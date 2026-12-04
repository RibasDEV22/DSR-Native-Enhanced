# DSR Native Enhanced — Performance engineering roadmap

## Wave 1: low-risk CPU and frame pacing
- Make sleep-site profiling opt-in; existing explicit profile=1 remains respected. Set profile=0 in settings for representative benchmarks.
- Replace pipeline compile completion polling with per-job condition variables; preserve the 2.5 ms budget and the mandatory one-shot wait.
- Avoid initializing texture workers for single jobs and wake only as many helpers as needed for small batches.
- Reduce FPS overlay text updates and guard zero-duration percentile samples.

## Wave 2: measure and prioritize
Use the existing detailed FPS overlay and opt-in CPU profiler. Record identical camera route, map, resolution, refresh, graphics options, power mode, temperature, online/offline and shader cache state. Test cold and warm cache independently, repeat at least three times. Compare median frame time, p95/p99, 1% low, CPU/GPU time, RSS, upload bytes, pipeline waits, submissions and thermal status. A 60 FPS budget is 16.67 ms. Avoid equating intentional pacing waits with CPU bottlenecks.
- CPU: profile guest sleep/futex/clock overhead, command decoding, draw preparation, descriptor hashing, texture conversion, geometry prehash. Evaluate PGO and ThinLTO in isolated builds; no fast-math globally, no forced thermal/clock changes. Use the OS scheduler; compare affinity modes.
- GPU: compare Xclipse system driver, present modes, barriers, render pass counts, bandwidth and GPU timestamps. Keep depth/stencil and visibility correctness. Do not enable async skipping, FP16, or relaxed barriers blindly. Cache/prewarm observed pipelines and validate driver cache identity. Optimize enhanced bloom/composite and exposure with pixel comparisons; preserve HUD, fog and particles.
- Memory: measure stream flush frequency, staging buffers, geometry eviction, texture cache hit rate, allocation pressure; tune sizes by device memory tier. Reuse scratch storage; validate fence ownership and resource lifetimes. No unbounded caches.
- Multiplayer: measure JNI/network and world-registry costs at idle, host-only and with peers. Use versioned delta/state coalescing for unchanged snapshots where protocol allows; never drop one-shot events or change authority. Keep offline hooks dormant where possible. Do not touch warp, combat, mimic animation semantics or world authority without targeted regression tests.
- Android: inspect touch/compositor overlay cost, logcat/file I/O, GC, activity lifecycle and sustained thermal behavior; reduce debug output when not requested. Evaluate ADPF hints using actual thread IDs and measured work, with API/runtime fallback.

## Acceptance
Compare identical routes in Asylum, Burg and a particle-heavy scene; validate menus, textures, lighting, fog, HUD, camera transitions, saves, audio, 30/60 FPS and existing multiplayer flows. Test at least 15 minutes sustained on Galaxy A56 and a second GPU family if available. Reject visual defects, lost events, crashes, increased memory pressure or worse p99. Build success is not a device benchmark. No claimed FPS gains without measurements.

## Wave 2 implementation — CPU hot paths
- Exact 64-bit conversions for normal time values, wide fallback for extreme values.
- Reuse clock tick in offline polling; refresh after existing sleep only.
- Nonblocking event/semaphore probes avoid reading the clock; preserve locking and auto-clear/permit semantics.
- Global epoch wake skips kernel syscall when no registered waiter; SC registration and expected-value check prevent lost wake.
- Affinity watchdog honors backoff before querying the kernel; no clock/thermal overrides.
- Optional compiler comparison: gradle assembleDebug -PdsrIpo=true. Default off pending ABI/TLS, APK and device benchmarks. PGO deferred until representative profiles are available.
- Standalone timing and wake protocol tests run before APK build. Compare CPU/GPU-bound scenes independently; no measured FPS gain yet.

## Wave 3 implementation — Vulkan command overhead
- Batch adjacent changed vertex bindings; preserve gaps, untouched bindings, draw order, index and instance state.
- Combine identical front/back stencil updates into a single command only when both need updating.
- Replace per-pass dynamically allocated framebuffer keys with fixed exact keys (render pass, size, attachment count and all views), including postprocessing; discard redundant newly created framebuffer on concurrent cache insertion.
- Bound submission handoff spin and block on a condition variable for slow recorder/driver work. GPU fence and resource-reuse rules are unchanged.
- Skip zero-length draw-packet copies. No shader precision, depth, barrier, render-pass compatibility, asynchronous pipeline policy or resolution changes.
- Exhaustive 16-binding masks and framebuffer-key regression tests run in CI. Benchmark command counts, CPU render/recorder time, p95/p99 and GPU time on Xclipse and Adreno before more invasive pass/barrier tuning.

## Wave 4 implementation — streaming and memory
- Copy uniforms then zero only alignment padding, preserving exact bytes and exposure modifications.
- Converted texture RAM cache uses O(1) LRU instead of FIFO, same 96 MiB payload limit; verified disk hits promote from ordinary memory to avoid repeated storage reads. No cache format or texture quality change.
- Count active background conversion against the three-job limit (24 MiB maximum payload per job); drop completed work when renderer is shutting down.
- Copy-worker completion uses bounded spin followed by condition variable; maintain original completion sequence before GPU submissions and guest writes. Recycle at most eight idle copy batches.
- Disk cache writer reuses batch metadata buffers, releases payloads when idle, fixes reservation accounting if a write fails while a producer copies.
- Test LRU, byte bounds, padding, disk roundtrip/promotion in CI. Profile cold/warm streaming, RSS, page faults and frame-time percentiles; no measured FPS gains yet. GPU heap suballocation and dynamic cache budget tuning deferred pending measurements.
