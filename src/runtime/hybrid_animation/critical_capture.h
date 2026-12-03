#pragma once
namespace dsr::player_mimic::hybrid_animation {
// Existing DSR critical-sequence families, shared with the runtime's
// terminal resolver classification. Classification alone never emits an action.
constexpr bool CriticalClip(int id){
    if(id<0||id>0xffffff)return false;
    const int suffix=id%10000,hand=suffix/1000,action=suffix%1000;
    return (suffix>=9000&&suffix<=9469)||
        (hand>=3&&hand<=5&&((action>=201&&action<=203)||(action>=206&&action<=208)||
         (action>=400&&action<=408)||action==980||action==985));
}
constexpr bool CriticalTrackCandidate(int request,int clip,int state,bool loop,
                                       bool pending,float time,float duration){
    return request>=0&&CriticalClip(clip)&&(CriticalClip(request)||request==clip)&&
        !loop&&!pending&&state>=1&&state<3&&time>=0.f&&duration>0.f&&time<duration-.035f;
}
}
