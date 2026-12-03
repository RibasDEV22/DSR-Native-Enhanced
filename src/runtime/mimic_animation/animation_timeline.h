#pragma once
#include <algorithm>
#include <cmath>
#include "runtime/hybrid_animation/action_handoff.h"
namespace dsr::network_animation {
// Native allocation keys are not reliable playback instance identities.
// A loop crossing its boundary or a recycled track must not restart a clip.
struct InstanceId {
    void ResetTracks() { actionId_=-1; loopId_=-1; leftAction_=false; }
    int Observe(int id,int slot,int raw,int state,float time,bool loop){
        if(loop){
            leftAction_=true;
            if(id!=loopId_){loopId_=id;loopToken_=NextToken();}
            return loopToken_;
        }
        const bool restart=dsr::player_mimic::hybrid_animation::ActionRestart(state>=0&&state<3,
            actionState_>=3,slot==actionSlot_&&raw!=actionRaw_,leftAction_,actionTime_,time);
        leftAction_=false;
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
    bool leftAction_=false;
};
// No artificial loop wrap and no non-loop rewind. Native playback owns endings.
inline float PhaseStep(float time,float duration,float error,bool loop,bool initial){
    if(duration<=.001f||!std::isfinite(error)||std::abs(error)<.045f)return time;
    const float correction=initial&&error>0.f?std::min(error,.18f):
        std::clamp(error*.18f,loop?-.006f:0.f,.012f);
    if(time>=duration-.02f)return time;
    return std::clamp(time+correction,0.f,duration-.001f);
}
}
