#pragma once
#include "runtime/mimic_invasion.h"
#include "runtime/mimic_runtime_access.h"
namespace dsr::player_mimic::invasion {
using namespace runtime_access;
// Guest frame thread only. No explicit local profile/save writes.
struct LocalVisual {
    uintptr_t manager=0,actor=0,profile=0;
    int32_t source=-1;
    Clock::time_point next{};
};
inline LocalVisual visual{};
inline std::atomic<const char*> visualStatus{"visual local normal"};
inline bool HasLocalVisual(){return visual.actor!=0;}
inline const char* LocalVisualStatus(){return visualStatus.load();}
inline bool SameLocal(const Heap& heap,uintptr_t manager,uintptr_t actor){
    return visual.actor&&visual.manager==manager&&visual.actor==actor&&
           heap.Contains(actor,0x510)&&heap.Read<uintptr_t>(actor+0x508)==visual.profile;
}
inline int32_t SourceBody(const Heap& heap,uintptr_t manager,uintptr_t actor){
    const auto body=heap.Read<int32_t>(actor+0xac);
    return body==EffectiveBody(Role::Invader,0)&&SameLocal(heap,manager,actor)?visual.source:body;
}
inline void TickLocalVisual(const Runtime& rt,const Heap& heap,uintptr_t manager,uintptr_t actor,bool wanted){
    if(!manager||!actor)return;
    constexpr uint64_t kPlayerTable=0x1b02b20;
    if(!heap.Contains(actor,0x510)||heap.Read<uintptr_t>(actor)!=rt.main.Addr(kPlayerTable))return;
    const auto profile=heap.Read<uintptr_t>(actor+0x508);
    if(!heap.Contains(profile,0x640))return;
    if(visual.actor&&!SameLocal(heap,manager,actor)){visual={};visualStatus="visual local normal";}
    const auto body=heap.Read<int32_t>(actor+0xac);
    wanted=wanted&&heap.Read<int32_t>(actor+0x388)>0;
    if(!wanted&&!visual.actor)return;
    if(wanted&&!visual.actor){
        if(!SourceBodyValid(body)){visualStatus="tipo corporal local não elegível";return;}
        visual={manager,actor,profile,body,{}};
    }
    if(wanted&&SourceBodyValid(body))visual.source=body;
    const auto target=wanted?EffectiveBody(Role::Invader,visual.source):visual.source;
    if(!wanted&&body!=EffectiveBody(Role::Invader,0)){visual={};visualStatus="visual local normal";return;}
    if(body==target&&wanted){visualStatus="visual invasor candidato aplicado";return;}
    const auto now=Clock::now();
    if(now<visual.next)return;
    visual.next=now+std::chrono::milliseconds(250);
    uintptr_t refresh=0;
    std::memcpy(&refresh,reinterpret_cast<const void*>(rt.main.Addr(kPlayerTable+0x140)),sizeof(refresh));
    if(!TextTarget(rt,refresh)){visualStatus="callback corporal indisponível";return;}
    if(!SameLocal(heap,manager,actor))return;
    Write(actor+0xac,target);
    arch::GuestCall<void>(reinterpret_cast<const void*>(refresh),actor);
    if(!SameLocal(heap,manager,actor))return;
    const auto after=heap.Read<int32_t>(actor+0xac);
    if(!wanted&&after==target){visual={};visualStatus="visual local restaurado";}
    else if(wanted&&after==target)visualStatus="visual invasor candidato aplicado";
    else visualStatus="refresh corporal não confirmado";
}
}
