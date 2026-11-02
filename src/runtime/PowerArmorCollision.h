#pragma once

#include "mechanism/PowerArmorControl.h"

namespace rock_pa_interactions
{
    // Moves the collision of one open power armor frame with its pose.
    //
    // A parked frame has one static body whose shape is a dynamic compound of 17 child
    // shapes (legs, arms, helmet, chest...). That compound is shared with every other frame
    // of the same model, so it is never edited. Instead, on first use this class copies it
    // into a compound of its own, installs that on the frame's body, and from then on moves
    // the 17 children to follow the bones that drive them. Destroying the object puts the
    // original shape back.
    //
    // The body itself is never changed otherwise: same motion type, collision filter and
    // world. Call only from ROCK's animation callback (the game thread).
    class PowerArmorCollision final
    {
    public:
        static constexpr std::size_t kChildShapes = 17;

        PowerArmorCollision() = default;
        ~PowerArmorCollision();
        PowerArmorCollision(const PowerArmorCollision&) = delete;
        PowerArmorCollision& operator=(const PowerArmorCollision&) = delete;

        // Checks once that the Havok functions used here hold the expected FO4VR code and
        // that the engine reference-counts body shapes, which the ownership below relies on.
        [[nodiscard]] static bool engineAvailable() noexcept;

        // collisionOwner: the frame's "colHelper" node, which owns the body.
        // rootWorld:      world transform of the frame's 3D root.
        // driverWorld:    world transforms of the 17 driver bones, in profile order.
        [[nodiscard]] bool update(
            RE::TESObjectREFR* reference,
            RE::NiAVObject* collisionOwner,
            const geo::Frame& rootWorld,
            std::span<const geo::Frame> driverWorld,
            double gameToHavok);

    private:
        // Holds one Havok reference to a shape and releases it on destruction.
        struct ShapeRelease
        {
            void operator()(const RE::hknpShape* shape) const noexcept { shape->RemoveReference(); }
        };
        template <class Shape>
        using ShapeReference = std::unique_ptr<Shape, ShapeRelease>;

        // The frame's body as found in the world's body array this call.
        struct LiveBody
        {
            const RE::hknpShape* shape{};
            geo::Frame world{};
        };

        struct ApplyRequest
        {
            PowerArmorCollision* self{};
            RE::hknpBSWorld* world{};
            const geo::Frame* rootWorld{};
            std::span<const geo::Frame> driverWorld;
            double gameToHavok{};
            bool success{};
        };

        struct RestoreRequest
        {
            PowerArmorCollision* self{};
            RE::hknpBSWorld* world{};
        };

        bool initialize(RE::TESObjectREFR* reference, RE::NiAVObject* collisionOwner, RE::hknpBSWorld* world, double gameToHavok);
        [[nodiscard]] std::optional<LiveBody> findBody(RE::hknpBSWorld* world, double havokToGame) const noexcept;
        static void apply(void* request) noexcept;
        static void restore(void* request) noexcept;

        // Declaration order is destruction order: shapes are released before the scene pointers.
        RE::NiPointer<RE::TESObjectREFR> reference_;
        RE::NiPointer<RE::NiAVObject> collisionOwner_;
        RE::NiPointer<RE::NiCollisionObject> collisionObject_;
        std::uintptr_t worldIdentity_{};
        std::uint32_t bodyId_{ 0x7FFF'FFFF };
        ShapeReference<const RE::hknpShape> originalShape_;           // the shared compound, kept alive until restored
        ShapeReference<RE::hknpDynamicCompoundShape> ownShape_;       // this frame's copy
        std::array<RE::hknpShapeInstance, kChildShapes> restChildren_{};     // closed-pose children, own compound's records
        std::array<RE::hknpShapeInstance, kChildShapes> movedChildren_{};    // scratch for UpdateInstances
        std::array<RE::hknpShapeInstanceId, kChildShapes> childIds_{};       // ids in the own compound
        std::array<RE::hknpShapeInstanceId, kChildShapes> movedChildIds_{};  // scratch for UpdateInstances
        std::array<RE::hkTransformf, kChildShapes> lastTransforms_{};        // last transform sent per child
        bool installed_{};
        bool sentOnce_{};
        const char* stage_{ "" };
    };
}
