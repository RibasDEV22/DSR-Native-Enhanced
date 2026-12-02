#include "runtime/mimic_death/death_controller.h"
#include "runtime/mimic_death/death_resolver.h"
#include "runtime/mimic_animation/animation_native.h"

namespace dsr::player_mimic::death {
using namespace runtime_access;
using namespace animation;
namespace {
std::atomic<unsigned> deathRequests{0},deathProgress{0},deathFinished{0},deathTimeouts{0},deathUnavailable{0},deathRetries{0},deathPriority{0},deathLayerBound{0},deathHandleRejected{0};
std::atomic<int> deathLastId{-1},deathLastState{-1},deathLastRequest{-1},deathNativeHp{-1};
std::atomic<uint64_t> deathLowerHandle{0},deathUpperHandle{0};
std::atomic<float> deathLastTime{-1.f},deathLastDuration{-1.f};
}
std::string DeathStatus(){
    return "Morte Mimic · pedidos "+std::to_string(deathRequests.load())+
        " · progresso "+std::to_string(deathProgress.load())+
        " · concluídas "+std::to_string(deathFinished.load())+
        " · timeout "+std::to_string(deathTimeouts.load())+
        " · prioridade "+std::to_string(deathPriority.load())+
        " · camadas vinculadas "+std::to_string(deathLayerBound.load())+
        " · handles recusados "+std::to_string(deathHandleRejected.load())+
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
    const auto lowerTrack=ReadTimeline(heap,dc,0),upperTrack=ReadTimeline(heap,dc,14);
    const auto ctl=Controller(heap,entity);
    const bool ownsController=ctl&&ctl!=Controller(heap,local)&&heap.Read<uintptr_t>(ctl+8)==dc;
    const auto matches=[&](const Timeline& t,int slot,int32_t priorToken){
        if(t.id<0||t.loop||t.state<1||t.token==priorToken)return false;
        const auto req=heap.Read<int32_t>(ds+size_t(slot)*0xa8);
        return d.requested>=0&&(t.id==d.requested||(req==d.requested&&t.id!=d.priorId));
    };
    auto t=lowerTrack;
    if(d.submitted&&!matches(t,0,d.priorLowerToken)&&matches(upperTrack,14,d.priorUpperToken))t=upperTrack;
    else if(t.id<0&&upperTrack.id>=0)t=upperTrack;
    deathNativeHp=heap.Read<int32_t>(entity+0x388);
    deathLastId=t.id;deathLastState=t.state;deathLastTime=t.time;deathLastDuration=t.duration;
    constexpr int kFallbackDeath=1600; // experimental asset, not a verified generic death selector
    const bool matching=matches(lowerTrack,0,d.priorLowerToken)||matches(upperTrack,14,d.priorUpperToken);
    if(d.submitted&&d.requested>=0&&MayRetry(d.attempts,d.advanced,matching,
          std::chrono::duration_cast<std::chrono::milliseconds>(now-d.submittedAt).count())){
        d.submitted=false;d.nextTry=now;++deathRetries;
    }
    if(d.submitted&&d.requested>=0){
        ProtectDeath(heap,entity,ds,d.requested,remoteIndex,d.terminalMask);
        if(matching){
            if(t.time>d.lastTime+.005f){
                if(d.lastTime>=0&&!d.advanced){d.advanced=true;++deathProgress;}
                d.lastTime=t.time;
            }
            if(d.advanced&&(t.state>=3||(t.duration>0.f&&t.time>=t.duration-.035f))){
                d.completed=true;++deathFinished;ClearDeath(remoteIndex);return true;
            }
        }
    }else if(d.attempts<3&&now>=d.nextTry){
        // Begin on the first validated terminal frame. A remote zero-HP
        // snapshot can already contain a new one-shot; do not wait for idle
        // or a second network packet. This candidate is still experimental.
        int id=kFallbackDeath;
        if(source&&(*source)[1]==0&&sampled!=Clock::time_point{}&&
           now-sampled<std::chrono::milliseconds(500)){
            const auto& v=*source;
            if(v[108]>=0&&v[108]!=d.priorId&&v[109]>=0&&v[109]<=28&&v[113]>=0&&
               v[114]>0&&v[113]<v[114]&&v[116]>=2&&v[116]<6&&!(v[116]&1)&&v[117]>=0)
                id=v[108];
        }
        const auto pool=SlotPool(heap,ds);
        const auto usable=[&](int key){
            return key>=0&&Call<int>(rt,kAnimationKeyValid,pool,key)&&!AssetLoops(rt,heap,pool,key);
        };
        if(!usable(id)){
            const int variant=d.priorId>=0?(d.priorId/10000)*10000+kFallbackDeath:-1;
            id=usable(variant)?variant:kFallbackDeath;
        }
        if(!usable(id)){
            ++deathUnavailable;d.nextTry=now+std::chrono::milliseconds(250);
        }else{
            const bool previous=networkPlay;networkPlay=true;
            if(!d.tookPriority){
                d.tookPriority=true;++deathPriority;
                // The living playback path binds actual handles at +78/+70.
                // Retire only verified competing layer slots outside 0/14;
                // never clear arbitrary auxiliary/cosmetic slots.
                if(ownsController)for(int layer=0;layer<2;++layer){
                    const auto old=heap.Read<std::array<uint32_t,2>>(ctl+0x78-layer*8);
                    if(old[1]>28||old[1]==0||old[1]==14||
                       heap.Read<uint32_t>(ds+size_t(old[1])*0xa8)!=old[0])continue;
                    const uint32_t bit=1u<<old[1];
                    if(d.terminalMask&bit)continue;
                    d.terminalMask|=bit;
                    Call<uint64_t>(rt,kNativePlay,ds,-1,int(old[1]),0,0,.1f,0.f);
                }
                d.priorLowerToken=lowerTrack.token;d.priorUpperToken=upperTrack.token;
            }
            d.requested=id;d.submitted=true;d.submittedAt=now;d.lastTime=-1.f;
            ++d.attempts;++deathRequests;
            ProtectDeath(heap,entity,ds,id,remoteIndex,d.terminalMask);
            uintptr_t wrapper=0;
            const auto vt=heap.Read<uintptr_t>(dc);
            if(InRange(rt.main.base(),rt.main.size(),vt,0x48))
                memcpy(&wrapper,reinterpret_cast<const void*>(vt+0x40),8);
            auto play=[&](int slot){
                // First use the verified component wrapper; a retry uses the
                // existing direct slot ABI to replace an unstarted request.
                return d.attempts==1&&wrapper==rt.main.Addr(kComponentPlay)?
                    Call<uint64_t>(rt,kComponentPlay,dc,id,slot,0,0,.1f):
                    Call<uint64_t>(rt,kNativePlay,ds,id,slot,0,0,.1f,0.f);
            };
            const auto lower=play(0),upper=play(14);
            const auto bind=[&](uint64_t handle,int slot,int offset){
                if(int32_t(handle)!=id||uint32_t(handle>>32)!=uint32_t(slot)){
                    ++deathHandleRejected;return;
                }
                if(ownsController&&Controller(heap,entity)==ctl&&heap.Read<uintptr_t>(ctl+8)==dc&&
                   heap.Read<int32_t>(ds+size_t(slot)*0xa8)==id){
                    Write(ctl+offset,handle);++deathLayerBound;
                }
            };
            bind(lower,0,0x78);bind(upper,14,0x70);
            deathLastRequest=id;deathLowerHandle=lower;deathUpperHandle=upper;
            LOGI("PlayerMimic","death priority key=%d lower=%llx upper=%llx",id,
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
