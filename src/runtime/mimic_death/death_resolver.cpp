#include "runtime/mimic_death/death_resolver.h"
#include "runtime/mimic_animation/animation_native.h"
#include <array>
#include <mutex>
namespace dsr::player_mimic::death {
using namespace runtime_access;
using namespace animation;
namespace {
struct Watch {
    std::atomic<uintptr_t> slots{0};
    uintptr_t actor=0,profile=0;
    std::array<uint32_t,4> context{};
    bool hasContext=false;
    int32_t reactionRequest=-1;
    Clock::time_point contextAt{};
    int32_t key=0;
    Clock::time_point until{};
};
struct Event {
    int32_t id=-1,slot=-1,flag=0,variant=0,hp=-1;
    uint64_t handle=0;
    bool blocked=false;
};
struct Trace {
    std::array<Event,12> recent{};
    unsigned count=0;
    int32_t lower=-1,upper=-1;
};
std::array<Watch,6> watches{};
Trace localTrace{}, replicaTrace{};
std::mutex traceMutex;
unsigned localDeaths=0,replicaDeaths=0;
bool localWasZero=false;
struct CatalogEntry {
    std::array<uint32_t,4> context{};
    int32_t clip=-1;
    unsigned confirmations=0;
    bool conflict=false;
};
std::array<CatalogEntry,64> catalog{};
size_t catalogNext=0;
int32_t localCandidate=-1;
int32_t localCandidateToken=-1;
float localCandidateTime=-1.f;
bool localLearned=false;
std::atomic<unsigned> classificationHooks{0},contextHooks{0},logicalReads{0},
    contextSamples{0},catalogMatches{0},catalogEntries{0};
std::atomic<int> lastSelection{-1},lastSource{0};
constexpr uint64_t kReactionHp=0x2a74dc,kStoreReaction=0x296f34;
constexpr uint64_t kPlayerVtable=0x1b02b20;
// Context words are opaque, not guessed semantic damage categories.
bool ReadContext(const Heap& heap,uintptr_t actor,std::array<uint32_t,4>& out){
    const auto ctl=Controller(heap,actor);
    if(!ctl||!heap.Contains(ctl,0x1f4)||heap.Read<uintptr_t>(ctl+8)!=Component(heap,actor))return false;
    out={heap.Read<uint32_t>(ctl+0x1dc),heap.Read<uint32_t>(ctl+0x1e0),
         heap.Read<uint32_t>(ctl+0x1e4),heap.Read<uint32_t>(ctl+0x1f0)};
    return out[0]!=99999&&out[0]<=100000&&out[1]<=8&&out[2]<=255;
}
void ResetLocalCandidate(){
    localCandidate=-1;localCandidateToken=-1;localCandidateTime=-1.f;localLearned=false;
}
void Remember(const std::array<uint32_t,4>& context,int32_t clip){
    // Landing fallback is not a generic combat death. Never learn it for
    // a reaction classification; do not learn arbitrary locomotion either.
    if(!ReactionCandidate(clip))return;
    for(auto& entry:catalog)if(entry.clip>=0&&entry.context==context){
        if(entry.clip!=clip)entry.conflict=true;
        else if(entry.confirmations<100)++entry.confirmations;
        return;
    }
    catalog[catalogNext++%catalog.size()]={context,clip,1,false};
    ++catalogEntries;
}
bool Valid(const Heap& heap,const Watch& w){
    return w.actor&&heap.Contains(w.actor,0x510)&&heap.Read<uintptr_t>(w.actor+0x508)==w.profile&&
        heap.Read<int32_t>(w.actor+0x500)==w.key&&Slots(heap,Component(heap,w.actor))==w.slots.load();
}
void Assign(Watch& w,const Heap& heap,uintptr_t actor,Clock::time_point until){
    w.slots=0;w.actor=actor;w.until=until;w.hasContext=false;w.context={};
    w.reactionRequest=-1;w.contextAt={};
    if(!heap.Contains(actor,0x510)){w.actor=0;return;}
    w.profile=heap.Read<uintptr_t>(actor+0x508);w.key=heap.Read<int32_t>(actor+0x500);
    w.slots=Slots(heap,Component(heap,actor));
}
int LayerId(const Heap& heap,uintptr_t actor,int layer){
    const auto dc=Component(heap,actor),ct=Controller(heap,actor),slots=Slots(heap,dc);
    if(!dc||!ct||!slots)return -1;
    const auto h=heap.Read<std::array<uint32_t,2>>(ct+0x78-layer*8);
    if(h[1]>28||heap.Read<uint32_t>(slots+size_t(h[1])*0xa8)!=h[0])return -1;
    return ReadTimeline(heap,dc,int(h[1])).id;
}
}
void ObserveLocal(const Heap& heap,uintptr_t actor){
    std::lock_guard lock(traceMutex);
    auto& w=watches[0];
    if(w.actor!=actor||!Valid(heap,w)){Assign(w,heap,actor,{});localWasZero=false;}
    if(!Valid(heap,w))return;
    const bool zero=heap.Read<int32_t>(actor+0x388)==0;
    if(zero&&!localWasZero){++localDeaths;localTrace={};ResetLocalCandidate();}
    localWasZero=zero;
    if(zero){
        const auto lo=LayerId(heap,actor,0),hi=LayerId(heap,actor,1);
        if(lo>=0)localTrace.lower=lo;
        if(hi>=0)localTrace.upper=hi;
        const auto dc=Component(heap,actor),ct=Controller(heap,actor),slots=Slots(heap,dc);
        if(!w.hasContext||!ct||!slots||localLearned)return;
        const auto handle=heap.Read<std::array<uint32_t,2>>(ct+0x78);
        if(handle[1]>28||heap.Read<uint32_t>(slots+size_t(handle[1])*0xa8)!=handle[0])return;
        const auto t=ReadTimeline(heap,dc,int(handle[1]));
        if(t.id<0||t.loop||t.state<1||t.time<0.f||t.duration<=0.f)return;
        bool observed=false;
        const unsigned n=std::min<unsigned>(localTrace.count,localTrace.recent.size());
        for(unsigned i=0;i<n;++i){const auto& e=localTrace.recent[(localTrace.count-1-i)%localTrace.recent.size()];
            if(!e.blocked&&e.slot==int(handle[1])&&e.id==int32_t(handle[0])&&e.hp==0){observed=true;break;}}
        if(!observed)return;
        if(localCandidate!=t.id||localCandidateToken!=t.token){
            localCandidate=t.id;localCandidateToken=t.token;localCandidateTime=t.time;return;
        }
        if(t.time>localCandidateTime+.005f&&(t.state>=3||t.time>=t.duration-.02f)){
            Remember(w.context,t.id);localLearned=true;
        }
    }
}
void ArmFatalTrace(const Heap& heap,uintptr_t actor,size_t slot){
    if(slot==0||slot>=watches.size()||!heap.Contains(actor,0x510))return;
    const auto& rt=GetRuntime();
    if(!RegisteredMimic(rt,heap,ReadLivePlayerTable(rt,heap),actor))return;
    std::lock_guard lock(traceMutex);
    auto& w=watches[slot];const auto now=Clock::now();
    if(w.actor==actor&&w.until>now&&Valid(heap,w))return;
    Assign(w,heap,actor,now+std::chrono::seconds(8));
    ++replicaDeaths;replicaTrace={};
}
void TraceRequest(uintptr_t slots,int32_t id,int32_t slot,int32_t flag,int32_t variant,
                  float,float,uint64_t handle,bool blocked){
    if(!slots||networkPlay||id<0||slot<0||slot>28||(flag&1))return;
    size_t index=watches.size();
    for(size_t i=0;i<watches.size();++i)if(watches[i].slots.load()==slots){index=i;break;}
    if(index==watches.size())return;
    // Non-blocking observation on the animation hot path.
    std::unique_lock lock(traceMutex,std::try_to_lock);
    if(!lock)return;
    Heap heap;auto& w=watches[index];
    if(w.slots.load()!=slots||!Valid(heap,w))return;
    const auto hp=heap.Read<int32_t>(w.actor+0x388);
    if(index==0){
        if(hp!=0)return;
        // A request can occur in the fatal frame before the periodic probe.
        if(!localWasZero){++localDeaths;localTrace={};ResetLocalCandidate();localWasZero=true;}
    }
    else if(Clock::now()>w.until)return;
    if(index>0&&w.hasContext&&(w.context[0]==2||w.context[0]==9)&&
       w.contextAt!=Clock::time_point{}&&Clock::now()-w.contextAt<std::chrono::milliseconds(500)&&
       ReactionCandidate(id)&&(slot==0||slot==14))w.reactionRequest=id;
    auto& trace=index==0?localTrace:replicaTrace;
    if(trace.count){
        const auto& last=trace.recent[(trace.count-1)%trace.recent.size()];
        if(last.id==id&&last.slot==slot&&last.flag==flag&&last.variant==variant&&last.blocked==blocked)return;
    }
    trace.recent[trace.count%trace.recent.size()]={id,slot,flag,variant,hp,handle,blocked};++trace.count;
}
namespace {
bool Staged(const Heap& heap,uintptr_t actor){
    const auto& rt=GetRuntime();
    if(!RegisteredMimic(rt,heap,ReadLivePlayerTable(rt,heap),actor))return false;
    const auto now=Clock::now();
    for(size_t i=1;i<watches.size();++i){
        const auto& w=watches[i];
        if(w.actor==actor&&w.until>now&&Valid(heap,w)&&heap.Read<int32_t>(actor+0x388)==1)
            return true;
    }
    return false;
}
// Verified getter used only by the reaction classifier, not the main
// actor update or rendering paths. Real player/native HP is unchanged.
int32_t ReactionHp(uintptr_t actor){
    const auto& rt=GetRuntime();
    const auto real=Call<int32_t>(rt,kReactionHp,actor);
    if(real!=1)return real;
    Heap heap;
    if(!heap.Contains(actor,0x510)||heap.Read<uintptr_t>(actor)!=rt.main.Addr(kPlayerVtable))return real;
    std::lock_guard lock(traceMutex);
    if(Staged(heap,actor)){++logicalReads;return 0;}
    return real;
}
void StoreReaction(uintptr_t ctl,uintptr_t payload,int32_t code,uint32_t direction){
    const auto& rt=GetRuntime();
    Call(rt,kStoreReaction,ctl,payload,code,direction);
    Heap heap;
    if(!heap.Contains(ctl,0x1f4))return;
    const auto component=heap.Read<uintptr_t>(ctl+8);
    if(!heap.Contains(component,0x48))return;
    const auto actor=heap.Read<uintptr_t>(component+8);
    if(!heap.Contains(actor,0x510)||heap.Read<uintptr_t>(actor)!=rt.main.Addr(kPlayerVtable)||
       Controller(heap,actor)!=ctl||Component(heap,actor)!=component)return;
    std::lock_guard lock(traceMutex);
    for(size_t i=0;i<watches.size();++i){
        auto& w=watches[i];
        if(w.actor!=actor||!Valid(heap,w))continue;
        const bool terminal=i==0?heap.Read<int32_t>(actor+0x388)==0:Staged(heap,actor);
        if(!terminal)continue;
        w.hasContext=ReadContext(heap,actor,w.context);
        if(w.hasContext){w.contextAt=Clock::now();w.reactionRequest=-1;++contextSamples;}
    }
}
}
void InstallResolver(Runtime& rt){
    if(rt.main_nso.build_id_hex!=player_reader::kSwitch100BuildId)return;
    struct Hook {uint64_t pc;uint32_t instruction;const void* fn;};
    const std::array<Hook,3> sites{{
        {0x2a71c8,0x940000c5,reinterpret_cast<const void*>(&ReactionHp)},
        {0x2a7234,0x940000aa,reinterpret_cast<const void*>(&ReactionHp)},
        {0x2a741c,0x97ffbec6,reinterpret_cast<const void*>(&StoreReaction)}
    }};
    for(size_t i=0;i<sites.size();++i){
        const auto& s=sites[i];if(!TextTarget(rt,rt.main.Addr(s.pc)))continue;
        uint32_t actual=0;memcpy(&actual,reinterpret_cast<const void*>(rt.main.Addr(s.pc)),4);
        if(actual!=s.instruction)continue;
        std::string error;
        if(rt.main.HookCall(s.pc,s.instruction,s.fn,&error)){
            if(i<2)++classificationHooks;else ++contextHooks;
        }
    }
}
int ResolveObserved(const Heap& heap,uintptr_t actor){
    std::lock_guard lock(traceMutex);
    for(size_t i=1;i<watches.size();++i){
        const auto& w=watches[i];
        if(w.actor!=actor||!w.hasContext||w.until<Clock::now()||!Valid(heap,w))continue;
        for(const auto& entry:catalog)
            if(entry.clip>=0&&entry.confirmations>=2&&!entry.conflict&&entry.context==w.context){
                ++catalogMatches;return entry.clip;
            }
    }
    return -1;
}
int ResolveNativeReaction(const Heap& heap,uintptr_t actor){
    std::lock_guard lock(traceMutex);
    for(size_t i=1;i<watches.size();++i){
        const auto& w=watches[i];
        if(w.actor==actor&&w.hasContext&&w.until>=Clock::now()&&Valid(heap,w)&&
           (w.context[0]==2||w.context[0]==9)&&ReactionCandidate(w.reactionRequest))
            return w.reactionRequest;
    }
    return -1;
}
void NoteSelection(int32_t id,int source){lastSelection=id;lastSource=source;}
std::string ResolverStatus(){
    std::lock_guard lock(traceMutex);
    auto format=[](const Trace& t){
        std::string s=std::to_string(t.count)+" [";
        const unsigned limit=std::min(t.count,4u);
        for(unsigned i=0;i<limit;++i){
            const auto& e=t.recent[(t.count-limit+i)%t.recent.size()];
            if(i)s+="; ";
            s+=std::to_string(e.id)+"@"+std::to_string(e.slot)+"/v"+std::to_string(e.variant)+
                "/hp"+std::to_string(e.hp)+(e.blocked?" bloqueado":" nativo");
        }
        return s+"]";
    };
    return "Death Resolver · local "+std::to_string(localDeaths)+" · pedidos "+format(localTrace)+
        " · camadas "+std::to_string(localTrace.lower)+"/"+std::to_string(localTrace.upper)+
        "\nDeath Resolver · réplicas "+std::to_string(replicaDeaths)+" · pedidos "+format(replicaTrace)+
        "\nDeath Resolver nativo · classificação "+std::to_string(classificationHooks.load())+"/2"+
        " · contexto "+std::to_string(contextHooks.load())+"/1"+
        " · HP lógico "+std::to_string(logicalReads.load())+
        " · contextos "+std::to_string(contextSamples.load())+
        " · catálogo "+std::to_string(catalogEntries.load())+
        " · correspondências "+std::to_string(catalogMatches.load())+
        " · escolha "+std::to_string(lastSelection.load())+
        " · origem "+std::to_string(lastSource.load())+" (0 queda, 1 dono, 2 contexto, 3 reação nativa, 4 não resolvida)";

}
}
