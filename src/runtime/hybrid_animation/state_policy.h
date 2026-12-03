#pragma once
#include <cstdint>

namespace dsr::player_mimic::hybrid_animation {
inline constexpr uint32_t kStateStride=0x48;
inline constexpr uint32_t kMaxStates=65535;
// Derived from the Switch 1.0.0 index resolver. Fail closed on unknown
// counts, misaligned records, and addresses outside the bounded table.
constexpr int32_t StateIndex(uintptr_t base, uintptr_t current, uint32_t count) {
    if(!base||!current||!count||count>kMaxStates||current<base)return -1;
    const auto delta=current-base;
    if(delta%kStateStride||delta/kStateStride>=count)return -1;
    return static_cast<int32_t>(delta/kStateStride);
}
static_assert(StateIndex(0x1000,0x1000,3)==0);
static_assert(StateIndex(0x1000,0x1048,3)==1);
static_assert(StateIndex(0x1000,0x1090,3)==2);
static_assert(StateIndex(0x1000,0x10d8,3)==-1);
static_assert(StateIndex(0x1000,0x1049,3)==-1);
static_assert(StateIndex(0x1000,0xff8,3)==-1);
static_assert(StateIndex(0,0,0)==-1);
static_assert(StateIndex(0x1000,0x1000,65536)==-1);
} // namespace dsr::player_mimic::hybrid_animation
