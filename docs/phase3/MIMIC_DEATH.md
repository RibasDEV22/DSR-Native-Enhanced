# Mimic Death — native resolver investigation

## Evidence and current state
- Switch 1.0.0 profile only. Device feedback confirmed staged HP can allow death playback, but not consistently.
- Fatal replica damage is staged through the verified native HP setter observer. Logical HP is zero while the replica's native presentation HP can stay at one. Real player HP is not staged.
- Action ESD (c0000.esd.dcx) controls character state transitions in DS1; TAE entries schedule clip-specific events. The exact Switch DSR death-selector function and state IDs are not established by the PC/debug documentation.
- The documented damage-level table distinguishes impact direction and elemental attributes; its death-animation column is explicitly incomplete. Do not infer a death variant from damage magnitude or simply use a stun ID.
- Existing static mapping: hit calculation 0x2d6ea0, hit application 0x2d7adc, HP setter 0x2cf8cc; component+0x198 behavior candidate, component+0x40 animation controller; 0x2a50e4 component play and 0x96818 slot consumer. These are observed playback/reaction paths, not a proven death-selector ABI.

## Module boundary
death_controller.h: terminal state and public interface.
death_controller.cpp: terminal animation selection/playback, progress and cleanup.
death_lease.cpp: short protection lease isolated from normal movement/attack arbitration.
Combat retains HP authority. PlayerMimic retains actor ownership, spawn and removal. The animation module exposes its verified playback primitives and delegates terminal lease checks only.

## Next investigation
1. Obtain the original matching Switch executable and character action/animation metadata from the user's own local game copy. No binary supplied in this turn. Trace the reaction branches from 0x2d7adc to the behavior dispatcher and animation request sites. The existing hook at the HP setter alone cannot reveal why an animation was chosen.
2. Record a bounded trace of actual local death events with identity, prior and subsequent controller handles, request key, resolved clip ID, flags, slot/layer, native clock and timestamp. Correlate with HP transition, but never assume every one-shot following zero HP is a death clip.
3. Compare ordinary melee, knockdown, environmental/fall, status-effect, and scripted death cases in-game. Identify the actual native selection function or ESD transition and verify its signature before invocation. Do not retain pointers to transient hit payloads.
4. Offline: run the validated native reaction selector against the isolated actor, or capture the resulting request before graph shutdown. Preserve staged presentation HP. Online: owner-selected death event wins; eventually add a versioned sequence/epoch with deduplication, map and identity validation. Keep normal snapshot interpolation separate. No transport changes yet.
5. Confirm playback using the resolved track and advancing clock, then retire only after completion or explicit bounded failure. Current fallback 1600 remains experimental; replace only after evidence. Current implementation marks a submission before track creation and needs a bounded retry policy in the next functional change.
6. Validate normal/invader/host/ally, both local and remote ownership, missing/late packets, map transitions, and no regressions in live loops/triggers.

## References
- https://soulsmodding.wikidot.com/reference:ds1-dmg-level-info
- https://soulsmodding.com/doku.php?id=format:esd
- https://soulsmodding.wikidot.com/format:tae
- https://darksoulsdebug.wikidot.com/animation-ids

This commit is a module extraction and research plan, not a confirmed native death resolver. No changes to combat, server, save format or network packet sizes.

### Native observation milestone
Added a bounded read-only trace of non-looping base/upper requests emitted while the local actor has zero HP or an owned replica is staged. Distinguishes native requests from suppressed requests, excludes module-owned replay, records resolved local layer IDs, and retains diagnostic entries after respawn. These events are evidence only, not automatic death classification. Added three-attempt recovery policy for an absent track after 700 ms; never reissue a matching or already advancing track. Remote candidate observation waits for independent samples rather than immediately committing to fallback. Actual native selector, alternate death variants and a dedicated network death event are still pending. No combat arithmetic changes or new unverified addresses.

### Immediate terminal priority
Removed the 200/450 ms initial delay and the independent-snapshot wait. On the first validated terminal frame, the module retires only verified competing controller layer slots, submits a one-shot to slots 0/14, and binds valid packed handles using the same +0x78/+0x70 layer path as normal network playback. A short terminal lease prevents retired layers from reclaiming the graph, and missing tracks retry after 250 ms (maximum 3 submissions, no restart once advancing). No new guest addresses, no damage arithmetic changes. The remote owner must still confirm zero HP; network latency and actual graph scheduling remain. The fallback asset and exact native death variant are still experimental.

### Exclusive death and completion-relative retirement
Terminal ownership now covers all 29 verified native request slots, including overlay requests; existing conflicting live/pending tracks are stopped once, and 0/14 are replaced by the terminal clip. Real local slots and other actors remain excluded. The two resolved death tracks are monitored independently for progress and completion. Once observed completion is recorded, the terminal lease stays active for 700 ms, then removal is requested. The watchdog is now based on eight seconds without actual progress, not total time since death, and is only exceptional cleanup. Resource/identity loss and native graph behavior still require device validation. No damage arithmetic or living playback changes.

### Native reaction classifier bridge (Switch 1.0.0)
Recovered matching NSO build ID 5A797A3A5DA6C4F3 and verified decompressed text SHA-256 against header. Decompilation of 0x2a714c reads actor HP via 0x2a74dc twice, choosing terminal reaction code 2 or conditional 9 when HP is nonpositive, then calls 0x296f34. Exact BL instructions verified at 0x2a71c8 (940000c5), 0x2a7234 (940000aa) and 0x2a741c (97ffbec6). Hook only those sites, not the global HP getter. Return logical zero only for an identity-validated staged replica; native actor remains at HP 1. Observe opaque reaction code/category/classification and extra word after the original store. The bounded in-memory catalog learns a completed non-looping local terminal track with matching native request; requires two consistent observations and rejects conflicting entries. This is empirical, not definitive TAE classification. Owner snapshot takes precedence online. Existing fallback remains when no validated candidate is available. No actual ESD/TAE resources were available, so full variant mapping and persistent catalog are not established. Do not invoke a guessed state transition. Existing terminal exclusivity, layer binding, 700 ms hold, retry and combat arithmetic unchanged.

### Paired actions and cause-specific fallback
The documented DS1 paired-action family and weapon-category critical offsets are recognized only while a resolved non-looping track is active. Terminal takeover waits for that sequence, not for idle. The 1600 landing fallback is restricted to an observed falling animation. Owner samples exclude paired/falling tracks; a context-matched catalog or native request emitted after fatal reaction classification 2/9 can nominate an experimental combat reaction. If no candidate exists, report unresolved instead of selecting an unrelated landing animation; the existing watchdog handles cleanup. References: https://darksoulsdebug.wikidot.com/animation-ids and https://soulsmodding.com/doku.php?id=ds1-refmat:attack-animation-schema. Normal playback and completion + 700 ms hold unchanged.
