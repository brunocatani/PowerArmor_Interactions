#include "PowerArmorControl.h"
#include <numbers>

namespace rock_pa_interactions::power_armor {
using namespace mechanism;
namespace {
std::optional<Vec3> radial(Vec3 p) noexcept {
    p.x=0;
    Vec3 unit;
    if(!isFinite(p)||lengthSquared(p)<1||!tryNormalize(p,unit))return {};
    return unit;
}
}
bool Wheel::grab(int h,Vec3 input) noexcept {
    if(h<0||h>1||phase_!=Phase::Turning||held_[h])return false;
    auto v=radial(input);if(!v)return false;
    last_[h]=*v;held_[h]=true;return true;
}
void Wheel::release(int h) noexcept { if(h>=0&&h<2)held_[h]=false; }
bool Wheel::held(int h) const noexcept { return h>=0&&h<2&&held_[h]; }
bool Wheel::move(const std::array<Vec3,2>& input,double travel) noexcept {
    if(phase_!=Phase::Turning||!std::isfinite(travel)||travel<=0)return false;
    double delta=0;int count=0;
    for(int h=0;h<2;++h)if(held_[h]){
        auto v=radial(input[h]);if(!v){release(h);continue;}
        const auto change=std::atan2(cross(last_[h],*v).x,dot(last_[h],*v));
        last_[h]=*v;
        // A tracking discontinuity is not a physical wheel turn.
        if(std::abs(change)>std::numbers::pi/3){release(h);continue;}
        delta+=change;++count;
    }
    if(!count)return false;
    angle_=std::clamp(angle_+delta/count,0.,travel);
    if(angle_<travel-.02)return false;
    angle_=travel;held_={};phase_=Phase::Opening;return true;
}
void Wheel::tick(double dt,double duration) noexcept {
    if(!std::isfinite(dt)||!std::isfinite(duration)||duration<=0)return;
    if(phase_==Phase::Closing){
        opening_=std::clamp(opening_-std::clamp(dt,0.,.1)/duration,0.,1.);
        if(opening_<=0){angle_=0;phase_=Phase::Closed;}
        return;
    }
    if(phase_!=Phase::Opening)return;
    opening_=std::clamp(opening_+std::clamp(dt,0.,.1)/duration,0.,1.);
    if(opening_>=1)phase_=Phase::Open;
}
bool Wheel::close() noexcept {
    if(phase_!=Phase::Open)return false;
    held_={};phase_=Phase::Closing;return true;
}
void Wheel::restoreOpen(double travel) noexcept {
    if(!std::isfinite(travel)||travel<=0)return;
    angle_=travel;opening_=1;phase_=Phase::Open;held_={};
}
std::optional<Vec3> rim(const Profile& p,Vec3 input) noexcept {
    const auto v=radial(input);if(!v)return {};
    return Vec3{p.rimDepth,v->y*p.rimRadius,v->z*p.rimRadius};
}
Frame wheelLocal(const Bone& wheel,double angle) noexcept {
    auto f=wheel.closed;f.rotation=multiply(f.rotation,fromUnitAxisAngle({1,0,0},angle));return f;
}
geo::Grip grip(const Profile& p,bool left) noexcept {
    geo::Grip result;std::copy(p.fingers.begin(),p.fingers.end(),result.fingers.begin());
    return left?geo::mirrorGrip(result):result;
}
Frame collisionChild(const Frame& body,const Frame& root,const Frame& closedBone,const Frame& liveBone,const Frame& child) noexcept {
    const auto closed=geo::compose(root,closedBone);
    const auto delta=geo::compose(liveBone,geo::inverse(closed));
    return geo::compose(geo::inverse(body),geo::compose(delta,geo::compose(body,child)));
}
Frame hand(const Profile& p,const Frame& wheel,Vec3 contact,bool left,double scale) noexcept {
    const double around=std::atan2(contact.z,contact.y)-std::numbers::pi/2;
    Quat rotation{-.5,-.5,-.5,.5};
    if(left){auto rows=geo::toNiRotation(rotation);const double handMirror[]{1,1,-1},rimMirror[]{1,-1,1};
        for(int r=0;r<3;++r)for(int c=0;c<3;++c)rows[r*3+c]*=handMirror[r]*rimMirror[c];
        rotation=geo::fromNiRotation(rows).value_or(Quat{});}
    rotation=multiply(wheel.rotation,multiply(fromUnitAxisAngle({1,0,0},around),rotation));
    return {geo::point(wheel,contact)-rotateVector(rotation,geo::palmPoint(grip(p,left))*scale),rotation,scale};
}
}
