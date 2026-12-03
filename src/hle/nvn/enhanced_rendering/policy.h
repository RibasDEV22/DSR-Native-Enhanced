#pragma once
#include <cstdint>
namespace dsr::enhanced_rendering {
// Central opt-in policy. Guest composition is not an optional effect.
enum Effect : uint32_t { Grade = 1, Glow = 2, Detail = 4, Vignette = 8, VisualTest = 16, Bloom = 32, Exposure = 64 };
template<class Config> constexpr bool BypassNativeOptional(const Config& c) {
    return !c.original_post_fx;
}
template<class Config> constexpr uint32_t Effects(const Config& c) {
    if (!c.enhanced_post_fx) return 0;
    return (c.enhanced_grade ? Grade : 0u) | (c.enhanced_glow ? Glow : 0u) |
           (c.enhanced_detail ? Detail : 0u) | (c.enhanced_vignette ? Vignette : 0u) |
           (c.enhanced_visual_test ? VisualTest : 0u) |
           (c.enhanced_bloom ? Bloom : 0u) | (c.enhanced_exposure ? Exposure : 0u);
}
constexpr bool IsNativeBloom(uint64_t h) {
    return h == 0xc3d56b6401ccb572ull || h == 0x512397bbc420f850ull ||
           h == 0x9b44066e84ff04c6ull || h == 0x82aa25701a19c22bull;
}
} // namespace dsr::enhanced_rendering
