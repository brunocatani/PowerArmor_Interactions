#include "AuthoredScene.h"
#include "NativeRuntimeGuard.h"
#include "support/Logger.h"
namespace rock_pa_interactions::authored_scene {
namespace api=rock::api;
std::optional<Frame> read(const RE::NiTransform& t) noexcept {
    geo::StoredRotation r{};for(int i=0;i<3;++i)for(int j=0;j<3;++j)r[i*3+j]=t.rotate.entry[i][j];
    const auto q=geo::fromNiRotation(r);if(!q)return {};
    Frame f{{t.translate.x,t.translate.y,t.translate.z},*q,t.scale};return geo::valid(f)?std::optional{f}:std::nullopt;
}
std::optional<Frame> read(const api::Transform& t) noexcept {
    geo::StoredRotation r{};std::copy(std::begin(t.rotate),std::end(t.rotate),r.begin());const auto q=geo::fromNiRotation(r);if(!q)return {};
    Frame f{{t.translate[0],t.translate[1],t.translate[2]},*q,t.scale};return geo::valid(f)?std::optional{f}:std::nullopt;
}
api::Transform encode(const Frame& f) noexcept {
    api::Transform t;auto r=geo::toNiRotation(f.rotation);for(int i=0;i<9;++i)t.rotate[i]=static_cast<float>(r[i]);
    t.translate[0]=static_cast<float>(f.position.x);t.translate[1]=static_cast<float>(f.position.y);t.translate[2]=static_cast<float>(f.position.z);t.scale=static_cast<float>(f.scale);return t;
}
void assign(RE::NiTransform& t,const Frame& f) noexcept {
    const auto r=geo::toNiRotation(f.rotation);for(int i=0;i<3;++i)for(int j=0;j<3;++j)t.rotate.entry[i][j]=static_cast<float>(r[i*3+j]);
    t.translate={static_cast<float>(f.position.x),static_cast<float>(f.position.y),static_cast<float>(f.position.z)};t.scale=static_cast<float>(f.scale);
}
RE::NiAVObject* find(RE::NiAVObject* root,std::string_view name) {
    const auto function=native_runtime::readVirtualSlot(reinterpret_cast<std::uintptr_t>(root),0x31);const auto base=REL::Module::get().base();
    if(function!=base+0x1C18500&&function!=base+0x1C233F0)return nullptr;
    using Find=RE::NiAVObject*(*)(RE::NiAVObject*,const RE::BSFixedString&);
    return reinterpret_cast<Find>(function)(root,RE::BSFixedString(name));
}
bool ready() noexcept {
    if(!REL::Module::IsVR()||REL::Module::get().version()!=F4SE::RUNTIME_VR_1_2_72)return false;
    struct Entry{std::uintptr_t rva;std::array<unsigned char,6> bytes;};
    constexpr Entry entries[]{
        {0x1C18500,{0x48,0x89,0x74,0x24,0x10,0x57}},
        {0x1C233F0,{0x48,0x8B,0x12,0x33,0xC0,0x48}},
        {0x1C23740,{0x40,0x53,0x48,0x83,0xEC,0x60}},
        {0x1E09890,{0x40,0x55,0x56,0x41,0x54,0x41}},
        {0x1C31C10,{0x40,0x53,0x48,0x83,0xEC,0x20}}};
    for(const auto& e:entries){std::array<unsigned char,6> actual{};
        if(!native_runtime::guardedCopy(reinterpret_cast<void*>(REL::Module::get().base()+e.rva),actual.data(),actual.size())||actual!=e.bytes){logger::error("Authored scene boundary mismatch RVA={:X}",e.rva);return false;}}
    return true;
}
bool supportsCollisionUpdate(RE::NiAVObject* node) noexcept {
    if(!node||!node->collisionObject)return true;
    // VR NiAVObject 1C23740 dispatches collision slot 2B; NPC wrapper
    // constructor 1E07710 installs the table containing 1E09890 there.
    return native_runtime::readVirtualSlot(reinterpret_cast<std::uintptr_t>(node->collisionObject.get()),0x2B)==REL::Offset(0x1E09890).address();
}
void updateWorldAndCollision(RE::NiAVObject* node) noexcept {
    RE::NiUpdateData update{};
    node->UpdateWorldData(&update);
}
}
