#pragma once
#include <atomic>
#include <chrono>
#include <string>
#include "runtime/hybrid_animation/observer.h"

namespace dsr::player_mimic::hybrid_animation {
using runtime_access::Clock;
// One explicit offline request. No auto replay, packet-driven state change,
// HP mutation, or competing legacy playback. Never call the packet decoder.
inline std::atomic<uint64_t> trialRequest{0};
inline std::atomic<unsigned> trialSerial{0};
inline void ArmTrial(unsigned epoch){
    uint64_t serial=uint64_t(++trialSerial);if(!serial)serial=uint64_t(++trialSerial);
    trialRequest.store((uint64_t(epoch)<<32)|serial);
}
inline void CancelTrial(){trialRequest.store(0);}
inline bool TransitionVerified(const Runtime& rt){
    return ProfileVerified(rt)&&MatchWord(rt,0x975518,0xf9401660)&&
        MatchWord(rt,0x97551c,0x940005f5)&&MatchWord(rt,0x975530,0x94000605)&&
        MatchWord(rt,0x97553c,0x940004a6)&&MatchWord(rt,0x975554,0xd65f03c0);
}
inline std::string Trial(const Runtime& rt,const Heap& heap,const Actor& local,const Actor& bot,
                         unsigned scope,uint32_t map,bool eligible,Clock::time_point now){
    struct State {
        uint64_t request=0;uint32_t map=0;Actor actor{};uintptr_t controller=0,machine=0;
        Clock::time_point until{},notBefore{};int target=-1,prior=-1,accepted=-1;
        bool attempted=false,finished=false;
        std::string status="aguardando solicitação";
    };
    static State t;
    const uint64_t request=trialRequest.load();
    if(!request||uint32_t(request>>32)!=scope){t={};return "HAC teste EZ1 · desarmado";}
    if(t.request!=request){
        t={};t.request=request;t.map=map;t.actor=bot;
        t.notBefore=now+std::chrono::milliseconds(700);t.until=now+std::chrono::seconds(8);
        t.status="armado; aguardando estado contínuo diferente";
    }
    auto report=[&](){return "HAC teste EZ1 · "+t.status+" · anterior "+std::to_string(t.prior)+" · destino "+std::to_string(t.target)+" · retorno "+std::to_string(t.accepted);};
    if(t.finished)return report();
    if(!eligible||!map||map!=t.map||!bot.address||bot.address!=t.actor.address||bot.key!=t.actor.key||local.address==bot.address||!TransitionVerified(rt)){
        t.finished=true;t.status="recusado: escopo/identidade/perfil/condições offline";return report();
    }
    const auto src=ReadActor(heap,local),dst=ReadActor(heap,bot);
    const auto& sm=src.layers[1];const auto& dm=dst.layers[1];
    const bool isolated=src.component&&dst.component&&src.controller&&dst.controller&&
        src.component!=dst.component&&src.controller!=dst.controller&&
        heap.Read<uintptr_t>(src.controller+8)==src.component&&heap.Read<uintptr_t>(dst.controller+8)==dst.component&&
        dm.object&&dm.object!=src.layers[0].object&&dm.object!=sm.object&&dm.object!=dst.layers[0].object;
    if(t.attempted){
        if(!isolated||dst.controller!=t.controller||dm.object!=t.machine){t.finished=true;t.status="interrompido: controlador mudou";}
        else if(dm.index==t.target){t.finished=true;t.status="transição observada";}
        else if(now>=t.until){t.finished=true;t.status="retorno sem confirmação do estado";}
        return report();
    }
    if(now>=t.until){t.finished=true;t.status="sem par de estados contínuos compatível em 8 s";return report();}
    if(now<t.notBefore)return report();
    if(!isolated||sm.index<0||dm.index<0||!sm.records||sm.records!=dm.records||sm.count!=dm.count){
        t.status="aguardando máquinas isoladas e tabela idêntica";return report();
    }
    if(sm.index==dm.index||!src.loops[0]||!dst.loops[0]){
        t.status="aguardando índice diferente e loops resolvidos";return report();
    }
    // Recheck actual object/table linkage immediately before the single call.
    const auto fresh=ReadMachine(heap,dst.controller,1);
    if(fresh.object!=dm.object||fresh.records!=sm.records||fresh.index!=dm.index||fresh.count!=sm.count||
       Controller(heap,bot.address)!=dst.controller||Controller(heap,local.address)!=src.controller||
       trialRequest.load()!=request)return report();
    t.attempted=true;t.controller=dst.controller;t.machine=dm.object;t.prior=dm.index;t.target=sm.index;
    t.until=now+std::chrono::seconds(2);
    // Verified Switch 1.0.0 bounded state-index transition. It may execute
    // state enter/exit events, which is why this is offline and explicit only.
    t.accepted=runtime_access::Call<int32_t>(rt,0x975500,dm.object,int32_t(sm.index));
    t.status=t.accepted?"solicitada; aguardando observação":"rotina recusou";
    if(!t.accepted)t.finished=true;
    return report();
}
} // namespace dsr::player_mimic::hybrid_animation
