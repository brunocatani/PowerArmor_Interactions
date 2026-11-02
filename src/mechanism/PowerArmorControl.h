#pragma once

#include "mechanism/Frame.h"

// The power armor wheel as a small state machine, plus the geometry that places the hand and
// the collision. No engine types: this is what the unit tests cover.
namespace rock_pa_interactions::power_armor
{
    using geo::Frame;
    using geo::Vec3;

    // One animated bone of the frame skeleton (from data/power-armor-wheel.json).
    struct Bone
    {
        std::string_view name;
        std::string_view parent;
        Frame closed;                   // local transform when the frame is closed
        std::span<const Frame> opening; // local transforms sampled evenly over the opening motion
    };

    // A collision child shape and the bone that drives it.
    struct CollisionBinding
    {
        std::string_view node;  // driver bone name
        Frame closedInRoot;     // that bone in the frame root's space when closed
    };

    // A point on the open frame that closes it when grabbed.
    struct CloseControl
    {
        std::string_view node;  // an animated bone of the profile
        Vec3 offset;            // the point in that bone's space
    };

    // Everything authored for one power armor frame model; generated into PowerArmorData.h.
    struct Profile
    {
        std::string_view model;
        std::string_view clipHash;
        std::span<const Bone> bones;
        std::span<const Frame> fingers;  // right-hand grip: 5 fingers x 3 joints
        double travel{};                 // wheel turn needed to unlock (radians)
        double openingSeconds{};         // duration of the opening motion
        double rimRadius{};
        double rimDepth{};
        std::span<const CollisionBinding> collisionBindings;
        std::span<const CloseControl> closeControls;
    };

    // Turning: closed, the wheel can be grabbed and turned.
    // Opening: unlocked, playing the opening motion.  Open: held open.
    // Closing: playing the opening motion backwards.  Closed: back at rest, wheel at 0.
    enum class Phase
    {
        Turning,
        Opening,
        Open,
        Closing,
        Closed
    };

    class Wheel final
    {
    public:
        // hand is 0 (right) or 1 (left). Inputs are hand positions in the CLOSED wheel's frame,
        // never in the turning one, so the wheel's own rotation does not feed back.
        bool grab(int hand, Vec3 input) noexcept;
        void release(int hand) noexcept;
        [[nodiscard]] bool held(int hand) const noexcept;

        // Turns by the average angle the holding hands moved around the wheel axis (two hands
        // do not turn it twice as fast). Returns true once, when the turn reaches travel and
        // the frame unlocks.
        bool move(const std::array<Vec3, 2>& input, double travel) noexcept;

        // Advances the opening or closing motion; it lasts duration seconds.
        void tick(double seconds, double duration) noexcept;

        // Starts an open frame (loaded from the save) fully open.
        void restoreOpen(double travel) noexcept;

        // Starts closing an open frame. Returns false unless it is open.
        bool close() noexcept;

        [[nodiscard]] double angle() const noexcept { return angle_; }
        [[nodiscard]] double opening() const noexcept { return opening_; }  // 0 closed .. 1 open
        [[nodiscard]] Phase phase() const noexcept { return phase_; }

    private:
        std::array<bool, 2> held_{};
        std::array<Vec3, 2> lastDirection_{};
        double angle_{};
        double opening_{};
        Phase phase_{};
    };

    // Point on the rim nearest to input (wheel frame), or nullopt when input is on the axis.
    [[nodiscard]] std::optional<Vec3> rim(const Profile& profile, Vec3 input) noexcept;

    // The wheel bone's local transform turned by angle around its axis.
    [[nodiscard]] Frame wheelLocal(const Bone& wheel, double angle) noexcept;

    // World transform of a hand gripping the rim at contact (wheel frame). The hand keeps
    // its own scale, not the frame's.
    [[nodiscard]] Frame hand(const Profile& profile, const Frame& liveWheel, Vec3 contact, bool left, double handScale) noexcept;

    // The authored grip, mirrored for the left hand.
    [[nodiscard]] geo::Grip grip(const Profile& profile, bool left) noexcept;

    // Moves a collision child (in body space) by how much its driver bone moved from its
    // closed pose. Closed bone in, original child out.
    [[nodiscard]] Frame collisionChild(const Frame& bodyWorld, const Frame& rootWorld, const Frame& closedBoneInRoot,
        const Frame& liveBoneWorld, const Frame& originalChildInBody) noexcept;
}
