# Reforged Shadows V1.3

Reforged Shadows is the always-active receiver backend from startup, independent
of developer access. Graphics > Shadow quality remains available, including
Off; the old backend toggle and legacy shadow_compare settings are ignored.
Original shadow atlas generation, quality presets and per-draw compatibility
fallbacks remain intact. This does not imply every draw is replaced.

## Reference and new filter
V1.2 commit e055f10be8e919ac9c50556b350c27e76f03ce0f was visually
reported equivalent to original shadows on Xclipse/RADV at effective
quality 2. That is a player observation, not pixelwise verification.
Keep the four explicit depth comparisons, verified power-of-two atlas
specialization, original comparison polarity, LOD, offsets and PCF.
No DrefGather until visual equivalence can be established.

V1.3 uses an analytic cross filter: average the bilinear PCF evaluated at
+/- radius along each axis. Reuse the four original comparison samples;
at radius <= 0.5 at most one additional texel column and row is needed
(two comparisons per axis). Additional taps are clamped at the internal
atlas seams after guest offset; the reference samples are not altered.
No random jitter, global strength adjustment or new render pass.

Effective quality 1: radius 0.5 atlas texels.
Effective quality 2: radius 0.30 atlas texels.
Effective quality 3: reference PCF, radius zero.
Only the first eligible static TEX per verified slot receives the
four additional comparisons; other instructions retain reference PCF.
A predicated instruction may not execute in every fragment. Uniform
comparison neighborhoods keep the same value; thin shadow features can
still soften. Away from atlas seams, the analytic filter is continuous
across texel cells. Not a blocker-search/physical penumbra algorithm.
Cost: +4 comparisons maximum per static slot, not per lookup; no runtime
size query or division. Higher GPU cost than V1.2 medium is possible.
No modifications to AO, DOF, motion blur, HUD, lighting, bias, projection,
alpha discard or original shadow map generation. Legacy fallback retained.

## Diagnostics and tests
Header: reforged_backend=explicit_pcf_v4. Draw mask reforged_wide means
softened code was emitted, not that every fragment executed it.
Summary adds occluded, prepass_skipped, deferred and other to account
for unqueued receiver attempts. Existing culling is not changed.
Host tests compare analytic axis formula against direct interpolation
for all binary comparison patterns, 101 fractional positions per preset,
including cell boundaries and uniform intensity. GPU correctness and
performance still require A/B tests with identical scene/settings.
