#include "PowerArmorCollision.h"
#include "AuthoredScene.h"
#include "NativeCollisionResolver.h"
#include "NativeRuntimeGuard.h"
#include "support/Logger.h"
#include <Windows.h>
#include <intrin.h>
#include <cstring>

namespace rock_pa_interactions {
namespace {
using geo::Frame;
constexpr std::size_t count=17;
struct alignas(16) Instance { std::array<std::byte,0x80> bytes{}; };
struct Cinfo { Instance* instances{};std::int32_t count{},capacity{};std::uint8_t flags{};std::array<std::byte,7> pad{};void* mass{};std::int16_t* ids{}; };
static_assert(sizeof(Cinfo)==0x28);
struct alignas(16) Matrix { float values[16]{}; };
template<class T> bool field(const void* base,std::size_t offset,T& value) noexcept {
    return base&&native_runtime::guardedCopy(static_cast<const char*>(base)+offset,&value,sizeof(value));
}
template<class Fn> Fn entry(std::uintptr_t rva) noexcept {return reinterpret_cast<Fn>(REL::Offset(rva).address());}
void retain(void* object) noexcept {
    if(!object)return;
    auto* value=reinterpret_cast<volatile long*>(static_cast<char*>(object)+8);
    for(;;){const long before=*value;const auto refs=std::uint16_t(before);
        if(!(std::uint32_t(before)>>16)||refs==0xffff)return;
        const long after=(before&0xffff0000L)|std::uint16_t(refs+1);
        if(_InterlockedCompareExchange(value,after,before)==before)return;}
}
void release(void* object) noexcept {
    if(!object)return;
    auto* value=reinterpret_cast<volatile long*>(static_cast<char*>(object)+8);
    for(;;){const long before=*value;const auto refs=std::uint16_t(before);
        if(!(std::uint32_t(before)>>16)||!refs||refs==0xffff)return;
        const long after=(before&0xffff0000L)|std::uint16_t(refs-1);
        if(_InterlockedCompareExchange(value,after,before)!=before)continue;
        if(refs==1)reinterpret_cast<void(*)(void*)>((*static_cast<void***>(object))[3])(object);
        return;}
}
struct ShapeRelease { void operator()(void* value) const noexcept {release(value);} };
using ShapeOwner=std::unique_ptr<void,ShapeRelease>;
struct WorldLock {
    void* world;
    explicit WorldLock(void* w):world(w){entry<void(*)(void*)>(0x1DF5FB0)(w);}
    ~WorldLock(){entry<void(*)(void*)>(0x1DF5FD0)(world);}
};
void freeAllocation(void* value,std::size_t bytes) noexcept {
    const auto key=*reinterpret_cast<std::uint32_t*>(REL::Offset(0x5B63B20).address());
    auto* tls=static_cast<char*>(TlsGetValue(key));if(!tls)return;
    auto* heap=*reinterpret_cast<void**>(tls+0x58);if(!heap)return;
    reinterpret_cast<void(*)(void*,void*,std::size_t)>((*static_cast<void***>(heap))[2])(heap,value,bytes);
}
void* allocate(std::size_t bytes) noexcept {
    const auto key=*reinterpret_cast<std::uint32_t*>(REL::Offset(0x5B63B20).address());
    auto* tls=static_cast<char*>(TlsGetValue(key));if(!tls)return nullptr;
    auto* heap=*reinterpret_cast<void**>(tls+0x58);if(!heap)return nullptr;
    return reinterpret_cast<void*(*)(void*,std::size_t)>((*static_cast<void***>(heap))[1])(heap,bytes);
}
std::optional<Frame> decode(const Matrix& matrix,double toGame) noexcept {
    RE::NiTransform transform{};
    for(int r=0;r<3;++r)for(int c=0;c<3;++c)transform.rotate.entry[r][c]=matrix.values[r*4+c];
    transform.translate={float(matrix.values[12]*toGame),float(matrix.values[13]*toGame),float(matrix.values[14]*toGame)};
    transform.scale=1;return authored_scene::read(transform);
}
Matrix encode(const Frame& pose,double toHavok) noexcept {
    Matrix matrix;const auto stored=geo::toNiRotation(pose.rotation);
    for(int r=0;r<3;++r)for(int c=0;c<3;++c)matrix.values[r*4+c]=float(stored[r*3+c]);
    matrix.values[12]=float(pose.position.x*toHavok);matrix.values[13]=float(pose.position.y*toHavok);matrix.values[14]=float(pose.position.z*toHavok);
    return matrix;
}
void* worldFor(RE::TESObjectREFR* ref) {
    auto* cell=ref?ref->GetParentCell():nullptr;auto* bhk=cell?cell->GetbhkWorld():nullptr;
    return reinterpret_cast<void*>(native_physics::resolveHknpWorld(reinterpret_cast<std::uintptr_t>(bhk)));
}
}
struct PowerArmorCollision::State {
    RE::NiPointer<RE::TESObjectREFR> ref;
    RE::NiPointer<RE::NiAVObject> node;
    RE::NiPointer<RE::NiCollisionObject> collision;
    std::uintptr_t worldIdentity{};
    std::uint32_t bodyId{native_physics::kInvalidBodyId};
    ShapeOwner original,owned;
    std::array<Instance,count> rest{},scratch{};
    std::array<std::int16_t,count> ids{},changedIds{};
    std::array<Matrix,count> previous{};
    bool installed{},sampled{};
    int stage{};
    struct Body {void* slot{};void* shape{};Frame world;};
    bool body(void* world,double toGame,Body& out) noexcept {
        if(reinterpret_cast<std::uintptr_t>(world)!=worldIdentity||!node||!collision)return false;
        const auto resolved=native_physics::resolveCollisionBody(reinterpret_cast<std::uintptr_t>(collision.get()),reinterpret_cast<std::uintptr_t>(node.get()),worldIdentity);
        if(!resolved.resolved()||resolved.bodyId!=bodyId||bodyId>0xfffff)return false;
        void* array{};if(!field(world,0x20,array)||!array)return false;
        out.slot=static_cast<char*>(array)+std::size_t(bodyId)*0x90;
        std::uint32_t id{};std::uintptr_t owner{};Matrix transform;
        if(!field(out.slot,0x60,id)||id!=bodyId||!field(out.slot,0x88,owner)||owner!=reinterpret_cast<std::uintptr_t>(collision.get())||
            !field(out.slot,0x48,out.shape)||!field(out.slot,0,transform))return false;
        const auto pose=decode(transform,toGame);if(!pose)return false;out.world=*pose;
        return !installed||out.shape==owned.get();
    }
    bool initialize(RE::TESObjectREFR* reference,RE::NiAVObject* owner,void* world,double scale) noexcept {
        stage=1;
        ref.reset(reference);node.reset(owner);collision=owner->collisionObject;worldIdentity=reinterpret_cast<std::uintptr_t>(world);
        const auto resolved=native_physics::resolveCollisionBody(reinterpret_cast<std::uintptr_t>(collision.get()),reinterpret_cast<std::uintptr_t>(owner),worldIdentity);
        if(!resolved.resolved())return false;bodyId=resolved.bodyId;stage=2;
        Body live;if(!body(world,1/scale,live)||!live.shape)return false;
        // Exact native type and readable topology, not a hash of the asset.
        stage=3;std::uintptr_t vtable{};std::int32_t children{};void* instances{};
        if(!field(live.shape,0,vtable)||vtable!=REL::Offset(0x2E017C8).address()||!field(live.shape,0x68,children)||children!=count||
            !field(live.shape,0x60,instances)||!native_runtime::guardedCopy(instances,rest.data(),sizeof(rest)))return false;
        stage=4;retain(live.shape);original.reset(live.shape);ids.fill(0x7fff);
        auto* storage=allocate(0xd0);if(!storage)return false;std::memset(storage,0,0xd0);
        Cinfo cinfo;entry<Cinfo*(*)(Cinfo*,Instance*,int,void*)>(0x16E1CF0)(&cinfo,rest.data(),int(count),nullptr);cinfo.ids=ids.data();
        owned.reset(entry<void*(*)(void*,Cinfo*)>(0x16E42B0)(storage,&cinfo));
        if(!owned.get()){freeAllocation(storage,0xd0);return false;}
        void* clonedInstances{};std::int32_t clonedCount{};
        if(!field(owned.get(),0x60,clonedInstances)||!field(owned.get(),0x68,clonedCount)||clonedCount<0||clonedCount>64)return false;
        for(std::size_t i=0;i<count;++i){
            if(ids[i]<0||ids[i]>=clonedCount)return false;
            for(std::size_t j=0;j<i;++j)if(ids[i]==ids[j])return false;
            // updateInstances copies whole records, including the native tree
            // leaf index packed into translation.w. Keep the NEW compound's
            // metadata, not the shared original compound's tree indices.
            if(!native_runtime::guardedCopy(static_cast<char*>(clonedInstances)+std::size_t(ids[i])*0x80,&rest[i],sizeof(Instance)))return false;
        }
        stage=5;return true;
    }
    struct Update {State* state;void* world;const Frame* root;std::span<const Frame> drivers;const power_armor::Profile* profile;double scale;bool success{};};
    static void apply(void* context) noexcept {
        auto& u=*static_cast<Update*>(context);auto& s=*u.state;Body body;
        s.stage=6;if(!s.body(u.world,1/u.scale,body)||!s.owned.get())return;
        std::size_t changed=0;
        for(std::size_t i=0;i<count;++i){Matrix original;std::memcpy(&original,s.rest[i].bytes.data(),sizeof(original));const auto rest=decode(original,1/u.scale);if(!rest)return;
            const auto pose=power_armor::collisionChild(body.world,*u.root,u.profile->collisionBindings[i].closedInRoot,u.drivers[i],*rest);
            const auto target=encode(pose,u.scale);
            bool different=!s.sampled;
            for(int j=0;j<16&&!different;++j)different=std::abs(target.values[j]-s.previous[i].values[j])>1e-5f;
            if(!different)continue;
            s.scratch[changed]=s.rest[i];s.changedIds[changed]=s.ids[i];
            entry<void(*)(Instance*,const Matrix*)>(0x16E1840)(&s.scratch[changed],&target);
            s.previous[i]=target;++changed;
        }
        s.stage=7;if(changed)entry<void(*)(void*,const std::int16_t*,int,const Instance*)>(0x16E4850)(s.owned.get(),s.changedIds.data(),int(changed),s.scratch.data());
        s.sampled=true;
        if(!s.installed){s.stage=8;entry<void(*)(void*,std::uint32_t,void*)>(0x153AC70)(u.world,s.bodyId,s.owned.get());s.installed=true;
            Body verified;if(!s.body(u.world,1/u.scale,verified))return;
            logger::info("Power armor collision installed ref={:08X} body={} sections={}; native body retained",s.ref->GetFormID(),s.bodyId,count);}
        s.stage=9;u.success=true;
    }
    struct Restore {State* state;void* world;};
    static void restore(void* context) noexcept {
        auto& request=*static_cast<Restore*>(context);auto& s=*request.state;Body live;
        if(!s.installed||!s.body(request.world,70,live))return;
        entry<void(*)(void*,std::uint32_t,void*)>(0x153AC70)(request.world,s.bodyId,s.original.get());s.installed=false;
    }
    ~State(){
        if(!installed)return;
        auto* live=worldFor(ref.get());if(reinterpret_cast<std::uintptr_t>(live)!=worldIdentity)return;
        WorldLock lock(live);Restore request{this,live};const auto result=native_runtime::guardedInvoke(restore,&request);
        if(!result.completed||installed)logger::warn("Power armor collision restoration unavailable ref={:08X} body={}; native identity changed",ref?ref->GetFormID():0,bodyId);
    }
};
PowerArmorCollision::PowerArmorCollision():state_(std::make_unique<State>()){}
PowerArmorCollision::~PowerArmorCollision()=default;
bool PowerArmorCollision::available() noexcept {
    if(!REL::Module::IsVR()||REL::Module::get().version()!=F4SE::RUNTIME_VR_1_2_72)return false;
    struct Entry {std::uintptr_t rva;std::array<unsigned char,8> bytes;};
    constexpr Entry required[]{
        {0x153AC70,{0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x6c}},
        {0x16E42B0,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74}},
        {0x16E4850,{0x48,0x89,0x5c,0x24,0x18,0x55,0x41,0x54}},
        {0x16E1840,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c}},
        {0x16E1CF0,{0x33,0xc0,0x48,0x89,0x11,0x44,0x89,0x41}},
        {0x1DF5FB0,{0x48,0x81,0xc1,0xd8,0x06,0,0,0xe9}},
        {0x1DF5FD0,{0x48,0x81,0xc1,0xd8,0x06,0,0,0xe9}}};
    for(const auto& e:required){std::array<unsigned char,8> actual{};if(!native_runtime::guardedCopy(reinterpret_cast<void*>(REL::Offset(e.rva).address()),actual.data(),8)||actual!=e.bytes){logger::error("Power armor collision boundary rejected RVA={:X}",e.rva);return false;}}
    std::uint8_t managed{};return field(reinterpret_cast<void*>(REL::Offset(0x386601E).address()),0,managed)&&managed;
}
bool PowerArmorCollision::update(RE::TESObjectREFR* ref,RE::NiAVObject* owner,const Frame& root,std::span<const Frame> drivers,const power_armor::Profile& profile,double scale) {
    if(!owner||!owner->collisionObject||drivers.size()!=count||profile.collisionBindings.size()!=count||!std::isfinite(scale)||scale<=0)return false;
    auto* current=worldFor(ref);if(!current)return false;
    // Called only on ROCK's animation-owner thread. Engine write lock excludes
    // the solver; native operations own broadphase/refcount notification. No
    // callbacks, threads or scene-pointer work occur under that lock elsewhere.
    WorldLock lock(current);
    if(!state_->owned.get()&&!state_->initialize(ref,owner,current,scale)){
        logger::error("Power armor collision initialization rejected ref={:08X} body={} stage={}",ref?ref->GetFormID():0,state_->bodyId,state_->stage);return false;}
    State::Update request{state_.get(),current,&root,drivers,&profile,scale};
    const auto result=native_runtime::guardedInvoke(State::apply,&request);
    if(!result.completed||!request.success)logger::error("Power armor collision native update rejected stage={} fault={:08X}",state_->stage,result.exceptionCode);
    return result.completed&&request.success;
}
}
