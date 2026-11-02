#include "mechanism/PowerArmorControl.h"

#include <numbers>

namespace rock_pa_interactions::power_armor
{
    using namespace mechanism;

    namespace
    {
        constexpr Vec3 kWheelAxis{ 1, 0, 0 };              // the wheel turns around its local X
        constexpr double kUnlockTolerance = 0.02;           // radians short of travel that still unlock
        constexpr double kMaxTurnPerFrame = std::numbers::pi / 3;  // more is a tracking jump, not a turn
        constexpr double kMaxTickSeconds = 0.1;

        // Unit direction from the wheel axis to p, or nullopt when p is (nearly) on the axis.
        [[nodiscard]] std::optional<Vec3> radialDirection(Vec3 p) noexcept
        {
            p.x = 0;
            Vec3 unit;
            if (!isFinite(p) || lengthSquared(p) < 1 || !tryNormalize(p, unit)) {
                return std::nullopt;
            }
            return unit;
        }
    }

    bool Wheel::grab(int hand, Vec3 input) noexcept
    {
        if (hand < 0 || hand > 1 || phase_ != Phase::Turning || held_[hand]) {
            return false;
        }
        const auto direction = radialDirection(input);
        if (!direction) {
            return false;
        }
        lastDirection_[hand] = *direction;
        held_[hand] = true;
        return true;
    }

    void Wheel::release(int hand) noexcept
    {
        if (hand >= 0 && hand < 2) {
            held_[hand] = false;
        }
    }

    bool Wheel::held(int hand) const noexcept
    {
        return hand >= 0 && hand < 2 && held_[hand];
    }

    bool Wheel::move(const std::array<Vec3, 2>& input, double travel) noexcept
    {
        if (phase_ != Phase::Turning || !std::isfinite(travel) || travel <= 0) {
            return false;
        }

        double totalTurn = 0;
        int turningHands = 0;
        for (int hand = 0; hand < 2; ++hand) {
            if (!held_[hand]) {
                continue;
            }
            const auto direction = radialDirection(input[hand]);
            if (!direction) {
                release(hand);
                continue;
            }
            // Signed angle from last frame's direction to this one, around the wheel axis.
            const auto turn = std::atan2(cross(lastDirection_[hand], *direction).x, dot(lastDirection_[hand], *direction));
            lastDirection_[hand] = *direction;
            if (std::abs(turn) > kMaxTurnPerFrame) {
                release(hand);
                continue;
            }
            totalTurn += turn;
            ++turningHands;
        }
        if (!turningHands) {
            return false;
        }

        angle_ = std::clamp(angle_ + totalTurn / turningHands, 0.0, travel);
        if (angle_ < travel - kUnlockTolerance) {
            return false;
        }
        angle_ = travel;
        held_ = {};
        phase_ = Phase::Opening;
        return true;
    }

    void Wheel::tick(double seconds, double duration) noexcept
    {
        if (!std::isfinite(seconds) || !std::isfinite(duration) || duration <= 0) {
            return;
        }
        const double step = std::clamp(seconds, 0.0, kMaxTickSeconds) / duration;
        if (phase_ == Phase::Closing) {
            opening_ = std::clamp(opening_ - step, 0.0, 1.0);
            if (opening_ <= 0) {
                angle_ = 0;
                phase_ = Phase::Closed;
            }
            return;
        }
        if (phase_ != Phase::Opening) {
            return;
        }
        opening_ = std::clamp(opening_ + step, 0.0, 1.0);
        if (opening_ >= 1) {
            phase_ = Phase::Open;
        }
    }

    bool Wheel::close() noexcept
    {
        if (phase_ != Phase::Open) {
            return false;
        }
        held_ = {};
        phase_ = Phase::Closing;
        return true;
    }

    void Wheel::restoreOpen(double travel) noexcept
    {
        if (!std::isfinite(travel) || travel <= 0) {
            return;
        }
        angle_ = travel;
        opening_ = 1;
        phase_ = Phase::Open;
        held_ = {};
    }

    std::optional<Vec3> rim(const Profile& profile, Vec3 input) noexcept
    {
        const auto direction = radialDirection(input);
        if (!direction) {
            return std::nullopt;
        }
        return Vec3{ profile.rimDepth, direction->y * profile.rimRadius, direction->z * profile.rimRadius };
    }

    Frame wheelLocal(const Bone& wheel, double angle) noexcept
    {
        auto frame = wheel.closed;
        frame.rotation = multiply(frame.rotation, fromUnitAxisAngle(kWheelAxis, angle));
        return frame;
    }

    geo::Grip grip(const Profile& profile, bool left) noexcept
    {
        geo::Grip result;
        std::copy(profile.fingers.begin(), profile.fingers.end(), result.fingers.begin());
        return left ? geo::mirrorGrip(result) : result;
    }

    Frame collisionChild(const Frame& bodyWorld, const Frame& rootWorld, const Frame& closedBoneInRoot,
        const Frame& liveBoneWorld, const Frame& originalChildInBody) noexcept
    {
        const auto closedBoneWorld = geo::compose(rootWorld, closedBoneInRoot);
        const auto boneMotion = geo::compose(liveBoneWorld, geo::inverse(closedBoneWorld));
        const auto childWorld = geo::compose(bodyWorld, originalChildInBody);
        return geo::compose(geo::inverse(bodyWorld), geo::compose(boneMotion, childWorld));
    }

    Frame hand(const Profile& profile, const Frame& liveWheel, Vec3 contact, bool left, double handScale) noexcept
    {
        // Angle of the contact point around the wheel axis, measured from the wheel's +Z.
        const double around = std::atan2(contact.z, contact.y) - std::numbers::pi / 2;

        // Orientation of the right hand gripping the rim at angle 0.
        Quat rotation{ -0.5, -0.5, -0.5, 0.5 };
        if (left) {
            // Left hand: mirror the rows (hand side) and the columns (rim side).
            auto rows = geo::toNiRotation(rotation);
            constexpr double handMirror[]{ 1, 1, -1 };
            constexpr double rimMirror[]{ 1, -1, 1 };
            for (int row = 0; row < 3; ++row) {
                for (int column = 0; column < 3; ++column) {
                    rows[row * 3 + column] *= handMirror[row] * rimMirror[column];
                }
            }
            rotation = geo::fromNiRotation(rows).value_or(Quat{});
        }
        rotation = multiply(liveWheel.rotation, multiply(fromUnitAxisAngle(kWheelAxis, around), rotation));

        // Place the hand so its palm point lands on the contact point.
        const auto palm = rotateVector(rotation, geo::palmPoint(grip(profile, left)) * handScale);
        return { geo::point(liveWheel, contact) - palm, rotation, handScale };
    }
}
