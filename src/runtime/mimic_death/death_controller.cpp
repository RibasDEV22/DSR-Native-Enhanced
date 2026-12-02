#include "runtime/mimic_death/death_controller.h"
#include "runtime/mimic_death/death_resolver.h"
#include "runtime/mimic_animation/animation_native.h"

namespace dsr::player_mimic::death {
using namespace runtime_access;
using namespace animation;
namespace {
std::atomic<unsigned> deathRequests{0},deathProgress{0},deathFinished{0},deathTimeouts{0},deathUnavailable{0},deathRetries{0};
std::atomic<int> deathLastId{-1},deathLastState{-1},deathLastRequest{-1},deathNativeHp{-1};
std::atomic<uint64_t> deathLowerHandle{0},deathUpperHandle{0};
std::atomic<float> deathLastTime{-1.f},deathLastDuration{-1.f};
}
std::string DeathStatus(){
    return "Morte Mimic · pedidos "+std::to_string(deathRequests.load())+
        " · progresso "+std::to_string(deathProgress.load())+
        " · concluídas "+std::to_string(deathFinished.load())+
        " · timeout "+std::to_string(deathTimeouts.load())+
        " · novas tentativas "+std::to_string(deathRetries.load())+
        " · recurso recusado "+std::to_string(deathUnavailable.load())+
        " · HP nativo "+std::to_string(deathNativeHp.load())+
        " · solicitado "+std::to_string(deathLastRequest.load())+
        " · handles "+std::to_string(deathLowerHandle.load())+"/"+std::to_string(deathUpperHandle.load())+
        " · clipe "+std::to_string(deathLastId.load())+
        " · estado "+std::to_string(deathLastState.load())+
        " · tempo "+std::to_string(deathLastTime.load())+"/"+std::to_string(deathLastDuration.load())+"\n"+ResolverStatus();
}
int32_t CurrentBaseClip(const Heap& heap,uintptr_t entity){return ReadTimeline(heap,Component(heap,entity),0).id;}
bool TickDeath(const Runtime& rt,const Heap& heap,uintptr_t local,uintptr_t entity,DeathState& d,
               Clock::time_point now,int remoteIndex,const NetState* source,Clock::time_point sampled){
    if(d.since==Clock::time_point{})d.since=now;
    const auto age=now-d.since;
    // The ordinary animation controller must not own any slots during death.
    if(remoteIndex>=0)SuspendRemote(size_t(remoteIndex));
    const auto dc=Component(heap,entity),sc=Component(heap,local);
    const auto ds=Slots(heap,dc),ss=Slots(heap,sc);
    const auto timeout=[&]{
        if(age<std::chrono::seconds(8))return false;
        ++deathTimeouts;ClearDeath(remoteIndex);return true;
    };
    if(!dc||!ds||!ss||dc==sc||ds==ss||!SlotPool(heap,ds))return timeout();
    for(size_t other=0;other<kNetPeers;++other)
        if(int(other)!=remoteIndex&&ds==remoteSlots[other].load())return timeout();
    if(remoteIndex>=0&&ds==updateMimicSlots.load())return timeout();
    auto t=ReadTimeline(heap,dc,0);
    const auto upperTrack=ReadTimeline(heap,dc,14);
    if(t.id<0&&upperTrack.id>=0)t=upperTrack;
    deathNativeHp=heap.Read<int32_t>(entity+0x388);
    deathLastId=t.id;deathLastState=t.state;deathLastTime=t.time;deathLastDuration=t.duration;
    // The DS1 debug animation list identifies a00_1600 as a death clip.
    // This is a fallback, not a verified match for every fatal-hit variant.
    constexpr int kFallbackDeath=1600; // documented landing variant, not generic melee death
    if(d.submitted&&d.requested>=0){
        const bool matching=(t.id==d.requested||
            (RequestedId(heap,dc)==d.requested&&t.id>=0&&t.id!=d.priorId))&&!t.loop&&t.state>=0;
        if(MayRetry(d.attempts,d.advanced,matching,
             std::chrono::duration_cast<std::chrono::milliseconds>(now-d.submittedAt).count())){
            d.submitted=false;d.nextTry=now;ClearDeath(remoteIndex);++deathRetries;
        }
    }
    if(d.submitted&&d.requested>=0){
        ProtectDeath(heap,entity,ds,d.requested,remoteIndex);
        if((t.id==d.requested||(RequestedId(heap,dc)==d.requested&&t.id>=0&&t.id!=d.priorId))&&!t.loop&&t.state>=0){
            if(t.time>d.lastTime+.005f){
                if(d.lastTime>=0&&!d.advanced){d.advanced=true;++deathProgress;}
                d.lastTime=t.time;
            }
            if(d.advanced&&(t.state>=3||(t.duration>0.f&&t.time>=t.duration-.035f))){
                d.completed=true;++deathFinished;ClearDeath(remoteIndex);return true;
            }
        }
    }else if(d.attempts<3&&age>=std::chrono::milliseconds(remoteIndex>=0?450:200)&&now>=d.nextTry){
        // Only an actual documented death clip or an available remote owner's
        // stable new one-shot may be requested. Never classify arbitrary
        // local hit-stun as successful death playback.
        int id=kFallbackDeath;
        if(source&&(*source)[1]==0&&sampled!=Clock::time_point{}&&
           now-sampled<std::chrono::milliseconds(500)){
            const auto& v=*source;
            const int candidate=v[108],token=v[117];
            if(candidate>=0&&candidate!=d.priorId&&v[109]==0&&v[113]>=0&&
               v[114]>0&&v[113]<v[114]&&v[116]>=2&&v[116]<6&&!(v[116]&1)&&token>=0){
                if(d.sourceCandidate!=candidate||d.sourceToken!=token){
                    d.sourceCandidate=candidate;d.sourceToken=token;d.candidateAt=sampled;
                }
                if(sampled>d.candidateAt&&sampled-d.candidateAt>=std::chrono::milliseconds(40))
                    id=candidate;
                else if(age<std::chrono::milliseconds(1000))return false;
            }
        }
        const auto pool=SlotPool(heap,ds);
        // Prefer the native category of the actor's preceding resolved
        // animation when the bare asset key is absent. The exact runtime
        // mapping is experimental, so require a valid non-looping resource.
        const auto usable=[&](int key){
            return key>=0&&Call<int>(rt,kAnimationKeyValid,pool,key)&&
                !AssetLoops(rt,heap,pool,key);
        };
        if(!usable(id)){
            const int variant=d.priorId>=0?(d.priorId/10000)*10000+kFallbackDeath:-1;
            id=usable(variant)?variant:kFallbackDeath;
        }
        if(!usable(id)){
            ++deathUnavailable;d.nextTry=now+std::chrono::milliseconds(500);
        }else{
            // The same native full-body request path used by the playback
            // module, with repeat disabled. Never target the local slots.
            d.requested=id;d.submitted=true;d.submittedAt=now;d.lastTime=-1.f;
            ++d.attempts;++deathRequests;
            ProtectDeath(heap,entity,ds,id,remoteIndex);
            const bool previous=networkPlay;networkPlay=true;
            const auto lower=Call<uint64_t>(rt,kComponentPlay,dc,id,0,0,0,.1f);
            const auto upper=Call<uint64_t>(rt,kComponentPlay,dc,id,14,0,0,.1f);
            deathLastRequest=id;deathLowerHandle=lower;deathUpperHandle=upper;
            LOGI("PlayerMimic","death request key=%d lower=%llx upper=%llx",id,
                 static_cast<unsigned long long>(lower),static_cast<unsigned long long>(upper));
            networkPlay=previous;
        }
    }
    // Continue the existing native component cadence only when the target
    // has stopped receiving native ticks. No parallel updater, even in death.
    const auto stamp=TickStamp();
    const auto sourceTick=localTicks.load();
    const auto lastTick=remoteIndex>=0?remoteLastTick[size_t(remoteIndex)].load():lastMimicTick.load();
    if(updateHook.load()&&network_animation::NeedsManualTick(stamp,lastTick,localTickIntervalMs.load(),
           sourceTick,d.lastManualSourceTick)){
        const auto vt=heap.Read<uintptr_t>(dc);
        if(heap.Contains(dc,0x1a0)&&InRange(rt.main.base(),rt.main.size(),vt,0x100)){
            uintptr_t update=0,play=0;
            memcpy(&update,reinterpret_cast<const void*>(vt+0xf8),8);
            memcpy(&play,reinterpret_cast<const void*>(vt+0x40),8);
            const auto pool=heap.Read<uintptr_t>(dc+0x10),mgr=heap.Read<uintptr_t>(ds+0x1310);
            const auto lt=lastLocalTick.load();const float step=nativeStep.load();
            if(update==rt.main.Addr(kUpdateComponent)&&play==rt.main.Addr(kComponentPlay)&&
               heap.Contains(pool,0xb4)&&pool!=heap.Read<uintptr_t>(sc+0x10)&&
               heap.Contains(mgr,0x38)&&mgr!=heap.Read<uintptr_t>(ss+0x1310)&&
               heap.Contains(heap.Read<uintptr_t>(pool+0x18),8)&&heap.Contains(heap.Read<uintptr_t>(pool+0x20),0x48)&&
               lt>0&&stamp-lt<=100&&std::isfinite(step)&&step>0.f&&step<=2.f){
                d.lastManualSourceTick=sourceTick;
                if(remoteIndex>=0){
                    remoteManual=true;Call(rt,kUpdateComponent,dc,step);remoteManual=false;++netManualUpdates;
                }else{
                    updateMimicSlots.store(0);Call(rt,kUpdateComponent,dc,step);updateMimicSlots.store(ds);++manualTicks;
                }
            }
        }
    }
    // An unresolved native track must not retain a slot indefinitely. The
    // timeout is a cleanup bound, not a claim that all clips last six seconds.
    return timeout();
}
} // namespace dsr::player_mimic::death
