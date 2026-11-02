#include "runtime/FrameScene.h"

#include "PowerArmorData.h"
#include "runtime/Transforms.h"

#include <cstring>

namespace rock_pa_interactions
{
    namespace
    {
        namespace pa = power_armor;

        const pa::Profile& profile = pa::authored::profile;

        // Longest parent chain walked when looking for an ancestor.
        constexpr int kMaxAncestorDepth = 64;

        // Engine functions the scene code compares vtable entries with. An object is only
        // trusted (searched, traversed or updated) when its vtable points at one of these.
        struct SceneFunctions
        {
            std::uintptr_t avObjectGetObjectByName{};   // NiAVObject: matches its own name only
            std::uintptr_t nodeGetObjectByName{};       // NiNode: also searches the children
            std::uintptr_t avObjectUpdateWorldData{};   // NiAVObject: updates the collision object too
            std::uintptr_t geometryUpdateWorldData{};   // BSGeometry
            std::uintptr_t collisionUpdateWorldData{};  // bhkNPCollisionObject
        };

        [[nodiscard]] std::optional<SceneFunctions> loadSceneFunctions() noexcept
        {
            if (!REL::Module::IsVR() || REL::Module::get().version() != F4SE::RUNTIME_VR_1_2_72) {
                logger::error("Scene functions: Fallout4VR.exe 1.2.72 is required");
                return std::nullopt;
            }
            const std::pair<const char*, bool> checks[]{
                { "NiNode", RE::NiNode::VRCodeMatches() },
                { "NiAVObject", RE::NiAVObject::VRCodeMatches() },
                { "BSGeometry", RE::BSGeometry::VRCodeMatches() },
                { "bhkNPCollisionObject", RE::bhkNPCollisionObject::VRCodeMatches() },
            };
            for (const auto& [name, matches] : checks) {
                if (!matches) {
                    logger::error("Scene functions: {} code does not match FO4VR 1.2.72", name);
                    return std::nullopt;
                }
            }
            return SceneFunctions{
                RE::NiAVObject::GetObjectByNameID.address(),
                RE::NiNode::GetObjectByNameID.address(),
                RE::NiAVObject::UpdateWorldDataID.address(),
                RE::BSGeometry::UpdateWorldDataID.address(),
                RE::bhkNPCollisionObject::VR_UpdateWorldDataOffset.address()
            };
        }

        [[nodiscard]] const std::optional<SceneFunctions>& sceneFunctions() noexcept
        {
            static const auto functions = loadSceneFunctions();
            return functions;
        }

        [[nodiscard]] const pa::Bone& wheelBone() noexcept
        {
            // tools/build_power_armor.py refuses a profile without a "Wheel" bone.
            return *std::find_if(profile.bones.begin(), profile.bones.end(),
                [](const pa::Bone& bone) { return bone.name == "Wheel"; });
        }

        [[nodiscard]] bool frameUsesProfiledModel(RE::TESObjectREFR* reference)
        {
            if (!reference || reference->IsDisabled() || reference->IsDeleted()) {
                return false;
            }
            const auto* base = reference->GetObjectReference();
            if (!base || !base->Is(RE::ENUM_FORM_ID::kFURN)) {
                return false;
            }
            const auto* model = reference->GetTESModel();
            if (!model || !model->GetModel()) {
                return false;
            }

            // The profile path starts with "meshes/"; the form's path may or may not.
            constexpr std::size_t kMeshesPrefix = 7;
            std::string_view path = model->GetModel();
            std::string_view expected = profile.model;
            expected.remove_prefix(kMeshesPrefix);
            if (path.size() == expected.size() + kMeshesPrefix) {
                path.remove_prefix(kMeshesPrefix);
            }
            if (path.size() != expected.size()) {
                return false;
            }
            for (std::size_t i = 0; i < path.size(); ++i) {
                char c = path[i];
                if (c == '\\') {
                    c = '/';
                }
                if (c >= 'A' && c <= 'Z') {
                    c = static_cast<char>(c + ('a' - 'A'));
                }
                if (c != expected[i]) {
                    return false;
                }
            }
            return true;
        }

