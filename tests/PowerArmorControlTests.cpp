#include "mechanism/PowerArmorControl.h"
#include "PowerArmorData.h"
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
namespace pa=rock_pa_interactions::power_armor;
namespace m=rock_pa_interactions::mechanism;
namespace c=rock_pa_interactions::geo;
void check(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
m::Vec3 radial(double angle,double sign=1){return {4,sign*7*std::cos(angle),sign*7*std::sin(angle)};}
int main(){try{
    const auto& p=pa::authored::profile;
    pa::Wheel one,two;
    check(one.grab(0,radial(0)),"right grip failed");
    check(two.grab(0,radial(0))&&two.grab(1,radial(0,-1)),"opposite-side two-hand grip failed");
    for(int i=1;i<=6;++i){const double a=i*.1;one.move({radial(a),{}},p.travel);two.move({radial(a),radial(a,-1)},p.travel);}
    check(std::abs(one.angle()-.6)<1e-8&&std::abs(one.angle()-two.angle())<1e-8,"two hands multiplied wheel movement");
    two.release(0);check(two.held(1),"one release detached the other hand");
    two.move({m::Vec3{},radial(.7,-1)},p.travel);check(std::abs(two.angle()-.7)<1e-8,"remaining left hand did not drive");
    two.release(1);two.move({radial(2),radial(2)},p.travel);check(std::abs(two.angle()-.7)<1e-8,"released wheel moved");
    check(two.grab(0,radial(-1)),"regrab failed");two.move({radial(-1),{}},p.travel);check(std::abs(two.angle()-.7)<1e-8,"regrab snapped to controller angle");
    two.move({radial(-.8),{}},p.travel);check(std::abs(two.angle()-.9)<1e-8,"regrab lost accumulated turn");
    pa::Wheel opposed;opposed.grab(0,radial(0));opposed.grab(1,radial(0,-1));opposed.move({radial(.3),radial(-.3,-1)},p.travel);check(opposed.angle()==0,"opposing inputs accelerated the wheel");
    pa::Wheel bad;check(!bad.grab(0,{4,0,0})&&!bad.grab(2,radial(0)),"invalid acquisition accepted");
    bad.grab(0,radial(0));bad.move({m::Vec3{4,std::numeric_limits<double>::quiet_NaN(),0},m::Vec3{}},p.travel);check(!bad.held(0)&&bad.angle()==0,"bad tracking moved wheel");
    bad.grab(0,radial(0));bad.move({radial(2),{}},p.travel);check(!bad.held(0)&&bad.angle()==0,"teleport opened wheel");
    pa::Wheel finish;finish.grab(1,radial(0));int unlocked=0;
    for(int i=1;i<=18;++i)unlocked+=finish.move({m::Vec3{},radial(i*.1)},p.travel);
    check(unlocked==1&&finish.phase()==pa::Phase::Opening&&!finish.held(1),"quarter-turn did not unlock exactly once");
    check(!finish.grab(0,radial(0)),"opening accepted another wheel grab");
    for(int i=0;i<400;++i)finish.tick(.01,p.openingSeconds);
    check(finish.phase()==pa::Phase::Open&&finish.opening()==1,"opening did not latch at source endpoint");
    finish.move({radial(-1),radial(-1)},p.travel);check(finish.phase()==pa::Phase::Open,"turning implicitly closed frame");
    pa::Wheel loaded;loaded.restoreOpen(p.travel);check(loaded.phase()==pa::Phase::Open&&loaded.opening()==1&&!loaded.held(0)&&!loaded.held(1),"saved opening restored an active grab");
    check(loaded.close()&&!loaded.close()&&!loaded.grab(0,radial(0)),"closing allowed duplicate activation or wheel grab");
    loaded.tick(.1,p.openingSeconds);check(loaded.opening()<1&&loaded.opening()>0,"closing snapped instead of reversing");
    const auto partial=loaded.opening();loaded.tick(std::numeric_limits<double>::quiet_NaN(),p.openingSeconds);
    check(loaded.opening()==partial,"invalid time changed closing pose");
    for(int i=0;i<100;++i)loaded.tick(.1,p.openingSeconds);
    check(loaded.phase()==pa::Phase::Closed&&loaded.opening()==0&&loaded.angle()==0,"closure did not reach rest endpoint");
    loaded={};check(loaded.grab(1,radial(0)),"closed frame could not start another opening");
    check(p.collisionBindings.size()==17,"native collision section binding incomplete");
    const c::Frame body{{120,-800,3},m::fromUnitAxisAngle({0,0,1},1.3),1};
    const c::Frame root{{120,-800,3},m::fromUnitAxisAngle({0,0,1},1.3),1.7};
    const c::Frame original{{8,14,70},m::fromUnitAxisAngle({1,0,0},.4),1};
    for(const auto& binding:p.collisionBindings){
        check(c::valid(binding.closedInRoot)&&!binding.node.empty(),"invalid collision binding");
        auto bone=c::compose(root,binding.closedInRoot);
        auto child=pa::collisionChild(body,root,binding.closedInRoot,bone,original);
        check(m::length(child.position-original.position)<1e-5&&m::angularDistance(child.rotation,original.rotation)<1e-5,"closed collider moved under instance transform");
        const m::Vec3 shift{3,-7,20};bone.position=bone.position+shift;
        child=pa::collisionChild(body,root,binding.closedInRoot,bone,original);
        check(m::length(c::point(body,child.position)-c::point(body,original.position)-shift)<1e-5,"opening collider movement lost body/root space");
        for(int i=0;i<100;++i){auto held=pa::collisionChild(body,root,binding.closedInRoot,bone,original);check(m::length(held.position-child.position)<1e-8,"held-open collision accumulated drift");}
    }
    const pa::Bone* wheel=nullptr;
    for(const auto& b:p.bones){check(!b.name.empty()&&!b.parent.empty()&&b.opening.size()==55,"source binding incomplete");check(c::valid(b.closed),"invalid closed source transform");for(const auto& f:b.opening)check(c::valid(f),"nonfinite source sample");if(b.name=="Wheel")wheel=&b;}
    check(wheel&&m::angularDistance(pa::wheelLocal(*wheel,p.travel).rotation,wheel->opening[0].rotation)<.002,"wheel endpoint disagrees with source opening");
    for(bool left:{false,true})for(double scale:{.65,1.,1.8})for(double a:{-2.,0.,2.}){
        const c::Frame instance{{300,-700,45},m::fromUnitAxisAngle({0,0,1},1.2),scale};
        const auto contact=pa::rim(p,radial(a));check(bool(contact),"rim selection failed");
        const auto h=pa::hand(p,instance,*contact,left,1.1);
        check(std::abs(h.scale-1.1)<1e-8&&m::length(c::point(h,c::palmPoint(pa::grip(p,left)))-c::point(instance,*contact))<1e-7,"hand scaled with object or drifted from rim");
        const auto roundTrip=c::localPoint(instance,c::point(instance,radial(a)));
        check(m::length(roundTrip-radial(a))<1e-7,"instance rotation/scale contaminated angular input");
    }
    std::cout<<"PASS one/two hands, release/regrab, opposing motion, tracking loss, open-only latch, source binding, scaled/mirrored contact\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
