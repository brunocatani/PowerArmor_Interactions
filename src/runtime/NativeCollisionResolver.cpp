#include "runtime/NativeCollisionResolver.h"
#include "runtime/NativeRuntimeGuard.h"

#include <cstddef>
#include <cstdint>
#include <limits>

namespace rock_pa_interactions::native_physics
{
    namespace
    {
        /*
         * Fallout4VR.exe 1.2.72 raw-disassembly witnesses:
         * - NiCollisionObject constructors at 0x142996C00/0x142996D20
         *   establish sceneObject at +0x10.
         * - bhkNPCollisionObject constructors at
         *   0x141E07710/0x141E0B0E0 establish spSystem at +0x20 and
         *   systemBodyIdx at +0x28.
         * - bhkPhysicsSystem methods at 0x141E0C430/0x141E0C460/
         *   0x141E0C490/0x141E0C620 establish instance at +0x18 and the
         *   instance world/bodyIds/bodyCount fields at +0x18/+0x20/+0x28.
         */
        constexpr std::uintptr_t
            kCollisionObjectSceneObjectOffset = 0x10;
        constexpr std::uintptr_t
            kCollisionObjectPhysicsSystemOffset = 0x20;
        constexpr std::uintptr_t
            kCollisionObjectBodyIndexOffset = 0x28;
        constexpr std::uintptr_t
            kPhysicsSystemInstanceOffset = 0x18;
        constexpr std::uintptr_t
            kPhysicsInstanceWorldOffset = 0x18;
        constexpr std::uintptr_t
            kPhysicsInstanceBodyIdsOffset = 0x20;
        constexpr std::uintptr_t
            kPhysicsInstanceBodyCountOffset = 0x28;
        constexpr std::int32_t
            kMaximumReasonablePhysicsSystemBodies = 4096;
        constexpr std::uint32_t
            kMaximumReadableBodyId = 0x000F'FFFFu;
        constexpr std::uintptr_t kMinimumNativeAddress = 0x10000;

        [[nodiscard]] bool plausibleAddress(
            const std::uintptr_t address) noexcept
        {
            return address > kMinimumNativeAddress;
        }

        [[nodiscard]] bool fieldAddress(
            const std::uintptr_t base,
            const std::uintptr_t offset,
            std::uintptr_t& out) noexcept
        {
            out = 0;
            if (!plausibleAddress(base) ||
                offset >
                    (std::numeric_limits<
                        std::uintptr_t>::max)() -
                        base) {
                return false;
            }
            out = base + offset;
            return plausibleAddress(out);
        }

        template <class T>
        [[nodiscard]] bool guardedReadField(
            const std::uintptr_t base,
            const std::uintptr_t offset,
            T& out) noexcept
        {
            std::uintptr_t address = 0;
            if (!fieldAddress(base, offset, address)) {
                return false;
            }
            return native_runtime::guardedCopy(
                reinterpret_cast<const void*>(address),
                &out,
                sizeof(out));
        }
    }

    std::uintptr_t resolveHknpWorld(std::uintptr_t bhkWorld) noexcept {
        // Same established FO4VR bhkWorld seam used by ROCK 0.9's HavokRuntime.
        std::uintptr_t world{};
        return guardedReadField(bhkWorld,0x60,world) && plausibleAddress(world) ? world : 0;
    }