        // Bone and driver names are matched ignoring case, like the engine's own lookups.
        [[nodiscard]] bool nameIs(const RE::NiAVObject* node, const char* name) noexcept
        {
            return node->name.c_str() && _stricmp(node->name.c_str(), name) == 0;
        }

        // The skeleton root and the collision owner are matched exactly.
        [[nodiscard]] bool nameIsExactly(const RE::NiAVObject* node, const char* name) noexcept
        {
            return node->name.c_str() && std::strcmp(node->name.c_str(), name) == 0;
        }

        // Walks up from node (included) and returns true when ancestor is on the way.
        [[nodiscard]] bool isUnder(const RE::NiAVObject* node, const RE::NiAVObject* ancestor) noexcept
        {
            for (int depth = 0; node && depth < kMaxAncestorDepth; ++depth, node = node->parent) {
                if (node == ancestor) {
                    return true;
                }
            }
            return false;
        }

        // GetObjectByName, called only when root uses one of the two known implementations.
        // (CommonLib declares the flat vtable slot; FO4VR's differs, see VR_GetObjectByNameSlot.)
        [[nodiscard]] RE::NiAVObject* findByName(const SceneFunctions& functions, RE::NiAVObject* root, std::string_view name)
        {
            const auto function = REL::guarded_read_vfunc(root, RE::NiAVObject::VR_GetObjectByNameSlot);
            if (function != functions.nodeGetObjectByName && function != functions.avObjectGetObjectByName) {
                return nullptr;
            }
            using GetObjectByName = RE::NiAVObject* (*)(RE::NiAVObject*, const RE::BSFixedString&);
            return reinterpret_cast<GetObjectByName>(function)(root, RE::BSFixedString(name));
        }

        // NiAVObject::UpdateWorldData also updates the node's collision object, but only when
        // that collision object's own update is bhkNPCollisionObject's. Nodes without a
        // collision object are always fine.
        [[nodiscard]] bool collisionUpdateIsKnown(const SceneFunctions& functions, RE::NiAVObject* node) noexcept
        {
            if (!node->collisionObject) {
                return true;
            }
            const auto function = REL::guarded_read_vfunc(
                node->collisionObject.get(), RE::NiCollisionObject::VR_UpdateWorldDataSlot);
            return function == functions.collisionUpdateWorldData;
        }
    }

    bool FrameScene::engineAvailable() noexcept
    {
        return sceneFunctions().has_value();
    }

    bool FrameScene::isProfiledFrame(RE::TESObjectREFR* reference)
    {
        return frameUsesProfiledModel(reference);
    }

    std::optional<std::uint32_t> FrameScene::resolveGuarded() noexcept
    {
        const auto result = REL::guarded_call(&FrameScene::resolve, this);
        return result.completed ? std::nullopt : std::optional{ result.exceptionCode };
    }

    std::optional<std::uint32_t> FrameScene::writePoseGuarded() noexcept
    {
        const auto result = REL::guarded_call(&FrameScene::writePose, this);
        return result.completed ? std::nullopt : std::optional{ result.exceptionCode };
    }

    void FrameScene::fail(const char* failure, std::string_view detail) noexcept
    {
        failure_ = failure;
        failureDetail_ = detail;
    }

    void FrameScene::resolve(void* context) noexcept
    {
        auto& scene = *static_cast<FrameScene*>(context);
        if (!scene.findWheel()) {
            return;
        }
        if (scene.purpose_ == Purpose::Inspect) {
            scene.valid_ = true;
            return;
        }
        if (scene.bindNodes()) {
            scene.valid_ = true;
        }
    }

