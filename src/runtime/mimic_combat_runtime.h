#pragma once
#include "runtime/mimic_combat.h"
#include "runtime/mimic_runtime_access.h"
#include "common/log.h"
#include <algorithm>
#include <mutex>

namespace dsr::player_mimic::combat {
using namespace runtime_access;
// Verified Switch 1.0.0 native call chain:
// status calculation 0x307e1c -> 0x378fa0
// actual attack data construction 0x5f38fc -> 0x378fa0.
// Hook these two callers, not the actor's virtual table: the resolver can
// choose a generic attack path without dispatching the player virtual.
inline constexpr uint64_t kResolver=0x378fa0,kRefreshRatings=0x307e1c,kAttackRow=0x5f34dc;
struct Sample {Key key{};Values values{};Clock::time_point at{};};
struct Binding {
    uintptr_t actor=0,profile=0;
    Packet packet{};
    Clock::time_point at{};
};
inline std::mutex combatMutex;
inline Binding source{};
inline uint32_t sourceMap=0;
inline std::array<Binding,5> targets{};
inline std::array<Sample,kSlots> history{};
inline Clock::time_point nextRefresh{};
inline std::atomic<unsigned> hooks{0},capturedBase{0},capturedExact{0},appliedBase{0},appliedExact{0},misses{0};
inline std::atomic<unsigned> refreshes{0},sourceCalls{0},remoteCalls{0},rowMisses{0},slotMisses{0},packetMisses{0};
inline void Reset(){
    std::lock_guard lock(combatMutex);
    source={};sourceMap=0;targets={};history={};nextRefresh={};
}
inline void SetSource(uintptr_t actor,uintptr_t profile,uint32_t map){
    std::lock_guard lock(combatMutex);
    if(source.actor!=actor||source.profile!=profile||sourceMap!=map){
        source={actor,profile};sourceMap=map;history={};targets={};nextRefresh={};
    }
}
inline void Suspend(std::size_t index){
    std::lock_guard lock(combatMutex);if(index<targets.size())targets[index]={};
}
inline void Bind(std::size_t index,uintptr_t actor,uintptr_t profile,const Packet& packet,Clock::time_point at){
    std::lock_guard lock(combatMutex);
    if(index<targets.size())targets[index]={actor,profile,packet,at};
}
inline bool StillOwned(const Heap& heap,const Binding& b){
    return b.actor&&b.profile&&heap.Contains(b.actor,0x7e0)&&heap.Contains(b.profile,0x640)&&
        heap.Read<uintptr_t>(b.actor+0x508)==b.profile;
}
inline Packet Snapshot(Clock::time_point now){
    Packet p{};std::lock_guard lock(combatMutex);
    for(std::size_t i=0;i<history.size();++i){
        const auto& s=history[i];if(s.at==Clock::time_point{})continue;
        auto age=std::chrono::duration_cast<std::chrono::milliseconds>(now-s.at).count();
        if(age>=0&&age<=kMaxAge)Put(p,i,s.key,int32_t(age),s.values);
    }
    return p;
}
template<class T> T Context(uintptr_t ctx,std::size_t offset){
    T value{};std::memcpy(&value,reinterpret_cast<const void*>(ctx+offset),sizeof(T));return value;
}
inline int Slot(const Heap& heap,uintptr_t actor,int32_t selector){
    if(selector>=0&&selector<4)return selector;
    if(selector!=-2&&selector!=-1)return -1;
    const auto eq=heap.Read<uintptr_t>(actor+0x7d8);
    if(!heap.Contains(eq,0x14))return -1;
    const auto active=heap.Read<int32_t>(eq+(selector==-2?0xc:0x10));
    return active>=0&&active<=1?active*2+(selector==-1?1:0):-1;
}
inline int ContextSlot(const Heap& heap,uintptr_t actor,uintptr_t ctx){
    const auto primary=Context<int32_t>(ctx,0x4c);
    const auto secondary=Context<int32_t>(ctx,0x54);
    // Bow/crossbow status contexts carry the original weapon slot in
    // the secondary selector. Do not confuse ammunition with a hand.
    const int first=Slot(heap,actor,primary);
    return first>=0?first:Slot(heap,actor,secondary);
}
inline bool RowRates(const Runtime& rt,const Heap& heap,uintptr_t ctx,std::array<float,4>& rates){
    const auto table=Context<uint32_t>(ctx,0xc),rowId=Context<uint32_t>(ctx,8);
    if(table>1||rowId>0x7fffffffu||!TextTarget(rt,rt.main.Addr(kAttackRow)))return false;
    alignas(16) std::array<std::byte,32> descriptor{};
    Call(rt,kAttackRow,descriptor.data(),table,rowId);
    uintptr_t row=0;std::memcpy(&row,descriptor.data()+8,8);
    if(!heap.Contains(row,0x46,2)&&!InRange(rt.main.base(),rt.main.size(),row,0x46))return false;
    for(std::size_t i=0;i<4;++i)rates[i]=Context<uint16_t>(row,0x3e + i*2)*.01f;
    return true;
}
inline bool ReadBase(const Runtime& rt,const Heap& heap,uintptr_t ctx,const Values& native,Values& result){
    std::array<float,4> row{};
    if(!RowRates(rt,heap,ctx,row))return false;
    result={};
    for(std::size_t i=0;i<4;++i)
        if(!DecodeBase(native[i],Context<float>(ctx,0x1c+4*i),Context<float>(ctx,0x2c+4*i),row[i],result[i]))return false;
    return ValidValues(result);
}
inline bool ApplyBase(const Runtime& rt,const Heap& heap,uintptr_t ctx,const Values& base,Values& result){
    std::array<float,4> row{};
    if(!RowRates(rt,heap,ctx,row))return false;
    Values next=result;
    for(std::size_t i=0;i<4;++i)
        if(!Compose(base[i],Context<float>(ctx,0x1c+4*i),Context<float>(ctx,0x2c+4*i),row[i],next[i]))return false;
    result=next;
    return ValidValues(result);
}
inline void RatingsHook(float* p0,float* p1,float* p2,float* p3,float* p4,uintptr_t ctx){
    const auto& rt=GetRuntime();
    Call(rt,kResolver,p0,p1,p2,p3,p4,ctx);
    if(!netEnabled.load()||!ctx||!p0||!p1||!p2||!p3||!p4)return;
    const auto actor=Context<uintptr_t>(ctx,0);
    if(!actor||Context<uint32_t>(ctx,8)!=101)return;
    Binding b{};
    {std::unique_lock lock(combatMutex,std::try_to_lock);if(!lock||actor!=source.actor)return;b=source;}
    Heap heap;if(!StillOwned(heap,b))return;
    ++sourceCalls;
    const auto slot=ContextSlot(heap,actor,ctx);
    if(slot<0){++slotMisses;return;}
    Values base{};
    if(!ReadBase(rt,heap,ctx,{*p0,*p1,*p2,*p3,*p4},base)){++rowMisses;return;}
    // A fixed slot identity replaces strict attack-context hashes.
    // No need to observe the same swing on the sender first.
    const auto now=Clock::now();
    std::unique_lock lock(combatMutex,std::try_to_lock);
    if(!lock||source.actor!=actor||source.profile!=b.profile)return;
    history[std::size_t(slot)]={SlotKey(std::size_t(slot)),base,now};
    ++capturedBase;
}
inline void HitHook(float* p0,float* p1,float* p2,float* p3,float* p4,uintptr_t ctx){
    const auto& rt=GetRuntime();
    Call(rt,kResolver,p0,p1,p2,p3,p4,ctx);
    if(!netEnabled.load()||!ctx||!p0||!p1||!p2||!p3||!p4)return;
    const auto actor=Context<uintptr_t>(ctx,0);
    if(!actor)return;
    Binding b{};
    {std::unique_lock lock(combatMutex,std::try_to_lock);if(!lock)return;
     for(const auto& target:targets)if(actor==target.actor){b=target;break;}}
    Heap heap;if(!StillOwned(heap,b))return;
    ++remoteCalls;
    // Keep spell/alternate paired formulas native until separately verified.
    if(Context<uint8_t>(ctx,0x5c)!=0){++misses;return;}
    const int slot=ContextSlot(heap,actor,ctx);
    if(slot<0){++slotMisses;++misses;return;}
    Values base{};Key key{};int32_t age=0;
    const auto now=Clock::now();
    const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-b.at).count();
    if(b.at==Clock::time_point{}||elapsed<0||!Get(b.packet,std::size_t(slot),key,age,base)||
       !(key==SlotKey(std::size_t(slot)))||elapsed+age>kMaxAge){
        ++packetMisses;++misses;return;
    }
    Values output{*p0,*p1,*p2,*p3,*p4};
    if(!ApplyBase(rt,heap,ctx,base,output)){++rowMisses;++misses;return;}
    if(!netEnabled.load()||!StillOwned(heap,b))return;
    // Four attack components entering the native hit payload. The fifth
    // and the entire collision/defence/target-HP path stay native.
    *p0=output[0];*p1=output[1];*p2=output[2];*p3=output[3];
    ++appliedBase;
}
inline void Refresh(const Runtime& rt,const Heap& heap,Clock::time_point now){
    if(hooks.load()!=2||!netEnabled.load())return;
    Binding b{};
    {
        std::unique_lock lock(combatMutex,std::try_to_lock);
        if(!lock||!source.actor||now<nextRefresh)return;
        b=source;nextRefresh=now+std::chrono::milliseconds(250);
    }
    if(!StillOwned(heap,b)||!TextTarget(rt,rt.main.Addr(kRefreshRatings))||
       !heap.Contains(heap.Read<uintptr_t>(b.actor+0x7d8),0x24)||
       !heap.Contains(heap.Read<uintptr_t>(b.actor+0x248),0x10))return;
    // Run the same native rating routine the game uses for its status panel.
    // No emulation of attribute scaling and no calls under combatMutex.
    ++refreshes;Call(rt,kRefreshRatings,b.actor);
}
inline uint64_t FindCall(const Runtime& rt,uint64_t begin,uint64_t end){
    uint64_t found=0;unsigned count=0;
    for(uint64_t pc=begin;pc<end;pc+=4){
        if(!TextTarget(rt,rt.main.Addr(pc)))return 0;
        uint32_t op=0;std::memcpy(&op,reinterpret_cast<const void*>(rt.main.Addr(pc)),4);
        const uint32_t expected=0x94000000u|(uint32_t((int64_t(kResolver)-int64_t(pc))/4)&0x03ffffffu);
        if(op==expected){found=pc;++count;}
    }
    return count==1?found:0;
}
inline void Install(Runtime& rt){
    const auto ratings=FindCall(rt,0x307e1c,0x308094);
    const auto hit=FindCall(rt,0x5f38fc,0x5f3d90);
    if(!ratings||!hit){
        LOGW("MimicCombat","resolver callers missing: ratings=%lx hit=%lx",(unsigned long)ratings,(unsigned long)hit);return;
    }
    auto patch=[&](uint64_t site,const void* callback){
        const uint32_t expected=0x94000000u|(uint32_t((int64_t(kResolver)-int64_t(site))/4)&0x03ffffffu);
        std::string error;
        if(rt.main.HookCall(site,expected,callback,&error)){++hooks;return;}
        LOGW("MimicCombat","resolver hook %lx: %s",(unsigned long)site,error.c_str());
    };
    patch(ratings,reinterpret_cast<const void*>(&RatingsHook));
    patch(hit,reinterpret_cast<const void*>(&HitHook));
    LOGI("MimicCombat","native status/attack call-site hooks %u/2",hooks.load());
}
}
