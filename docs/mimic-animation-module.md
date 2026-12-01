# PlayerMimic animation module

The runtime owns actor identity and network transport; the animation module owns per-actor playback state, native hooks, clip clocks, continuous states and trigger replay. No extra thread or network message is introduced. Native replay remains on the existing guest frame thread, with the original rate limits and command budget.

- `animation_controller.h/.cpp`: lifecycle and layer arbitration.
- `animation_state.h`: offline and remote per-actor states.
- `animation_native.h/.cpp`: playback hooks, resources, registration and diagnostics.
- `animation_timeline.h/.cpp`: clip clocks, native track reads and network snapshot capture.
- `animation_continuous.h` and `animation_continuous_playback.h`: persistent state policy and playback/recovery.
- `animation_trigger.h` and `animation_trigger_playback.h`: one-shot tokens and playback.
- `network_animation.h`: compatibility include for existing tests.

Keep warp, appearance, equipment and world events out of this directory. The actor updates changed grip selectors before remote animation playback; normal appearance/effects cadence is unchanged. Only confirmed live/pending network-owned base-layer slots are protected from competing native requests; overlays and other slots remain native. Manual ticking follows measured local cadence with a one-local-tick guard. Phase correction is forward-only, bounded, and limited to verified slow looping tracks with matching source tokens and independent clocks. Triggers are still snapshot-based; no new network protocol is introduced. Preserve wire layout (123 words plus existing optional hints), native hook callsites and independent native slots. The APK workflow runs a standalone policy test before building; this is not a substitute for two-device gameplay.

Regression matrix: hold idle/walk/run 15 seconds; switch walk/run and return to idle; repeat the same trigger twice; perform upper-body actions during movement; recover after a short snapshot gap; disconnect/rejoin; verify existing warp and world events. Check animation counters and frame rate. Do not shorten recovery throttles or change native hook flags when fixing a persistent-state bug without a separate test.

Action arbitration: an accepted one-shot owns its native slot across later bool snapshots until its destination track ends (bounded grace for missing/stalled tracks). Retire old owned repeat requests rather than dropping their metadata; suppress only competing repeat requests in the action/suspension mask. Independent upper/lower source layers remain eligible. Test walk → full-body action → walk, idle → action → idle, and upper-body action during lower-body locomotion.