    // Finds the frame's 3D, its wheel and the skeleton root, and computes where the wheel is
    // when closed and where it is now.
    bool FrameScene::findWheel()
    {
        const auto& functions = sceneFunctions();
        if (!functions) {
            fail("engine functions unavailable");
            return false;
        }

        fail("reference");
        auto* reference = RE::TESForm::GetFormByID<RE::TESObjectREFR>(referenceFormId_);
        if (!frameUsesProfiledModel(reference)) {
            return false;
        }
        root_ = reference->Get3D();
        if (!root_) {
            return false;
        }

        fail("wheel");
        wheelNode_ = findByName(*functions, root_, "Wheel");
        if (!wheelNode_ || !wheelNode_->parent) {
            return false;
        }
        RE::NiAVObject* ancestor = wheelNode_->parent;
        for (int depth = 0; ancestor && depth < kMaxAncestorDepth; ++depth, ancestor = ancestor->parent) {
            if (nameIsExactly(ancestor, "Root")) {
                skeletonRoot_ = ancestor;
                break;
            }
        }
        if (!skeletonRoot_) {
            return false;
        }

        const auto wheelParent = transforms::read(wheelNode_->parent->world);
        if (!wheelParent) {
            return false;
        }
        closedWheel_ = geo::compose(*wheelParent, wheelBone().closed);
        liveWheel_ = geo::compose(*wheelParent, pa::wheelLocal(wheelBone(), wheel_.angle()));
        // While the hand turns the wheel this mod writes its pose, so the computed one is the
        // truth. Otherwise the scene graph is.
        if (wheel_.phase() != pa::Phase::Turning) {
            const auto wheelWorld = transforms::read(wheelNode_->world);
            if (!wheelWorld) {
                return false;
            }
            liveWheel_ = *wheelWorld;
        }

        // An open frame closes from any of the profile's close controls: points on animated
        // bones, so they follow the opening pose. A control whose bone is not found is skipped.
        if (purpose_ == Purpose::Inspect && wheel_.phase() == pa::Phase::Open) {
            for (const auto& control : profile.closeControls) {
                if (closeControlCount_ == closeControls_.size()) {
                    break;
                }
                auto* bone = findByName(*functions, skeletonRoot_, control.node);
                if (!bone) {
                    continue;
                }
                if (const auto boneWorld = transforms::read(bone->world)) {
                    closeControls_[closeControlCount_++] = geo::point(*boneWorld, control.offset);
                }
            }
        }
        return true;
    }

