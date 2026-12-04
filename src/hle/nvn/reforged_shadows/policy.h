#pragma once
#include <cstdint>

namespace dsr::reforged_shadows {

// Versioned host-side policy; guest matrices, bias, images and compare ops
// are deliberately not part of the filter. Lighting may consume visibility
// independently of this legacy occlusion convention.
inline constexpr uint32_t kFilterVersion = 4;
// Power-of-two atlas sizes allow exact reciprocal specialization.
constexpr bool ValidAtlasSize(uint32_t n) {
    return n >= 256 && n <= 2048 && (n & (n - 1)) == 0;
}
// In atlas texels: low is softer, medium gently softens, high is
// the V1.2 visual reference. At most one TEX per slot gets extra taps.
constexpr float SoftRadius(uint32_t q) {
    return q == 1 ? 0.5f : q == 2 ? 0.30f : 0.0f;
}
constexpr float Mix(float a,float b,float t) { return a+(b-a)*t; }
constexpr float Bilinear(float a,float b,float c,float d,float x,float y) {
    return Mix(Mix(a,b,x),Mix(c,d,x),y);
}
// Mean of linear interpolation at t +/- radius. For radius <= .5,
// only one of those positions can leave the central texel interval.
constexpr float AxialWeight(float t,float radius) {
    const float d=t<1-t?t:1-t;
    return radius>d ? (radius-d)*0.5f : 0.0f;
}
constexpr float AxialSoft(float a,float b,float outer,float t,float radius) {
    const float near=t<.5f?a:b, far=t<.5f?b:a;
    return Mix(a,b,t)+AxialWeight(t,radius)*(outer-2.0f*near+far);
}
constexpr uint32_t EffectiveQuality(uint32_t requested, uint32_t size) {
    if (!requested || !size) return 0;
    const uint32_t resolution_quality = size <= 512 ? 1 : size <= 1024 ? 2 : 3;
    return requested < resolution_quality ? requested : resolution_quality;
}
// A 2x2 atlas is identified by aligned half-size producer viewports, not the address.
constexpr uint32_t AtlasTile(float x, float y, float w, float h, uint32_t size) {
    if (size < 256 || size > 2048 || size % 2) return 0;
    const float half = float(size / 2);
    if (w != half || h != half || (x != 0 && x != half) || (y != 0 && y != half)) return 0;
    return 1u << ((x == half ? 1u : 0u) + (y == half ? 2u : 0u));
}
constexpr bool IsAtlas(uint32_t tiles) { return tiles && (tiles & (tiles - 1)); }
constexpr float Saturate(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
constexpr float Visibility(float occlusion, float strength = 1.0f) {
    return 1.0f - Saturate(occlusion) * Saturate(strength);
}
} // namespace dsr::reforged_shadows
