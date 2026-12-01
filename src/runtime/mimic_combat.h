#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace dsr::player_mimic::combat {
// Switch 1.0.0: native attack calculation main+0x30b864 -> main+0x379564.
// Only the five scalar inputs read by the latter routine; no pointers or inventory.
inline constexpr std::array<std::size_t,5> kOffsets{0x58,0x60,0x68,0x70,0x84};
using Stats=std::array<int32_t,kOffsets.size()>;
inline constexpr Stats kMissing{-1,-1,-1,-1,-1};
inline constexpr bool Valid(const Stats& stats) {
    for(std::size_t i=0;i<stats.size();++i)
        if(stats[i]<(i==stats.size()-1?0:1)||stats[i]>99)return false;
    return true;
}
inline constexpr Stats Normalize(const Stats& stats) {
    return Valid(stats)?stats:kMissing;
}
}
