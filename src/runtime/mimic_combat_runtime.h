#pragma once
#include "runtime/mimic_combat.h"
#include "runtime/mimic_runtime_access.h"
#include "loader/dynamic_thunks.h"
#include "common/log.h"
#include <algorithm>
#include <mutex>
#include <limits>

namespace dsr::player_mimic::combat {
using namespace runtime_access;
inline constexpr uint64_t kNativeAttack=0x30b864,kBodyExcluded=0x2d4ac0,kAttackRow=0x5f34dc;
// Ghidra relocations 7101b02cd8 and 7101b03560 both point to 710030b864.
// Both player vtables dispatch +0x1b8 from the real attack resolver 0x378fa0.
inline constexpr std::array<uint64_t,2> kVtableSlots{0x1b02cd8,0x1b03560};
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
inline std::array<Sample,kSlots+kRecent> history{};
inline std::atomic<unsigned> hooks{0},capturedBase{0},capturedExact{0},appliedBase{0},appliedExact{0},misses{0};

inline void Reset(){
    std::lock_guard lock(combatMutex);
    source={};sourceMap=0;targets={};history={};
}
inline void SetSource(uintptr_t actor,uintptr_t profile,uint32_t map){
    std::lock_guard lock(combatMutex);
    if(source.actor!=actor||source.profile!=profile||sourceMap!=map){
        source={actor,profile};sourceMap=map;history={};targets={};
    }
}
inline void Suspend(std::size_t index){
    std::lock_guard lock(combatMutex);if(index<targets.size())targets[index]={};
}
inline void Bind(std::size_t index,uintptr_t actor,uintptr_t profile,const Packet& packet,Clock::time_point at){
    std::lock_guard lock(combatMutex);
    if(index<targets.size())targets[index]={actor,profile,packet,at};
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
template<class T> T Context(uintptr_t context,std::size_t offset){
    T value{};std::memcpy(&value,reinterpret_cast<const void*>(context+offset),sizeof(T));return value;
}
inline Key Hash(const uint32_t* words,std::size_t count){
    uint32_t a=2166136261u,b=0x9e3779b9u;
    for(std::size_t i=0;i<count;++i){a=(a^words[i])*16777619u;b^=words[i]+0x9e3779b9u+(b<<6)+(b>>2);}
    return {int32_t((a&0x7fffffffu)|1u),int32_t((b&0x7fffffffu)|1u)};
}
inline int Slot(const Heap& heap,uintptr_t actor,int32_t selector){
    if(selector>=0&&selector<=3)return selector;
    if(selector!=-2&&selector!=-1)return -1;
    const auto eq=heap.Read<uintptr_t>(actor+0x7d8);
    if(!heap.Contains(eq,0x14))return -1;
    const int active=heap.Read<int32_t>(eq+(selector==-2?0xc:0x10));
    return active>=0&&active<=1?active*2+(selector==-1?1:0):-1;
}
struct Attack {
    Key exact{},base{};
    int slot=-1;
    uint32_t row=0,table=0;
    bool neutral=false,ordinary=false;
};
inline Attack Describe(const Heap& heap,uintptr_t actor,uintptr_t ctx){
    Attack out{};
    if(!ctx||Context<uintptr_t>(ctx,0)!=actor)return out;
    const auto selector=Context<int32_t>(ctx,0x4c),otherSelector=Context<int32_t>(ctx,0x54);
    const auto weapon=Context<uint32_t>(ctx,0x50),other=Context<uint32_t>(ctx,0x58);
    const auto flags=uint32_t(Context<uint8_t>(ctx,0x5c))|(uint32_t(Context<uint8_t>(ctx,0x5d))<<8)|
                     (uint32_t(Context<uint8_t>(ctx,0x68))<<16);
    const auto type=Context<uint32_t>(ctx,0x14),element=Context<uint32_t>(ctx,0x18);
    out.row=Context<uint32_t>(ctx,8);out.table=Context<uint32_t>(ctx,0xc);
    if(out.row>0x7fffffffu||out.table>1)return out;
    out.slot=Slot(heap,actor,selector);
    const int alt=Slot(heap,actor,otherSelector);
    const uint32_t keys[]={out.row,out.table,type,element,uint32_t(out.slot>=0?out.slot:selector),weapon,
        uint32_t(other==0xffffffffu?0xffffffffu:alt>=0?uint32_t(alt):uint32_t(otherSelector)),other,flags};
    out.exact=Hash(keys,sizeof(keys)/sizeof(keys[0]));
    // Exclude special weapon pairs, projectiles, and alternate damage formulas from the neutral fallback.
    out.ordinary=out.slot>=0&&weapon<=0x7fffffffu&&(other==0xffffffffu||other==weapon)&&
                 (flags&0xff00ffu)==0;
    if(out.ordinary){
        const uint32_t baseWords[]={uint32_t(out.slot),weapon,flags};
        out.base=Hash(baseWords,3);out.neutral=out.row==0x65&&out.table==1;
    }
    return out;
}
inline bool RowRates(const Runtime& rt,const Heap& heap,const Attack& a,std::array<float,4>& rates){
    if(!TextTarget(rt,rt.main.Addr(kAttackRow)))return false;
    alignas(16) std::array<std::byte,32> descriptor{};
    Call(rt,kAttackRow,descriptor.data(),a.table,a.row);
    uintptr_t row=0;std::memcpy(&row,descriptor.data()+8,8);
    if(!heap.Contains(row,0x46,2)&&!InRange(rt.main.base(),rt.main.size(),row,0x46))return false;
    for(std::size_t i=0;i<4;++i)rates[i]=Context<uint16_t>(row,0x3e + i*2)*.01f;
    return true;
}
inline bool ReadBase(const Runtime& rt,const Heap& heap,const Attack& a,uintptr_t ctx,const Values& native,Values& result){
    std::array<float,4> row{};
    if(!RowRates(rt,heap,a,row))return false;
    result={};
    for(std::size_t i=0;i<4;++i)
        if(!DecodeBase(native[i],Context<float>(ctx,0x1c+4*i),Context<float>(ctx,0x2c+4*i),row[i],result[i]))return false;
    return ValidValues(result);
}
inline bool ApplyBase(const Runtime& rt,const Heap& heap,const Attack& a,uintptr_t ctx,const Values& base,Values& result){
    std::array<float,4> row{};
    if(!RowRates(rt,heap,a,row))return false;
    // Preserve the fifth, not-yet-classified output in the fallback; exact samples preserve all five.
    for(std::size_t i=0;i<4;++i)
        if(!Compose(base[i],Context<float>(ctx,0x1c+4*i),Context<float>(ctx,0x2c+4*i),row[i],result[i]))return false;
    return ValidValues(result);
}
inline bool FreshRecord(const Binding& b,std::size_t index,Key wanted,Clock::time_point now,Values& result){
    Key key;int32_t age;Values v;
    if(!wanted.Valid()||!Get(b.packet,index,key,age,v)||!(key==wanted)||b.at==Clock::time_point{})return false;
    auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-b.at).count();
    const int32_t maxAge=index<kSlots?kMaxAge:650;
    if(elapsed<0||elapsed+age>maxAge)return false;
    result=v;return true;
}
inline bool StillOwned(const Heap& heap,const Binding& b){
    return b.actor&&b.profile&&heap.Contains(b.actor,0x510)&&heap.Contains(b.profile,0x640)&&
        heap.Read<uintptr_t>(b.actor+0x508)==b.profile;
}
inline void AttackHook(uintptr_t actor,float* p0,float* p1,float* p2,float* p3,float* p4,uintptr_t context){
    const auto& rt=GetRuntime();
    const auto original=[&]{Call(rt,kNativeAttack,actor,p0,p1,p2,p3,p4,context);};
    if(!netEnabled.load()||!actor||!context||!p0||!p1||!p2||!p3||!p4){original();return;}
    Binding binding{};bool local=false;
    {
        std::unique_lock lock(combatMutex,std::try_to_lock);
        if(lock){
            if(actor==source.actor){binding=source;local=true;}
            else for(const auto& target:targets)if(actor==target.actor){binding=target;break;}
        }
    }
    if(!binding.actor){original();return;}
    Heap heap;
    if(!StillOwned(heap,binding)||(Call<uint32_t>(rt,kBodyExcluded,actor)&1u)){original();return;}
    original();
    if(!StillOwned(heap,binding)||!netEnabled.load())return;
    const auto now=Clock::now();const auto a=Describe(heap,actor,context);
    if(!a.exact.Valid())return;
    Values values{*p0,*p1,*p2,*p3,*p4};
    if(!ValidValues(values))return;
    if(local){
        Values base{};const bool hasBase=a.neutral&&ReadBase(rt,heap,a,context,values,base);
        std::unique_lock lock(combatMutex,std::try_to_lock);
        if(!lock||source.actor!=actor||source.profile!=binding.profile)return;
        if(a.neutral){
            if(hasBase){history[std::size_t(a.slot)]={a.base,base,now};++capturedBase;}
        }else{
            std::size_t replace=kSlots;
            for(std::size_t i=kSlots;i<history.size();++i){
                if(history[i].key==a.exact){replace=i;break;}
                if(history[i].at<history[replace].at)replace=i;
            }
            history[replace]={a.exact,values,now};++capturedExact;
        }
        return;
    }
    Values exact{};bool found=false;
    if(!a.neutral)for(std::size_t i=kSlots;i<kSlots+kRecent;++i)
        if(FreshRecord(binding,i,a.exact,now,exact)){found=true;break;}
    if(found){values=exact;++appliedExact;}
    else {
        Values base{};
        if(!a.ordinary||!FreshRecord(binding,std::size_t(a.slot),a.base,now,base)||
           !ApplyBase(rt,heap,a,context,base,values)){if(!a.neutral)++misses;return;}
        ++appliedBase;
    }
    // Only the registered remote actor's native output arguments, never target HP.
    if(!netEnabled.load()||!StillOwned(heap,binding))return;
    *p0=values[0];*p1=values[1];*p2=values[2];*p3=values[3];*p4=values[4];
}
inline void Install(Runtime& rt){
    if(!TextTarget(rt,rt.main.Addr(kNativeAttack))||!TextTarget(rt,rt.main.Addr(kBodyExcluded)))return;
    const auto original=rt.main.Addr(kNativeAttack);
    for(auto slot:kVtableSlots){
        if(!InRange(rt.main.base(),rt.main.size(),rt.main.Addr(slot),sizeof(uintptr_t)))return;
        uintptr_t target=0;std::memcpy(&target,reinterpret_cast<const void*>(rt.main.Addr(slot)),8);
        if(target!=original)return;
    }
    const auto thunk=reinterpret_cast<uintptr_t>(loader::MakeDynamicThunk(reinterpret_cast<const void*>(&AttackHook),0));
    if(!thunk)return;
    // These relocated vtable entries are in the writable NSO data segment
    // (Ghidra .data starts at 0x1ae2000), not in rodata. Install before nnMain.
    // Preflight both slots before touching either, preserving atomic startup admission.
    const auto dataStart=uint64_t(rt.main_nso.data.mem_offset);
    const auto dataSize=uint64_t(rt.main_nso.data.size);
    for(auto slot:kVtableSlots)
        if(!InRange(dataStart,dataSize,slot,sizeof(uintptr_t)))return;
    for(auto slot:kVtableSlots){
        std::memcpy(reinterpret_cast<void*>(rt.main.Addr(slot)),&thunk,sizeof(thunk));
        ++hooks;
    }
    LOGI("MimicCombat","native attack virtual hooks %u/2",hooks.load());
}
}
