#pragma once
#include "runtime/mimic_combat.h"
#include "runtime/mimic_invasion.h"
#include "runtime/mimic_runtime_access.h"
#include "common/log.h"
#include <mutex>
#include <vector>

namespace dsr::player_mimic::combat {
using namespace runtime_access;
inline constexpr uint64_t kNativeDurability=0x254c78,kWeaponId=0x251a58;
struct Binding {
    uintptr_t actor=0,profile=0;
    Packet packet{};
    Clock::time_point at{};
    int32_t key=0;
    uintptr_t manager=0;
    std::size_t slot=0;
    int32_t logicalSlot=-1,generation=0,map=0;
    uint64_t receiptEpoch=0;
    invasion::Role role=invasion::Role::Offline;
};
inline std::mutex combatMutex;
inline std::array<Binding,5> targets{};
struct ReceiptEntry {HitReceipt values{};Clock::time_point at{};};
inline std::mutex receiptMutex;
inline std::array<ReceiptEntry,kReceiptLimit> receipts{};
inline uint32_t receiptSequence=0;
inline std::atomic<uint64_t> receiptEpoch{1};
inline void RecordHostReceipt(const Binding& b,int32_t before,int32_t after){
    std::lock_guard lock(receiptMutex);
    if(!netEnabled.load()||!netHosting.load()||b.receiptEpoch!=receiptEpoch.load()||receiptSequence>=0x7fffffffu)return;
    HitReceipt row{int32_t(receiptSequence+1),b.map,b.logicalSlot,b.generation,before,after,0};
    if(!ValidHitReceipt(row))return;
    ++receiptSequence;receipts[(receiptSequence-1)%kReceiptLimit]={row,Clock::now()};
}
inline std::vector<int32_t> HostReceipts(){
    std::lock_guard lock(receiptMutex);std::vector<int32_t> out;
    if(!netEnabled.load()||!netHosting.load())return out;
    const auto now=Clock::now();
    const uint32_t first=receiptSequence>kReceiptLimit?receiptSequence-uint32_t(kReceiptLimit)+1:1;
    for(uint32_t seq=first;seq<=receiptSequence;++seq){
        const auto& item=receipts[(seq-1)%kReceiptLimit];
        if(item.values[0]!=int32_t(seq))continue;
        auto v=item.values;const auto age=std::chrono::duration_cast<std::chrono::milliseconds>(now-item.at).count();
        if(age<0||age>3000)continue;
        v[6]=int32_t(age);out.insert(out.end(),v.begin(),v.end());
    }
    return out;
}
// PvP is a separate event stream: only actual native HP loss on the
// attacker's replica is exported. Never mix it with NPC diagnostics.
inline std::mutex pvpMutex;
inline std::array<ReceiptEntry,kReceiptLimit> pvpReceipts{};
inline uint32_t pvpSequence=0;
struct PvpPending { int32_t slot,generation,map,damage; Clock::time_point at; };
inline std::vector<PvpPending> pvpPending;
inline std::atomic<unsigned> pvpQueued{0},pvpApplied{0},pvpDiscarded{0};
inline void RecordPvp(const Binding& b,int32_t before,int32_t after){
    std::lock_guard lock(pvpMutex);
    if(!netEnabled.load()||b.receiptEpoch!=receiptEpoch.load()||pvpSequence>=0x7fffffffu)return;
    HitReceipt row{int32_t(pvpSequence+1),b.map,b.logicalSlot,b.generation,before,after,0};
    if(!ValidHitReceipt(row))return;
    ++pvpSequence;pvpReceipts[(pvpSequence-1)%kReceiptLimit]={row,Clock::now()};
}
inline std::vector<int32_t> PvpReceipts(){
    std::lock_guard lock(pvpMutex);std::vector<int32_t> out;
    if(!netEnabled.load())return out;
    const auto now=Clock::now();
    const uint32_t first=pvpSequence>kReceiptLimit?pvpSequence-uint32_t(kReceiptLimit)+1:1;
    for(uint32_t seq=first;seq<=pvpSequence;++seq){
        const auto& item=pvpReceipts[(seq-1)%kReceiptLimit];
        if(item.values[0]!=int32_t(seq))continue;
        auto v=item.values;
        const auto age=std::chrono::duration_cast<std::chrono::milliseconds>(now-item.at).count();
        if(age<0||age>2500)continue;
        v[6]=int32_t(age);out.insert(out.end(),v.begin(),v.end());
    }
    return out;
}
inline bool QueuePvp(int32_t slot,int32_t gen,int32_t map,int32_t damage){
    if(!netEnabled.load()||slot<0||slot>=5||gen<=0||map<=0||damage<=0||damage>10000000)return false;
    std::lock_guard lock(pvpMutex);
    if(!netEnabled.load()||pvpPending.size()>=32)return false;
    pvpPending.push_back({slot,gen,map,damage,Clock::now()});++pvpQueued;return true;
}
inline std::vector<PvpPending> TakePvp(){
    std::lock_guard lock(pvpMutex);std::vector<PvpPending> out;out.swap(pvpPending);return out;
}
inline void ClearPvp(){std::lock_guard lock(pvpMutex);pvpReceipts={};pvpPending.clear();}
inline void ClearReceipts(){std::lock_guard lock(receiptMutex);++receiptEpoch;receipts={};}
// Offline diagnostics have their own lifecycle. Network resets must never
// clear the local mirror or require a P2P room for its native combat path.
inline Binding offlineTarget{};
inline std::atomic<unsigned> offlineSamples{0},offlineDurUsed{0};
inline std::atomic<bool> offlineBound{false};
inline void SuspendOffline(){
    std::lock_guard lock(combatMutex);offlineTarget={};offlineBound=false;
}
inline void BindOffline(uintptr_t actor,uintptr_t profile,const Packet& packet,Clock::time_point at,
                        uintptr_t manager,std::size_t slot,invasion::Role role,int32_t key){
    std::lock_guard lock(combatMutex);
    offlineTarget={actor,profile,packet,at,key,manager,slot,-1,0,0,0,role};offlineBound=actor!=0&&profile!=0&&manager!=0&&slot>0;
    ++offlineSamples;
}
inline std::atomic<unsigned> hooks{0},statReads{0},statWrites{0},durReads{0},durUsed{0},durMisses{0};
inline void Reset(){std::lock_guard lock(combatMutex);targets={};ClearReceipts();ClearPvp();}
inline void Suspend(std::size_t index){
    std::lock_guard lock(combatMutex);if(index<targets.size())targets[index]={};
}
inline void Bind(std::size_t index,uintptr_t actor,uintptr_t profile,const Packet& packet,Clock::time_point at,
                 int32_t key,uintptr_t manager,std::size_t slot,int32_t generation,int32_t map,invasion::Role role){
    std::lock_guard lock(combatMutex);
    if(index<targets.size())targets[index]={actor,profile,packet,at,key,manager,slot,int32_t(index),generation,map,receiptEpoch.load(),role};
}
inline Stats ReadStats(const Heap& heap,uintptr_t profile){
    Stats v{};for(std::size_t i=0;i<v.size();++i)v[i]=heap.Read<int32_t>(profile+kStatOffsets[i]);return v;
}
inline void WriteStats(uintptr_t profile,const Stats& v){
    for(std::size_t i=0;i<v.size();++i)Write(profile+kStatOffsets[i],v[i]);
}
inline Packet ReadLocal(const Runtime& rt,const Heap& heap,uintptr_t actor,uintptr_t profile){
    Packet packet{};
    if(!heap.Contains(actor,0x510)||!heap.Contains(profile,0x640)||heap.Read<uintptr_t>(actor+0x508)!=profile)return packet;
    if(PutStats(packet,ReadStats(heap,profile)))++statReads;
    const auto equip=profile+0x260;
    if(!TextTarget(rt,rt.main.Addr(kWeaponId)))return packet;
    for(std::size_t slot=0;slot<kSlots;++slot){
        // Mirrors the native 0x254c78 memory walk, but checks every link.
        const int32_t index=heap.Read<int32_t>(equip+0x24+4*slot);
        const int32_t last=heap.Read<int32_t>(equip+0x188);
        if(index<0||last<0||index>last||index>100000)continue;
        const int32_t split=heap.Read<int32_t>(equip+0x148);
        const auto inventory=heap.Read<uintptr_t>(equip+0x158+(split<=index?8:0));
        if(!heap.Contains(inventory,0x1c,4))continue;
        const auto entry=inventory+std::size_t(index)*0x1c;
        if(!heap.Contains(entry,0x1c,4))continue;
        const auto durability=heap.Read<int32_t>(entry+0x14);
        const auto weapon=Call<int32_t>(rt,kWeaponId,equip,uint32_t(slot));
        if(PutDurability(packet,slot,weapon,durability))++durReads;
    }
    if(heap.Read<uintptr_t>(actor+0x508)!=profile)return {};
    return packet;
}
inline int32_t DurabilityHook(uintptr_t inventory,int32_t slot){
    const auto& rt=GetRuntime();
    const auto original=[&]{return Call<int32_t>(rt,kNativeDurability,inventory,slot);};
    if(slot<0||slot>=int32_t(kSlots))return original();
    if(!netEnabled.load()&&!offlineBound.load())return original();
    Binding b{};bool localMirror=false;
    {
        std::lock_guard lock(combatMutex);
        {
            if(offlineTarget.profile&&offlineTarget.profile+0x260==inventory&&hasInstance.load()){
                b=offlineTarget;localMirror=true;
            }else if(netEnabled.load())for(const auto& candidate:targets)
                if(candidate.profile&&candidate.profile+0x260==inventory){b=candidate;break;}
        }
    }
    if(!b.actor)return original();
    Heap heap;
    const auto live=ReadLivePlayerTable(rt,heap);
    if(!live||b.manager!=live.manager||b.slot<1||b.slot>=6||
       heap.Read<uintptr_t>(live.entries+b.slot*0x38)!=b.actor||
       !RegisteredMimic(rt,heap,live,b.actor,b.profile,b.key)||
       inventory==live.profile+0x260||
       !heap.Contains(b.actor,0x510)||!heap.Contains(b.profile,0x640)||
       heap.Read<uintptr_t>(b.actor+0x508)!=b.profile||
       heap.Read<int32_t>(b.actor+0x500)!=b.key)return original();
    auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-b.at).count();
    const auto weapon=Call<int32_t>(rt,kWeaponId,inventory,uint32_t(slot));
    int32_t value=0;
    if(b.at==Clock::time_point{}||elapsed<0||elapsed>kMaxAge||
       !GetDurability(b.packet,std::size_t(slot),weapon,value)){
        ++durMisses;return original();
    }
    ++durUsed;if(localMirror)++offlineDurUsed;
    // Return the owner's real durability instead of the zero produced by
    // the imported profile's missing inventory index. Native calculation
    // (scaling, requirements, motion values and defence) is unchanged.
    return value;
}
inline uint64_t FindNativeCall(const Runtime& rt,uint64_t begin,uint64_t end,uint64_t target){
    uint64_t found=0;unsigned count=0;
    for(uint64_t pc=begin;pc<end;pc+=4){
        if(!TextTarget(rt,rt.main.Addr(pc)))return 0;
        uint32_t op=0;std::memcpy(&op,reinterpret_cast<const void*>(rt.main.Addr(pc)),4);
        const uint32_t expected=0x94000000u|(uint32_t((int64_t(target)-int64_t(pc))/4)&0x03ffffffu);
        if(op==expected){found=pc;++count;}
    }
    return count==1?found:0;
}
} // namespace dsr::player_mimic::combat
#include "runtime/mimic_combat_authority.h"
namespace dsr::player_mimic::combat {
inline void Install(Runtime& rt){
    authority::Install(rt);
    if(!TextTarget(rt,rt.main.Addr(kNativeDurability))||!TextTarget(rt,rt.main.Addr(kWeaponId)))return;
    // Both native player attack calculations call this same durability lookup.
    // Install only at verified BL sites; never hook global inventory operations.
    const std::array<uint64_t,2> sites{
        FindNativeCall(rt,0x30b864,0x30baa0,kNativeDurability),
        FindNativeCall(rt,0x30baa0,0x30bca8,kNativeDurability)};
    if(!sites[0]||!sites[1]){
        LOGW("MimicCombat","native durability call sites unavailable");return;
    }
    for(auto site:sites){
        const uint32_t expected=0x94000000u|(uint32_t((int64_t(kNativeDurability)-int64_t(site))/4)&0x03ffffffu);
        std::string error;
        if(rt.main.HookCall(site,expected,reinterpret_cast<const void*>(&DurabilityHook),&error))++hooks;
        else LOGW("MimicCombat","durability hook: %s",error.c_str());
    }
    LOGI("MimicCombat","native durability hooks %u/2",hooks.load());
}
inline std::string StatusLine(){
    return "Combate Mimic · offline "+std::string(offlineBound.load()?"ativo":"inativo")+
        " · hooks durabilidade "+std::to_string(hooks.load())+"/2"+
        " · amostras offline "+std::to_string(offlineSamples.load())+
        " · atributos lidos "+std::to_string(statReads.load())+
        " · atributos aplicados "+std::to_string(statWrites.load())+
        " · durabilidades lidas "+std::to_string(durReads.load())+
        " · durabilidades usadas "+std::to_string(durUsed.load())+
        " · usadas offline "+std::to_string(offlineDurUsed.load())+
        " · sem durabilidade correspondente "+std::to_string(durMisses.load())+
        "\n"+authority::StatusLine();
}
}
