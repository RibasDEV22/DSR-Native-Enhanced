#include "runtime/mimic_animation/animation_native.h"
#include "runtime/mimic_death/death_controller.h"
#include "runtime/mimic_animation/animation_trigger_playback.h"
#include "runtime/mimic_animation/animation_trigger_release.h"
#include "runtime/hybrid_animation/action_handoff.h"
#include "runtime/hybrid_animation/critical_capture.h"
#include "runtime/mimic_animation/animation_continuous_playback.h"

namespace dsr::player_mimic::animation {
namespace {
// DS1 TAE keys: category*10000 + hand (3000/4000/5000) + action.
// Restrict to documented attack families; no rolls, locomotion, interactions
// or stop commands. Special moves outside this schema stay native.
bool OfflineAttackKey(int id){
    if(id<0)return false;
    const int suffix=id%10000,hand=suffix/1000,action=suffix%1000;
    if(hand<3||hand>5)return false;
    switch(action){
        case 0:case 1:case 2:case 5:case 6:case 7:
        // Whiff variants carry no reliable active attack window.
        case 100:case 105:case 300:case 301:case 305:case 306:
        case 310:case 315:case 500:case 505:case 600:case 605:
        case 640:case 645:case 900:case 905:return true;
        default:return false;
    }
}
void ReplayAnimations(const Runtime& rt,const Heap& heap,uintptr_t local,uintptr_t entity,LocalState& active,bool following,Clock::time_point now) {
    if(!IsolatedAnimation(rt,heap,local,entity)){ClearAnimation();return;}
    const auto sc=Component(heap,local),dc=Component(heap,entity);
    const auto src=Slots(heap,sc),dst=Slots(heap,dc);
    const auto sp=SlotPool(heap,src),dp=SlotPool(heap,dst);
    animationResources.store((src?1u:0u)|(dst?2u:0u)|(sp?4u:0u)|(dp?8u:0u));
    if(!src || !dst || src==dst){ClearAnimation();return;}
    // Capture even if the destination resource table is not yet ready.
    if(animationSource.exchange(src)!=src){std::lock_guard lock(animationMutex);animationQueue.clear();}
    if(!sp||!dp)return;
    // Capture resolved attack tracks as well as intercepted requests. The
    // source controller can choose a different request key or bypass a
    // captured call site. A new resolved one-shot is replayed once, never
    // per frame. Retain the bot's own equipment and stats.
    std::array<Timeline,2> observed{ReadTimeline(heap,sc,0),ReadTimeline(heap,sc,14)};
    for(size_t layer=0;layer<observed.size();++layer){
        const auto& t=observed[layer];
        if(t.id<0||!OfflineAttackKey(t.id)||t.loop||t.state<0||t.state>=3||t.time<0.f||t.time>.45f)continue;
        if(active.attackTrackToken[layer]==t.token&&active.attackTrackId[layer]==t.id)continue;
        const int slot=layer==0?0:14;
        const auto key=heap.Read<int32_t>(src+size_t(slot)*0xa8);
        const int request=OfflineAttackKey(key)&&Call<int>(rt,kAnimationKeyValid,dp,key)?key:t.id;
        if(!Call<int>(rt,kAnimationKeyValid,dp,request))continue;
        if(active.lastEvents[slot]!=Clock::time_point{}&&now-active.lastEvents[slot]<std::chrono::milliseconds(200))continue;
        const auto current=ReadTimeline(heap,dc,slot);
        if(heap.Read<int32_t>(dst+size_t(slot)*0xa8)==request&&current.id>=0&&current.state>=1&&current.state<3){
            active.attackTrackToken[layer]=t.token;active.attackTrackId[layer]=t.id;continue;
        }
        const auto handle=Call<uint64_t>(rt,kComponentPlay,dc,request,slot,0,0,.1f);
        active.attackTrackToken[layer]=t.token;active.attackTrackId[layer]=t.id;
        if(uint32_t(handle>>32)>28){++animationSkipped;continue;}
        active.lastEvents[slot]=now;active.lastEventIds[slot]=request;
        ++animationReplayed;
    }
    std::deque<AnimationCommand> due;
    {
        std::lock_guard lock(animationMutex);
        const auto delay=following?kFollowDelay:std::chrono::milliseconds(0);
        while(!animationQueue.empty()&&animationQueue.front().time+delay<=now){
            due.push_back(animationQueue.front());animationQueue.pop_front();
        }
    }
    for(const auto& cmd:due){
        if(cmd.source!=src||now-cmd.time>std::chrono::milliseconds(300)||
           !OfflineAttackKey(cmd.key)||(cmd.flag&1)||cmd.kind==AnimationCommand::Kind::Overlay){
            ++animationSkipped;continue;
        }
        if(cmd.key>=0&&!Call<int>(rt,kAnimationKeyValid,dp,cmd.key)){
            const unsigned n=++resourceRejected;
            if(n<=8 || n%100==0)LOGW("PlayerMimic","animation resource unavailable id=%d slot=%d local=%d",cmd.key,cmd.slot,Call<int>(rt,kAnimationKeyValid,sp,cmd.key));
            ++animationSkipped;continue;
        }
        const int slot=cmd.slot;
        // 97388 sets dirty=1 and resets blend/time-related scalar fields every
        // time it is called. Repeating the same command can starve playback.
        const auto& last=active.lastCommands[slot];
        const auto record=dst+size_t(slot)*0xa8;
        if(active.lastEventIds[slot]==cmd.key&&active.lastEvents[slot]!=Clock::time_point{}&&
           now-active.lastEvents[slot]<std::chrono::milliseconds(200)){++suppressedRepeats;continue;}
        if(last && last->key==cmd.key && last->kind==cmd.kind &&
            last->flag==cmd.flag && last->variant==cmd.variant &&
            last->overlayIndex==cmd.overlayIndex &&
            std::abs(last->blend-cmd.blend)<0.001f && std::abs(last->rate-cmd.rate)<0.001f &&
            heap.Read<int32_t>(record)==cmd.key&&
            now-active.lastEvents[slot]<std::chrono::milliseconds(180)){
            ++suppressedRepeats;
            continue;
        }
        if(cmd.key<0&&active.lastEvents[slot]==Clock::time_point{})continue; // only clear slots we mirrored
        uint64_t handle=0;
        switch(cmd.kind){
        case AnimationCommand::Kind::Simple: handle=Call<uint64_t>(rt,kNativePlaySimple,dst,cmd.key,slot,cmd.flag);break;
        case AnimationCommand::Kind::Overlay: handle=Call<uint64_t>(rt,kNativePlayOverlay,dst,cmd.key,slot,cmd.flag,cmd.variant,cmd.overlayIndex,cmd.rate);break;
        case AnimationCommand::Kind::Normal: handle=Call<uint64_t>(rt,kNativePlay,dst,cmd.key,slot,cmd.flag,cmd.variant,cmd.blend,cmd.rate);break;
        }
        if(uint32_t(handle>>32)>28){++animationSkipped;continue;}
        active.lastEvents[slot]=now;active.lastEventIds[slot]=cmd.key;active.lastReplay=now;
        active.lastCommands[slot]=cmd;
        ++animationReplayed;
        LOGI("PlayerMimic","animation native id=%d slot=%d handle=%llx",cmd.key,slot,static_cast<unsigned long long>(handle));
    }
}
void MirrorClips(const Runtime& rt,const Heap& heap,uintptr_t local,uintptr_t entity,LocalState& active,bool following,Clock::time_point now) {
    if(!IsolatedAnimation(rt,heap,local,entity))return;
    const auto sc=Component(heap,local),dc=Component(heap,entity);
    const auto src=Slots(heap,sc),dst=Slots(heap,dc),dp=SlotPool(heap,dst);
    if(!sc||!dc||!src||!dst||src==dst||!dp)return;
    auto read=[&](uint64_t p,void* out,size_t n){
        if(!heap.Contains(p,n,1))return false;
        memcpy(out,reinterpret_cast<const void*>(p),n);return true;
    };
    auto ids=player_reader::ReadAnimationIds(sc,heap.base,heap.size,read);
    const auto controller=Controller(heap,local);
    std::array<int32_t,2> slots{-1,-1};
    if(controller){
        for(int i=0;i<2;++i){
            const auto h=heap.Read<std::array<uint32_t,2>>(controller+0x70+i*8);
            if(h[1]<=28&&heap.Read<uint32_t>(src+h[1]*0xa8)==h[0])slots[i]=int32_t(h[1]);
        }
    }
    // The native multiplayer sender uses the behavior animation ID if the
    // lower layer has no resolved clip. Native full-body requests at 2c77bc
    // and 2c77e4 use the paired slots 0 / 14.
    if(ids[1]<0 || slots[1]<0){
        const int id=Locomotion(rt,heap,sc);
        if(id>=0){ids[1]=id;slots[1]=0;}
        else {
            // Slot 0/14 pair used by the native full-body state machine. If
            // both agree and the local dictionary recognizes the request, this
            // is a safer fallback than a guessed walk/idle ID.
            const auto requested=RequestedId(heap,sc,0), paired=RequestedId(heap,sc,14);
            const auto sp=SlotPool(heap,src);
            if(requested>=0 && requested==paired && sp && Call<int>(rt,kAnimationKeyValid,sp,requested)){
                ids[1]=requested;slots[1]=0;
            }
        }
    }
    std::array<bool,2> loops{};
    for(int i=0;i<2;++i)
        if(slots[i]>=0&&ids[i]>=0)
            loops[i]=heap.Read<int32_t>(src+size_t(slots[i])*0xa8)==ids[i]?
                SlotLoops(heap,src,slots[i]):AssetLoops(rt,heap,heap.Read<uintptr_t>(sc+0x10),ids[i]);
    active.clips.push_back({now,ids,slots,loops});
    while(active.clips.size()>40)active.clips.pop_front();
    const auto desired=now-(following?kFollowDelay:std::chrono::milliseconds(0));
    if(active.clips.front().at>desired)return;
    while(active.clips.size()>1&&active.clips[1].at<=desired)active.clips.pop_front();
    const auto& sample=active.clips.front();
    // Prefer actual commands, and only use the polling fallback after a gap.
    if(active.lastReplay!=Clock::time_point{}&&now-active.lastReplay<std::chrono::milliseconds(400))return;
    const auto actual=player_reader::ReadAnimationIds(dc,heap.base,heap.size,read);
    const auto vt=heap.Read<uintptr_t>(dc);
    uintptr_t play=0;
    if(InRange(rt.main.base(),rt.main.size(),vt,0x48))
        memcpy(&play,reinterpret_cast<const void*>(vt+0x40),8);
    for(int i=1;i>=0;--i){
        const int id=sample.ids[i],slot=sample.layers[i];
        if(active.lastClip[i]!=id||active.lastClipLayer[i]!=slot){
            active.lastClip[i]=-1;active.lastClipLayer[i]=-1;
        }
        if(id<0||slot<0||slot>28)continue;
        // A matching requested/behavior ID is not proof of a resolved clip.
        const auto track=ProbeTrack(heap,dc);
        if(actual[i]==id || (i==1&&track.id==id))continue;
        const auto record=dst+size_t(slot)*0xa8;
        if(heap.Read<int32_t>(record)==id &&
           (heap.Read<uint8_t>(record+0xa1)!=0 || track.id==id))continue;
        if(active.lastClip[i]==id&&active.lastClipLayer[i]==slot&&
           (!sample.loops[i]||now-active.lastClipAttempt[i]<std::chrono::milliseconds(600)))continue;
        active.lastClip[i]=id;active.lastClipLayer[i]=slot;active.lastClipAttempt[i]=now;
        if(!Call<int>(rt,kAnimationKeyValid,dp,id)){++resourceRejected;++animationSkipped;continue;}
        // Prefer component wrapper when the native vtable matches, otherwise
        // use the same validated native slot routine as the captured events.
        auto apply=[&](int s){
            const int loop=sample.loops[i];
            return play==rt.main.Addr(kComponentPlay)?Call<uint64_t>(rt,kComponentPlay,dc,id,s,loop,0,0.1f):
                Call<uint64_t>(rt,kNativePlay,dst,id,s,loop,0,0.1f,0.f);
        };
        const auto handle=apply(slot);
        if(uint32_t(handle>>32)>28){++animationSkipped;continue;}
        if(i==1&&slot==0)apply(14);
        const auto targetController=Controller(heap,entity);
        // Record only the handle returned by the target's native play routine.
        if(targetController&&heap.Read<uintptr_t>(targetController+8)==dc)
            Write(targetController+0x70+i*8,handle);
        ++animationReplayed;
        LOGI("PlayerMimic","animation fallback id=%d slot=%d targetBefore=%d handle=%llx",id,slot,actual[i],static_cast<unsigned long long>(handle));
    }
}


void EnsureAnimationUpdate(const Runtime& rt,const Heap& heap,uintptr_t local,uintptr_t entity,LocalState& active,Clock::time_point spawned,Clock::time_point now){
    if(!updateHook.load()||now<active.nextManual||!IsolatedAnimation(rt,heap,local,entity))return;
    const auto sc=Component(heap,local),dc=Component(heap,entity);
    const auto ss=Slots(heap,sc),ds=Slots(heap,dc);
    if(!ss||!ds||ss==ds||sc==dc||!SlotPool(heap,ds))return;
    if(!heap.Contains(dc,0x1a0))return;
    const auto vt=heap.Read<uintptr_t>(dc);
    if(!InRange(rt.main.base(),rt.main.size(),vt,0x100))return;
    uintptr_t update=0,play=0;
    memcpy(&update,reinterpret_cast<const void*>(vt+0xf8),8);
    memcpy(&play,reinterpret_cast<const void*>(vt+0x40),8);
    if(update!=rt.main.Addr(kUpdateComponent)||play!=rt.main.Addr(kComponentPlay))return;
    const auto pool=heap.Read<uintptr_t>(dc+0x10),sourcePool=heap.Read<uintptr_t>(sc+0x10);
    const auto manager=heap.Read<uintptr_t>(ds+0x1310);
    if(!heap.Contains(pool,0xb4)||pool==sourcePool||!heap.Contains(manager,0x38)||
       manager==heap.Read<uintptr_t>(ss+0x1310)||
       !heap.Contains(heap.Read<uintptr_t>(pool+0x18),8)||
       !heap.Contains(heap.Read<uintptr_t>(pool+0x20),0x48))return;
    const auto stamp=TickStamp(),lt=lastLocalTick.load(),mt=lastMimicTick.load();
    const float step=nativeStep.load();
    if(lt<=0||stamp-lt>100||!std::isfinite(step)||step<=0||step>2.f||
       now-spawned<std::chrono::seconds(2))return;
    // Once native target updates are observed, never run a parallel updater.
    // Manual updates are only for a target with no native consumer observed.
    if(mimicTicks.load()!=0 || (mt>0 && stamp-mt<250))return;
    const auto record=ds;
    if(heap.Read<int32_t>(record)<0 && heap.Read<int32_t>(ds+14*0xa8)<0)return;
    active.nextManual=now+std::chrono::milliseconds(16);
    if(manualTicks.load()==0)LOGI("PlayerMimic","animation component fallback begin step=%f",step);
    // Prevent the callsite probe from classifying our explicit tick as native.
    updateMimicSlots.store(0,std::memory_order_release);
    Call(rt,kUpdateComponent,dc,step);
    updateMimicSlots.store(ds,std::memory_order_release);
    ++manualTicks;
    if(manualTicks.load()==1)LOGI("PlayerMimic","animation component fallback completed");
}
void ReconcileTimeline(const Heap& heap,uintptr_t local,uintptr_t dc,uintptr_t ds,
                       size_t index,RemoteState& n,const NetState& v,int layer,
                       Clock::time_point now,Clock::time_point sampled){
    const int base=layer==0?113:118,idWord=layer==0?108:111;
    const int slot=v[idWord+1];
    auto& prev=n.phase[layer];
    // Never change a trigger clock or a track whose controller is not owned.
    if(hasInstance.load()||v[base]<0||v[idWord]<0||v[base+2]<=0||
       !(v[base+3]&1)||v[base+3]/2>=3||slot<0||slot>28||
       !n.layerLoop[layer]||n.layerSlot[layer]!=slot||
       n.clips[slot]<0||remoteWanted[index][slot].load()!=n.clips[slot]||
       heap.Read<int32_t>(ds+size_t(slot)*0xa8)!=n.clips[slot]){prev={};return;}
    const auto t=ReadTimeline(heap,dc,slot);
    if(t.id!=v[idWord]||!t.clock||t.state>=3||!t.loop||
       std::abs(v[base+1]/1000.f-t.duration)>.025f){prev={};return;}
    const float elapsed=std::chrono::duration<float>(now-sampled).count();
    // Drive rate recovery from the render/game frame, not packet arrivals.
    // The last valid remote rate can be reused across network jitter, but
    // stale samples must never accelerate a different or retired request.
    const float sourceRate=v[base+2]/1000.f;
    if(elapsed<0.f||elapsed>.60f||!std::isfinite(sourceRate)||sourceRate<=.05f||sourceRate>4.f){
        prev={};return;
    }
    const float dt=std::chrono::duration<float>(now-prev.at).count();
    const bool sameClock=prev.sourceToken==v[base+4]&&prev.trackToken==t.token;
    if(sameClock&&dt>=0.f&&dt<.008f)return;
    float measured=-1.f;
    if(sameClock&&dt>=.008f&&dt<=.12f){
        float delta=t.time-prev.time;
        if(delta<-.05f)delta+=t.duration;
        if(delta>=0.f)measured=delta/dt;
    }
    const unsigned slow=measured>=0.f&&measured<sourceRate*.8f?std::min(prev.slowSamples+1,3u):0;
    prev={v[base+4],t.token,t.time,slow,now};
    if(slow<2)return;
    // Replace only the measured missing progression. Do not chase absolute
    // network phase (ambiguous after wrap), restart clips or rewind clocks.
    // Bound the correction to a single frame of source playback.
    const float missing=std::max(0.f,(sourceRate-measured)*dt);
    const float next=std::min(t.time+std::min(missing,.05f),t.duration-.001f);
    if(next<=t.time)return;
    // Paired body tracks may refer to a single native clock.
    if(layer==1&&n.layerLoop[0]&&n.layerSlot[0]>=0&&
       ReadTimeline(heap,dc,n.layerSlot[0]).clock==t.clock)return;
    // Require independent pools and clocks, including other P2P actors.
    const auto aliases=[&](uintptr_t component){
        if(!component)return false;
        if(component==dc||heap.Read<uintptr_t>(component+0x10)==heap.Read<uintptr_t>(dc+0x10))return true;
        if(!Slots(heap,component))return false;
        for(int k=0;k<29;++k){const auto q=ReadTimeline(heap,component,k);if(q.clock&&q.clock==t.clock)return true;}
        return false;
    };
    if(aliases(Component(heap,local)))return;
    for(size_t other=0;other<kNetPeers;++other)
        if(other!=index&&aliases(remoteComponents[other].load()))return;
    Write(t.clock+0x14,next);prev.time=next;++netPhaseCorrections;
}
} // namespace
void ResetLocalHistory(LocalState& state,bool full){
    state.clips.clear();state.lastClip.fill(-1);
    if(full){state.lastEvents.fill({});state.lastReplay={};state.lastCommands.fill(std::nullopt);state.attackTrackId.fill(-1);state.attackTrackToken.fill(-1);}
}
void ReplayLocalAttacks(const Runtime& rt,const Heap& heap,uintptr_t local,uintptr_t entity,LocalState& state,Clock::time_point spawned,Clock::time_point now){
    ReplayAnimations(rt,heap,local,entity,state,false,now);
    EnsureAnimationUpdate(rt,heap,local,entity,state,spawned,now);
}
void TickLocalClips(const Runtime& rt,const Heap& heap,uintptr_t local,uintptr_t entity,LocalState& state,bool following,Clock::time_point now){
    if(now>=state.nextAnim){state.nextAnim=now+std::chrono::milliseconds(50);MirrorClips(rt,heap,local,entity,state,following,now);}
}
void SuspendRemote(size_t index){remoteLease[index]=0;remoteProtected[index]=0;remoteActionMask[index]=0;}
void DetachRemote(size_t index){death::ClearDeath(int(index));remoteLease[index]=0;remoteActionMask[index]=0;remoteProtected[index]=0;remoteSlots[index]=0;remoteComponents[index]=0;remoteTicks[index]=0;remoteLastTick[index]=0;}
RemoteState PreserveOnRetirement(const RemoteState& previous){RemoteState state;state.triggers=previous.triggers;return state;}
void StartRemote(size_t index,RemoteState& state,bool generationChanged){
    death::ClearDeath(int(index));
    if(generationChanged){state.triggers={};remoteTriggerIds[index].Clear();}
    state.clips.fill(-1);state.failedClip.fill(-1);state.clipRetry={};
}
void TickRemote(const Runtime& rt,const Heap& heap,uintptr_t local,uintptr_t entity,Clock::time_point spawned,size_t index,RemoteState& n,const NetState& snapshot,const NetHints& hints,Clock::time_point sampled,Clock::time_point now){
    if(!IsolatedAnimation(rt,heap,local,entity)){SuspendRemote(index);++netAnimUnavailable;return;}
    auto sc=Component(heap,local),dc=Component(heap,entity);
    auto ss=Slots(heap,sc),ds=Slots(heap,dc),dp=SlotPool(heap,ds);
    if(!ss||!ds||ss==ds||!dp||sc==dc){SuspendRemote(index);++netAnimUnavailable;return;}
    if(ds==updateMimicSlots.load()){SuspendRemote(index);++netAnimUnavailable;return;}
    for(size_t other=0;other<kNetPeers;++other)if(other!=index&&ds==remoteSlots[other].load()){SuspendRemote(index);++netAnimUnavailable;return;}
    if(remoteSlots[index].load()!=ds||remoteComponents[index].load()!=dc){
        remoteLease[index]=0;remoteProtected[index]=0;remoteActionMask[index]=0;remoteTicks[index]=0;remoteLastTick[index]=0;
        for(auto& wanted:remoteWanted[index])wanted=-1;
        remoteComponents[index]=dc;
        remoteSlots[index]=ds;
        n.clips.fill(-1);n.clipLoop={};n.loopWatch={};n.failedClip.fill(-1);n.clipRetry={};
        n.layerId.fill(-1);n.layerSlot.fill(-1);n.layerMissing={};n.layerLoop={};
        n.continuousRaw.fill(-1);n.continuousGrip.fill(-1);
        n.clockToken.fill(-1);n.tokenRetry={};n.phase={};
        n.failedTrigger.fill(-1);n.triggerRetry={};n.playingTriggers={};n.suspendedLoops={};
        n.stableSlots={};n.layerCandidate={};n.lastAnimSample={};n.nextAnim={};n.lastManualSourceTick=0;
    }
    // Only the frame thread writes to the independently owned native slots.
    const auto submitClip=[&](int id,int slot,int layer,bool pair,bool loop,Clock::time_point deadline=Clock::time_point{}){
        if(id>=0&&!Call<int>(rt,kAnimationKeyValid,dp,id)){++netAnimRejected;return false;}
        // Identical live request: do not re-call native Play. 97388 dirties
        // blend/time and is the main source of stutter on bools.
        if(hybrid_animation::ReuseNativeRequest(loop,deadline!=Clock::time_point{})&&
           id>=0&&slot>=0&&slot<=28&&n.clips[slot]==id&&n.clipLoop[slot]==loop){
            const auto record=ds+size_t(slot)*0xa8;
            if(heap.Read<int32_t>(record)==id&&SlotLoops(heap,ds,slot)==loop){
                const auto track=ReadTimeline(heap,dc,slot);
                const bool live=track.id>=0&&track.state>=0&&track.state<3&&track.loop==loop;
                const bool pending=heap.Read<uint8_t>(record+0xa1)!=0;
                if(live||pending){
                    remoteWanted[index][slot]=id;
                    if(deadline!=Clock::time_point{})n.playingTriggers[slot]={id,id,deadline};
                    else if(!loop)n.playingTriggers[slot]={};
                    return true;
                }
            }
        }
        uintptr_t wrapper=0;
        const auto vt=heap.Read<uintptr_t>(dc);
        if(InRange(rt.main.base(),rt.main.size(),vt,0x48))
            memcpy(&wrapper,reinterpret_cast<const void*>(vt+0x40),8);
        struct Guard{bool old=networkPlay;Guard(){networkPlay=true;}~Guard(){networkPlay=old;}} guard;
        auto command=[&](int s){
            return id>=0&&wrapper==rt.main.Addr(kComponentPlay)?
                Call<uint64_t>(rt,kComponentPlay,dc,id,s,int(loop),0,0.1f):
                Call<uint64_t>(rt,kNativePlay,ds,id,s,int(loop),0,0.1f,0.f);
        };
        const auto recordSlot=[&](int s){
            n.clips[s]=id;n.clipLoop[s]=loop;n.loopWatch[s].Reset();remoteWanted[index][s]=id;
            n.playingTriggers[s]=deadline==Clock::time_point{}?RemoteState::PlayingTrigger{}:RemoteState::PlayingTrigger{id,id,deadline};
        };
        auto handle=command(slot);
        if(uint32_t(handle>>32)>28||int32_t(handle)!=id){++netAnimRejected;return false;}
        recordSlot(slot);
        if(layer>=0){
            const auto ctl=Controller(heap,entity);
            if(ctl&&heap.Read<uintptr_t>(ctl+8)==dc)Write(ctl+(layer==0?0x78:0x70),handle);
        }
        if(pair&&slot==0){
            auto paired=command(14);
            if(uint32_t(paired>>32)<=28&&int32_t(paired)==id){
                recordSlot(14);
                if(layer==0){
                    const auto ctl=Controller(heap,entity);
                    if(ctl&&heap.Read<uintptr_t>(ctl+8)==dc)Write(ctl+0x70,paired);
                }
            }
        }
        return true;
    };
    const auto actionActive=[&](int slot){
        if(slot<0||slot>28)return false;
        const auto& action=n.playingTriggers[slot];
        if(action.id<0)return false;
        const auto record=ds+size_t(slot)*0xa8;
        const auto track=ReadTimeline(heap,dc,slot);
        // The native clock may resolve late; do not mistake an absent
        // timeline for an ended action. Limit stalled/looping actions.
        const bool resolved=track.id==action.id;
        const bool overdue=now>=action.deadline+std::chrono::milliseconds(500);
        return !overdue&&network_animation::ActionOwnsSlot(true,
            heap.Read<int32_t>(record)==action.requested,
            heap.Read<uint8_t>(record+0xa1)!=0,resolved,
            resolved&&track.state>=3,resolved&&track.loop,now<action.deadline);
    };
    uint32_t actionMask=0;
    const auto refreshActions=[&](){
        actionMask=0;
        for(int s=0;s<29;++s)if(actionActive(s))actionMask|=network_animation::SlotBit(s);
        for(int l=0;l<2;++l){
            const int s=n.layerSlot[l];
            const bool paired=l==0&&s==0&&actionActive(14)&&
                n.playingTriggers[14].id==n.layerId[0];
            if(actionActive(s)||paired)actionMask|=n.suspendedLoops[l];
            else n.suspendedLoops[l]=0;
        }
        remoteActionMask[index]=actionMask;
    };
    const auto age=std::chrono::duration_cast<std::chrono::milliseconds>(now-sampled).count();
    const bool validSample=network_animation::PlaybackSampleUsable(age);
    const bool newSnapshot=sampled!=n.lastAnimSample;
    const uint32_t previousMask=remoteActionMask[index].load();
    if(!validSample){SuspendRemote(index);return;}
    // Refresh action ownership on the frame thread even without packets.
    refreshActions();
    const bool released=(previousMask&~actionMask)!=0;
    const bool freshAction=network_animation::ActionSampleUsable(age);
    // Retry a fresh unconsumed event (e.g. temporary resource refusal),
    // even if its snapshot is unchanged. The ledger prevents duplicates.
    bool pendingAction=false;
    for(int l=0;l<2;++l){
        const int b=l==0?113:118,iw=l==0?108:111;
        pendingAction|=freshAction&&snapshot[iw]>=0&&snapshot[b]>=0&&snapshot[b+3]>=0&&
            !(snapshot[b+3]&1)&&snapshot[b+3]/2<3&&snapshot[b]<snapshot[b+1]-35&&
            snapshot[b+4]>=0&&!n.triggers[l].Seen(snapshot[b+4]);
    }
    // Restore the lease after a transient component suspension only while
    // the same accepted snapshot is still valid; expire on disconnect.
    remoteLease[index]=TickStamp()+network_animation::PlaybackLeaseRemaining(age);
    // Trigger finished: restore bools immediately, do not wait the 35 ms gate.
    if(released)n.nextAnim={};
    if((pendingAction||network_animation::ReprocessContinuous(newSnapshot,previousMask,actionMask))&&
       (released||now>=n.nextAnim)){
        n.nextAnim=now+std::chrono::milliseconds(released?15:45);n.lastAnimSample=sampled;
        NetState v=snapshot;
        if(newSnapshot)++netAnimSamples;
        if(!freshAction){
            if(newSnapshot)++netAnimFallbackSamples;
            // Only affirmative repeat evidence survives a delayed snapshot.
            // Old attack/interaction clips must never restart via raw slots.
            for(int slot=0;slot<29;++slot)
                if(!network_animation::ExplicitSlotRepeat(hints[0],slot))v[8+slot]=-1;
            for(int l=0;l<2;++l){
                const int iw=l==0?108:111,base=l==0?113:118,slot=v[iw+1];
                const bool loop=(v[base]>=0&&(v[base+3]&1)!=0)||
                    (slot>=0&&slot<=28&&network_animation::RepeatLayer(
                        v[iw],snapshot[8+slot],v[68],slot,hints[0],l==0));
                if(!loop){v[iw]=v[iw+1]=-1;std::fill_n(v.begin()+base,5,-1);}
            }
        }
        const auto requestLoops=[&](int id,int slot){
            // The behavior/locomotion fallback is persistent, even when
            // the clip clock or asset metadata is temporarily unavailable.
            if(network_animation::LocomotionRepeat(id,slot,v[68]))return true;
            if(hints[0]>=0&&v[8+slot]==id)
                return network_animation::ExplicitSlotRepeat(hints[0],slot);
            for(int l=0;l<2;++l)
                if(n.layerLoop[l]&&n.layerId[l]==id&&n.layerSlot[l]==slot)return true;
            return AssetLoops(rt,heap,heap.Read<uintptr_t>(dc+0x10),id);
        };
        // Learn both resolved and requested IDs before any fallback executes.
        // A pending/requested ID can differ from the resolved clip ID.
        auto& triggerIds=remoteTriggerIds[index];
        const auto isTrigger=[&](int base){
            if(v[base]<0||(v[base+3]&1))return false;
            const int iw=base==113?108:111,slot=v[iw+1];
            if(slot<0||slot>28||v[iw]<0)return false;
            // Only override inconsistent clock metadata when the lower
            // layer is explicitly the currently requested locomotion.
            if(!hybrid_animation::CriticalClip(v[iw])&&
               network_animation::RepeatLayer(v[iw],v[8+slot],v[68],slot,hints[0],base==113))return false;
            return true;
        };
        for(int l=0;l<2;++l){
            const int iw=l==0?108:111,base=l==0?113:118,other=l==0?111:108,otherBase=l==0?118:113;
            if(!isTrigger(base))continue;
            triggerIds.Remember(v[iw]);
            const int requested=v[8+v[iw+1]];
            const int persistent=v[otherBase]>=0&&!isTrigger(otherBase)?v[other]:-1;
            if(requested!=v[68]&&requested!=persistent)triggerIds.Remember(requested);
        }
        std::array<bool,29> reserved{};reserved[0]=true;
        const bool sourceBodyPair=v[8]>=0&&v[8]==v[22]&&
            (hints[0]<0||((hints[0]^(hints[0]>>14))&1)==0);
        const bool sharedTrigger=sourceBodyPair&&isTrigger(113)&&isTrigger(118)&&v[109]==0&&v[112]==14&&v[108]==v[111];
        const bool splitUpperTrigger=!sharedTrigger&&isTrigger(118)&&v[112]==14&&v[121]/2<3;
        const bool upperEnded=isTrigger(118)&&v[121]/2>=3;
        const bool independentUpper=v[112]==14&&v[111]>=0&&!sharedTrigger&&!upperEnded&&
            (!sourceBodyPair||v[111]!=v[108]||isTrigger(118)!=isTrigger(113));
        // Additional raw-slot evidence is used ONLY by continuous playback.
        const bool independentContinuousUpper=independentUpper||
            network_animation::IndependentUpperRepeat(v[8],v[22],hints[0]);
        unsigned budget=6;
        const auto releaseLoop=[&](int slot){
            const int id=n.clips[slot];
            const auto record=ds+size_t(slot)*0xa8;
            if(!budget||id<0||!n.clipLoop[slot]||remoteWanted[index][slot].load()!=id||
               heap.Read<int32_t>(record)!=id||!SlotLoops(heap,ds,slot))return false;
            --budget;
            const bool stopped=submitClip(-1,slot,-1,false,false)||heap.Read<int32_t>(record)!=id;
            if(stopped){
                n.clips[slot]=-1;n.clipLoop[slot]=false;
                remoteWanted[index][slot]=-1;n.stableSlots[slot]={};
            }
            return stopped;
        };
        refreshActions();
        for(int l=0;l<2;++l){
            const int iw=l==0?108:111,base=l==0?113:118;
            int id=v[iw],slot=v[iw+1];
            const bool timed=id>=0&&slot>=0&&slot<=28&&v[base]>=0;
            if(!freshAction&&l==1&&id<0&&!network_animation::IndependentUpperRepeat(v[8],v[22],hints[0])){
                const int old=n.layerSlot[l];if(old>=0&&old<=28)reserved[old]=true;
                continue; // a filtered stale action is not an explicit pose release
            }
            const bool sourceTrigger=isTrigger(base);
            const bool ending=timed&&sourceTrigger&&v[base+3]/2>=3;
            bool loop=timed&&!sourceTrigger;
            auto& ledger=n.triggers[l];
            const int previousSlot=n.layerSlot[l];
            const bool previousLoop=n.layerLoop[l];
            const int previousId=n.layerId[l];
            const bool oldPair=l==0&&previousSlot==0&&previousLoop&&
                n.clips[0]>=0&&n.clips[14]==n.clips[0]&&n.clipLoop[14];
            const bool newAction=sourceTrigger&&!ending&&v[base]<v[base+1]-35&&!ledger.Seen(v[base+4]);
            // Same-layer bools wait for actual destination completion. A
            // new genuine trigger token may still replace the previous action.
            const bool ownAction=actionActive(previousSlot)||(l==0&&previousSlot==0&&
                actionActive(14)&&n.playingTriggers[14].id==previousId);
            if(!newAction&&(ownAction||(!sourceTrigger&&network_animation::LoopBlocked(actionMask,slot)))){
                if(previousSlot>=0)reserved[previousSlot]=true;
                if(slot>=0&&slot<=28)reserved[slot]=true;
                continue;
            }
            const bool actionOwns=sourceTrigger&&ReplayTrigger(heap,index,n,v,entity,dc,ds,now,l,id,slot,base,
                ending,sourceBodyPair,sharedTrigger,splitUpperTrigger,independentUpper,
                ledger,triggerIds,reserved,budget,submitClip);
            if(newAction&&ledger.Seen(v[base+4])&&n.layerSlot[l]==slot&&!n.layerLoop[l]&&actionActive(slot)){
                // A changed layer can leave its old bool running on a
                // different native slot. Retire it only if we still own it.
                if(network_animation::RetireOldLoop(previousSlot,slot,n.layerSlot[1-l],previousLoop)){
                    n.suspendedLoops[l]|=network_animation::SlotBit(previousSlot);
                    releaseLoop(previousSlot);
                }
                // Remove an obsolete mirrored upper bool, but preserve an
                // explicitly independent source pose or independent action.
                const bool genuineUpper=independentUpper&&v[111]>=0&&
                    (isTrigger(118)||v[111]!=previousId)&&
                    (v[22]!=n.continuousRaw[0]||isTrigger(118));
                if(oldPair&&!genuineUpper&&!splitUpperTrigger&&slot!=14&&
                   n.clipLoop[14]&&!actionActive(14)){
                    n.suspendedLoops[l]|=network_animation::SlotBit(14);
                    releaseLoop(14);
                    if(n.layerSlot[1]==14&&n.layerLoop[1]){
                        n.layerId[1]=n.layerSlot[1]=-1;n.layerLoop[1]=false;
                        n.layerCandidate[1]={};n.layerMissing[1]={};n.tokenRetry[1]={};
                    }
                }
                refreshActions();
            }
            // A finished upper action may still have a resolved handle while
            // the sender already requests a distinct persistent upper pose.
            // Only explicit repeat evidence can replace it in this sample.
            const bool upperReplacement=l==1&&ending&&slot==14&&
                network_animation::IndependentUpperRepeat(v[8],v[22],hints[0])&&
                v[22]!=id&&slot!=n.layerSlot[0]&&!sourceBodyPair;
            if(actionOwns&&!upperReplacement)continue;
            if(upperReplacement&&network_animation::LoopBlocked(actionMask,slot))continue;
            if(upperReplacement){
                reserved[slot]=false;
                ReplayContinuous(rt,heap,index,n,v,hints,entity,dc,ds,dp,now,l,v[22],slot,iw,
                    false,false,false,true,false,true,false,
                    triggerIds,reserved,budget,actionMask,requestLoops,releaseLoop,submitClip);
            }else ReplayContinuous(rt,heap,index,n,v,hints,entity,dc,ds,dp,now,l,id,slot,iw,
                timed,ending,sourceTrigger,loop,sourceBodyPair,independentContinuousUpper,splitUpperTrigger,
                triggerIds,reserved,budget,actionMask,requestLoops,releaseLoop,submitClip);
        }
        // A suspension is retried only if a previously owned repeat survived
        // the native stop; never spend budget restarting an active action.
        const uint32_t suspended=n.suspendedLoops[0]|n.suspendedLoops[1];
        for(int slot=0;slot<29;++slot)if(network_animation::LoopBlocked(suspended,slot)&&
            n.clipLoop[slot]&&!actionActive(slot))releaseLoop(slot);
        // Slot 0/14 and resolved body layers have exactly one writer.
        // Auxiliary one-shots are edge-triggered. Continuous slots are
        // monitored against the native track, not just the cached ID.
        for(int slot=0;slot<29;++slot){
            if(reserved[slot]||network_animation::LoopBlocked(actionMask,slot)){n.stableSlots[slot]={};continue;}
            // A still-running one-shot owns its slot until it ends or the
            // authoritative body controller replaces it.
            const auto& action=n.playingTriggers[slot];
            if(action.id>=0&&heap.Read<int32_t>(ds+size_t(slot)*0xa8)==action.requested)continue;
            const int id=v[8+slot];
            const bool stable=n.stableSlots[slot].Observe(id);
            if(!stable||!budget)continue;
            if(id<0){
                if(!network_animation::CanRetireFromAbsence(freshAction,true))continue;
                n.loopWatch[slot].Reset();
                // Stable absence releases an owned repeating slot. Native
                // one-shots can finish without receiving a stop command.
                if(n.clipLoop[slot]&&remoteWanted[index][slot].load()==n.clips[slot]&&
                   heap.Read<int32_t>(ds+size_t(slot)*0xa8)==n.clips[slot]&&SlotLoops(heap,ds,slot)&&
                   !releaseLoop(slot))continue;
                remoteWanted[index][slot]=-1;n.clips[slot]=-1;n.clipLoop[slot]=false;continue;
            }
            const bool loop=requestLoops(id,slot);
            if(!loop&&triggerIds.Contains(id)){n.stableSlots[slot]={};continue;}
            const bool same=id==n.clips[slot]&&n.clipLoop[slot]==loop;
            if(same&&!loop)continue; // never replay a one-shot just because it ended
            if(now<n.clipRetry[slot]&&(same||n.failedClip[slot]==id))continue;
            const auto current=ReadTimeline(heap,dc,slot);
            const auto record=ds+size_t(slot)*0xa8;
            const bool matches=heap.Read<int32_t>(record)==id&&SlotLoops(heap,ds,slot)==loop;
            int resolved=-1;
            for(int l=0;l<2;++l){
                const int iw=l==0?108:111;
                if(v[iw+1]==slot&&v[8+slot]==id)resolved=v[iw];
            }
            const bool live=loop?network_animation::ConfirmedRepeatTrack(id,resolved,current.id,matches,current.loop,current.state>=0&&current.state<3):
                current.id==id&&current.state>=0&&current.state<3&&!current.loop;
            if(live){
                // Live and matching: network already owns it. Do not re-issue.
                n.loopWatch[slot].Reset();n.clips[slot]=id;n.clipLoop[slot]=loop;remoteWanted[index][slot]=id;
                continue;
            }
            if(loop&&same&&!n.loopWatch[slot].Observe(id,false,matches&&
                (heap.Read<uint8_t>(record+0xa1)||current.id<0),TickStamp()))continue;
            // One-shots are edge-triggered only from the timed layer path.
            // Never restart them from raw slot polling.
            if(!loop){n.stableSlots[slot]={};continue;}
            if(!freshAction&&!loop)continue;
            --budget;
            if(submitClip(id,slot,-1,false,loop)){++netAnimSlotChanges;if(same&&loop)++netLoopRecoveries;}
            else n.failedClip[slot]=id;
            n.clipRetry[slot]=now+std::chrono::milliseconds(750);
        }
        uint32_t protectedMask=0;
        for(int l=0;l<2;++l){
            const int slot=n.layerSlot[l];
            if(slot>=0&&slot<=28&&n.layerId[l]>=0&&remoteWanted[index][slot].load()>=0)
                protectedMask|=1u<<slot;
        }
        if(sourceBodyPair&&reserved[14]&&!independentContinuousUpper&&!splitUpperTrigger&&
           n.layerSlot[0]==0&&remoteWanted[index][14].load()==n.layerId[0])
            protectedMask|=1u<<14;
        // Explicitly owned auxiliary repeats and a confirmed paired base
        // layer also need protection from native competing requests.
        for(int slot=0;slot<29;++slot)
            if(n.clipLoop[slot]&&remoteWanted[index][slot].load()==n.clips[slot]&&n.clips[slot]>=0&&
               v[8+slot]==n.clips[slot]&&network_animation::ExplicitSlotRepeat(hints[0],slot)&&
               !network_animation::LoopBlocked(actionMask,slot))protectedMask|=1u<<slot;
        remoteProtected[index]=protectedMask;
    }
    // Handoff after arbitration: retire an obsolete pose only after a
    // different base handle is backed by a live native track.
    unsigned releaseBudget=2;
    for(int slot=0;slot<29;++slot){
        const auto trigger=n.playingTriggers[slot];
        if(trigger.id<0)continue;
        const auto record=ds+size_t(slot)*0xa8;
        const int request=heap.Read<int32_t>(record);
        const bool cached=n.clips[slot]==trigger.requested&&!n.clipLoop[slot];
        const int wanted=remoteWanted[index][slot].load();
        // Never clear a new request, a live repeat, or another owner's slot.
        const bool owned=cached&&(wanted==trigger.requested||wanted<0);
        const auto track=ReadTimeline(heap,dc,slot);
        const bool pending=heap.Read<uint8_t>(record+0xa1)!=0;
        const auto decision=network_animation::TriggerRelease(owned,request==trigger.requested,
            pending,track.id==trigger.id,track.state,track.loop,now>=trigger.deadline);
        if(decision==network_animation::TriggerReleaseDecision::Keep)continue;
        if(decision==network_animation::TriggerReleaseDecision::Stop){
            if(!releaseBudget||now<trigger.nextRelease)continue;
            const auto ctl=Controller(heap,entity);
            if(!ctl||heap.Read<uintptr_t>(ctl+8)!=dc)continue;
            const auto lower=heap.Read<std::array<uint32_t,2>>(ctl+0x78);
            const auto upper=heap.Read<std::array<uint32_t,2>>(ctl+0x70);
            const bool boundLower=lower[1]==uint32_t(slot);
            const bool boundUpper=upper[1]==uint32_t(slot);
            bool replacementLive=false;
            if(lower[1]<=28&&!boundLower&&heap.Read<uint32_t>(ds+size_t(lower[1])*0xa8)==lower[0]){
                const auto next=ReadTimeline(heap,dc,int(lower[1]));
                replacementLive=next.id>=0&&next.state>=0&&next.state<3&&
                    !heap.Read<uint8_t>(ds+size_t(lower[1])*0xa8+0xa1);
            }
            const int partner=slot==0?14:slot==14?0:-1;
            const bool partnerActive=partner>=0&&n.playingTriggers[partner].id==trigger.id&&
                n.playingTriggers[partner].deadline==trigger.deadline&&actionActive(partner);
            // A stale logical upper binding is not a live source action.
            // Retire it only on affirmative, fresh source evidence; preserve
            // uncertain, independent or still-playing upper layers.
            const bool sourceUpperEnded=snapshot[118]>=0&&!(snapshot[121]&1)&&snapshot[121]/2>=3;
            const bool sourceUpperAbsent=snapshot[111]<0&&snapshot[22]<0;
            const bool sourceIndependentRepeat=network_animation::IndependentUpperRepeat(snapshot[8],snapshot[22],hints[0]);
            const bool obsoleteUpper=freshAction&&!sourceIndependentRepeat&&(sourceUpperEnded||sourceUpperAbsent);
            const bool upperOwned=n.layerSlot[1]==slot&&!obsoleteUpper;
            if(!hybrid_animation::CanReleasePose(boundLower,boundUpper,upperOwned,replacementLive,partnerActive)){
                ++netTriggerHandoffDeferred;continue;
            }
            --releaseBudget;
            n.playingTriggers[slot].nextRelease=now+std::chrono::milliseconds(500);
            if(!submitClip(-1,slot,-1,false,false)&&heap.Read<int32_t>(record)==trigger.requested){
                ++netTriggerReleaseRetries;continue;
            }
            if(track.loop)++netTriggerLoopsStopped;else ++netTriggerPosesReleased;
            if(obsoleteUpper&&n.layerSlot[1]==slot&&!n.layerLoop[1]){
                n.layerId[1]=n.layerSlot[1]=-1;n.layerCandidate[1]={};n.layerMissing[1]={};n.tokenRetry[1]={};
            }
        }
        // Clear only the retired action's claim, not an independently
        // replaced clip. Leave the source token ledger intact.
        if(owned){
            if(remoteWanted[index][slot].load()==trigger.requested){
                remoteWanted[index][slot]=-1;
                remoteProtected[index].fetch_and(~network_animation::SlotBit(slot));
            }else if(remoteWanted[index][slot].load()<0){
                remoteProtected[index].fetch_and(~network_animation::SlotBit(slot));
            }
            n.clips[slot]=-1;n.clipLoop[slot]=false;n.loopWatch[slot].Reset();
        }else if(n.clips[slot]<0&&remoteWanted[index][slot].load()<0){
            remoteProtected[index].fetch_and(~network_animation::SlotBit(slot));
        }
        n.playingTriggers[slot]={};++netTriggerClaimsReleased;
    }
    refreshActions();
    // Evaluate the owned repeating clocks each frame, independently of the
    // network arbitration gate. Triggers keep their native timeline untouched.
    for(int l=0;l<2;++l){
        if(network_animation::LoopBlocked(actionMask,n.layerSlot[l]))n.phase[l]={};
        else ReconcileTimeline(heap,local,dc,ds,index,n,snapshot,l,now,sampled);
    }
    const auto stamp=TickStamp(),lastTick=remoteLastTick[index].load();
    const auto sourceTick=localTicks.load();
    if(!updateHook.load()||now-spawned<std::chrono::milliseconds(500)||
       !network_animation::NeedsManualTick(stamp,lastTick,localTickIntervalMs.load(),
                                         sourceTick,n.lastManualSourceTick))return;
    auto vt=heap.Read<uintptr_t>(dc);
    if(!heap.Contains(dc,0x1a0)||!InRange(rt.main.base(),rt.main.size(),vt,0x100))return;
    uintptr_t update=0,play=0;memcpy(&update,reinterpret_cast<const void*>(vt+0xf8),8);memcpy(&play,reinterpret_cast<const void*>(vt+0x40),8);
    if(update!=rt.main.Addr(kUpdateComponent)||play!=rt.main.Addr(kComponentPlay))return;
    auto pool=heap.Read<uintptr_t>(dc+0x10),mgr=heap.Read<uintptr_t>(ds+0x1310);
    if(!heap.Contains(pool,0xb4)||pool==heap.Read<uintptr_t>(sc+0x10)||!heap.Contains(mgr,0x38)||
        mgr==heap.Read<uintptr_t>(ss+0x1310)||!heap.Contains(heap.Read<uintptr_t>(pool+0x18),8)||
        !heap.Contains(heap.Read<uintptr_t>(pool+0x20),0x48))return;
    auto lt=lastLocalTick.load();float step=nativeStep.load();
    if(lt<=0||stamp-lt>100||!std::isfinite(step)||step<=0||step>2.f)return;
    n.lastManualSourceTick=sourceTick;
    remoteManual=true;Call(rt,kUpdateComponent,dc,step);remoteManual=false;++netManualUpdates;
}
} // namespace dsr::player_mimic::animation
