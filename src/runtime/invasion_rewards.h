#pragma once
#include "runtime/mimic_runtime_access.h"
#include "runtime/ground_items/ground_item_sync.h"
#include "common/log.h"
#include <array>
#include <mutex>
#include <vector>
#include <algorithm>

namespace dsr::player_mimic::rewards {
using namespace runtime_access;
inline constexpr uint64_t kDataRoot=0x22cadc8,kDeathTransfer=0x12debc,kSoulDelta=0x269990;
inline constexpr int32_t kMaxSouls=999999999;
inline std::atomic<bool> hooked{false};
inline std::mutex mu;
using Stain=std::array<uint8_t,0x44>;
struct Data {
    uintptr_t actor=0,profile=0,stain=0;
    bool active=false;
    int32_t hp=0,souls=0,humanity=0,stainSouls=0,stainHumanity=0;
    Stain bytes{};
    explicit operator bool() const {return profile!=0;}
};
inline Data Read(const Runtime& rt){
    Heap heap;
    const auto live=ReadLivePlayerTable(rt,heap);
    if(!live||!heap.Contains(live.local,0x390))return {};
    uintptr_t manager=0;
    memcpy(&manager,reinterpret_cast<const void*>(rt.main.Addr(kDataRoot)),8);
    if(!heap.Contains(manager,0x50)||heap.Read<uintptr_t>(manager+0x10)!=live.profile)return {};
    const auto stain=heap.Read<uintptr_t>(manager+0x40);
    if(!heap.Contains(stain,0x44))return {};
    const auto flag=heap.Read<uint8_t>(manager+0x38);
    if(flag>1)return {};
    Data d{};
    d.actor=live.local;d.profile=live.profile;d.stain=stain;d.active=flag!=0;
    d.hp=heap.Read<int32_t>(live.local+0x388);
    const auto maxHp=heap.Read<int32_t>(live.local+0x38c);
    if(d.hp<0||maxHp<=0||maxHp>10000000||d.hp>maxHp)return {};
    d.souls=heap.Read<int32_t>(live.profile+0x94);
    d.humanity=heap.Read<int32_t>(live.profile+0x84);
    d.stainSouls=heap.Read<int32_t>(stain+0x38);
    d.stainHumanity=heap.Read<int32_t>(stain+0x34);
    d.bytes=heap.Read<Stain>(stain);
    if(d.souls<0||d.souls>kMaxSouls||d.humanity<0||d.humanity>99)return {};
    return d;
}
// Phase 0 awaiting verified local profile, 1 armed, 2 loss requested,
// 3 grant requested, 4 loss complete, 5 grant complete, -1 failed.
struct State {
    int32_t token=0,phase=-1,souls=0,humanity=0,resin=0;
    uintptr_t profile=0,stain=0;
    bool baselineActive=false,deathRecorded=false,seenDead=false;
    Stain baseline{},death{};
    int32_t deathSouls=0,deathHumanity=0;
    Clock::time_point deadline{},waitUntil{};
};
inline State state;
inline void Fail(const char* why){state.phase=-1;state.souls=state.humanity=state.resin=0;LOGW("InvasionRewards","%s",why);}
// The only native call site with flag=1 transfers the local player's
// held souls/humanity to the save-backed stain. Observe, never suppress it.
inline void DeathHook(uintptr_t event,uintptr_t actor,uint64_t flag,uint64_t a4,uint64_t a5,uint64_t a6,uint64_t a7,uint64_t a8){
    const auto& rt=GetRuntime();
    const auto before=Read(rt);
    dsr_guest_call8(reinterpret_cast<const void*>(rt.main.Addr(kDeathTransfer)),event,actor,flag,a4,a5,a6,a7,a8);
    if(!(flag&1)||!before||before.actor!=actor)return;
    const auto after=Read(rt);
    if(!after||after.profile!=before.profile||!after.active||after.souls||after.humanity||
       after.stainSouls<0||after.stainSouls>kMaxSouls||after.stainHumanity<0||after.stainHumanity>99)return;
    std::lock_guard lock(mu);
    if((state.phase!=1&&state.phase!=2)||state.profile!=after.profile)return;
    if(before.hp>0&&!state.seenDead)return;
    state.seenDead=true;state.deathRecorded=true;state.stain=after.stain;
    state.death=after.bytes;state.deathSouls=after.stainSouls;state.deathHumanity=after.stainHumanity;
    LOGI("InvasionRewards","captured round death stain souls=%d humanity=%d",after.stainSouls,after.stainHumanity);
}
inline void Install(Runtime& rt){
    if(rt.main_nso.build_id_hex!=player_reader::kSwitch100BuildId)return;
    uint64_t site=0;uint32_t opcode=0;unsigned matches=0;
    // FUN_7100144094: only direct BL to the flag=1 death-transfer function.
    for(uint64_t pc=0x144094;pc<0x1440d0;pc+=4){
        if(!TextTarget(rt,rt.main.Addr(pc)))break;
        uint32_t op=0;memcpy(&op,reinterpret_cast<const void*>(rt.main.Addr(pc)),4);
        const auto expected=0x94000000u|(uint32_t((int64_t(kDeathTransfer)-int64_t(pc))/4)&0x03ffffffu);
        if(op==expected){site=pc;opcode=op;++matches;}
    }
    std::string why;
    hooked=matches==1&&TextTarget(rt,rt.main.Addr(kSoulDelta))&&
        rt.main.HookCall(site,opcode,reinterpret_cast<const void*>(&DeathHook),&why);
    LOGI("InvasionRewards","death transfer hook matches=%u installed=%d %s",matches,int(hooked.load()),why.c_str());
}
inline std::vector<int32_t> Control(int action,int token,int souls,int humanity,int resin){
    std::lock_guard lock(mu);
    if(token<=0||!hooked.load())return {-1,0,0,0};
    if(action==1&&state.token!=token){
        if(state.phase==2||state.phase==3)return {-1,0,0,0};
        state={};state.token=token;state.phase=0;
    }
    if(state.token!=token)return {-1,0,0,0};
    if(action==2&&state.phase==1){
        state.phase=2;state.deadline=Clock::now()+std::chrono::seconds(90);
    }else if(action==3&&state.phase==1){
        if(souls<0||souls>kMaxSouls||humanity<1||humanity>3||resin<0||resin>1)return {-1,0,0,0};
        state.souls=souls;state.humanity=humanity;state.resin=resin;
        state.phase=3;state.deadline=Clock::now()+std::chrono::seconds(90);
    }else if(action==5&&state.phase==1){
        if(state.waitUntil==Clock::time_point{})state.waitUntil=Clock::now()+std::chrono::seconds(90);
    }else if(action==4&&(state.phase>=0&&state.phase<=3)){
        Fail("settlement canceled");
    }
    return {state.phase,state.souls,state.humanity,state.resin};
}
inline bool BlocksReturn(){
    std::lock_guard lock(mu);
    const auto now=Clock::now();
    return ((state.phase==2||state.phase==3)&&now<state.deadline)||(state.phase==1&&now<state.waitUntil);
}
inline void Tick(const Runtime& rt,bool loading){
    if(!hooked.load())return;
    std::lock_guard lock(mu);
    if(state.phase<0||state.phase>=4)return;
    if((state.phase==2||state.phase==3)&&Clock::now()>=state.deadline){Fail("settlement timed out");return;}
    if(loading)return;
    const auto d=Read(rt);
    if(!d)return;
    if(state.phase==0){
        if(d.hp<=0)return;
        state.profile=d.profile;state.stain=d.stain;state.baseline=d.bytes;
        state.baselineActive=d.active;state.phase=1;return;
    }
    if(d.profile!=state.profile){Fail("local character changed");return;}
    if(d.hp<=0)state.seenDead=true;
    if(state.phase==1)return;
    if(state.phase==2){
        // No unscoped stain edits: require the hook's exact captured record,
        // or an unchanged pre-round stain. A recovered stain is already in held currency.
        if(!state.seenDead)return;
        bool clearStain=false;
        if(d.active){
            if(state.deathRecorded&&d.stain==state.stain&&d.bytes==state.death)clearStain=true;
            else if(!state.deathRecorded&&state.baselineActive&&d.stain==state.stain&&d.bytes==state.baseline){}
            else {Fail("unidentified bloodstain; no debit");return;}
        }
        // If native death transfer has not run, wait for the living player.
        // That avoids leaving a new recoverable stain after confirming the debit.
        if(!state.deathRecorded&&d.hp<=0)return;
        if(clearStain&&(d.stainSouls<0||d.stainSouls>kMaxSouls||d.stainHumanity<0||d.stainHumanity>99)){Fail("invalid stain balance");return;}
        if(d.souls>0&&Call<int32_t>(rt,kSoulDelta,d.profile,-d.souls)!=-d.souls){Fail("native soul debit failed");return;}
        Write(d.profile+0x84,int32_t(0));
        if(clearStain){Write(d.stain+0x38,int32_t(0));Write(d.stain+0x34,int32_t(0));}
        const auto after=Read(rt);
        if(!after||after.profile!=d.profile||after.souls||after.humanity||
           (clearStain&&(after.stain!=d.stain||after.stainSouls||after.stainHumanity))){Fail("debit verification failed");return;}
        state.souls=d.souls+(clearStain?d.stainSouls:0);
        state.humanity=d.humanity+(clearStain?d.stainHumanity:0);
        state.resin=0;state.phase=4;
        LOGI("InvasionRewards","confirmed loss souls=%d humanity=%d",state.souls,state.humanity);
        return;
    }
    if(state.phase==3){
        if(d.hp<=0)return;
        const int amount=std::min(state.souls,kMaxSouls-d.souls);
        const auto granted=amount?Call<int32_t>(rt,kSoulDelta,d.profile,amount):0;
        // No retries of an uncertain insertion. Count the actual accepted goods.
        const int h=ground_items::GrantInvasionGood(rt,500,state.humanity);
        const int r=state.resin?ground_items::GrantInvasionGood(rt,311,state.resin):0;
        state.souls=std::max(0,granted);state.humanity=std::max(0,h);state.resin=std::max(0,r);
        state.phase=5;
        LOGI("InvasionRewards","grant souls=%d humanity=%d resin=%d",state.souls,state.humanity,state.resin);
    }
}
}
