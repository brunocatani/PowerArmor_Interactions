// Tests of the engine-free wheel state machine and geometry, against the real authored profile.

#include "PowerArmorData.h"
#include "mechanism/PowerArmorControl.h"

#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace
{
    namespace pa = rock_pa_interactions::power_armor;
    namespace m = rock_pa_interactions::mechanism;
    namespace geo = rock_pa_interactions::geo;

    const pa::Profile& profile = pa::authored::profile;
    constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

    void check(bool ok, const char* what)
    {
        if (!ok) {
            throw std::runtime_error(what);
        }
    }

    // A point on the rim (radius 7, depth 4) at angle around the wheel axis. sign -1 puts it on
    // the opposite side, as the other hand would hold it.
    m::Vec3 rimPoint(double angle, double sign = 1)
    {
        return { 4, sign * 7 * std::cos(angle), sign * 7 * std::sin(angle) };
    }

    void oneAndTwoHands()
    {
        pa::Wheel one;
        pa::Wheel two;
        check(one.grab(0, rimPoint(0)), "right grip failed");
        check(two.grab(0, rimPoint(0)) && two.grab(1, rimPoint(0, -1)), "opposite-side two-hand grip failed");
        for (int i = 1; i <= 6; ++i) {
            const double angle = i * 0.1;
            one.move({ rimPoint(angle), {} }, profile.travel);
            two.move({ rimPoint(angle), rimPoint(angle, -1) }, profile.travel);
        }
        check(std::abs(one.angle() - 0.6) < 1e-8 && std::abs(one.angle() - two.angle()) < 1e-8,
            "two hands multiplied wheel movement");

        two.release(0);
        check(two.held(1), "one release detached the other hand");
        two.move({ m::Vec3{}, rimPoint(0.7, -1) }, profile.travel);
        check(std::abs(two.angle() - 0.7) < 1e-8, "remaining left hand did not drive");

        two.release(1);
        two.move({ rimPoint(2), rimPoint(2) }, profile.travel);
        check(std::abs(two.angle() - 0.7) < 1e-8, "released wheel moved");

        check(two.grab(0, rimPoint(-1)), "regrab failed");
        two.move({ rimPoint(-1), {} }, profile.travel);
        check(std::abs(two.angle() - 0.7) < 1e-8, "regrab snapped to controller angle");
        two.move({ rimPoint(-0.8), {} }, profile.travel);
        check(std::abs(two.angle() - 0.9) < 1e-8, "regrab lost accumulated turn");

        pa::Wheel opposed;
        opposed.grab(0, rimPoint(0));
        opposed.grab(1, rimPoint(0, -1));
        opposed.move({ rimPoint(0.3), rimPoint(-0.3, -1) }, profile.travel);
        check(opposed.angle() == 0, "opposing inputs accelerated the wheel");
    }

    void badInput()
    {
        pa::Wheel wheel;
        check(!wheel.grab(0, { 4, 0, 0 }) && !wheel.grab(2, rimPoint(0)), "invalid acquisition accepted");

        wheel.grab(0, rimPoint(0));
        wheel.move({ m::Vec3{ 4, kNaN, 0 }, m::Vec3{} }, profile.travel);
        check(!wheel.held(0) && wheel.angle() == 0, "bad tracking moved wheel");

        wheel.grab(0, rimPoint(0));
        wheel.move({ rimPoint(2), {} }, profile.travel);
        check(!wheel.held(0) && wheel.angle() == 0, "teleport opened wheel");
    }

    void unlockOpenAndClose()
    {
        pa::Wheel wheel;
        wheel.grab(1, rimPoint(0));
        int unlocked = 0;
        for (int i = 1; i <= 18; ++i) {
            unlocked += wheel.move({ m::Vec3{}, rimPoint(i * 0.1) }, profile.travel);
        }
        check(unlocked == 1 && wheel.phase() == pa::Phase::Opening && !wheel.held(1), "quarter-turn did not unlock exactly once");
        check(!wheel.grab(0, rimPoint(0)), "opening accepted another wheel grab");

        for (int i = 0; i < 400; ++i) {
            wheel.tick(0.01, profile.openingSeconds);
        }
        check(wheel.phase() == pa::Phase::Open && wheel.opening() == 1, "opening did not latch at source endpoint");
        wheel.move({ rimPoint(-1), rimPoint(-1) }, profile.travel);
        check(wheel.phase() == pa::Phase::Open, "turning implicitly closed frame");

        pa::Wheel loaded;
        loaded.restoreOpen(profile.travel);
        check(loaded.phase() == pa::Phase::Open && loaded.opening() == 1 && !loaded.held(0) && !loaded.held(1),
            "saved opening restored an active grab");
        check(loaded.close() && !loaded.close() && !loaded.grab(0, rimPoint(0)), "closing allowed duplicate activation or wheel grab");

        loaded.tick(0.1, profile.openingSeconds);
        check(loaded.opening() < 1 && loaded.opening() > 0, "closing snapped instead of reversing");
        const auto partial = loaded.opening();
        loaded.tick(kNaN, profile.openingSeconds);
        check(loaded.opening() == partial, "invalid time changed closing pose");
        for (int i = 0; i < 100; ++i) {
            loaded.tick(0.1, profile.openingSeconds);
        }
        check(loaded.phase() == pa::Phase::Closed && loaded.opening() == 0 && loaded.angle() == 0, "closure did not reach rest endpoint");

        loaded = {};
        check(loaded.grab(1, rimPoint(0)), "closed frame could not start another opening");
    }

    void collisionChildren()
    {
        check(profile.collisionBindings.size() == 17, "native collision section binding incomplete");
        const geo::Frame body{ { 120, -800, 3 }, m::fromUnitAxisAngle({ 0, 0, 1 }, 1.3), 1 };
        const geo::Frame root{ { 120, -800, 3 }, m::fromUnitAxisAngle({ 0, 0, 1 }, 1.3), 1.7 };
        const geo::Frame original{ { 8, 14, 70 }, m::fromUnitAxisAngle({ 1, 0, 0 }, 0.4), 1 };

        for (const auto& binding : profile.collisionBindings) {
            check(geo::valid(binding.closedInRoot) && !binding.node.empty(), "invalid collision binding");

            // A bone in its closed pose leaves its child where the asset put it.
            auto bone = geo::compose(root, binding.closedInRoot);
            auto child = pa::collisionChild(body, root, binding.closedInRoot, bone, original);
            check(m::length(child.position - original.position) < 1e-5 && m::angularDistance(child.rotation, original.rotation) < 1e-5,
                "closed collider moved under instance transform");

            // A moved bone moves its child by the same world offset.
            const m::Vec3 shift{ 3, -7, 20 };
            bone.position = bone.position + shift;
            child = pa::collisionChild(body, root, binding.closedInRoot, bone, original);
            check(m::length(geo::point(body, child.position) - geo::point(body, original.position) - shift) < 1e-5,
                "opening collider movement lost body/root space");

            // Recomputing every frame does not accumulate drift.
            for (int i = 0; i < 100; ++i) {
                const auto again = pa::collisionChild(body, root, binding.closedInRoot, bone, original);
                check(m::length(again.position - child.position) < 1e-8, "held-open collision accumulated drift");
            }
        }
    }

    void authoredBones()
    {
        const pa::Bone* wheel = nullptr;
        for (const auto& bone : profile.bones) {
            check(!bone.name.empty() && !bone.parent.empty() && bone.opening.size() == 55, "source binding incomplete");
            check(geo::valid(bone.closed), "invalid closed source transform");
            for (const auto& sample : bone.opening) {
                check(geo::valid(sample), "nonfinite source sample");
            }
            if (bone.name == "Wheel") {
                wheel = &bone;
            }
        }
        // A fully turned wheel ends where the opening motion starts.
        check(wheel && m::angularDistance(pa::wheelLocal(*wheel, profile.travel).rotation, wheel->opening[0].rotation) < 0.002,
            "wheel endpoint disagrees with source opening");
    }

    void handOnRim()
    {
        for (const bool left : { false, true }) {
            for (const double scale : { 0.65, 1.0, 1.8 }) {
                for (const double angle : { -2.0, 0.0, 2.0 }) {
                    const geo::Frame instance{ { 300, -700, 45 }, m::fromUnitAxisAngle({ 0, 0, 1 }, 1.2), scale };
                    const auto contact = pa::rim(profile, rimPoint(angle));
                    check(bool(contact), "rim selection failed");

                    // The palm lands on the contact point and the hand keeps its own scale.
                    const auto hand = pa::hand(profile, instance, *contact, left, 1.1);
                    check(std::abs(hand.scale - 1.1) < 1e-8 &&
                              m::length(geo::point(hand, geo::palmPoint(pa::grip(profile, left))) - geo::point(instance, *contact)) < 1e-7,
                        "hand scaled with object or drifted from rim");

                    const auto roundTrip = geo::localPoint(instance, geo::point(instance, rimPoint(angle)));
                    check(m::length(roundTrip - rimPoint(angle)) < 1e-7, "instance rotation/scale contaminated angular input");
                }
            }
        }
    }
}

int main()
{
    try {
        oneAndTwoHands();
        badInput();
        unlockOpenAndClose();
        collisionChildren();
        authoredBones();
        handOnRim();
        std::cout << "PASS one/two hands, release/regrab, opposing motion, tracking loss, open-only latch, source binding, scaled/mirrored contact\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
