#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace dsr::network_animation {
// Transport accepts snapshots for 1200 ms; animation must still recover
// persistent states on the 500 ms health-channel fallback. Never use this
// extended window to start an old one-shot.
constexpr bool PlaybackSampleUsable(int64_t ageMs){return ageMs>=0&&ageMs<=1200;}
constexpr bool ActionSampleUsable(int64_t ageMs){return ageMs>=0&&ageMs<=300;}
constexpr bool ExplicitSlotRepeat(int mask,int slot){return mask>=0&&slot>=0&&slot<=28&&(static_cast<uint32_t>(mask)&(1u<<slot));}
// Locomotion is a persistent behavior even if the transient raw-slot
// repeat bit is cleared while the engine rebuilds its clip.
constexpr bool LocomotionRepeat(int id,int slot,int locomotion){
    return id>=0&&slot==0&&id==locomotion;
}
constexpr bool RecoverPersistentLoop(bool live,bool pendingOrAllocated,int64_t missingMs){
    // Require a longer confirmed absence before re-submitting a bool.
    // Brief native timeline gaps and track recycling must not restart loops.
    return !live&&missingMs>= (pendingOrAllocated?1100:700);
}
// The lease ends with the accepted snapshot, not an arbitrary 400 ms
// interval shorter than the reliable 500 ms fallback channel.
constexpr int64_t PlaybackLeaseRemaining(int64_t ageMs){
    return PlaybackSampleUsable(ageMs)?1200-ageMs:0;
}
constexpr bool RepeatLayer(int id,int raw,int locomotion,int slot,int mask,bool lower){
    if(id<0||slot<0||slot>28)return false;
    return (lower&&LocomotionRepeat(id,slot,locomotion)&&
            (raw<0||raw==id))||
           (ExplicitSlotRepeat(mask,slot)&&raw>=0&&
            (id==raw||(lower&&slot==0&&raw==locomotion)));
}
constexpr bool CanRetireFromAbsence(bool fresh,bool absent){return fresh&&absent;}
// Retries are driven by destination track state, never by cached key alone.
struct LoopWatch {
    int key=-1;
    int64_t since=-1;
    bool Observe(int id,bool live,bool pending,int64_t now){
        if(id!=key||live||now<since){key=id;since=-1;}
        if(live||id<0)return false;
        if(since<0)since=now;
        return RecoverPersistentLoop(false,pending,now-since);
    }
    void Reset(){key=-1;since=-1;}
};
// A different resolved clip is acceptable only when its identity is
// corroborated by the source layer and the destination request.
constexpr bool ConfirmedRepeatTrack(int expected,int resolved,int actual,bool requestMatches,bool repeating,bool active){
    return expected>=0&&actual>=0&&requestMatches&&repeating&&active&&
        (actual==expected||(resolved>=0&&actual==resolved));
}
constexpr bool ReprocessContinuous(bool newSnapshot,uint32_t previousMask,uint32_t currentMask){
    return newSnapshot||(previousMask&~currentMask)!=0;
}
struct StableSlot {
    int candidate=-2,observations=0;
    bool Observe(int id){
        if(candidate!=id){candidate=id;observations=1;}
        else observations=std::min(3,observations+1);
        return observations>=(id<0?3:2);
    }
};
// The requested native key stays stable across resolved locomotion variants.
// Apply this only after the caller has positively classified a persistent state.
constexpr int PersistentKey(int resolved,int requested,bool repeatRequested){
    return repeatRequested&&requested>=0?requested:resolved;
}
constexpr bool PersistentTrackMatches(int expected,int requested,int resolved,int actual,bool ownsRequest,bool clockAvailable){
    return actual>=0&&(actual==expected||(ownsRequest&&requested==expected&&
        (actual==resolved||!clockAvailable)));
}
// The upper body can own a repeating pose independently of locomotion.
constexpr bool IndependentUpperRepeat(int lowerRequest,int upperRequest,int repeatMask){
    return upperRequest>=0&&upperRequest!=lowerRequest&&repeatMask>=0&&
        (static_cast<unsigned>(repeatMask)&(1u<<14))!=0;
}
constexpr bool PreferResolvedGripClip(int grip,int resolved,int requested,bool timed,bool loop){
    return (grip==2||grip==3)&&timed&&loop&&resolved>=0&&resolved!=requested;
}
// Grace follows the actual local native cadence rather than waiting 250ms
// after a single remote tick. Never request two manual updates for one tick.
constexpr int NativeTickGraceMs(int intervalMs){
    return std::clamp(intervalMs*3,50,200);
}
constexpr bool NeedsManualTick(int64_t now,int64_t lastRemote,int intervalMs,
                               uint64_t localTick,uint64_t lastManualTick){
    return localTick!=0&&localTick!=lastManualTick&&
           (lastRemote<=0||now-lastRemote>=NativeTickGraceMs(intervalMs));
}
// Protect only confirmed, currently owned base-layer requests; never
// infer ownership from a historical trigger ID or an unverified track.
constexpr bool ProtectLiveRequest(bool owned,bool sameRequest,bool pending,bool live){
    return owned&&sameRequest&&(pending||live);
}
// A timed non-loop is an action unless an explicit repeat request for the
// very same clip (or known lower locomotion) proves otherwise.
constexpr bool ExplicitRepeat(int id,int raw,int locomotion,int slot,int mask,bool lower){
    return slot>=0&&slot<=28&&raw>=0&&mask>=0&&
        (static_cast<unsigned>(mask)&(1u<<slot))&&
        (id==raw||(lower&&locomotion>=0&&(id==locomotion||raw==locomotion)));
}
constexpr bool PairBodySlots(bool sourcePair,bool upperIndependent,bool upperTrigger){
    return sourcePair&&!upperIndependent&&!upperTrigger;
}
// A one-shot owns its native request across snapshots, not just while the
// sender still advertises the action. Unresolved tracks get a bounded grace.
constexpr bool ActionOwnsSlot(bool tracked,bool requestMatches,bool pending,
                              bool resolved,bool finished,bool repeating,bool beforeDeadline){
    if(!tracked||!requestMatches)return false;
    if(pending||!resolved)return beforeDeadline;
    if(finished)return false;
    return !repeating||beforeDeadline;
}
constexpr uint32_t SlotBit(int slot){return slot>=0&&slot<=28?1u<<slot:0u;}
constexpr bool LoopBlocked(uint32_t actionMask,int slot){return (actionMask&SlotBit(slot))!=0;}
constexpr bool RetireOldLoop(int oldSlot,int newSlot,int otherSlot,bool oldLoop){
    return oldLoop&&oldSlot>=0&&oldSlot<=28&&oldSlot!=newSlot&&oldSlot!=otherSlot;
}
// Only advance a verified repeating clip that is demonstrably running slow.
// Do not rewind, wrap, jump triggers, or correct a harmless fixed phase offset.
inline float SlowLoopAdvance(float time,float duration,float error,float remoteRate,float sourceRate){
    if(!std::isfinite(time)||!std::isfinite(duration)||!std::isfinite(error)||
       !std::isfinite(remoteRate)||!std::isfinite(sourceRate)||sourceRate<=.05f||
       remoteRate<0.f||remoteRate>=sourceRate*.8f||error<.09f||
       error>.35f||time>=duration-.03f)return time;
    return std::min(time+std::min(error*.15f,.018f),duration-.02f);
}
// A stale track index is not proof of an allocated native track.
constexpr bool UnresolvedTrackMayBeLive(bool loop,bool keyInRange,bool verifiedTrack){
    return keyInRange&&(!loop||verifiedTrack);
}
}
