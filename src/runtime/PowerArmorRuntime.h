#pragma once

#include "mechanism/PowerArmorControl.h"
#include "runtime/PowerArmorCollision.h"

#include <ROCK/Animation.h>
#include <ROCK/Client.h>
#include <ROCK/Collision.h>
#include <ROCK/Grab.h>
#include <ROCK/Hands.h>
#include <ROCK/Input.h>
#include <ROCK/Touch.h>

#include <atomic>

namespace F4SE
{
    class SerializationInterface;
}

namespace rock_pa_interactions
{
    class FrameScene;

    // The whole interaction, driven by ROCK's animation phase callback.
    //
    // Before ROCK runs each frame (BeforeRock) it finds parked power armor frames near the
    // player, reads both hands, and lets a hand grab and turn a frame's back wheel or grab one
    // of an open frame's close controls to close it. After ROCK runs (AfterRock) it writes the frame's
    // bone pose, moves its collision, and places the grabbing hand on the wheel.
    //
    // Ownership: the animation callback owns all scene and wheel state. The F4SE message
    // callbacks bind ROCK (connect) and set dataReady_ and epoch_; the serialization callbacks
    // read and reset the opened-frame list. Those three are atomic and hold plain values
    // (form IDs), never engine pointers.
    class PowerArmorRuntime final
    {
    public:
        static PowerArmorRuntime& get() noexcept;

        void connect() noexcept;    // binds to ROCK; safe to call again
        void dataReady() noexcept;  // the game data is loaded
        void invalidate() noexcept; // a save is being loaded: drop everything tracked
        void revert() noexcept;     // new game or load: forget which frames were open

        void save(const F4SE::SerializationInterface* serialization) noexcept;
        // Returns false for records this mod does not own, so the caller can skip them.
        bool loadRecord(const F4SE::SerializationInterface* serialization, std::uint32_t type,
            std::uint32_t version, std::uint32_t length) noexcept;

    private:
        using Context = rock::api::animation::AnimationPhaseContext;

        static constexpr std::size_t kMaxTrackedArmor = 16;
        static constexpr std::size_t kMaxOpenedArmor = 256;

        // A parked power armor frame near the player.
        struct TrackedArmor
        {
            std::uint32_t referenceFormId{};
            std::uint32_t classifiedBaseFormId{};  // base form already confirmed as a power armor frame
            std::uintptr_t rootIdentity{};         // its 3D root when last seen; a new 3D resets the wheel
            power_armor::Wheel wheel;
            bool manual{};    // this mod drives the pose (turned, opening, open or closing)
            bool admitted{};  // passed this frame's BeforeRock checks
            double poseMicros{};
            double peakPoseMicros{};
            std::uint32_t poseSamples{};
            std::unique_ptr<PowerArmorCollision> collision;
        };

        // One hand (index 0 right, 1 left).
        struct HandState
        {
            int armor{ -1 };            // index into armors_ of the wheel this hand holds
            bool buttonDown{ true };    // grip button level last frame; starts "down" so a held grip is not a press
            bool touchLeased{};         // a ROCK Touch authored-hand lease is active
            bool visualLeased{};        // a ROCK Animation hand-visual lease is active
            bool inputLeased{};         // a ROCK Input suppression lease is active
            geo::Frame tracked{};       // the hand's raw tracked frame this frame
            geo::Vec3 contact{};        // grip point on the rim, in the wheel's own (rotating) frame
        };

        // This frame's view of both hands, filled by readHands().
        struct HandInputs
        {
            std::array<bool, 2> valid{};
            std::array<bool, 2> pressed{};  // grip went from released to held this frame
            std::array<geo::Vec3, 2> palms{};
        };

        // Closest reachable wheel rim and close control per hand, filled by updateArmors().
        struct Candidates
        {
            std::array<int, 2> rimArmor{ -1, -1 };
            std::array<double, 2> rimDistance{};
            std::array<geo::Vec3, 2> rimContact{};
            std::array<int, 2> closeArmor{ -1, -1 };
            std::array<double, 2> closeDistance{};
            std::array<geo::Vec3, 2> closePoint{};
            std::array<geo::Frame, kMaxTrackedArmor> closedWheel{};
            std::array<geo::Frame, kMaxTrackedArmor> liveWheel{};
        };

        static void ROCK_CALL animationCallback(const Context* context, void* self) noexcept;
        void onAnimationPhase(const Context& context);

        // BeforeRock steps, in order.
        void beforeRock(const Context& context);
        [[nodiscard]] HandInputs readHands(const Context& context, bool normalHands);
        [[nodiscard]] Candidates updateArmors(const Context& context, const HandInputs& hands, bool normalHands);
        void updateGrips(const Context& context, const HandInputs& hands, const Candidates& candidates);
        void turnWheels(const HandInputs& hands, const Candidates& candidates);

        // AfterRock: pose, collision and hand placement of every frame this mod drives.
        void afterRock(const Context& context);

        // Discovery.
        void scan();
        void consider(std::uint32_t referenceFormId);
        [[nodiscard]] bool nativeAllowsInteraction(TrackedArmor& armor, const Context& context);

        // ROCK leases for one hand.
        bool leaseTouch(int hand, const TrackedArmor& armor, geo::Vec3 point, bool attached, const Context& context,
            bool reserveGrab = true);
        bool presentHand(int hand, const FrameScene& scene, const Context& context);
        void clearHand(int hand) noexcept;
        void clearHandsOn(std::size_t armorIndex) noexcept;
        void clear(bool restorePartial) noexcept;

        // Frames left open, saved in the co-save.
        [[nodiscard]] bool isRemembered(std::uint32_t referenceFormId) const noexcept;
        bool remember(std::uint32_t referenceFormId) noexcept;
        void forget(std::uint32_t referenceFormId) noexcept;

        void logAdmission(const char* stage, const Context& context, rock::api::Status status = rock::api::Status::Ok,
            std::uint32_t armorFlags = 0) const;

        rock::api::Client client_;
        const rock::api::hands::Api* handsApi_{};
        const rock::api::input::Api* inputApi_{};
        const rock::api::grab::Api* grabApi_{};
        const rock::api::animation::Api* animationApi_{};
        const rock::api::collision::Api* collisionApi_{};
        const rock::api::touch::Api* touchApi_{};
        std::uint64_t callbackToken_{};

        std::atomic_bool dataReady_{};
        std::atomic<std::uint64_t> epoch_{ 1 };  // bumped by invalidate()
        std::uint64_t seenEpoch_{};
        std::array<std::uint32_t, 3> generations_{};
        std::uint64_t lastFrame_{};
        std::uint64_t nextFailureLogFrame_{};
        std::uint32_t diagnosticCountdown_{};
        bool diagnoseThisFrame_{};

        std::array<TrackedArmor, kMaxTrackedArmor> armors_{};
        std::array<HandState, 2> hands_{};
        std::uint32_t cellFormId_{};
        std::size_t scanCursor_{};
        std::size_t rememberedCursor_{};
        double scanDelaySeconds_{};

        // Form IDs of frames left open. Atomic because serialization may read or reset it.
        std::array<std::atomic<std::uint32_t>, kMaxOpenedArmor> opened_{};
    };
}
