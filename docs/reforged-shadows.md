# Reforged Shadows V1 (developer experiment)

Enable Graphics > Reforged Shadows > Native shadow filter (experimental).
The session-only toggle is off by default and revoked with developer access.
It applies at frame boundaries. Shadow quality continues to use the existing
guest setting (map resolution changes still require the normal restart).
Low/medium/high choose two broad, three medium, or four tight weighted
depth-gather footprints, bounded by the actual source resolution.
The low two-footprint diagonal is a deliberate initial trade-off; inspect
diagonal and thin-geometry edges. Gather counts are not physical reads or
measured GPU savings. The filter is emitted directly as Vulkan SPIR-V;
there is no fullscreen pass, extra texture, or guest shadow-map modification.

Eligibility: single simple comparison TEX per slot, 2D non-array base LOD,
no explicit offset, verified GREATER compare, single-level square depth image
observed as a depth-only producer, distinct world-depth consumer with opaque
single color output. The producer classification is conservative and still
heuristic; unknown or multiple lookups retain current filtering. No changes
to alpha discard, projections, original receiver bias, depth rasterization,
AO/DOF/motion blur/HUD, or the existing off/unlit behaviors.
The original module remains available during compilation or pipeline failure.
Driver-specific visual errors require turning the developer option off.
No GPU benchmark or original-shader semantic validation is claimed.
The common visibility convention is 1 - occlusion * strength, ready for
future native lighting; the legacy output stays in the game's compare polarity.

Validation: capture Native Render Profiler before/after at fixed resolution
and camera. Inspect draw lines reforged_shadow (hex slot mask) and
reforged_shadow_quality. If all masks are zero, the classifier did not find
a supported receiver; do not infer a successful visual replacement.
Compare median/p95 GPU time, diagonal stair steps, temporal stability,
foliage/contact shadows, HUD and AO. Repeat on Xclipse, Adreno and Mali,
and separately on Switch builds 1.0.0 and 1.0.3. No executable offsets used.
