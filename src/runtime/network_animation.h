#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
namespace dsr::network_animation {
// Native allocation keys are not reliable playback instance identities.
// A loop crossing its boundary or a recycled track must not restart a clip.
struct InstanceId {
    void ResetTracks() { actionId_=-1; loopId_=-1; }
    int Observe(int id,int slot,int raw,int state,float time,bool loop){
        if(loop){
            if(id!=loopId_){loopId_=id;loopToken_=NextToken();}
            return loopToken_;
        }
        const bool restart=state<3&&(actionState_>=3||(slot==actionSlot_&&raw!=actionRaw_))&&
            actionTime_-time>=.10f&&time<=.20f;
        const bool newAction=id!=actionId_||restart;
        if(newAction)actionToken_=NextToken();
        if(newAction||slot==actionSlot_||time>=actionTime_){
            actionId_=id;actionSlot_=slot;actionRaw_=raw;actionState_=state;
            actionTime_=newAction?time:std::max(actionTime_,time);
        }
        return actionToken_;
    }
private:
    int NextToken() { return sequence_=sequence_==0x7fffffff?1:sequence_+1; }
    int sequence_=0,loopId_=-1,loopToken_=0;
    int actionId_=-1,actionSlot_=-1,actionToken_=0,actionRaw_=-1,actionState_=-1;
    float actionTime_=0;
};
// Tokens increase within a source layer, including across actor replacements.
// Keep a watermark so an older action never becomes playable after eviction.
struct TriggerLedger {
    int consumed=-1;
    bool Seen(int token) const {
        if(consumed<0)return false;
        if(token==consumed)return true;
        constexpr int halfRange=0x3fffffff;
        return token<consumed ? consumed-token<=halfRange : token-consumed>halfRange;
    }
    void Consume(int token) {
        if(token>=0&&!Seen(token))consumed=token;
    }
};
// Shared with the native play hooks. Only the frame thread updates the IDs.
// Store id+1 so zero-initialization also works for native animation ID 0.
class TriggerIds {
public:
    bool Contains(int id) const {
        if(id<0||id>0xffffff)return false;
        for(const auto& entry:entries_)
            if(entry.load(std::memory_order_relaxed)==id+1)return true;
        return false;
    }
    void Remember(int id) {
        if(id>=0&&id<=0xffffff&&!Contains(id))entries_[cursor_++%entries_.size()].store(id+1,std::memory_order_relaxed);
    }
    void Clear() {
        for(auto& entry:entries_)entry.store(0,std::memory_order_relaxed);
        cursor_=0;
    }
private:
    std::array<std::atomic<int>,64> entries_{};
    unsigned cursor_=0;
};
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
// No artificial loop wrap and no non-loop rewind. Native playback owns endings.
inline float PhaseStep(float time,float duration,float error,bool loop,bool initial){
    if(duration<=.001f||!std::isfinite(error)||std::abs(error)<.045f)return time;
    const float correction=initial&&error>0.f?std::min(error,.18f):
        std::clamp(error*.18f,loop?-.006f:0.f,.012f);
    if(time>=duration-.02f)return time;
    return std::clamp(time+correction,0.f,duration-.001f);
}
}
