#include "runtime/mimic_death/death_controller.h"
#include "runtime/mimic_animation/animation_native.h"

namespace dsr::player_mimic::death {
using namespace runtime_access;
using namespace animation;
namespace {
struct DeathLease {
    std::atomic<uintptr_t> actor{0},slots{0};
    std::atomic<int32_t> id{-1};
    std::atomic<uint32_t> mask{0};
    std::atomic<uintptr_t> profile{0};
    std::atomic<int32_t> key{-1};
    std::atomic<int64_t> expires{0};
};
std::array<DeathLease,kNetPeers+1> deathLeases{};
}
void ProtectDeath(const Heap& heap,uintptr_t actor,uintptr_t slots,int id,int index,uint32_t mask){
    if(index< -1||index>=int(kNetPeers)||id<0||!slots||
       !heap.Contains(actor,0x510)||heap.Read<int32_t>(actor+0x388)>1)return;
    const auto& rt=GetRuntime();const auto live=ReadLivePlayerTable(rt,heap);
    if(!live||!IsolatedAnimation(rt,heap,live.local,actor)||Slots(heap,Component(heap,actor))!=slots)return;
    auto& lease=deathLeases[size_t(index+1)];
    lease.actor=actor;lease.id=id;lease.slots=slots;lease.mask=mask;
    lease.profile=heap.Read<uintptr_t>(actor+0x508);lease.key=heap.Read<int32_t>(actor+0x500);
    lease.expires=TickStamp()+250;
}
void ClearDeath(int index){
    if(index< -1||index>=int(kNetPeers))return;
    auto& lease=deathLeases[size_t(index+1)];lease.expires=0;lease.slots=0;lease.actor=0;
}

std::optional<uint64_t> SuppressPlay(uintptr_t slots,int32_t slot,bool overlay){
    if(!networkPlay&&slots&&slot>=0&&slot<=28&&slots!=updateLocalSlots.load()){
        const auto stamp=TickStamp();
        for(auto& lease:deathLeases){
            if(lease.slots.load()!=slots||lease.expires.load()<stamp||!(lease.mask.load()&(1u<<slot)))continue;
            Heap heap;const auto actor=lease.actor.load();
            const auto& rt=GetRuntime();const auto live=ReadLivePlayerTable(rt,heap);
            if(!live||!IsolatedAnimation(rt,heap,live.local,actor)||
                slots==Slots(heap,Component(heap,live.local))||
                !heap.Contains(actor,0x510)||heap.Read<int32_t>(actor+0x388)>1||
                heap.Read<uintptr_t>(actor+0x508)!=lease.profile.load()||
                heap.Read<int32_t>(actor+0x500)!=lease.key.load()||
                Slots(heap,Component(heap,actor))!=slots)continue;
            const auto wanted=lease.id.load();
            if(wanted>=0){
                if(!overlay&&(slot==0||slot==14))return uint64_t(uint32_t(wanted))|(uint64_t(uint32_t(slot))<<32);
                return uint64_t(0x1effffffffull); // retired conflicting layer, no fake active handle
            }
        }
    }
    return {};
}
} // namespace dsr::player_mimic::death
