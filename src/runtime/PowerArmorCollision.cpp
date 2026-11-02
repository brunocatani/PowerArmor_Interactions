#include "runtime/PowerArmorCollision.h"

#include "PowerArmorData.h"
#include "runtime/Transforms.h"

namespace rock_pa_interactions
{
    namespace
    {
        const power_armor::Profile& profile = power_armor::authored::profile;

        constexpr std::uint32_t kInvalidBodyId = 0x7FFF'FFFF;
        constexpr std::uint32_t kMaxBodyId = 0x000F'FFFF;      // larger ids are treated as garbage
        constexpr std::int32_t kMaxSystemBodies = 4096;        // bodies in one bhkPhysicsSystem
        constexpr std::int32_t kMaxOwnCompoundSlots = 64;      // instance slots of the copied compound
        constexpr float kTransformTolerance = 1.0e-5f;         // smaller child moves are not sent
        // Havok-to-game scale used only to validate the body transform while restoring.
        constexpr double kApproxHavokToGame = 70.0;

        // Reads a field of an engine object through its address, without trusting the object.
        template <class T>
        [[nodiscard]] std::optional<T> readField(const T& field) noexcept
        {
            return REL::guarded_read<T>(std::addressof(field));
        }

        // Finds the body id of a collision object's single body:
        // collision object -> physics system -> instance in the current world -> body id.
        // Every hop is checked; a stale or foreign object gives nullopt.
        [[nodiscard]] std::optional<std::uint32_t> findBodyId(
            const RE::NiCollisionObject* collisionObject,
            const RE::NiAVObject* expectedOwner,
            const RE::hknpBSWorld* expectedWorld) noexcept
        {
            if (!collisionObject || !expectedOwner || !expectedWorld) {
                return std::nullopt;
            }
            const auto owner = readField(collisionObject->sceneObject);
            if (!owner || *owner != expectedOwner) {
                return std::nullopt;
            }

            const auto* npCollision = static_cast<const RE::bhkNPCollisionObject*>(collisionObject);
            static_assert(sizeof(npCollision->spSystem) == sizeof(RE::bhkPhysicsSystem*));
            const auto system = REL::guarded_read<RE::bhkPhysicsSystem*>(std::addressof(npCollision->spSystem));
            const auto bodyIndex = readField(npCollision->systemBodyIdx);
            if (!system || !*system || !bodyIndex) {
                return std::nullopt;
            }

            const auto instancePointer = readField((*system)->instance);
            if (!instancePointer || !*instancePointer) {
                return std::nullopt;
            }
            const auto instance = REL::guarded_read<RE::hknpPhysicsSystemInstance>(*instancePointer);
            if (!instance || instance->world != expectedWorld) {
                return std::nullopt;
            }
            if (instance->bodyCount <= 0 || instance->bodyCount > kMaxSystemBodies || !instance->bodyIds ||
                *bodyIndex >= static_cast<std::uint32_t>(instance->bodyCount)) {
                return std::nullopt;
            }

            const auto bodyId = REL::guarded_read<std::uint32_t>(instance->bodyIds + *bodyIndex);
            if (!bodyId || *bodyId == kInvalidBodyId || *bodyId > kMaxBodyId) {
                return std::nullopt;
            }
            return *bodyId;
        }

        [[nodiscard]] RE::hknpBSWorld* worldOf(RE::TESObjectREFR* reference)
        {
            auto* cell = reference ? reference->GetParentCell() : nullptr;
            return RE::hknpBSWorld::FromBhkWorld(cell ? cell->GetbhkWorld() : nullptr);
        }
    }

    bool PowerArmorCollision::engineAvailable() noexcept
    {
        if (!REL::Module::IsVR() || REL::Module::get().version() != F4SE::RUNTIME_VR_1_2_72) {
            logger::error("Collision functions: Fallout4VR.exe 1.2.72 is required");
            return false;
        }
        const std::pair<const char*, bool> checks[]{
            { "hknpWorld::SetBodyShape", RE::hknpWorld::SetBodyShapeVRCodeMatches() },
            { "hknpDynamicCompoundShape", RE::hknpDynamicCompoundShape::VRCodeMatches() },
            { "hknpShapeInstance", RE::hknpShapeInstance::VRCodeMatches() },
            { "hknpCompoundShapeCinfo", RE::hknpCompoundShapeCinfo::VRCodeMatches() },
            { "hknpBSWorld", RE::hknpBSWorld::VRCodeMatches() },
        };
        for (const auto& [name, matches] : checks) {
            if (!matches) {
                logger::error("Collision functions: {} code does not match FO4VR 1.2.72", name);
                return false;
            }
        }
        if (!RE::hknpWorld::AreBodyShapesReferenceCounted()) {
            logger::error("Collision functions: the engine does not reference-count body shapes");
            return false;
        }
        return true;
    }

