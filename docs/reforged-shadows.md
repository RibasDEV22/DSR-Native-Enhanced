# Reforged Shadows V1.2 (developer experiment)

Enable Graphics > Reforged Shadows > Native shadow filter (experimental).
Session-only, off by default, revoked with developer access, frame-boundary
activation. Guest shadow resolution settings unchanged.

## Evidence
The Switch 1.0.0 Xclipse/RADV trace at 1176x544 used a 1024x1024 atlas,
effective quality 2: 163 selected attempts, 126 applied draws, no queued
fallback, wide=0. The player observed weaker shadows. Queuing is not proof
of pixel equivalence. The geometry cache may recursively retry draws.

## Reference filter
Four explicit comparisons at legacy texel centers, LOD zero, same sampler
and offsets. Verified power-of-two single-level atlas size specializes
the cache key and shader: no per-lookup size query or divisions.
Medium/high keep reference interpolation to isolate the visual discrepancy
with DrefGather. No arbitrary intensity boost. Gather optimization is
deferred pending image equivalence; the root cause remains unproven.

Low quality widens one static TEX per verified slot using four extra outer
taps. Blend is bounded by 0.35, fades to zero at texel-cell boundaries,
and clamps added taps to the internal atlas seam after guest offset.
Uniformly lit/shadowed neighborhoods remain unchanged. Other TEX calls
use four taps; original gathers, arrays and cube comparisons untouched.
Extra taps may cost GPU time; no measured speedup. No new passes/textures
or changes to shadow generation, projection, receiver bias, alpha discard,
AO/DOF/motion blur/HUD. Legacy pipeline fallback remains available.

## Validation
Header: reforged_enabled, reforged_backend=explicit_pcf_v3.
Draw fields: reforged_shadow, reforged_wide, reforged_atlas_size,
reforged_reason, shadow_slot7_lookups. Summary separates attempts,
queued receivers, applied, wide, fallback, retry and not_queued.
Compare toggle off/on at identical camera, render resolution, atlas size
and driver. At effective quality 2/3 compare strength against legacy;
at 1 inspect contact shadows and seams. Measure median/p95 GPU times.
No device-side equivalence or FPS gain claimed. No executable offsets.
