#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
namespace dsr::network_animation {
// Native allocation keys are not reliable playback instance identities.
// A loop crossing its boundary or a recycled track must not restart a clip.
struct InstanceId {
    int id=-1,slot=-1,token=0,raw=-1,state=-1;
    float time=0,duration=0;
    int Observe(int nextId,int nextSlot,int nextRaw,int nextState,float nextTime,float nextDuration,bool loop){
        const bool restart=id==nextId&&slot==nextSlot&&!loop&&
            (raw!=nextRaw||state>=3)&&time-nextTime>=.10f&&nextTime<=.20f;
        if(id!=nextId||(!loop&&slot!=nextSlot)||restart||token==0)
            token=token==0x7fffffff?1:token+1;
        id=nextId;slot=nextSlot;raw=nextRaw;state=nextState;time=nextTime;duration=nextDuration;
        return token;
    }
};
// Remember consumed action identities independently of persistent motion.
struct TriggerLedger {
    struct Entry { int id=-1,token=-1; };
    std::array<Entry,32> entries{};
    unsigned cursor=0;
    bool Seen(int id,int token) const {
        for(const auto& e:entries)if(e.id==id&&e.token==token)return true;
        return false;
    }
    bool Knows(int id) const {
        if(id<0)return false;
        for(const auto& e:entries)if(e.id==id)return true;
        return false;
    }
    void Consume(int id,int token){
        if(id<0||token<0||Seen(id,token))return;
        entries[cursor++%entries.size()]={id,token};
    }
};
struct StableSlot {
    int candidate=-2,observations=0;
    bool Observe(int id){
        if(candidate!=id){candidate=id;observations=1;}
        else observations=std::min(3,observations+1);
        return observations>=(id<0?3:2);
    }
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