    // Walks every node under the frame's 3D (skeleton and attached armor) and binds:
    // - each animated bone of the profile, matched by its name and its parent's name;
    // - the 17 collision drivers and the colHelper node that owns the frame's body;
    // - which nodes can be refreshed with UpdateWorldData after the pose is written.
    // Nothing is written here; writePose() runs only after everything bound.
    bool FrameScene::bindNodes()
    {
        const auto& functions = *sceneFunctions();
        fail("node walk");
        nodes_[nodeCount_++] = root_;
        boneOfNode_.fill(-1);
        std::array<bool, 100> boneFound{};  // the profile compiler allows at most 100 bones

        for (std::size_t i = 0; i < nodeCount_; ++i) {
            auto* node = nodes_[i];
            const auto getObjectByName = REL::guarded_read_vfunc(node, RE::NiAVObject::VR_GetObjectByNameSlot);
            const auto updateWorldData = REL::guarded_read_vfunc(node, RE::NiAVObject::VR_UpdateWorldDataSlot);
            if (!getObjectByName || !updateWorldData) {
                return false;
            }

            updateWorldOfNode_[i] = updateWorldData == functions.avObjectUpdateWorldData ||
                                    updateWorldData == functions.geometryUpdateWorldData;
            if (updateWorldOfNode_[i] && !collisionUpdateIsKnown(functions, node)) {
                fail("unknown collision update", node->name.c_str() ? node->name.c_str() : "");
                return false;
            }

            // Collision owner and drivers come from the frame skeleton, not attached armor.
            if (node->name.c_str() && isUnder(node, skeletonRoot_)) {
                if (nameIsExactly(node, "colHelper") && node->collisionObject) {
                    collisionOwner_ = node;
                }
                for (std::size_t b = 0; b < profile.collisionBindings.size(); ++b) {
                    if (nameIs(node, profile.collisionBindings[b].node.data())) {
                        collisionDrivers_[b] = node;
                    }
                }
            }

            // Animated bones, in the skeleton and in skinned armor copies of it alike.
            if (node->name.c_str() && node->parent && node->parent->name.c_str()) {
                for (std::size_t b = 0; b < profile.bones.size(); ++b) {
                    const auto& bone = profile.bones[b];
                    if (!nameIs(node, bone.name.data()) || !nameIs(node->parent, bone.parent.data())) {
                        continue;
                    }
                    if (updateWorldData != functions.avObjectUpdateWorldData || !transforms::read(node->local)) {
                        fail("bone with unknown update or transform", bone.name);
                        return false;
                    }
                    boneOfNode_[i] = static_cast<std::int16_t>(b);
                    boneFound[b] = true;
                    break;
                }
            }

            // Queue the children of nodes that use NiNode's GetObjectByName (real NiNodes).
            if (getObjectByName == functions.nodeGetObjectByName) {
                const auto& children = reinterpret_cast<RE::NiNode*>(node)->GetRuntimeData().children;
                if (children.size() > nodes_.size()) {
                    return false;
                }
                for (const auto& child : children) {
                    if (!child) {
                        continue;
                    }
                    if (nodeCount_ == nodes_.size() || child->parent != node) {
                        return false;
                    }
                    nodes_[nodeCount_++] = child.get();
                }
            }
        }

        fail("bindings");
        for (std::size_t b = 0; b < profile.bones.size(); ++b) {
            if (!boneFound[b]) {
                fail("missing bone", profile.bones[b].name);
                return false;
            }
        }
        if (!collisionOwner_) {
            fail("missing colHelper");
            return false;
        }
        for (std::size_t b = 0; b < collisionDrivers_.size(); ++b) {
            if (!collisionDrivers_[b]) {
                fail("missing collision driver", profile.collisionBindings[b].node);
                return false;
            }
        }
        return true;
    }

    // Writes the bone poses for the wheel's current phase, then refreshes world transforms.
    // Shared skin bones and attached skeleton copies follow the same pose; the armor
    // inventory and the furniture state stay the engine's.
    void FrameScene::writePose(void* context) noexcept
    {
        auto& scene = *static_cast<FrameScene*>(context);
        const auto phase = scene.wheel_.phase();
        const bool restoring = scene.purpose_ == Purpose::RestoreClosed;

        for (std::size_t i = 0; i < scene.nodeCount_; ++i) {
            if (scene.boneOfNode_[i] < 0) {
                continue;
            }
            const auto& bone = profile.bones[scene.boneOfNode_[i]];
            auto& local = scene.nodes_[i]->local;

            if (phase == pa::Phase::Closed || (restoring && phase != pa::Phase::Turning)) {
                // Every bone at rest.
                transforms::write(bone.closed, local);
            } else if (phase == pa::Phase::Turning || restoring) {
                // Only the wheel moves while it is turned.
                if (bone.name == "Wheel") {
                    transforms::write(restoring ? bone.closed : pa::wheelLocal(bone, scene.wheel_.angle()), local);
                }
            } else {
                // Opening, open or closing: sample the authored opening motion.
                transforms::write(geo::sample(bone.opening, scene.wheel_.opening()), local);
            }
        }

        // Refresh world transforms of every node below the root. The frame body itself
        // (owned by colHelper) is driven by PowerArmorCollision; any other collider on a moving
        // attachment gets the engine's normal collision update, like an animated door's.
        for (std::size_t i = 1; i < scene.nodeCount_; ++i) {
            if (!scene.updateWorldOfNode_[i]) {
                continue;
            }
            auto* node = scene.nodes_[i];
            if (node->collisionObject && node != scene.collisionOwner_) {
                // Non-null update data makes UpdateWorldData update the collision object too.
                RE::NiUpdateData update{};
                node->UpdateWorldData(&update);
            } else {
                node->UpdateWorldData(nullptr);
            }
        }
    }
}
