# Enhanced Rendering — diagnostic phase

No rendering behavior is replaced in this phase. Enable Developer Mode and Detailed diagnostic files, restart the game, and leave detailed logging enabled for the diagnostic session. Disable it for normal gameplay and benchmarks. Existing frame capture (L3 + R3) records target images, constants, and GPU timestamps where supported. Disable Lighter post-processing / Disable bloom when investigating the original pipeline; use original graphics settings and keep shadow quality on.

Collect the generated files in Download/DSRNative/logs:
- dsr_shaders_*.bin: original Maxwell shaders/control data (existing).
- dsr_spirv_*.bin: exact translated SPIR-V before Vulkan module creation, translator failures, variant IDs and resource metadata (new). Limited to 256 MiB per process; includes shaders translated during the session, not unseen assets or unsupported stages.
- dsr_frame_*.bin: existing frame render-target snapshots.
- Detailed logs: shader trace and shader inputs lines join captured draw/pass, shader hash, variant, targets, textures, blend/depth and HUD candidate. Existing GPU timestamps are pass-level, not per shader. Draw tracing shares the existing 1500-draw capture limit; image captures have their existing limits. HUD candidate is heuristic only; sharp is existing sharp-HUD redirection. Guest targets can be reused, so interpret addresses within each capture.

Run `python tools/unpack_shader_diagnostics.py dsr_spirv_DATE.bin shader_export` on a PC. The output includes .spv files and manifest.json. SPIRV-Tools can disassemble/validate modules separately (a magic header check is not full validation).

DSV1 record: 82 little-endian u32 header words, then spirv_word_count * 4 bytes, then error_bytes UTF-8 bytes. Header words: magic DSV1, version 1, header words, hash low/high, variant low/high, stage (0 vertex, 1 fragment, 0xffffffff failed), success, word count, error length, cbuf/texture/shadow/image/input/flat/output masks, shader flags (depth/discard/point size/primitive ID bits 0..3), instruction count, integer/signed attribute masks, translation options (depth range bit 0, alpha func bits 4..7, debug bit 8, depth func bits 12..), debug slot, 18 constant buffer sizes, 32 texture dimensions, 8 image dimensions (dimension enum in low byte, array bit 8).

Capture title menu, loading, HUD off/on, inventory, outdoor daylight, dark interior, fog, bonfire, effects, multiple maps, different resolutions and both supported game builds where available. Keep the baseline unchanged. Compare pass dependencies and outputs before any bypass. Never classify UI solely by full-screen geometry or the HUD heuristic. Do not upload extracted proprietary shader binaries to the repository; share privately for analysis.
