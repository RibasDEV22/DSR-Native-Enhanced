# HAC 0.1 — native state observer

First functional foundation for the Hybrid Animation Controller. This is a read-only experimental observer, not a replacement playback backend. Switch 1.0.0 only (exact Build ID and instruction signatures). No new hooks, guest calls, writes, transport messages, or save changes. Legacy animation, combat, movement, world sync, spawn and terminal lifecycle remain unchanged.

## Evidence
The supplied original NSO was decompressed and all three segment hashes matched. Encoder candidate 0x2958d8 and application candidate 0x294d38 reference a machine pointer at controller +0x28 + layer*0x20. The state-index routine at 0x9754f8 loads the pair at machine +0x20/+0x28 and branches to 0x976cf8; the latter uses table +8, table +0x10, and a 0x48-byte stride. The observer reproduces the bounded index lookup rather than calling either native candidate. The raw controller counter at +0x38/+0x58 is shown without asserting complete bit semantics.

## Test
1. Enable developer access and open HAC Research, which uses the existing runtime acquisition panel.
2. Start acquisition, return to the game, alternate idle/walk/run/stop and other normal character actions; copy the report.
3. Spawn an offline bot in the existing panel, repeat the sample; copy the report. No state replay is added in this release.
4. Test with a consenting peer in a private DSR NE room; both players can copy reports. Test map transition and reconnect.
5. Look for two valid indexes for each actor, independent machine objects/controllers, table counts and whether records are shared. A different table is not by itself a failure. Readable indexes do not establish an invocation ABI or compatible state semantics.

The diagnostic shares the existing developer acquisition gate and cadence (10 Hz native research; UI report rate separately configurable). It resets baselines on map, acquisition epoch, actor, generation, or controller/machine changes. A stale report expires via the existing diagnostic path. Fast state changes can be missed. Only validated owned replicas are sampled; no native pointers are transmitted. Pure index bounds are checked by compile-time assertions.

Next: validate live state structures and state semantics, then design a separately gated playback experiment. Do not call the candidate encoder or application function until their context and side effects have been verified. Do not remove mimic_death until native completion is demonstrated in gameplay.
