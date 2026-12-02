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
bool Valid(const Heap& heap,const Watch& w){
    return w.actor&&heap.Contains(w.actor,0x510)&&heap.Read<uintptr_t>(w.actor+0x508)==w.profile&&
        heap.Read<int32_t>(w.actor+0x500)==w.key&&Slots(heap,Component(heap,w.actor))==w.slots.load();
}
void Assign(Watch& w,const Heap& heap,uintptr_t actor,Clock::time_point until){
    w.slots=0;w.actor=actor;w.until=until;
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
    if(zero&&!localWasZero){++localDeaths;localTrace={};}
    localWasZero=zero;
    if(zero){
        const auto lo=LayerId(heap,actor,0),hi=LayerId(heap,actor,1);
        if(lo>=0)localTrace.lower=lo;
        if(hi>=0)localTrace.upper=hi;
    }
}
void ArmFatalTrace(const Heap& heap,uintptr_t actor,size_t slot){
    if(slot==0||slot>=watches.size()||!heap.Contains(actor,0x510))return;
    std::lock_guard lock(traceMutex);
    auto& w=watches[slot];const auto now=Clock::now();
    if(w.actor==actor&&w.until>now&&Valid(heap,w))return;
    Assign(w,heap,actor,now+std::chrono::seconds(8));
    ++replicaDeaths;replicaTrace={};
}
void TraceRequest(uintptr_t slots,int32_t id,int32_t slot,int32_t flag,int32_t variant,
                  float,float,uint64_t handle,bool blocked){
    if(!slots||networkPlay||id<0||(slot!=0&&slot!=14)||(flag&1))return;
    size_t index=watches.size();
    for(size_t i=0;i<watches.size();++i)if(watches[i].slots.load()==slots){index=i;break;}
    if(index==watches.size())return;
    // Non-blocking observation on the animation hot path.
    std::unique_lock lock(traceMutex,std::try_to_lock);
    if(!lock)return;
    Heap heap;const auto& w=watches[index];
    if(w.slots.load()!=slots||!Valid(heap,w))return;
    const auto hp=heap.Read<int32_t>(w.actor+0x388);
    if(index==0){
        if(hp!=0)return;
        // A request can occur in the fatal frame before the periodic probe.
        if(!localWasZero){++localDeaths;localTrace={};localWasZero=true;}
    }
    else if(Clock::now()>w.until)return;
    auto& trace=index==0?localTrace:replicaTrace;
    if(trace.count){
        const auto& last=trace.recent[(trace.count-1)%trace.recent.size()];
        if(last.id==id&&last.slot==slot&&last.flag==flag&&last.variant==variant&&last.blocked==blocked)return;
    }
    trace.recent[trace.count%trace.recent.size()]={id,slot,flag,variant,hp,handle,blocked};++trace.count;
}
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
        "\nDeath Resolver · réplicas "+std::to_string(replicaDeaths)+" · pedidos "+format(replicaTrace);
}
}
