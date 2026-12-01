#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <vector>
namespace dsr::world_sync {
// Only metadata crosses the network in the initial read-only protocol.
// No pointers, raw flag banks, save data or native function addresses.
constexpr size_t kProbeWords=8;
using Probe=std::array<int32_t,kProbeWords>;
// map, flag manager ready, two bank sizes, candidate reset stage,
// candidate bonfire animation, object manager ready, ObjAct manager ready.
inline bool Valid(const Probe& p) {
    auto bit=[](int32_t x){return x==0||x==1;};
    return p[0]>0&&bit(p[1])&&p[2]>=0&&p[2]<=1048576&&p[3]>=0&&p[3]<=1048576
        &&(p[1]||(p[2]==0&&p[3]==0))&&p[4]>=-1&&p[4]<=5&&p[5]>=-1&&p[5]<=1
        &&bit(p[6])&&bit(p[7]);
}
// Candidate layout; no mutation permitted until per-build gameplay validation.
constexpr uint64_t kFlags=0x22bed78,kObjects=0x22d46e8,kObjAct=0x22d45f8;
constexpr uint64_t kBonfireContext=0x22c25e8;
constexpr uint64_t kFlagRead=0x11e834,kFlagWrite=0x11e444,kFlagValueRead=0x11eaf0,kFlagValueWrite=0x11e934;
constexpr uint64_t kResetCandidate=0x2079f0,kWarpCandidate=0x142458;
// Native EMEVD WarpPlayer dispatcher calls 142458 with area/block and
// a region entity ID; -1 requests the map's native default spawn region.
constexpr uint64_t kWarpEventContext=0x22bed90,kWarpCommit=0x1451c4;
inline bool SupportedJoinWarpMap(uint32_t map){
    if((map&0xffffu)!=0)return false;
    switch(map>>16){
        case 0x0a00:case 0x0a01:case 0x0a02:case 0x0b00:
        case 0x0c00:case 0x0c01:case 0x0d00:case 0x0d01:case 0x0d02:
        case 0x0e00:case 0x0e01:case 0x0f00:case 0x0f01:case 0x1000:
        case 0x1100:case 0x1200:case 0x1201:return true;
        default:return false;
    }
}
// Native rest dispatcher case 0x36 calls this request; game update owns stages 1..5.
constexpr uint64_t kRequestReset=0x323130;
// Native bonfire case 0x36: recover character separately from resetting world.
// 308290 demonstrates the three bounded resource setters; 306AFC refills
// eligible goods, spell uses and applies the native rest effects.
constexpr uint64_t kRecoverCharacter=0x306afc,kSetHealth=0x2cf8cc,
    kSetResource2=0x2cfa1c,kSetResource3=0x2d513c;
constexpr uint64_t kBonfireTable=0x22ca868,kBonfireRefill=0x21891c;
inline bool RestCharacterType(uint32_t type){return type==0||type==1||type==8;}
inline bool ValidRefill(int amount){return amount>=1&&amount<=20;}
inline bool ValidRestResources(int hp,int maxHp,int max2,int max3){
    return hp>0&&maxHp>=hp&&maxHp<=100000&&max2>=0&&max2<=100000&&max3>=0&&max3<=100000;
}
constexpr uint64_t kObjectRebuildCandidate=0x3cbdd8,kObjectAnimation=0x3d0d1c,kObjectTime=0x3d0e78;
// Burgh EMEVD 11010621. The object and its activator are distinct map parts.
constexpr int32_t kBurghMap=0x0a010000,kGateEvent=11010621,kGateObject=1011121,kGateLever=1011120;
constexpr int32_t kGateClosedAnimation=3,kGateOpenAnimation=4;
enum class GatePhase : int32_t { Unknown=-1, Closed=0, Opening=1, Open=2 };
inline bool GateReached(GatePhase target,GatePhase actual){
    return target!=GatePhase::Unknown&&(actual==target||(target==GatePhase::Opening&&actual==GatePhase::Open));
}
inline bool ValidGate(int32_t map,int32_t event,int32_t revision,int32_t phase,int32_t elapsed,int32_t duration){
    if(map!=kBurghMap||event!=kGateEvent||revision<=0)return false;
    if(phase==int32_t(GatePhase::Opening))return duration>0&&duration<=30000&&elapsed>=0&&elapsed<duration;
    return (phase==int32_t(GatePhase::Closed)||phase==int32_t(GatePhase::Open))&&elapsed==0&&duration==0;
}
// EMEVD 2005[02] (RequestObjectRestoration): script wrapper 143F94
// invokes 3D02BC after resolving the object. Distinct from ObjAct reconstruction.
constexpr uint64_t kRestoreObject=0x3d02bc,kObjectVtable=0x1b07a50;
constexpr uint32_t kDestroyedObject=0x1000;
constexpr int kMaxMapObjects=8192,kPropsPerFrame=8;
inline bool PhysicalProp(int16_t maxHp,uint8_t p9,uint8_t p10,uint32_t flags){
    // Only breakable, non-animated, non-ladder, non-moving physical props.
    const auto kind=flags&0x300;
    // 3D2C40 sets destroy bit then clears 0x900, including the live damage bit.
    // Broken candidates still require an independently observed intact identity.
    return maxHp>0&&(p9&2)&&!(p9&0x84)&&!(p10&4)&&
           (kind==0x100||(kind==0&&(flags&kDestroyedObject)!=0));
}
inline bool BrokenProp(int16_t hp,uint32_t flags){return hp==0&&(flags&kDestroyedObject)!=0;}
inline bool ValidObjectHandle(uint32_t handle,unsigned block,unsigned index){
    return handle!=0xffffffffu&&((handle>>20)&255)==block&&(handle&0xfffff)==index;
}
constexpr uint64_t kWorldInfo=0x22d4720,kBlockIndex=0x358918,kEventGate=0x22cf920,kEventManager=0x22ca418;
// Only report observed stages; a missing bit is not proof a stage did not run.
inline unsigned StageMask(unsigned mask,int stage) {
    return stage>=0&&stage<=5?mask|(1u<<stage):mask;
}
inline bool CompletedCycle(unsigned mask) {return (mask&0x3e)!=0&&(mask&1)!=0;}
inline bool ValidBlock(int32_t index,int32_t count,int32_t entries){
    return count>0&&count<=256&&index>=0&&index<count&&entries>=0&&entries<=512;
}
}
