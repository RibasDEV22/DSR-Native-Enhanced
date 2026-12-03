#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include "runtime/hybrid_animation/state_policy.h"
#include "runtime/mimic_runtime_access.h"
#include "runtime/mimic_animation/animation_native.h"

namespace dsr::player_mimic::hybrid_animation {
using runtime_access::Heap;
using runtime_access::Component;
using runtime_access::Controller;
using runtime_access::TextTarget;

struct Actor {
    uintptr_t address=0;
    int32_t key=0, generation=0;
};

struct Machine {
    uintptr_t object=0, table=0, records=0;
    uint32_t count=0, sequence=0;
    int32_t index=-1;
    const char* status="indisponível";
};

// Observational evidence only: no guest call, write, new hook, or network data.
inline bool MatchWord(const Runtime& rt, uint64_t offset, uint32_t expected){
    const auto p=rt.main.Addr(offset);
    if(!TextTarget(rt,p))return false;
    uint32_t actual=0;
    std::memcpy(&actual,reinterpret_cast<const void*>(p),sizeof(actual));
    return actual==expected;
}
inline bool ProfileVerified(const Runtime& rt){
    if(rt.main_nso.build_id_hex!=player_reader::kSwitch100BuildId)return false;
    return MatchWord(rt,0x2958d8,0xa9bd57f6)&&MatchWord(rt,0x2958f8,0xf94016c0)&&
           MatchWord(rt,0x295900,0x941b7efe)&&MatchWord(rt,0x294d38,0xa9bd57f6)&&
           MatchWord(rt,0x294d60,0xf94016d3)&&MatchWord(rt,0x9754f8,0xa9420001)&&
           MatchWord(rt,0x976cfc,0xb9401109)&&MatchWord(rt,0x976d04,0xf9400508)&&
           MatchWord(rt,0x976d14,0x91012108)&&MatchWord(rt,0x975500,0xa9be4ff4);
}
inline Machine ReadMachine(const Heap& heap, uintptr_t ctl, size_t layer){
    Machine m;
    if(layer>1||!heap.Contains(ctl,0x60)){m.status="controlador inválido";return m;}
    m.object=heap.Read<uintptr_t>(ctl+0x28+layer*0x20);
    m.sequence=heap.Read<uint32_t>(ctl+0x38+layer*0x20);
    if(!heap.Contains(m.object,0x30)){m.status="máquina ausente/fora do heap";return m;}
    const auto current=heap.Read<uintptr_t>(m.object+0x20);
    m.table=heap.Read<uintptr_t>(m.object+0x28);
    if(!heap.Contains(m.table,0x18)){m.status="tabela ausente/fora do heap";return m;}
    m.records=heap.Read<uintptr_t>(m.table+8);
    m.count=heap.Read<uint32_t>(m.table+0x10);
    if(!m.count||m.count>kMaxStates){m.status="contagem recusada";return m;}
    if(!heap.Contains(m.records,size_t(m.count)*kStateStride)){m.status="registros fora do heap";return m;}
    if(!current){m.status="sem estado ativo";return m;}
    m.index=StateIndex(m.records,current,m.count);
    if(m.index<0){m.status="estado não pertence à tabela";return m;}
    if(heap.Read<uintptr_t>(m.object+0x20)!=current||
       heap.Read<uintptr_t>(m.object+0x28)!=m.table||
       heap.Read<uintptr_t>(ctl+0x28+layer*0x20)!=m.object||
       heap.Read<uintptr_t>(m.table+8)!=m.records||
       heap.Read<uint32_t>(m.table+0x10)!=m.count){
        m.index=-1;m.status="estrutura mudou durante leitura";return m;
    }
    m.status="índice observado";
    return m;
}
struct Snapshot {
    uintptr_t component=0, controller=0;
    std::array<Machine,2> layers{};
    std::array<int32_t,2> clips{-1,-1}, slots{-1,-1};
    std::array<bool,2> loops{};
    const char* status="ausente";
};
inline Snapshot ReadActor(const Heap& heap, const Actor& actor){
    Snapshot s;
    if(!actor.address)return s;
    s.component=Component(heap,actor.address);
    s.controller=Controller(heap,actor.address);
    if(!s.component||!s.controller){s.status="componente/controlador indisponível";return s;}
    if(heap.Read<uintptr_t>(s.controller+8)!=s.component){
        s.status="vínculo do controlador recusado";return s;
    }
    s.status="vínculo confirmado";
    for(size_t i=0;i<2;++i){
        s.layers[i]=ReadMachine(heap,s.controller,i);
        const auto table=animation::Slots(heap,s.component);
        const auto h=heap.Read<std::array<uint32_t,2>>(s.controller+0x78-i*8);
        if(table&&h[1]<=28&&heap.Read<uint32_t>(table+size_t(h[1])*0xa8)==h[0]){
            const auto track=animation::ReadTimeline(heap,s.component,int(h[1]));
            s.slots[i]=int32_t(h[1]);s.clips[i]=track.id;
            s.loops[i]=track.id>=0&&track.loop&&track.state>=0&&track.state<3;
        }
        if(s.clips[i]<0){
            auto read=[&](uint64_t address,void* out,size_t size){if(!heap.Contains(address,size,1))return false;std::memcpy(out,reinterpret_cast<const void*>(address),size);return true;};
            const auto ids=player_reader::ReadAnimationIds(s.component,heap.base,heap.size,read);
            s.clips[i]=ids[1-i];
        }
    }
    return s;
}

class Observer {
    struct History {
        Actor actor{};
        uintptr_t controller=0;
        std::array<uintptr_t,2> machine{}, records{};
        std::array<int32_t,2> index{-1,-1};
        std::array<uint32_t,2> sequence{}, changes{};
    };
    std::array<History,2+kNetworkPeers> history_{};
    unsigned epoch_=0, samples_=0;
    uint32_t map_=0;
public:
    std::string Sample(const Runtime& rt,const Heap& heap,
                       const std::array<Actor,2+kNetworkPeers>& actors,
                       unsigned epoch,uint32_t map){
        if(epoch_!=epoch||map_!=map){history_={};samples_=0;epoch_=epoch;map_=map;}
        if(!map)return "HAC 0.2 · aguardando mapa estável · playback legacy";
        if(!ProfileVerified(rt))return "HAC 0.2 · perfil/assinaturas recusados · playback legacy";
        ++samples_;
        std::array<Snapshot,2+kNetworkPeers> snapshots{};
        for(size_t i=0;i<actors.size();++i)snapshots[i]=ReadActor(heap,actors[i]);
        const auto& local=snapshots[0];
        std::ostringstream out;
        out<<"HAC 0.2 · somente leitura · perfil 1.0.0 verificado · amostras "<<samples_;
        out<<"\nBackend multiplayer: legacy · teste nativo offline separado · mapa 0x"<<std::hex<<map<<std::dec;
        unsigned comparable=0, isolated=0;
        for(size_t i=0;i<actors.size();++i){
            const auto& a=actors[i];const auto& s=snapshots[i];auto& h=history_[i];
            if(!a.address){h={};if(i<2)out<<"\nHAC "<<(i==0?"local":"bot offline")<<": ausente";continue;}
            if(h.actor.address!=a.address||h.actor.key!=a.key||h.actor.generation!=a.generation||
               h.controller!=s.controller){h={};h.actor=a;h.controller=s.controller;}
            out<<"\nHAC ";
            if(i==0)out<<"local";else if(i==1)out<<"bot offline";else out<<"peer "<<i-1<<" gen "<<a.generation;
            out<<": "<<s.status;
            bool own=i>0&&s.component&&s.controller&&local.component&&local.controller&&
                s.component!=local.component&&s.controller!=local.controller&&
                heap.Read<uintptr_t>(s.controller+8)==s.component;
            if(i>0&&own){
                for(size_t j=1;j<actors.size();++j){
                    if(j==i||!actors[j].address)continue;
                    if(s.component==snapshots[j].component||s.controller==snapshots[j].controller)own=false;
                }
            }
            if(i>0)out<<" · controle independente "<<(own?"sim":"não confirmado");
            bool both=own;
            for(size_t l=0;l<2;++l){
                const auto& m=s.layers[l];const auto& lm=local.layers[l];
                if(h.machine[l]!=m.object||h.records[l]!=m.records){h.machine[l]=m.object;h.records[l]=m.records;h.index[l]=-1;h.changes[l]=0;}
                if(m.index>=0){
                    if(h.index[l]>=0&&(h.index[l]!=m.index||h.sequence[l]!=m.sequence))++h.changes[l];
                    h.index[l]=m.index;h.sequence[l]=m.sequence;
                }else h.index[l]=-1;
                out<<"\n  EZ"<<l<<" · "<<m.status<<" · estado "<<m.index<<"/"<<m.count
                   <<" · seqRaw 0x"<<std::hex<<m.sequence<<std::dec
                   <<" · mudanças "<<h.changes[l]<<" · camada handle slot "<<s.slots[l]<<" · clip "<<s.clips[l]<<" · loop resolvido "<<s.loops[l];
                if(i>0){
                    bool separate=own&&m.object&&lm.object&&
                        m.object!=local.layers[0].object&&m.object!=local.layers[1].object&&
                        m.object!=s.layers[1-l].object;
                    for(size_t j=1;j<actors.size()&&separate;++j)if(j!=i&&actors[j].address)
                        for(const auto& other:snapshots[j].layers)if(m.object==other.object)separate=false;
                    both=both&&separate&&m.index>=0&&lm.index>=0;
                    out<<" · máquina independente "<<(separate?"sim":"não confirmado")
                       <<" · registros iguais "<<(m.records&&m.records==lm.records?"sim":"não")
                       <<" · contagem igual "<<(m.count&&m.count==lm.count?"sim":"não");
                }
            }
            if(i>0){if(own)++isolated;if(both)++comparable;}
        }
        out<<"\nHAC resumo · controladores isolados "<<isolated<<" · réplicas com 2 estados observáveis "<<comparable;
        out<<"\nHAC: igualdade de tabelas não prova compatibilidade semântica; mudanças rápidas podem escapar à amostragem.";
        return out.str();
    }
};
} // namespace dsr::player_mimic::hybrid_animation
