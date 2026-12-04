# Reforged Shadows V1.1 (developer experiment)

Enable Graphics > Reforged Shadows > Native shadow filter (experimental).
The session-only toggle is off by default and revoked with developer access.
It applies at frame boundaries. Existing guest shadow resolution settings
are unchanged. The filter is emitted directly as Vulkan SPIR-V.

## Runtime evidence and conservative eligibility
A Switch 1.0.0 trace showed slot 7 (mask 0x80) consuming an original 2048x2048
depth atlas, with two observed 1024x1024 producer viewports. Scene depth was
a different image. Small indexed draws and alpha-tested/blended materials
also used that atlas; index count and blending alone do not identify HUD.
V1.1 requires slot 7, indexed world geometry, one color target with depth,
and a distinct original square depth resource observed as a depth-only
producer with at least two aligned half-size viewports since the depth clear.
This is not a proof of cascade semantics. Other atlas layouts or builds may
fall back; no executable offsets or hardcoded guest addresses are used.

## Native filter
For unique simple depth TEX lookups, low/medium/high use two broad, three
medium, or four tight weighted gathers. Widened taps are clamped to the
original side of the internal atlas seam (not the outer texture border).
For repeated or offset TEX lookups, use a single equivalent weighted
gather per eligible instruction, preserving original offsets and the
existing base-LOD behavior. This avoids multiplying the game's kernel;
these lookups do not gain extra preset blur yet. Original TLD4 gathers,
arrays and cube comparisons are unchanged. No fullscreen pass or extra
texture. No changes to projection, receiver bias, generation, alpha discard,
AO/DOF/motion blur/HUD. Legacy pipeline fallback during compilation/failure.
The shader still returns the original comparison polarity; the common
visibility helper remains available for future lighting.

## Validation
Capture Native Render Profiler with the toggle enabled. Header:
reforged_enabled, shadow_quality, shadow_compare, unlit. Draw fields:
reforged_candidates, reforged_shadow (applied mask), reforged_wide,
reforged_reason, shadow_slot7_lookups (2 means two or more).
Summary counts all queued material draws, including those omitted from
individual trace lines. A nonzero applied count proves the variant was
queued, not that the GPU rendered it correctly. Compare visually and use
median/p95 GPU time in repeatable scenes; compare diagonal/thin shadows,
atlas seams, foliage, and different GPUs. No performance gain is claimed.
