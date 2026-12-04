#pragma once
#include <cstdint>
namespace dsr::enhanced_rendering {
// Central opt-in policy. Guest composition is not an optional effect.
enum Effect : uint32_t { Grade = 1, Glow = 2, Detail = 4, Vignette = 8, VisualTest = 16, Bloom = 32, Exposure = 64, MotionBlur = 128 };
template<class Config> constexpr bool BypassNativeOptional(const Config& c) {
    return !c.original_post_fx;
}
template<class Config> constexpr uint32_t Effects(const Config& c) {
    if (!c.enhanced_post_fx) return 0;
    return (c.enhanced_grade ? Grade : 0u) | (c.enhanced_glow ? Glow : 0u) |
           (c.enhanced_detail ? Detail : 0u) | (c.enhanced_vignette ? Vignette : 0u) |
           (c.enhanced_visual_test ? VisualTest : 0u) |
           (c.enhanced_bloom ? Bloom : 0u) | (c.enhanced_exposure ? Exposure : 0u) |
           (c.enhanced_motion_blur > 0 && !c.enhanced_unlit_test ? MotionBlur : 0u);
}
// Preserve native optical effects if the original path is enabled; do not stack
// a second bloom/exposure or two different sharpening operators.
constexpr uint32_t CompositeEffects(uint32_t effects, bool original, bool rcas) {
    if (effects & VisualTest) return VisualTest;
    if (original) effects &= ~(uint32_t(Bloom) | uint32_t(Glow) | uint32_t(Exposure) | uint32_t(MotionBlur));
    if (rcas) effects &= ~uint32_t(Detail);
    return effects;
}
enum DepthEffect : uint32_t { AmbientOcclusion = 1, DepthOfField = 2 };
template<class Config> constexpr uint32_t RequestedDepthEffects(const Config& c) {
    return c.enhanced_post_fx && !c.enhanced_visual_test && !c.enhanced_unlit_test ?
        (c.enhanced_ao ? AmbientOcclusion : 0u) | (c.enhanced_dof ? DepthOfField : 0u) : 0u;
}
// When native optional effects are on, wait for a compatible frame before replacing.
constexpr uint32_t ActiveDepthEffects(uint32_t requested, uint32_t armed, bool original) {
    return requested & (original ? armed : 3u);
}
// An unknown/invalid native value preserves the tested Enhanced fallback. An observed
// disabled effect never runs, even if the user selected it as an available replacement.
constexpr uint32_t GameControlledDepthEffects(uint32_t eligible, uint32_t observed) {
    const uint32_t valid = (observed >> 8) & 3u;
    return eligible & ((observed & 3u & valid) | (~valid & 3u));
}
constexpr bool IsNativeBloom(uint64_t h) {
    return h == 0xc3d56b6401ccb572ull || h == 0x512397bbc420f850ull ||
           h == 0x9b44066e84ff04c6ull || h == 0x82aa25701a19c22bull;
}
} // namespace dsr::enhanced_rendering