    // Reads the frame's body from the world's body array and checks it is still ours: same
    // id, same owning collision object, and (once installed) still carrying our compound.
    std::optional<PowerArmorCollision::LiveBody> PowerArmorCollision::findBody(
        RE::hknpBSWorld* world, double havokToGame) const noexcept
    {
        if (reinterpret_cast<std::uintptr_t>(world) != worldIdentity_ || !collisionOwner_ || !collisionObject_) {
            return std::nullopt;
        }
        const auto bodyId = findBodyId(collisionObject_.get(), collisionOwner_.get(), world);
        if (!bodyId || *bodyId != bodyId_) {
            return std::nullopt;
        }
        auto* bodies = world->GetBodyArrayGuarded();
        if (!bodies) {
            return std::nullopt;
        }
        const auto& body = bodies[bodyId_];

        const auto storedId = readField(body.bodyId.value);
        const auto owner = readField(body.userData);
        const auto shape = readField(body.shape);
        RE::hkTransformf transform{};
        if (!storedId || *storedId != bodyId_ ||
            !owner || *owner != reinterpret_cast<std::uintptr_t>(collisionObject_.get()) ||
            !shape || !REL::guarded_copy(body.transformCol0, std::addressof(transform), sizeof(transform))) {
            return std::nullopt;
        }
        const auto pose = transforms::read(transform, havokToGame);
        if (!pose) {
            return std::nullopt;
        }
        if (installed_ && *shape != ownShape_.get()) {
            return std::nullopt;
        }
        return LiveBody{ *shape, *pose };
    }

    // First update: finds the body, checks its shape is the 17-child compound the profile
    // was made for, and builds this frame's own copy of it.
    bool PowerArmorCollision::initialize(
        RE::TESObjectREFR* reference, RE::NiAVObject* collisionOwner, RE::hknpBSWorld* world, double gameToHavok)
    {
        stage_ = "find body";
        reference_.reset(reference);
        collisionOwner_.reset(collisionOwner);
        collisionObject_ = collisionOwner->collisionObject;
        worldIdentity_ = reinterpret_cast<std::uintptr_t>(world);
        const auto bodyId = findBodyId(collisionObject_.get(), collisionOwner, world);
        if (!bodyId) {
            return false;
        }
        bodyId_ = *bodyId;

        stage_ = "read body";
        const auto live = findBody(world, 1.0 / gameToHavok);
        if (!live || !live->shape) {
            return false;
        }

        // The exact engine type and child count, not a hash of the asset.
        stage_ = "check shape";
        const auto* shared = static_cast<const RE::hknpDynamicCompoundShape*>(live->shape);
        static const REL::Relocation<std::uintptr_t> compoundVtable{ RE::VTABLE::hknpDynamicCompoundShape[0] };
        const auto vtable = REL::guarded_read<std::uintptr_t>(shared);
        const auto childCount = readField(shared->numInstances);
        const auto children = readField(shared->instances);
        if (!vtable || *vtable != compoundVtable.address() ||
            !childCount || *childCount != static_cast<std::int32_t>(kChildShapes) || !children ||
            !REL::guarded_copy(*children, restChildren_.data(), sizeof(restChildren_))) {
            return false;
        }

        stage_ = "copy shape";
        live->shape->AddReference();
        originalShape_.reset(live->shape);
        childIds_.fill(0x7FFF);
        RE::hknpCompoundShapeCinfo cinfo{ restChildren_.data(), static_cast<std::int32_t>(kChildShapes) };
        cinfo.instanceIdsOut = childIds_.data();
        ownShape_.reset(RE::hknpDynamicCompoundShape::Create(cinfo));
        if (!ownShape_) {
            return false;
        }

        const auto ownChildren = readField(ownShape_->instances);
        const auto ownSlots = readField(ownShape_->numInstances);
        if (!ownChildren || !ownSlots || *ownSlots < 0 || *ownSlots > kMaxOwnCompoundSlots) {
            return false;
        }
        for (std::size_t i = 0; i < kChildShapes; ++i) {
            if (childIds_[i] < 0 || childIds_[i] >= *ownSlots) {
                return false;
            }
            for (std::size_t j = 0; j < i; ++j) {
                if (childIds_[i] == childIds_[j]) {
                    return false;
                }
            }
            // UpdateInstances copies whole records, including the compound's own tree index
            // packed into the transform's w. Keep the new compound's records, not the shared
            // original's.
            if (!REL::guarded_copy(*ownChildren + childIds_[i], std::addressof(restChildren_[i]), sizeof(RE::hknpShapeInstance))) {
                return false;
            }
        }
        stage_ = "ready";
        return true;
    }