    CollisionBodyResolveResult resolveCollisionBody(
        const std::uintptr_t collisionObject,
        const std::uintptr_t expectedSceneObject,
        const std::uintptr_t expectedHknpWorld) noexcept
    {
        CollisionBodyResolveResult result{};
        if (!plausibleAddress(collisionObject)) {
            return result;
        }
        result.stage =
            CollisionBodyResolveStage::CollisionObject;

        if (!plausibleAddress(expectedSceneObject)) {
            result.status =
                CollisionBodyResolveStatus::
                    MissingSceneOwner;
            return result;
        }
        if (!plausibleAddress(expectedHknpWorld)) {
            result.status =
                CollisionBodyResolveStatus::
                    MissingExpectedWorld;
            return result;
        }

        std::uintptr_t sceneObject = 0;
        if (!guardedReadField(
                collisionObject,
                kCollisionObjectSceneObjectOffset,
                sceneObject)) {
            result.status =
                CollisionBodyResolveStatus::
                    UnreadableSceneOwner;
            return result;
        }
        result.stage =
            CollisionBodyResolveStage::SceneOwner;
        if (sceneObject != expectedSceneObject) {
            result.status =
                CollisionBodyResolveStatus::
                    SceneOwnerMismatch;
            return result;
        }

        std::uintptr_t physicsSystem = 0;
        if (!guardedReadField(
                collisionObject,
                kCollisionObjectPhysicsSystemOffset,
                physicsSystem)) {
            result.status =
                CollisionBodyResolveStatus::
                    UnreadablePhysicsSystem;
            return result;
        }
        if (!plausibleAddress(physicsSystem)) {
            result.status =
                CollisionBodyResolveStatus::
                    MissingPhysicsSystem;
            return result;
        }
        result.stage =
            CollisionBodyResolveStage::PhysicsSystem;

        std::uint32_t bodyIndex = 0;
        if (!guardedReadField(
                collisionObject,
                kCollisionObjectBodyIndexOffset,
                bodyIndex)) {
            result.status =
                CollisionBodyResolveStatus::
                    UnreadableBodyIndex;
            return result;
        }

        std::uintptr_t physicsInstance = 0;
        if (!guardedReadField(
                physicsSystem,
                kPhysicsSystemInstanceOffset,
                physicsInstance)) {
            result.status =
                CollisionBodyResolveStatus::
                    UnreadablePhysicsInstance;
            return result;
        }
        if (!plausibleAddress(physicsInstance)) {
            result.status =
                CollisionBodyResolveStatus::
                    MissingPhysicsInstance;
            return result;
        }
        result.stage =
            CollisionBodyResolveStage::PhysicsInstance;

        std::uintptr_t instanceWorld = 0;
        std::uintptr_t bodyIds = 0;
        std::int32_t bodyCount = 0;
        if (!guardedReadField(
                physicsInstance,
                kPhysicsInstanceWorldOffset,
                instanceWorld) ||
            !guardedReadField(
                physicsInstance,
                kPhysicsInstanceBodyIdsOffset,
                bodyIds) ||
            !guardedReadField(
                physicsInstance,
                kPhysicsInstanceBodyCountOffset,
                bodyCount)) {
            result.status =
                CollisionBodyResolveStatus::
                    UnreadableInstanceFields;
            return result;
        }
        if (instanceWorld != expectedHknpWorld) {
            result.status =
                CollisionBodyResolveStatus::WorldMismatch;
            return result;
        }
        result.stage =
            CollisionBodyResolveStage::CurrentWorld;

        if (bodyCount <= 0 ||
            bodyCount >
                kMaximumReasonablePhysicsSystemBodies) {
            result.status =
                CollisionBodyResolveStatus::
                    InvalidBodyCount;
            return result;
        }
        if (!plausibleAddress(bodyIds)) {
            result.status =
                CollisionBodyResolveStatus::MissingBodyIds;
            return result;
        }
        result.stage =
            CollisionBodyResolveStage::BodyTable;

        if (bodyIndex >=
            static_cast<std::uint32_t>(bodyCount)) {
            result.status =
                CollisionBodyResolveStatus::
                    BodyIndexOutOfRange;
            return result;
        }
        result.stage =
            CollisionBodyResolveStage::BodyIndex;

        const auto bodyIdOffset =
            static_cast<std::uintptr_t>(bodyIndex) *
            sizeof(std::uint32_t);
        std::uint32_t bodyId = kInvalidBodyId;
        if (!guardedReadField(
                bodyIds,
                bodyIdOffset,
                bodyId)) {
            result.status =
                CollisionBodyResolveStatus::
                    UnreadableBodyId;
            return result;
        }
        if (bodyId == kInvalidBodyId ||
            bodyId > kMaximumReadableBodyId) {
            result.status =
                CollisionBodyResolveStatus::InvalidBodyId;
            return result;
        }

        result.status =
            CollisionBodyResolveStatus::Resolved;
        result.stage = CollisionBodyResolveStage::BodyId;
        result.bodyId = bodyId;
        return result;
    }
}
