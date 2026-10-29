#include "mechanism/Frame.h"
#include <algorithm>
#include <cmath>

namespace rock_pa_interactions::geo
{
    using namespace mechanism;
    bool valid(const Frame& f) noexcept {
        return isFinite(f.position) && isFinite(f.rotation) &&
            std::abs(dot(f.rotation, f.rotation)-1) < .005 &&
            std::isfinite(f.scale) && f.scale > .001 && f.scale < 100;
    }
    Vec3 point(const Frame& f, Vec3 p) noexcept { return f.position + rotateVector(f.rotation, p*f.scale); }
    Vec3 localPoint(const Frame& f, Vec3 p) noexcept { return rotateVector(conjugate(f.rotation), p-f.position)/f.scale; }
    Frame compose(const Frame& a, const Frame& b) noexcept {
        return {point(a,b.position), multiply(a.rotation,b.rotation), a.scale*b.scale};
    }
    Frame inverse(const Frame& f) noexcept {const auto q=conjugate(f.rotation);return {rotateVector(q,f.position*-1)/f.scale,q,1/f.scale};}
    Frame interpolate(const Frame& a,const Frame& b,double t) noexcept {
        Quat end=b.rotation;if(dot(a.rotation,end)<0)end={-end.w,-end.x,-end.y,-end.z};
        Quat rotation{a.rotation.w+(end.w-a.rotation.w)*t,a.rotation.x+(end.x-a.rotation.x)*t,
            a.rotation.y+(end.y-a.rotation.y)*t,a.rotation.z+(end.z-a.rotation.z)*t};
        Quat unit;if(!tryNormalize(rotation,unit))unit=a.rotation;
        return {a.position+(b.position-a.position)*t,unit,a.scale+(b.scale-a.scale)*t};
    }
    Frame sample(std::span<const Frame> frames,double p) noexcept {
        if(frames.empty())return {};
        const double x=std::clamp(p,0.,1.)*(frames.size()-1);
        const auto i=static_cast<std::size_t>(x);
        return interpolate(frames[i],frames[(std::min)(i+1,frames.size()-1)],x-i);
    }
    StoredRotation toNiRotation(Quat q) noexcept {
        const auto x=rotateVector(q,{1,0,0}), y=rotateVector(q,{0,1,0}), z=rotateVector(q,{0,0,1});
        return {x.x,x.y,x.z,y.x,y.y,y.z,z.x,z.y,z.z};
    }
    std::optional<Quat> fromNiRotation(const StoredRotation& m) noexcept {
        for (double v:m) if (!std::isfinite(v)) return {};
        for (int r=0;r<3;++r) for (int c=0;c<3;++c) {
            double sum=0; for (int k=0;k<3;++k) sum+=m[r*3+k]*m[c*3+k];
            if (std::abs(sum-(r==c?1.:0.))>.01) return {};
        }
        if (dot(cross(Vec3{m[0],m[1],m[2]}, Vec3{m[3],m[4],m[5]}),Vec3{m[6],m[7],m[8]})<.99) return {};
        // Read the transpose into an ordinary active rotation matrix.
        const double a=m[0],b=m[3],c=m[6],d=m[1],e=m[4],f=m[7],g=m[2],h=m[5],i=m[8];
        Quat q; const double trace=a+e+i;
        if (trace>0) { const double s=std::sqrt(trace+1)*2; q={s*.25,(h-f)/s,(c-g)/s,(d-b)/s}; }
        else if (a>e && a>i) { const double s=std::sqrt(1+a-e-i)*2; q={(h-f)/s,s*.25,(b+d)/s,(c+g)/s}; }
        else if (e>i) { const double s=std::sqrt(1+e-a-i)*2; q={(c-g)/s,(b+d)/s,s*.25,(f+h)/s}; }
        else { const double s=std::sqrt(1+i-a-e)*2; q={(d-b)/s,(c+g)/s,(f+h)/s,s*.25}; }
        Quat normalized; return tryNormalize(q,normalized)?std::optional{normalized}:std::nullopt;
    }
    Grip mirrorGrip(const Grip& right) noexcept {
        Grip left=right;
        for (auto& finger:left.fingers) {
            finger.position.z=-finger.position.z;
            finger.rotation.x=-finger.rotation.x; finger.rotation.y=-finger.rotation.y;
        }
        return left;
    }
    Vec3 palmPoint(const Grip& grip) noexcept {
        Vec3 palm; for (int i=0;i<15;i+=3) palm=palm+grip.fingers[i].position;
        palm=palm/6.; palm.y=-.25; return palm;
    }
}
