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
} // namespace dsr::player_mimic::runtime_access
