#pragma once
#include "mechanism/PowerArmorControl.h"
#include <memory>
namespace RE { class TESObjectREFR; class NiAVObject; }
namespace rock_pa_interactions {
// Owns a per-reference compound on the existing native body. It never changes
// motion/filter settings, creates a second body, or edits a shared source shape.
class PowerArmorCollision final {
public:
    PowerArmorCollision();
    ~PowerArmorCollision();
    PowerArmorCollision(const PowerArmorCollision&)=delete;
    PowerArmorCollision& operator=(const PowerArmorCollision&)=delete;
    bool update(RE::TESObjectREFR*,RE::NiAVObject* collisionOwner,const geo::Frame& root,
        std::span<const geo::Frame> driverWorld,const power_armor::Profile&,double gameToHavok);
    static bool available() noexcept;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
