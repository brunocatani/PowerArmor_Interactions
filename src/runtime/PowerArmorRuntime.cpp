#include "PowerArmorRuntime.h"
#include "PowerArmorData.h"
#include "AuthoredScene.h"
#include "NativeRuntimeGuard.h"
#include "support/Logger.h"
#include <Windows.h>
#include <algorithm>
#include <cstring>
#include <chrono>

namespace rock_pa_interactions {
namespace {
namespace api=rock::api;
namespace pa=power_armor;
using geo::Frame;using geo::Vec3;
using authored_scene::read;using authored_scene::encode;using authored_scene::assign;
constexpr api::Hand side[]{api::Hand::Right,api::Hand::Left};
constexpr std::uint32_t recordType=0x504F4150; // PAOP
constexpr auto required=static_cast<std::uint32_t>(api::animation::AnimationPhaseContextFlag::RockEnabled)|
    static_cast<std::uint32_t>(api::animation::AnimationPhaseContextFlag::ProviderReady)|
    static_cast<std::uint32_t>(api::animation::AnimationPhaseContextFlag::SkeletonReady)|
    static_cast<std::uint32_t>(api::animation::AnimationPhaseContextFlag::VisualWritesAllowed);
const pa::Profile& profile=pa::authored::profile;
const pa::Bone& wheelBone() noexcept {
    // Validated by the build-time profile compiler.
    return *std::find_if(profile.bones.begin(),profile.bones.end(),[](const auto& b){return b.name=="Wheel";});
}
bool source(RE::TESObjectREFR* ref) {
    if(!ref||ref->IsDisabled()||ref->IsDeleted())return false;
    const auto* base=ref->GetObjectReference();if(!base||!base->Is(RE::ENUM_FORM_ID::kFURN))return false;
    const auto* model=ref->GetTESModel();if(!model||!model->GetModel())return false;
    std::string_view path=model->GetModel(),expected=profile.model;expected.remove_prefix(7);
    if(path.size()==expected.size()+7)path.remove_prefix(7);
    if(path.size()!=expected.size())return false;
    for(std::size_t i=0;i<path.size();++i){char a=path[i];if(a=='\\')a='/';if(a>='A'&&a<='Z')a+=32;if(a!=expected[i])return false;}
    return true;
}
template<class T> bool current(const T& s,const api::animation::AnimationPhaseContext& c) noexcept {
    return s.worldGeneration==c.worldGeneration&&s.skeletonGeneration==c.skeletonGeneration&&s.providerGeneration==c.providerGeneration&&s.frameIndex<=c.frameIndex&&c.frameIndex-s.frameIndex<=1;
}
}
struct PowerArmorRuntime::Scene {
    Target* target{};
    RE::NiAVObject* root{};
    RE::NiAVObject* wheel{};
    Frame closedWheel{},liveWheel{};
    std::optional<Vec3> closePoint;
    RE::NiAVObject* collisionOwner{};
    std::array<RE::NiAVObject*,17> drivers{};
    RE::NiAVObject* skeletonRoot{};
    std::array<RE::NiAVObject*,768> nodes{};
    std::array<std::int16_t,768> binding{};
    std::array<bool,768> updateWorld{};
    std::size_t count{};
    bool valid{},prepareWrite{},restore{};
    int stage{};
};
void PowerArmorRuntime::resolve(void* value) noexcept {
    auto& s=*static_cast<Scene*>(value);s.stage=1;
    auto* ref=RE::TESForm::GetFormByID<RE::TESObjectREFR>(s.target->ref);if(!source(ref))return;
    s.root=ref->Get3D();if(!s.root)return;s.stage=2;
    s.wheel=authored_scene::find(s.root,"Wheel");if(!s.wheel||!s.wheel->parent)return;
    auto* wheelAncestor=s.wheel->parent;
    for(int depth=0;wheelAncestor&&depth<64;++depth,wheelAncestor=wheelAncestor->parent){
        auto* ancestor=wheelAncestor;
        if(ancestor->name.c_str()&&std::strcmp(ancestor->name.c_str(),"Root")==0){s.skeletonRoot=ancestor;break;}
    }
    if(!s.skeletonRoot)return;
    const auto parent=read(s.wheel->parent->world);if(!parent)return;
    s.closedWheel=geo::compose(*parent,wheelBone().closed);
    s.liveWheel=geo::compose(*parent,pa::wheelLocal(wheelBone(),s.target->wheel.angle()));
    if(s.target->wheel.phase()!=pa::Phase::Turning){auto w=read(s.wheel->world);if(!w)return;s.liveWheel=*w;}
    if(!s.prepareWrite){
        if(s.target->wheel.phase()==pa::Phase::Open){
            auto* arm=authored_scene::find(s.skeletonRoot,"RArm_ForeArm_Armor");
            if(arm)if(const auto frame=read(arm->world))s.closePoint=frame->position;
        }
        s.valid=true;return;
    }
    s.stage=3;s.nodes[s.count++]=s.root;s.binding.fill(-1);
    std::array<bool,100> matched{};const auto base=REL::Module::get().base();
    for(std::size_t i=0;i<s.count;++i){auto* node=s.nodes[i];
        const auto lookup=native_runtime::readVirtualSlot(reinterpret_cast<std::uintptr_t>(node),0x31);
        const auto update=native_runtime::readVirtualSlot(reinterpret_cast<std::uintptr_t>(node),0x37);
        if(!lookup||!update)return;
        s.updateWorld[i]=update==base+0x1C23740||update==base+0x1C31C10;
        if(s.updateWorld[i]&&!authored_scene::supportsCollisionUpdate(node)){s.stage=52;return;}
        if(node->name.c_str()){
            bool primary=false;auto* ancestor=node;
            for(int depth=0;ancestor&&depth<64;++depth,ancestor=ancestor->parent)if(ancestor==s.skeletonRoot){primary=true;break;}
            if(primary){
                if(std::strcmp(node->name.c_str(),"colHelper")==0&&node->collisionObject)s.collisionOwner=node;
                for(std::size_t b=0;b<profile.collisionBindings.size();++b)if(_stricmp(node->name.c_str(),profile.collisionBindings[b].node.data())==0)s.drivers[b]=node;
            }
        }
        if(node->name.c_str()&&node->parent&&node->parent->name.c_str())for(std::size_t b=0;b<profile.bones.size();++b){
            const auto& track=profile.bones[b];
            if(_stricmp(node->name.c_str(),track.name.data())||_stricmp(node->parent->name.c_str(),track.parent.data()))continue;
            if(update!=base+0x1C23740||!read(node->local))return;
            s.binding[i]=static_cast<std::int16_t>(b);matched[b]=true;break;
        }
        if(lookup==base+0x1C18500){
            // VR NiNode::RuntimeData is qualified by the existing world-object
            // service. Attached armor is traversed too, including skin meshes.
            const auto& children=reinterpret_cast<RE::NiNode*>(node)->GetRuntimeData().children;
            if(children.size()>s.nodes.size())return;
            for(const auto& child:children)if(child){
                if(s.count==s.nodes.size()||child->parent!=node)return;
                s.nodes[s.count++]=child.get();
            }
        }
    }
    s.stage=4;for(std::size_t b=0;b<profile.bones.size();++b)if(!matched[b]){s.stage=100+static_cast<int>(b);return;}
    if(!s.collisionOwner){s.stage=50;return;}
    for(auto* driver:s.drivers)if(!driver){s.stage=51;return;}
    s.valid=true;
}
void PowerArmorRuntime::write(void* value) noexcept {
    auto& s=*static_cast<Scene*>(value);const auto& drive=s.target->wheel;
    // All bindings are validated before the first mutation. Existing shared
    // skin-bone pointers and any matching attached skeleton copies follow the
    // same pose; armor inventory and furniture state remain engine-owned.
    for(std::size_t i=0;i<s.count;++i)if(s.binding[i]>=0){
        const auto& b=profile.bones[s.binding[i]];
        if(drive.phase()==pa::Phase::Closed||(s.restore&&drive.phase()!=pa::Phase::Turning))assign(s.nodes[i]->local,b.closed);
        else if(drive.phase()==pa::Phase::Turning||s.restore){
            if(b.name=="Wheel")assign(s.nodes[i]->local,s.restore?b.closed:pa::wheelLocal(b,drive.angle()));
        }else assign(s.nodes[i]->local,geo::sample(b.opening,drive.opening()));
    }
    // The same callback already qualified these targets during resolve.
    for(std::size_t i=1;i<s.count;++i)if(s.updateWorld[i]){
        auto* node=s.nodes[i];
        // The frame's fixed colHelper body uses articulated child shapes below.
        // Any additional native collider on a moving attachment uses its own
        // regular Bethesda update, just like an animated door's collider.
        if(node->collisionObject&&node!=s.collisionOwner)authored_scene::updateWorldAndCollision(node);
        else node->UpdateWorldData(nullptr);
    }
}
PowerArmorRuntime& PowerArmorRuntime::get() noexcept {static PowerArmorRuntime runtime;return runtime;}
void PowerArmorRuntime::connect() noexcept {
    if(callbackToken_)return;
    try {
        if(!authored_scene::ready()||!PowerArmorCollision::available())return;
        const auto module=GetModuleHandleA("ROCK.dll");const auto query=module?reinterpret_cast<api::QueryInterfaceV1>(GetProcAddress(module,api::kQueryExportName)):nullptr;
        auto status=client_.connect(query,"ROCK_PowerArmor_Interactions");if(status!=api::Status::Ok)return;
        const api::core::Api* core{};
        api::animation::PhaseCallbackRegistration phases{};phases.callback=callback;phases.userData=this;
        phases.phaseMask=api::animation::phaseBit(api::animation::AnimationPhase::BeforeRock)|api::animation::phaseBit(api::animation::AnimationPhase::AfterRock);
        if((status=client_.acquire(1,core))!=api::Status::Ok||(status=client_.acquire(1,hands_))!=api::Status::Ok||
            (status=client_.acquire(3,input_))!=api::Status::Ok||(status=client_.acquire(1,grab_))!=api::Status::Ok||
            (status=client_.acquire(7,animation_))!=api::Status::Ok||
            (status=client_.acquire(3,touch_))!=api::Status::Ok||(status=client_.acquire(1,collisionApi_))!=api::Status::Ok||
            (status=animation_->registerAnimationPhaseCallback(client_.owner(),&phases,&callbackToken_))!=api::Status::Ok){
            logger::error("Power armor interaction bind rejected status={}",static_cast<unsigned>(status));(void)client_.close();return;}
        logger::info("Power armor wheel ready: one/two hands; {} source bones; wheel opening and right forearm closing, no activation/equip",profile.bones.size());
    }catch(const std::exception& e){logger::error("Power armor bind: {}",e.what());}catch(...){logger::error("Power armor bind failed");}
}
void PowerArmorRuntime::dataReady() noexcept {ready_.store(true);connect();}
void PowerArmorRuntime::invalidate() noexcept {epoch_.fetch_add(1);}
bool PowerArmorRuntime::remembered(std::uint32_t id) const noexcept {for(const auto& v:opened_)if(v.load()==id)return true;return false;}
bool PowerArmorRuntime::remember(std::uint32_t id) noexcept {
    if(!id)return false;if(remembered(id))return true;
    for(auto& v:opened_){std::uint32_t empty=0;if(v.compare_exchange_strong(empty,id))return true;}return false;
}
void PowerArmorRuntime::forget(std::uint32_t id) noexcept {for(auto& v:opened_){auto found=id;(void)v.compare_exchange_strong(found,0);}}
void PowerArmorRuntime::revert() noexcept {for(auto& v:opened_)v.store(0);invalidate();}
void PowerArmorRuntime::clearHand(int h) noexcept {
    auto& hand=control_[h];if(hand.target>=0)targets_[hand.target].wheel.release(h);
    if(hand.authored)(void)touch_->clearAuthoredHand(client_.owner(),side[h]);
    if(hand.visual)(void)animation_->clearHandVisualAuthority(client_.owner(),side[h]);
    if(hand.suppressed)(void)input_->clearHandInputSuppression(client_.owner(),side[h]);
    hand.target=-1;hand.authored=hand.visual=hand.suppressed=false;
}
void PowerArmorRuntime::clear(bool restorePartial) noexcept {
    clearHand(0);clearHand(1);
    if(restorePartial)for(auto& t:targets_)if(t.ref&&t.manual&&(t.wheel.phase()==pa::Phase::Turning||t.wheel.phase()==pa::Phase::Closing||t.wheel.phase()==pa::Phase::Closed)){
        Scene s{&t};s.prepareWrite=s.restore=true;const auto result=native_runtime::guardedInvoke(resolve,&s);
        if(result.completed&&s.valid&&reinterpret_cast<std::uintptr_t>(s.root)==t.root)(void)native_runtime::guardedInvoke(write,&s);
    }
    targets_={};control_={};cell_=0;scanCursor_=restoreCursor_=0;scanDelay_=0;
}
void PowerArmorRuntime::consider(std::uint32_t id) {
    if(!id||std::any_of(targets_.begin(),targets_.end(),[id](const auto& t){return t.ref==id;}))return;
    auto* ref=RE::TESForm::GetFormByID<RE::TESObjectREFR>(id);if(!source(ref)||!ref->Get3D())return;
    const auto* player=RE::PlayerCharacter::GetSingleton();if(!player)return;
    const auto d=ref->GetPosition()-player->GetPosition();if(d.x*d.x+d.y*d.y+d.z*d.z>500.f*500.f)return;
    auto slot=std::find_if(targets_.begin(),targets_.end(),[](const auto& t){return !t.ref;});if(slot==targets_.end())return;
    *slot={};slot->ref=id;logger::info("Power armor frame discovered ref={:08X}",id);
}
void PowerArmorRuntime::scan() {
    auto* player=RE::PlayerCharacter::GetSingleton();auto* cell=player?player->GetParentCell():nullptr;if(!cell)return;
    if(cell_!=cell->GetFormID()){clear(true);cell_=cell->GetFormID();}
    // Persistent references may live outside cell->references. Check only the
    // bounded set of previously opened IDs, never the game's global form map.
    for(int i=0;i<4;++i){consider(opened_[restoreCursor_].load());restoreCursor_=(restoreCursor_+1)%opened_.size();}
    if(scanDelay_>0)return;
    const auto size=cell->references.size();
    for(int budget=0;budget<64&&scanCursor_<size;++budget,++scanCursor_){auto* ref=cell->references[static_cast<std::uint32_t>(scanCursor_)].get();if(ref)consider(ref->GetFormID());}
    if(scanCursor_>=size){scanCursor_=0;scanDelay_=2;}
}
bool PowerArmorRuntime::allowed(Target& target,const Context& c) {
    api::grab::ReferenceQuery q{};q.referenceFormId=target.ref;q.worldGeneration=c.worldGeneration;q.skeletonGeneration=c.skeletonGeneration;q.providerGeneration=c.providerGeneration;
    api::grab::ReferenceInteraction state{};
    if(grab_->queryReferenceInteraction(client_.owner(),&q,&state)!=api::Status::Ok)return false;
    const auto flags=static_cast<unsigned>(api::grab::TargetDetailFlag::FurnitureUse)|static_cast<unsigned>(api::grab::TargetDetailFlag::ActivationBlocked);
    if(state.referenceFormId!=target.ref||(state.flags&flags)!=flags||state.activationBlocked||state.furnitureInUse||state.furnitureInUseIncludingReservations)return false;
    // The full PA descriptor walks both armor-hand bones. Classification is a
    // base-form property; source() checks the current model each callback.
    // Occupancy/reservations remain fresh, without those unused bone searches.
    if(!target.classifiedBase||target.classifiedBase!=state.baseFormId){
        api::grab::PowerArmorTarget result{};
        if(grab_->queryPowerArmorTarget(client_.owner(),&q,&result)!=api::Status::Ok||
            !(result.flags&static_cast<unsigned>(api::grab::TargetDetailFlag::PowerArmorFrame))||result.frameReference.referenceFormId!=target.ref)return false;
        target.classifiedBase=state.baseFormId;
    }
    return true;
}
bool PowerArmorRuntime::publish(int h,const Target& t,Vec3 point,bool attached,const Context& c,bool reserve) {
    auto& hand=control_[h];api::touch::AuthoredHand request{};request.hand=side[h];request.referenceFormId=t.ref;
    request.contactWorldGame={float(point.x),float(point.y),float(point.z)};request.flags=attached?6:(reserve?3:1);request.leaseFrames=2;
    if(touch_->getSample(client_.owner(),&request.sample)!=api::Status::Ok||touch_->setAuthoredHand(client_.owner(),&request)!=api::Status::Ok)return false;
    hand.authored=true;
    if(attached){api::input::HandInputSuppressionRequest input{};input.hand=side[h];input.leaseFrames=2;
        input.flags=static_cast<unsigned>(api::input::HandInputSuppressionFlag::SuppressOpenVrGameInput)|static_cast<unsigned>(api::input::HandInputSuppressionFlag::SuppressHeldWeaponTriggerEquip);
        input.worldGeneration=c.worldGeneration;input.skeletonGeneration=c.skeletonGeneration;input.providerGeneration=c.providerGeneration;
        if(input_->setHandInputSuppression(client_.owner(),&input)!=api::Status::Ok)return false;hand.suppressed=true;}
    return true;
}
bool PowerArmorRuntime::present(int h,const Scene& s,const Context& c) {
    auto& hand=control_[h];api::animation::HandVisualAuthorityRequest r{};r.hand=side[h];r.flags=3;r.priority=450;r.fingerLocalTransformMask=0x7fff;
    r.worldTransform=encode(pa::hand(profile,s.liveWheel,hand.contact,h!=0,hand.raw.scale));
    const auto grip=pa::grip(profile,h!=0);for(int i=0;i<15;++i)r.fingerLocalTransforms[i]=encode(grip.fingers[i]);
    r.leaseFrames=2;r.worldGeneration=c.worldGeneration;r.skeletonGeneration=c.skeletonGeneration;r.providerGeneration=c.providerGeneration;
    if(animation_->setHandVisualAuthority(client_.owner(),&r)!=api::Status::Ok)return false;
    hand.visual=true;return true;
}
void ROCK_CALL PowerArmorRuntime::callback(const Context* c,void* self) noexcept {
    if(!c||!self)return;auto& runtime=*static_cast<PowerArmorRuntime*>(self);
    try{runtime.phase(*c);}catch(const std::exception& e){logger::error("Power armor interaction: {}",e.what());runtime.clear(true);}catch(...){logger::error("Power armor interaction failed");runtime.clear(true);}
}
void PowerArmorRuntime::phase(const Context& c) {
    if(c.phase!=api::animation::AnimationPhase::BeforeRock&&c.phase!=api::animation::AnimationPhase::AfterRock)return;
    // One snapshot per 600 owner frames, including early rejections. Do not reset
    // this counter in clear(): a rejected frame must not turn into a log flood.
    const bool diagnose=c.phase==api::animation::AnimationPhase::BeforeRock&&diagnosticCountdown_==0;
    if(c.phase==api::animation::AnimationPhase::BeforeRock)diagnosticCountdown_=diagnose?600:diagnosticCountdown_-1;
    const auto report=[&](const char* stage,api::Status status=api::Status::Ok,std::uint32_t armorFlags=0){
        if(diagnose)logger::info("Power armor admission stage={} status={} context={:X} armor={:X} ready={} frame={} generations={}/{}/{} cell={:08X} cursor={} tracked={}",
            stage,static_cast<unsigned>(status),c.flags,armorFlags,ready_.load(),c.frameIndex,c.worldGeneration,c.skeletonGeneration,c.providerGeneration,
            cell_,scanCursor_,std::count_if(targets_.begin(),targets_.end(),[](const auto& t){return t.ref!=0;}));
    };
    if(!ready_.load()||!callbackToken_){report("data-not-ready");return;}
    const std::array<std::uint32_t,3> generations{c.worldGeneration,c.skeletonGeneration,c.providerGeneration};
    if(seenEpoch_!=epoch_.load()||generations!=generations_){clear(false);seenEpoch_=epoch_.load();generations_=generations;}
    if((c.flags&required)!=required||(c.flags&(static_cast<unsigned>(api::animation::AnimationPhaseContextFlag::MenuBlocking)|static_cast<unsigned>(api::animation::AnimationPhaseContextFlag::ConfigBlocking)))){report("context-blocked");clear(true);return;}
    if(c.phase==api::animation::AnimationPhase::AfterRock){
        // lastFrame_ is this frame only when BeforeRock passed the player
        // classification below; it does not change within a frame.
        if(lastFrame_!=c.frameIndex||std::none_of(targets_.begin(),targets_.end(),[](const auto& t){return t.ref&&t.manual&&t.admitted;}))return;
        api::collision::Environment physics{};
        if(collisionApi_->getEnvironment(client_.owner(),&physics)!=api::Status::Ok||!current(physics.sample,c))return;
        for(std::size_t i=0;i<targets_.size();++i){auto& t=targets_[i];if(!t.ref||!t.manual||!t.admitted)continue;
            if(!allowed(t,c)){forget(t.ref);t.manual=false;t.collision.reset();for(int h=0;h<2;++h)if(control_[h].target==int(i))clearHand(h);continue;}
            const auto started=std::chrono::steady_clock::now();
            Scene s{&t};s.prepareWrite=true;const auto resolved=native_runtime::guardedInvoke(resolve,&s);
            if(!resolved.completed||!s.valid||reinterpret_cast<std::uintptr_t>(s.root)!=t.root){
                if(c.frameIndex>=failureFrame_){logger::warn("Power armor source binding rejected ref={:08X} stage={} fault={:08X}",t.ref,s.stage,resolved.exceptionCode);failureFrame_=c.frameIndex+180;}
                for(int h=0;h<2;++h)if(control_[h].target==int(i))clearHand(h);t.manual=false;t.collision.reset();continue;}
            const auto applied=native_runtime::guardedInvoke(write,&s);
            if(!applied.completed){logger::error("Power armor pose write failed ref={:08X} fault={:08X}",t.ref,applied.exceptionCode);t.manual=false;t.collision.reset();for(int h=0;h<2;++h)if(control_[h].target==int(i))clearHand(h);continue;}
            if(t.wheel.phase()==pa::Phase::Closed){
                t.collision.reset();forget(t.ref);t.manual=false;t.wheel={};
                logger::info("Power armor closed ref={:08X}; native collision restored, no activation/equip",t.ref);
                continue;
            }
            if(t.wheel.phase()!=pa::Phase::Turning){
                std::array<Frame,17> drivers{};bool valid=true;
                for(std::size_t b=0;b<drivers.size();++b){const auto f=read(s.drivers[b]->world);if(!f){valid=false;break;}drivers[b]=*f;}
                const auto root=read(s.root->world);auto* reference=RE::TESForm::GetFormByID<RE::TESObjectREFR>(t.ref);
                if(!t.collision)t.collision=std::make_unique<PowerArmorCollision>();
                if(!valid||!root||!t.collision->update(reference,s.collisionOwner,*root,drivers,profile,physics.gameToHavokScale)){
                    logger::error("Power armor collision update rejected ref={:08X}; authored ownership released",t.ref);
                    t.collision.reset();t.manual=false;forget(t.ref);continue;}
            }
            const auto micros=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-started).count();
            t.poseMicros+=micros;t.peakPoseMicros=(std::max)(t.peakPoseMicros,micros);++t.poseSamples;
            if(t.poseSamples==300){logger::info("Power armor pose cost ref={:08X} nodes={} bones={} phase={} meanUs={:.1f} peakUs={:.1f}",
                t.ref,s.count,profile.bones.size(),static_cast<unsigned>(t.wheel.phase()),t.poseMicros/t.poseSamples,t.peakPoseMicros);
                t.poseSamples=0;t.poseMicros=t.peakPoseMicros=0;}
            for(int h=0;h<2;++h)if(control_[h].target==int(i)&&!present(h,s,c))clearHand(h);
        }return;
    }
    api::grab::ReferenceQuery player{};player.referenceFormId=0x14;player.worldGeneration=c.worldGeneration;player.skeletonGeneration=c.skeletonGeneration;player.providerGeneration=c.providerGeneration;
    api::grab::PowerArmorTarget playerArmor{};
    const auto armorStatus=grab_->queryPowerArmorTarget(client_.owner(),&player,&playerArmor);
    if(armorStatus!=api::Status::Ok||
        !(playerArmor.flags&static_cast<unsigned>(api::grab::TargetDetailFlag::PowerArmorClassification))){report("player-classification",armorStatus,playerArmor.flags);clear(true);return;}
    const bool normalHands=!(playerArmor.flags&static_cast<unsigned>(api::grab::TargetDetailFlag::PowerArmorActor));
    if(!normalHands){report("player-in-power-armor",armorStatus,playerArmor.flags);clearHand(0);clearHand(1);}
    if(lastFrame_==c.frameIndex){report("duplicate-frame");return;}lastFrame_=c.frameIndex;scanDelay_-=std::clamp(double(c.deltaSeconds),0.,.1);scan();
    report("scan-complete",armorStatus,playerArmor.flags);
    std::array<bool,2> valid{},pressed{};std::array<Vec3,2> palms{};
    for(int h=0;h<2;++h){auto& hand=control_[h];api::hands::HandFrame raw{};api::input::RawWandButtonState button{};api::grab::HandInteractionState state{};api::input::HandInputSuppressionState suppression{};
        valid[h]=normalHands&&hands_->getHandFrame(client_.owner(),side[h],&raw)==api::Status::Ok&&(raw.flags&1)&&current(raw.sample,c)&&
            input_->getRawWandButtonState(client_.owner(),side[h],2,&button)==api::Status::Ok&&button.available&&button.sampleAgeMilliseconds<=100&&
            grab_->getHandInteractionState(client_.owner(),side[h],&state)==api::Status::Ok&&current(state,c)&&(state.flags&1)&&
            (state.phase==api::grab::HandInteractionPhase::Idle||state.phase==api::grab::HandInteractionPhase::Touching)&&
            !(state.flags&(static_cast<unsigned>(api::grab::HandInteractionFlag::RockGripActive)|static_cast<unsigned>(api::grab::HandInteractionFlag::TouchGrab)|static_cast<unsigned>(api::grab::HandInteractionFlag::NativeWeaponCarry)))&&
            input_->getHandInputSuppressionState(client_.owner(),side[h],&suppression)==api::Status::Ok&&!(suppression.effectiveFlags&~suppression.callerFlags);
        const auto frame=valid[h]?read(raw.transform):std::nullopt;valid[h]=frame.has_value();pressed[h]=valid[h]&&button.held&&!hand.down;hand.down=valid[h]?bool(button.held):true;
        if(diagnose)logger::info("Power armor hand={} valid={} rawFlags={:X} rawFrame={} rawGenerations={}/{}/{} buttonAvailable={} buttonAgeMs={} grabPhase={} grabFlags={:X} grabFrame={} suppression={:X}/{:X} target={:08X}",
            h,valid[h],raw.flags,raw.sample.frameIndex,raw.sample.worldGeneration,raw.sample.skeletonGeneration,raw.sample.providerGeneration,button.available,button.sampleAgeMilliseconds,static_cast<unsigned>(state.phase),state.flags,state.frameIndex,suppression.effectiveFlags,suppression.callerFlags,state.targetFormId);
        if(!valid[h]){clearHand(h);continue;}
        hand.raw=*frame;palms[h]=geo::point(*frame,geo::palmPoint(pa::grip(profile,h!=0)));consider(state.targetFormId);
        if(hand.target>=0&&!hand.down){logger::info("Power armor wheel hand released ref={:08X} hand={}",targets_[hand.target].ref,h);clearHand(h);}
    }
    std::array<int,2> closest{-1,-1};std::array<double,2> distances{8,8};std::array<Vec3,2> contacts{};
    std::array<Frame,16> closed{},live{};
    std::array<int,2> closeTargets{-1,-1};std::array<double,2> closeDistances{80,80};std::array<Vec3,2> closePoints{};
    for(std::size_t i=0;i<targets_.size();++i){auto& t=targets_[i];t.admitted=false;if(!t.ref)continue;
        Scene s{&t};const auto resolved=native_runtime::guardedInvoke(resolve,&s);
        if(!resolved.completed||!s.valid){
            if(c.frameIndex>=failureFrame_){logger::warn("Power armor discovery binding rejected ref={:08X} stage={} fault={:08X}",t.ref,s.stage,resolved.exceptionCode);failureFrame_=c.frameIndex+180;}
            for(int h=0;h<2;++h)if(control_[h].target==int(i))clearHand(h);t={};continue;}
        if(!allowed(t,c)){
            if(t.manual)logger::info("Power armor yielded to native use/block ref={:08X}",t.ref);
            forget(t.ref);t.manual=false;t.collision.reset();t.wheel={};for(int h=0;h<2;++h)if(control_[h].target==int(i))clearHand(h);continue;}
        if(t.root!=reinterpret_cast<std::uintptr_t>(s.root)){
            for(int h=0;h<2;++h)if(control_[h].target==int(i))clearHand(h);
            t.collision.reset();t.root=reinterpret_cast<std::uintptr_t>(s.root);t.wheel={};t.manual=remembered(t.ref);if(t.manual)t.wheel.restoreOpen(profile.travel);
        }
        bool distant=true;for(int h=0;h<2;++h)if(valid[h]&&mechanism::length(palms[h]-s.closedWheel.position)<500)distant=false;
        if(distant&&normalHands&&(valid[0]||valid[1])){for(int h=0;h<2;++h)if(control_[h].target==int(i))clearHand(h);t={};continue;}
        t.admitted=true;closed[i]=s.closedWheel;live[i]=s.liveWheel;
        const auto before=t.wheel.phase();t.wheel.tick(c.deltaSeconds,profile.openingSeconds);
        if(before==pa::Phase::Opening&&t.wheel.phase()==pa::Phase::Open)logger::info("Power armor held open ref={:08X}; player entry not requested",t.ref);
        if(t.wheel.phase()==pa::Phase::Open&&s.closePoint){
            for(int h=0;h<2;++h)if(valid[h]&&control_[h].target<0){
                const auto distance=mechanism::length(palms[h]-*s.closePoint)/s.liveWheel.scale;
                if(distance<closeDistances[h]){closeTargets[h]=int(i);closeDistances[h]=distance;closePoints[h]=*s.closePoint;}
            }
        }
        if(t.wheel.phase()!=pa::Phase::Turning)continue;
        for(int h=0;h<2;++h)if(valid[h]&&control_[h].target<0){
            const auto contact=pa::rim(profile,geo::localPoint(s.liveWheel,palms[h]));if(!contact)continue;
            const auto distance=mechanism::length(palms[h]-geo::point(s.liveWheel,*contact))/s.liveWheel.scale;
            if(distance<distances[h]){closest[h]=int(i);distances[h]=distance;contacts[h]=*contact;}
        }
    }
    for(int h=0;h<2;++h){auto& hand=control_[h];if(!valid[h])continue;
        if(hand.target<0&&closeTargets[h]>=0&&closest[h]<0){
            auto& t=targets_[closeTargets[h]];
            if(t.wheel.phase()!=pa::Phase::Open){clearHand(h);continue;}
            const bool inReach=closeDistances[h]<=14;
            if(!publish(h,t,closePoints[h],false,c,inReach)){clearHand(h);continue;}
            if(inReach&&pressed[h]&&publish(h,t,closePoints[h],true,c)&&t.wheel.close()){
                t.manual=true;forget(t.ref);
                logger::info("Power armor close control grabbed ref={:08X} hand={}; reversing opening motion",t.ref,h);
            }
            continue;
        }
        if(hand.target<0){const auto i=closest[h];if(i<0){clearHand(h);continue;}auto& t=targets_[i];
            if(!publish(h,t,geo::point(live[i],contacts[h]),false,c)){clearHand(h);continue;}
            if(pressed[h]&&t.wheel.grab(h,geo::localPoint(closed[i],palms[h]))){hand.target=i;hand.contact=contacts[h];t.manual=true;
                logger::info("Power armor wheel grabbed ref={:08X} hand={} angle={:.1f}",t.ref,h,t.wheel.angle()*180/3.141592653589793);}
        }
        if(hand.target>=0){const auto i=hand.target;auto& t=targets_[i];
            if(!t.admitted||mechanism::length(palms[h]-geo::point(live[i],hand.contact))>32||!publish(h,t,geo::point(live[i],hand.contact),true,c))clearHand(h);}
    }
    for(std::size_t i=0;i<targets_.size();++i){auto& t=targets_[i];if(!t.ref||!t.admitted||!t.manual||t.wheel.phase()!=pa::Phase::Turning)continue;
        std::array<Vec3,2> input{};for(int h=0;h<2;++h)if(control_[h].target==int(i))input[h]=geo::localPoint(closed[i],palms[h]);
        if(t.wheel.move(input,profile.travel)){
            if(remember(t.ref))logger::info("Power armor wheel unlocked ref={:08X}; opening source segment 1.0..2.8s",t.ref);
            else{logger::error("Power armor open-state capacity reached; frame {:08X} not opened",t.ref);t.wheel={};t.manual=false;}
        }
        for(int h=0;h<2;++h)if(control_[h].target==int(i)&&!t.wheel.held(h))clearHand(h);
    }
}
void PowerArmorRuntime::save(const F4SE::SerializationInterface* io) noexcept {
    if(!io)return;std::array<std::uint32_t,256> ids{};std::uint32_t count=0;for(const auto& value:opened_)if(const auto id=value.load())ids[count++]=id;
    if(!io->OpenRecord(recordType,1)||!io->WriteRecordData(ids.data(),count*sizeof(std::uint32_t)))logger::error("Power armor open-state save failed");
    else logger::info("Saved {} open power armor frames",count);
}
bool PowerArmorRuntime::loadRecord(const F4SE::SerializationInterface* io,std::uint32_t type,std::uint32_t version,std::uint32_t length) noexcept {
    if(type!=recordType)return false;
    if(version!=1||length%4||length>opened_.size()*4){logger::warn("Rejected incompatible power armor state record version={} bytes={}",version,length);return false;}
    std::array<std::uint32_t,256> ids{};
    if(io->ReadRecordData(ids.data(),length)!=length){logger::error("Power armor state record truncated");return true;}
    std::uint32_t accepted=0;for(std::uint32_t i=0;i<length/4;++i)if(auto id=io->ResolveFormID(ids[i]);id&&*id&&remember(*id))++accepted;
    logger::info("Loaded {} open power armor frames",accepted);return true;
}
}
