#pragma once
#include <atomic>
#include <chrono>
#include <cstring>
#include "arch/arch.h"
#include "hle/os/heap.h"
#include "runtime/player_reader.h"
#include "runtime/runtime.h"
namespace dsr::player_mimic::runtime_access {
using Clock = std::chrono::steady_clock;
using player_reader::InRange;
inline std::atomic<bool> hasInstance{false}, netEnabled{false}, netHosting{false};
inline constexpr uint64_t kAnimationKeyValid = 0x8d110;
inline constexpr auto kFollowDelay = std::chrono::milliseconds(750);
inline bool TextTarget(const Runtime& rt, uintptr_t address) {
    return InRange(rt.main.Addr(rt.main_nso.text.mem_offset), rt.main_nso.text.size, address, 4) && address % 4 == 0;
}

struct Heap {
    uintptr_t base = 0;
    size_t size = 0;
    Heap() { hle::os::GuestHeapRange(&base, &size); }

    bool Contains(uintptr_t address, size_t bytes, size_t alignment = 8) const {
        return base && address % alignment == 0 && InRange(base, size, address, bytes);
    }
    template<class T> T Read(uintptr_t address) const {
        T result{};
        if (Contains(address, sizeof(T), alignof(T))) memcpy(&result, reinterpret_cast<const void*>(address), sizeof(T));
        return result;
    }
};

template<class Result = void, class... Args>
Result Call(const Runtime& runtime, uint64_t offset, Args... args) {
    return arch::GuestCall<Result>(reinterpret_cast<const void*>(runtime.main.Addr(offset)), args...);
}

template<class T>
void Write(uintptr_t address, const T& value) {
    memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}


inline uintptr_t Component(const Heap& heap, uintptr_t actor) {
    if(!actor || !heap.Contains(actor,0x50))return 0;
    const auto p = heap.Read<uintptr_t>(actor + 0x48);
    return heap.Contains(p, 0x48) ? p : 0;
}
inline uintptr_t Controller(const Heap& heap, uintptr_t actor) {
    const auto c = Component(heap, actor);
    if (!c) return 0;
    const auto p = heap.Read<uintptr_t>(c + 0x40);
    return heap.Contains(p, 0x600) ? p : 0;
}
// The native slot zero, not a cached animation address, defines local ownership.
struct LivePlayerTable {
    uintptr_t manager=0, entries=0, local=0, profile=0;
    explicit operator bool() const { return local!=0; }
};
inline LivePlayerTable ReadLivePlayerTable(const Runtime& rt,const Heap& heap) {
    if(rt.main_nso.build_id_hex!=player_reader::kSwitch100BuildId)return {};
    uintptr_t manager=0;
    std::memcpy(&manager,reinterpret_cast<const void*>(rt.main.Addr(0x22cf620)),sizeof(manager));
    if(!heap.Contains(manager,0x68)||heap.Read<int32_t>(manager+0x30)!=6)return {};
    const auto entries=heap.Read<uintptr_t>(manager+0x38),local=heap.Read<uintptr_t>(manager+0x60);
    if(!heap.Contains(entries,6*0x38)||!heap.Contains(local,0x510)||
       heap.Read<uintptr_t>(entries)!=local||heap.Read<uintptr_t>(local)!=rt.main.Addr(0x1b02b20))return {};
    const auto profile=heap.Read<uintptr_t>(local+0x508);
    if(!heap.Contains(profile,0x640))return {};
    return {manager,entries,local,profile};
}
inline bool RegisteredMimic(const Runtime& rt,const Heap& heap,const LivePlayerTable& live,
                            uintptr_t actor,uintptr_t profile=0,int32_t key=-1) {
    if(!live||!actor||actor==live.local||!heap.Contains(actor,0x510)||
       heap.Read<uintptr_t>(actor)!=rt.main.Addr(0x1b02b20))return false;
    const auto actualProfile=heap.Read<uintptr_t>(actor+0x508);
    const auto actualKey=heap.Read<int32_t>(actor+0x500);
    if(!heap.Contains(actualProfile,0x640)||actualProfile==live.profile||
       actualKey<32760||actualKey>32766||(profile&&profile!=actualProfile)||
       (key>=0&&key!=actualKey))return false;
    for(size_t i=1;i<6;++i)
        if(heap.Read<uintptr_t>(live.entries+i*0x38)==actor)return true;
    return false;
}
inline bool IsolatedAnimation(const Runtime& rt,const Heap& heap,uintptr_t local,uintptr_t actor) {
    const auto live=ReadLivePlayerTable(rt,heap);
    if(!live||live.local!=local||!RegisteredMimic(rt,heap,live,actor))return false;
    const auto src=Component(heap,local),dst=Component(heap,actor);
    if(!src||!dst||src==dst)return false;
    const auto ss=heap.Read<uintptr_t>(src+0x18),ds=heap.Read<uintptr_t>(dst+0x18);
    if(!heap.Contains(ss,0x1338)||!heap.Contains(ds,0x1338)||ss==ds)return false;
    const auto lc=Controller(heap,local),rc=Controller(heap,actor);
    return !lc||!rc||lc!=rc;
}
} // namespace dsr::player_mimic::runtime_access
