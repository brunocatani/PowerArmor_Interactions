#pragma once

#include <cstdint>

namespace rock_pa_interactions::native_physics
{
    inline constexpr std::uint32_t kInvalidBodyId =
        0x7FFF'FFFFu;

    enum class CollisionBodyResolveStage : std::uint8_t
    {
        None,
        CollisionObject,
        SceneOwner,
        PhysicsSystem,
        PhysicsInstance,
        CurrentWorld,
        BodyTable,
        BodyIndex,
        BodyId
    };

    enum class CollisionBodyResolveStatus : std::uint8_t
    {
        Resolved,
        MissingCollisionObject,
        MissingSceneOwner,
        MissingExpectedWorld,
        UnreadableSceneOwner,
        SceneOwnerMismatch,
        UnreadablePhysicsSystem,
        MissingPhysicsSystem,
        UnreadableBodyIndex,
        UnreadablePhysicsInstance,
        MissingPhysicsInstance,
        UnreadableInstanceFields,
        WorldMismatch,
        InvalidBodyCount,
        MissingBodyIds,
        BodyIndexOutOfRange,
        UnreadableBodyId,
        InvalidBodyId
    };

    struct CollisionBodyResolveResult
    {
        CollisionBodyResolveStatus status{
            CollisionBodyResolveStatus::
                MissingCollisionObject
        };
        CollisionBodyResolveStage stage{
            CollisionBodyResolveStage::None
        };
        std::uint32_t bodyId{ kInvalidBodyId };

        [[nodiscard]] constexpr bool resolved()
            const noexcept
        {
            return status ==
                       CollisionBodyResolveStatus::Resolved &&
                   bodyId != kInvalidBodyId;
        }
    };

    [[nodiscard]] std::uintptr_t resolveHknpWorld(std::uintptr_t bhkWorld) noexcept;

    /*
     * Native scene pointers are transient witnesses, not lifetime-owning
     * references. This resolver performs guarded, fail-closed reads across the
     * verified FO4VR collision-wrapper layout and never invokes a virtual
     * function through the untrusted collision pointer.
     */
    [[nodiscard]] CollisionBodyResolveResult
    resolveCollisionBody(
        std::uintptr_t collisionObject,
        std::uintptr_t expectedSceneObject,
        std::uintptr_t expectedHknpWorld) noexcept;
}
