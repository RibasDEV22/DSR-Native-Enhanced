#pragma once
#include <cstdint>

namespace dsr::reforged_shadows {

// Versioned host-side policy; guest matrices, bias, images and compare ops
// are deliberately not part of the filter. Lighting may consume visibility
// independently of this legacy occlusion convention.
inline constexpr uint32_t kFilterVersion = 2;
struct Tap { float x, y; };
struct Kernel { uint32_t count; Tap taps[4]; };

// Two broad, three medium, four tight bilinear PCF footprints. Fixed
// offsets avoid temporal noise. Radius is in actual image-view texels.
// Low is intentionally softer; its diagonal footprint is a V1 trade-off.
constexpr Kernel FilterKernel(uint32_t quality) {
    if (quality <= 1) return {2, {{-0.90f,-0.90f},{0.90f,0.90f},{0,0},{0,0}}};
    if (quality == 2) return {3, {{0,0.75f},{-0.649519f,-0.375f},{0.649519f,-0.375f},{0,0}}};
    return {4, {{-0.35f,0},{0.35f,0},{0,-0.35f},{0,0.35f}}};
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