    // Moves the children whose driver bone moved, then installs the own compound on the
    // first call. Runs under REL::guarded_call with the world write lock held.
    void PowerArmorCollision::apply(void* context) noexcept
    {
        auto& request = *static_cast<ApplyRequest*>(context);
        auto& self = *request.self;

        self.stage_ = "read body";
        const auto body = self.findBody(request.world, 1.0 / request.gameToHavok);
        if (!body || !self.ownShape_) {
            return;
        }

        std::size_t changed = 0;
        for (std::size_t i = 0; i < kChildShapes; ++i) {
            RE::hkTransformf restTransform;
            std::memcpy(std::addressof(restTransform), self.restChildren_[i].transform, sizeof(restTransform));
            const auto rest = transforms::read(restTransform, 1.0 / request.gameToHavok);
            if (!rest) {
                return;
            }
            const auto pose = power_armor::collisionChild(
                body->world, *request.rootWorld, profile.collisionBindings[i].closedInRoot, request.driverWorld[i], *rest);
            const auto target = transforms::toHavok(pose, request.gameToHavok);
            if (self.sentOnce_ && transforms::nearlyEqual(target, self.lastTransforms_[i], kTransformTolerance)) {
                continue;
            }
            self.movedChildren_[changed] = self.restChildren_[i];
            self.movedChildIds_[changed] = self.childIds_[i];
            self.movedChildren_[changed].SetTransform(target);
            self.lastTransforms_[i] = target;
            ++changed;
        }

        self.stage_ = "update children";
        if (changed) {
            self.ownShape_->UpdateInstances(self.movedChildIds_.data(), static_cast<std::int32_t>(changed), self.movedChildren_.data());
        }
        self.sentOnce_ = true;

        if (!self.installed_) {
            self.stage_ = "install shape";
            request.world->SetBodyShape(RE::hknpBodyId{ self.bodyId_ }, self.ownShape_.get());
            self.installed_ = true;
            if (!self.findBody(request.world, 1.0 / request.gameToHavok)) {
                return;
            }
            logger::info("Power armor collision installed ref={:08X} body={} sections={}; native body retained",
                self.reference_->GetFormID(), self.bodyId_, kChildShapes);
        }
        self.stage_ = "done";
        request.success = true;
    }

    // Puts the shared compound back on the body. Runs under REL::guarded_call with the world
    // write lock held.
    void PowerArmorCollision::restore(void* context) noexcept
    {
        auto& request = *static_cast<RestoreRequest*>(context);
        auto& self = *request.self;
        if (!self.installed_ || !self.findBody(request.world, kApproxHavokToGame)) {
            return;
        }
        request.world->SetBodyShape(RE::hknpBodyId{ self.bodyId_ }, self.originalShape_.get());
        self.installed_ = false;
    }

    PowerArmorCollision::~PowerArmorCollision()
    {
        if (!installed_) {
            return;
        }
        // A different world means the cell unloaded and the body is gone with it.
        auto* world = worldOf(reference_.get());
        if (reinterpret_cast<std::uintptr_t>(world) != worldIdentity_) {
            return;
        }
        RE::hknpBSWorld::WriteLock lock{ *world };
        RestoreRequest request{ this, world };
        const auto result = REL::guarded_call(&PowerArmorCollision::restore, &request);
        if (!result.completed || installed_) {
            logger::warn("Power armor collision restoration unavailable ref={:08X} body={}; native identity changed",
                reference_ ? reference_->GetFormID() : 0, bodyId_);
        }
    }

    bool PowerArmorCollision::update(
        RE::TESObjectREFR* reference,
        RE::NiAVObject* collisionOwner,
        const geo::Frame& rootWorld,
        std::span<const geo::Frame> driverWorld,
        double gameToHavok)
    {
        if (!collisionOwner || !collisionOwner->collisionObject || driverWorld.size() != kChildShapes ||
            profile.collisionBindings.size() != kChildShapes || !std::isfinite(gameToHavok) || gameToHavok <= 0) {
            return false;
        }
        auto* world = worldOf(reference);
        if (!world) {
            return false;
        }

        // The write lock keeps the physics step out while the shape changes. Only ROCK's
        // animation callback (game thread) gets here.
        RE::hknpBSWorld::WriteLock lock{ *world };
        if (!ownShape_ && !initialize(reference, collisionOwner, world, gameToHavok)) {
            logger::error("Power armor collision initialization rejected ref={:08X} body={} stage={}",
                reference ? reference->GetFormID() : 0, bodyId_, stage_);
            return false;
        }

        ApplyRequest request{ this, world, &rootWorld, driverWorld, gameToHavok };
        const auto result = REL::guarded_call(&PowerArmorCollision::apply, &request);
        if (!result.completed || !request.success) {
            logger::error("Power armor collision native update rejected stage={} fault={:08X}", stage_, result.exceptionCode);
        }
        return result.completed && request.success;
    }
}
