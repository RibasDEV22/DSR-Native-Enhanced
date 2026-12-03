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

### Persistent recovery and host receipts

Continuous requests use a snapshot-bounded 1200 ms lease; stale snapshots cannot explicitly retire a pose or start a new one-shot. Auxiliary repeats and paired upper tracks use bounded recovery after observed missing playback rather than an indefinite cached request. Native controller arbitration, trigger ledgers, and transport packet sizes remain unchanged. The tests cover policy decisions, not device playback.

The host publishes a bounded recent ring of observed HP reductions from registered remote Mimics against the verified NPC class, with a monotonic process-local sequence, map and logical player generation. Java resolves the attacker to the current roster, sends the receipts on the existing reliable channel and deduplicates host receipts on clients. Receipts are diagnostics only: no enemy pointers, target matching, HP subtraction, PvP, or enemy health replication. Both sides continue local native calculation; discrepancies remain possible until a stable cross-world enemy identity and authoritative state protocol are implemented. Only verified native BL sites are patched. No claim of complete coverage of native hit routes or additional target classes.

### Frame-owned action expiry and low-priority receipt protocol v2
Action masks are recomputed on the frame thread. When an action releases a slot the last valid snapshot may restore continuous states without replaying its triggers. Exact requested or source-resolved identity is required for a confirmed repeating clip; native playback and bounded phase correction remain separate from action ownership. Policy tests cover identity, release and lease cases. Runtime timing and animation variants require device tests.

Receipt v2 is bounded to eight entries per batch, with per-player cumulative acknowledgements, a room epoch, reconnect deduplication and low-priority sends only on spare gameplay channel capacity. A native receipt epoch rejects in-flight results after a reset. Receipts are best-effort diagnostics, not a complete reliable enemy state protocol; the ring can expire, and no cross-world enemy identity or PvP authority is asserted. Update both peers for v2. The previous native target-class filter remains intentionally conservative.

### Terminal Mimic animation lifecycle
Zero HP from the actual offline actor or a validated remote-owner snapshot enters a team-independent terminal state. Stop ordinary animation replay and remote slot ownership, avoid movement/equipment/HP copying, preserve native death processing, and retire after observed one-shot completion (minimum 1.8 s) or a 6 s cleanup bound. A remote-only fallback may submit a stable new one-shot from the actual zero-HP source snapshot if no native motion has progressed; no assumed death asset ID. Respawn requires a fresh positive-HP snapshot after retirement. Offline bots rely on native death selection. Map/identity/session loss still takes precedence for safety. Device validation is needed for native clip selection, special death variants, and timing.

Death revision: documented `a00_1600` is used as an explicit experimental fallback for a zero-HP owned replica (source: https://darksoulsdebug.wikidot.com/animation-ids). It is not claimed to be the normal melee variant. The full-body one-shot uses the existing native play ABI, with a short terminal-only lease for slots 0/14; no live-player animation authority changes. Progress and timeout counters persist after retirement; resource availability and actual playback require device validation.

### Dedicated death module
`runtime/mimic_death` owns terminal state, playback, leases and persistent diagnostics. The ordinary animation controller only delegates terminal suppression and clears the lease during remote lifetime transitions. The proven HP-staging and network wire format are unchanged. See `phase3/MIMIC_DEATH.md` for the native resolver research and next steps.

### Completed trigger pose release
The online frame controller now explicitly retires only an owned, matching, resolved one-shot after its native track reports completion (or a verified repeating variant after its existing deadline). A pending, unresolved or still-playing non-loop is never stopped based solely on elapsed time. Changed requests and unresolved tracks past the existing deadline drop only old bookkeeping, never the replacement clip. The native stop uses the already-established slot API, with a two-stop frame budget and 500 ms retry gate. Paired actions retain the finished partner until the other completes or its original deadline. The trigger ledger is preserved, and continuous arbitration is reconsidered immediately after release. Diagnostics report released poses, claims and retries. Scope: remote playback only; no changes to locomotion selection, rates, trigger tokens, offline bot playback, terminal lifecycle, or HAC transition trial. Device validation is still required; a retained native pose is a candidate explanation, not a confirmed visual root cause.
