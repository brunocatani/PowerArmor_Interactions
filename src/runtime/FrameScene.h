#pragma once

#include "mechanism/PowerArmorControl.h"

namespace RE
{
    class NiAVObject;
}

namespace rock_pa_interactions
{
    // The scene graph of one parked power armor frame, looked up again every animation phase.
    //
    // Engine pointers are only valid for the phase that found them, so nothing here is kept
    // between phases. resolve() and writePose() read and write engine memory and must run
    // through REL::guarded_call (see run()), which turns a stale pointer into a failed
    // lookup instead of a crash.
    class FrameScene
    {
    public:
        enum class Purpose
        {
            Inspect,       // find the wheel and the close controls only
            WritePose,     // also bind every animated bone and collision driver
            RestoreClosed  // like WritePose, but puts every bone back in its closed pose
        };

        // Nodes visited when binding bones: the frame skeleton plus attached armor pieces.
        static constexpr std::size_t kMaxNodes = 768;
        // Close controls a profile may author (tools/build_power_armor.py enforces it).
        static constexpr std::size_t kMaxCloseControls = 4;

        FrameScene(std::uint32_t referenceFormId, const power_armor::Wheel& wheel, Purpose purpose) noexcept :
            referenceFormId_(referenceFormId),
            wheel_(wheel),
            purpose_(purpose)
        {}

        // Checks once that the game is FO4VR 1.2.72 and that the engine functions used by the
        // scene code hold the expected code, then remembers their addresses.
        [[nodiscard]] static bool engineAvailable() noexcept;

        // True when the reference is an enabled power armor frame furniture that uses the
        // model the authored profile was made from.
        [[nodiscard]] static bool isProfiledFrame(RE::TESObjectREFR* reference);

        // Run resolve() or writePose() under REL::guarded_call.
        // Return the exception code when it faulted, nullopt when it ran to the end.
        [[nodiscard]] std::optional<std::uint32_t> resolveGuarded() noexcept;
        [[nodiscard]] std::optional<std::uint32_t> writePoseGuarded() noexcept;

        // Results of a successful resolve.
        [[nodiscard]] bool valid() const noexcept { return valid_; }
        [[nodiscard]] const char* failure() const noexcept { return failure_; }
        [[nodiscard]] std::string_view failureDetail() const noexcept { return failureDetail_; }
        [[nodiscard]] std::uintptr_t rootIdentity() const noexcept { return reinterpret_cast<std::uintptr_t>(root_); }
        [[nodiscard]] RE::NiAVObject* root() const noexcept { return root_; }
        [[nodiscard]] const geo::Frame& closedWheel() const noexcept { return closedWheel_; }
        [[nodiscard]] const geo::Frame& liveWheel() const noexcept { return liveWheel_; }
        // World points of the profile's close controls; empty unless the frame is open.
        [[nodiscard]] std::span<const geo::Vec3> closeControls() const noexcept
        {
            return { closeControls_.data(), closeControlCount_ };
        }
        [[nodiscard]] std::size_t nodeCount() const noexcept { return nodeCount_; }

        // Only after a WritePose or RestoreClosed resolve.
        [[nodiscard]] RE::NiAVObject* collisionOwner() const noexcept { return collisionOwner_; }
        [[nodiscard]] const std::array<RE::NiAVObject*, 17>& collisionDrivers() const noexcept { return collisionDrivers_; }

    private:
        static void resolve(void* scene) noexcept;
        static void writePose(void* scene) noexcept;

        bool findWheel();
        bool bindNodes();
        void fail(const char* failure, std::string_view detail = {}) noexcept;

        // Inputs.
        std::uint32_t referenceFormId_;
        const power_armor::Wheel& wheel_;
        Purpose purpose_;

        // Wheel and close controls.
        RE::NiAVObject* root_{};
        RE::NiAVObject* wheelNode_{};
        RE::NiAVObject* skeletonRoot_{};
        geo::Frame closedWheel_{};
        geo::Frame liveWheel_{};
        std::array<geo::Vec3, kMaxCloseControls> closeControls_{};
        std::size_t closeControlCount_{};

        // Bone and collision bindings (WritePose and RestoreClosed).
        RE::NiAVObject* collisionOwner_{};
        std::array<RE::NiAVObject*, 17> collisionDrivers_{};
        std::array<RE::NiAVObject*, kMaxNodes> nodes_{};
        std::array<std::int16_t, kMaxNodes> boneOfNode_{};    // index into the profile's bones, -1 for none
        std::array<bool, kMaxNodes> updateWorldOfNode_{};     // node uses a known UpdateWorldData
        std::size_t nodeCount_{};

        bool valid_{};
        const char* failure_{ "not resolved" };
        std::string_view failureDetail_;
    };
}
