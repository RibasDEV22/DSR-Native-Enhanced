# Phase 3 — Runtime Data Acquisition (Switch 1.0.0)

## Compatibility contract
Research target: **Dark Souls Remastered, Nintendo Switch, base game 1.0.0, ARM64, NSO exefs/main**.
Exact full NSO Build ID:
`5A797A3A5DA6C4F3468CB7C84E4DDE6300000000000000000000000000000000`.

**Multiplayer and Runtime Diagnostics are supported/tested only against this target. Other versions may fail or behave incorrectly.** The loader's ability to launch 1.0.3 does not establish Enhanced multiplayer compatibility. The 1.0.3 diagnostic profile (prefix DF3766A2BB651A3E822828ABF10B6F7B) is evidence-only, without a mapped player root. Never reuse 1.0.0 offsets on another build. Version text alone is insufficient; match the full ID for acquisition.

## Architecture and provenance
Implementation: [player_reader.cpp](../../src/runtime/player_reader.cpp), [header](../../src/runtime/player_reader.h), [Android panel](../../android/app/src/main/java/com/dsrnative/app/RuntimePanel.java).
Research used Ghidra ARM64 decompilation of the base NSO, static references and user gameplay observations on Galaxy A56. No game binaries or save contents are distributed. Offsets below are hexadecimal; main+ denotes module-relative address, other offsets are relative to the named object. All reads are local; no remote entities, guest function calls, game memory writes or synchronization in Phase 3.

## Player structure
| Field | Chain / type | Interpretation |
|---|---|---|
| Local entity | *(main+22CF620) → *(manager+60) | 64-bit pointers; experimental local player |
| HP | player+388, +38C | two signed 32-bit values, 0 <= current <= max |
| Spatial component | *(player+48) | 64-bit pointer |
| Transform | *(component+20) | 64-bit pointer |
| Orientation | transform+0..0F | four raw floats, **not confirmed quaternion** |
| Position | transform+10,+14,+18 | three finite floats X/Y/Z |
| Body | player+AC | signed 32-bit type: 0 human, 8 hollow, 1 white phantom, 2 black phantom; others raw |
| Equipment | *(player+7D8) | only with vtable main+1B02B20 or +1B033A8 |
| Effects | *(player+248) | active effect manager |

Static evidence: player resolver main+12381C, HP ratio main+2DE508, spatial getters main+29DBB4/+29DBEC, equipment virtual slot +320 → main+310210.

## Equipment
Read 19 signed 32-bit words starting at equipment+08. Indices 0 = grip (0 empty, 1 one-handed, 2 left two-handed, 3 right two-handed); 1/2 = active left/right selector (0 or 1); left slots 7/9, right 8/10; armor 15 head, 16 torso, 17 arms, 18 legs. Raw IDs preserved. Appearance heuristics: torso 1001000 dragon body; head 1000000 dragon head, 1010000 egg head, 1020000 advanced egg head. Equipment pointers and vtable rechecked before publishing.

## Animation
From spatial component: controller = *(component+40), owner = *(controller+08), slots = *(owner+18), tracks = *(slots+1310), clip pool = *(component+10). Pool count at +0, entries pointer at +8.
Upper/lower handles at controller+70/+78 contain generation and slot index (<=28). Slot record at slots+index*A8 must match generation; second word is track key. Low 16 bits select track (<=5), pointer at tracks+8+index*8. Track key at +0 must match; clip key at +150 (not the animation ID). Clip pool entry at entries+(key & FFFF)*78 must match key and be within pool count. Clip pointer at entry+20; binding at clip+8 must exist; signed ID at clip+0 must be nonnegative. Repeat lookup and discard changed layers. Evidence: main+298DE0, +297E08/+297E30, +303F5C, +8DD38.
Animation state/progress/speed are not resolved and are hidden in the current panel. Stamina is out of scope.

## Buffs and debuffs
Effect list head at manager+8; nodes are 0x48 bytes. Flags at node+14; ID at +28; param pointer +30; next +38, prev +40. Active when flags & 0x800C0003 == 0. Traversal bounded to 512 nodes, previous link checked, manager/head reread. Unknown IDs displayed as other active effects, not classified by guess. Classification is the curated effectLabels table in source (magic weapon, rings, resins, poison, toxin, bleed, curse and other effects); labels are not an exhaustive semantic catalog. Evidence: main+33E24C/+33E2CC.

## Map / world block
Independent manager slot main+22CF7A8. manager+28 signed selected index; manager+10 table pointer; table+18 signed count; table+20 entries pointer; entry = entries+index*68; unsigned 32-bit map ID at entry+8. Double sample compares manager, table, entries, index, count and ID. Zero/all-ones wait; invalid range or format rejected. High-to-low bytes format mAA_BB_CC_DD. Evidence: main+122444 (lookup), +2065C0 (MapName consumer), +3B1510 (format).
Names are block-level labels, not precise subzone detection; raw map ID always retained.

| Block | Label |
|---|---|
| m10_00 | Depths |
| m10_01 | Undead Burg / Parish |
| m10_02 | Firelink Shrine |
| m11_00 | Painted World |
| m12_00 | Darkroot Garden / Basin |
| m12_01 | Oolacile |
| m13_00 | Catacombs |
| m13_01 | Tomb of the Giants |
| m13_02 | Great Hollow / Ash Lake |
| m14_00 | Blighttown |
| m14_01 | Demon Ruins / Lost Izalith |
| m15_00 | Sen's Fortress |
| m15_01 | Anor Londo |
| m16_00 | New Londo / Valley of Drakes |
| m17_00 | Duke's Archives / Crystal Cave |
| m18_00 | Kiln |
| m18_01 | Northern Undead Asylum |

## Safety, lifecycle and validation
Module/committed guest heap bounds, alignment, overflow checks and kernel-mediated pread on read-only /proc/self/mem. No direct candidate pointer dereference. Session mutex protects attach/detach; local root/component/transform rechecked. This is not an atomic game-frame snapshot. Map failure does not invalidate other fields. Worker rates 1/5/10 Hz (default 5), pauses in background, report publication capped at 5 Hz. Overlay does not consume touches.
User reported existing fields working and successful map test; raw orientation semantics, exact subzones, effect completeness, other builds and full regression coverage remain unverified. Test damage/heal, movement, equipment, animations, transformations, effects, area transitions, death/warp and background/foreground. Compare performance with reader off/on. Do not promote another build without independent mapping and device validation.

## Commit trail
- [Player mapping](https://github.com/RibasDEV22/DSR-Native-Enhanced/commit/d20916acb16393a4fc7803229ba2cec087400bae)
- [Equipment](https://github.com/RibasDEV22/DSR-Native-Enhanced/commit/112412327d12eca309e32b66da17d8f3194ca1a5)
- [Animation](https://github.com/RibasDEV22/DSR-Native-Enhanced/commit/9945eeb9eee08a4575e8cbb0371bd3ab7588bd18)
- [Body/effects](https://github.com/RibasDEV22/DSR-Native-Enhanced/commit/a0c492f454d8df1b113ff43a73216a8a9daa4203)
- [Map](https://github.com/RibasDEV22/DSR-Native-Enhanced/commit/12163942bb4aa0d52ee2a0fe73b28d5a646bc51f)

## Phase 3B — offline spawn crash isolation
The base NSO was checked directly: the sole native caller of the slot constructor at main+2ecbfc is wrapper main+323da8 (binds via vtable+6a0). Its caller at main+6c45fc subsequently writes body type and dispatches vtable+140. The network-specific setup following that dispatch is not reproduced by this offline probe. The character position wrapper at main+2d33d4 forwards to the spatial component. Native profile lookup main+260898 must resolve the reserved profile before construction. Raw equipment and HP overrides are deferred while native creation is tested; the free profile does not necessarily have a populated inventory. Logs tagged PlayerMimic record numbered begin/end stages and are written without buffering. This does not establish the crash cause or guarantee offline construction; compare the last completed stage and the signal/PC/LR in the device run log. Test only with a disposable backup save and no multiplayer session.

### Follow-up: build 2ab24c7 device crash
All stages 00–10 completed, then HighGraphics faulted at main+8a95c0 with x0=0x2800, x1=0x39, x2=0. The immediately preceding call at main+8a95b8 is a no-op diagnostic with format "ID[0x%08X] -> H[0x%08X]"; it preserves x1/x2, establishing command ID 0x39 and graphics handle 0. The native handle decoder at main+8ac1f0 rejects handles without bit 31. Native player spawn calls vtable+0x88 (main+300d74) after body refresh; this writes entity+138, emits graphics command 0x39 when the model exists, and can resolve the handle from world-map entry+50. Model setup main+300bcc passes the stored handle back to that callback. The offline path now preflights the selected map's handle and checked HG writer chain, explicitly invokes the native callback and verifies the result. HP is logged after construction and body refresh and initialized from the local sample before returning to game updates; the reported death sound suggests but does not prove zero HP. No renderer-wide exception masking, raw inventory copying, or network/session changes. This is a targeted experimental fix; validate in offline gameplay with a backup save.

### Offline full-body probe after f57a55e
Device report: spawn survives and displays an idle face with collision; no visible body and no demonstrated damage/gravity. This confirms graphical context fix in one offline test, not multiplayer readiness. Static inspection found native packet 0x0a export main+269580 and import main+269730 (called at main+5be880); 20 equipment IDs are passed through main+2518f4, not a raw profile copy. Face data main+2697e8 copies 0x84 bytes to profile+4a0. Native actor initialization main+27f168 copies the 27 scalar appearance words from profile+2e8 to actor's equipment object. Native stats routine main+2ff970 reads max HP from profile+18 and current HP from profile+14. The offline probe now initializes those fields before construction, uses native packet round-trip validation, explicitly copies the resulting value-only equipment to the isolated actor object, preserves successful map graphics binding, and records two post-spawn observations (500 ms / 2 s). Does not implement gravity, damage authority, animation playback, or P2P. No whole-profile cloning or pointer sharing; restore changed slot data when removal is confirmed. Experimental: test with backup save and offline only.

### Offline mirroring experiment
Full body and equipment spawn observed by developer in c6ca79e, with enemy targeting observed separately offline. Native frame hook now samples isolated local/remote HP and optional pose at 20 Hz; appearance and supported effect reconciliation at 4 Hz. Follow is off by default; Runtime panel toggles both position and rotation, with a bounded 750 ms history, shortest-arc yaw interpolation and 1.25-unit lateral offset. Native orientation wrapper main+2d33a8 is used with the raw orientation vector (not quaternion). No local actor writes. Map/local-player changes or zero HP suspend/remove the owned probe instead of resurrecting a native dead actor. Native appearance import and refresh are change-triggered, not per frame. Effect apply main+2db620 and node removal main+33e2cc are used only for selected recognized effects; unknown effects, exact duration/stacking and buildup are not mirrored. Only bridge-added effects are removed by ID. The animation event dispatcher calls main+295a10 and +295bf4 at ten verified BL sites; hooks preserve the original call, capture scalar arguments for the local controller, and replay on the isolated mimic when both clip pools accept the key. Bounded event queue, delayed with movement if enabled. No shared animation pointers, no arbitrary slot copying. Playback coverage, precise animation speed/progress, non-event locomotion, damage semantics, all body types and effect completeness remain experimental/unimplemented. Test offline with a backup save; no P2P or server changes.

Follow-up hardening: map checks are throttled to 10 Hz; unreadable map suspends rather than removing immediately, while confirmed different map removes the owned probe. The supported effect allowlist matches the diagnostic reader's named IDs; rejected/transient applications are not retried until the local effect disappears. Removal is restricted to an observed bridge-added node and matching ID, never a pre-existing passive. Animation pool preflight covers the native lookup offsets. These are code-level checks, not device validation.

### Offline synchronization revision and health HUD
Pose target sampling runs on an 18 Hz monotonic cadence; render-frame smoothing lerps toward delayed target with shortest-arc yaw. HP uses native setter main+2cf8cc for positive values after updating max/profile, logging actual result rather than assuming success. Target zero no longer immediately despawns a still registered mimic; local zero still ends probe. Animation events now validate component+10 pools; additionally poll both native animation IDs, map the actual slot to native layer arguments using main+1fedce8/+1fedcf0, and replay changed supported IDs. Exact phase/speed and unsupported layers remain unverified. The read-only health overlay consumes frame-thread snapshots (5 Hz) through JNI, displays registered offline mimic and room members, and sends only HP/max over the existing foundation data channel (2 Hz, host aggregates and relays, 3 s expiry, validated sender/room and limits). No server change or remote actor writes. Test offline and with updated APKs on both peers. Unsupported/unknown HP shown as unavailable. No claim of confirmed runtime animation or HP fix until device validation.

Follow-up: bounded 600 ms clip retry when the observed target still differs; clear interpolation and clip history on unavailable transforms/map transitions. HUD uses compact row heights for larger rosters and avoids touch regions where possible; telemetry is cleared on peer link replacement or loss. Device validation pending.

### Animation root-cause revision
The previous loader Module::HookCall rejected every call-site hook after the first one. The frame hook succeeded, leaving all ten earlier animation hooks rejected. Shared veneer allocation now supports multiple callbacks, reuses the same veneer for all sites of one callback, validates the original BL before writing and preserves the original AAPCS64 return value. Static scan of the supplied exact NSO found 85 direct gameplay/component call sites to main+97388 (excluding internal main+974d4); these include state controllers bypassing the event dispatcher. The new hook captures only the local character's independent slot manager (component+18), replays scalar commands on the mimic's independent slot manager and validates the destination resource dictionary. Read-only diagnostics use the game's own fallback main+2a76a8, as called by main+303fc0 when lower-body ID lookup fails. Native getter runs on the frame thread, with 500 ms cache expiry and component identity validation; diagnostic worker does not execute guest code. Poll fallback uses the component's native play function main+2a50e4, verified vtable target, and the full-body pair 0/14 observed at main+2c77bc/+2c77e4. Exact clip progress/speed, Havok state-machine coverage and device stability remain unverified. Synthetic test covers fallback availability and component mismatch. No changes to P2P or save contents.

Regression test added for multiple verified call hooks (two distinct callbacks and one shared veneer, invalid expected instruction and duplicate rejection), without executing guest code. The Runtime diagnostic now exposes the actual number of installed native animation hooks, captured/applied/rejected commands and observed source/mimic lower-body IDs. An accepted command is not proof of playback; compare observed IDs. No gameplay or APK validation performed locally.

### Follow-up after reported no playback (816f05f)
Binary inspection confirms main+974a4 wraps 97388 and sets slot+80/+84 after the call; only caller 2a52ac was missing. Also three direct BLs to overlay routine 9756c (2a5398, 2cb400, 2cb440), which sets one of three secondary animation requests. Hook exact wrapper sites and replay their full signatures. Source capture no longer depends on target dictionary readiness. Diagnostics separately expose actual resolved ID, requested slot-0 ID, source/destination slot+resource readiness mask (bits 1/2/4/8), resource rejection count and 89 hook count. Poll fallback may use equal full-body slot 0/14 requests only when recognized by the local dictionary; playback still validates destination resources. Removed incorrect all-or-nothing vtable gate for direct native slot fallback. No device log for the reported test; cannot establish whether source capture, assets or target state machine is failing. Device validation required; no P2P/save changes.

### Actual playback investigation (user report a4bfcda)
The supplied device report shows 89/89 request hooks, 2280 captured, 247 submitted, no resource rejection, slot 0 request and locomotion 20000 on both actors, while mimic remains visually still. Binary inspection: main+97388 sets slot+0 ID and +a1 dirty flag, resets blend fields; it does not produce a track. Native consumer main+96818 (sole direct caller main+2a2a10 within component virtual update main+2a29cc) resolves slot requests via main+96df0 -> 9864c, then advances tracks via 9842c. Component vtables in data (e.g. play main+2a50e4 at +40; update main+2a29cc at +f8) corroborate that signature. The new consumer probe counts real ticks and reads actual track key, resolved descriptor and native clock (+14 from clip entry+8, as in 9c708), not just ID requests. Repeated equivalent commands with unchanged target slot request are suppressed to avoid resetting pending playback. Fallback no longer treats behavior ID alone as actual playback. Experimental guarded component update only after 2 s with fresh source ticks, no observed target native ticks, separate validated slot/pool/track managers and exact vtable targets; native tick observation disables explicit updates. No device result yet; manual fallback and clip clocks require testing. The existing spawn and 18 Hz position interpolation are preserved.

### Phase 3B — first P2P native actor integration
Host relays versioned value-only snapshots through the existing foundation WebRTC channel. 18 Hz native state and approximately 18 Hz Java transport, fixed 68-word payload, validated room/link/roster membership, monotonic per-sender sequence, bounded packet and peer count, 1.2 s receive expiry; native frame thread owns up to five reserved actors with distinct keys 32760–32764. Same-map/live-player checks, individual profile ownership and cleanup, spawn throttling and 110 ms buffered pose interpolation. Remote health/body/recognized effects and requested animation IDs are applied only to owned actors. Destination resource validation and guarded manual native component tick use the offline playback path. Equipment is deliberately conservative: use corresponding locally known IDs or empty, retain local template for unknown remote items; face/complete remote appearance, exact clip progress, combat/damage authority, enemy and world-state synchronization are not complete. No save or server changes. Experimental first integration; multi-device test and CI required. Offline mode remains distinct.

Hardening follow-up: pass generation/sequence/age into JNI, avoid duplicate stale snapshots refreshing the native timestamp; retain owned actor during brief unreadable map while suspending writes; reject missing spawn completion; independently validate equipment object aliases; limit repeated unavailable clip lookups; coalesce pending state sends and skip congested channels; prefer fresh P2P state HP in roster. No claim of reliable adversarial game authority; native appearance is intentionally conservative.

Added native regression test for the 68-word state validator (valid/zero HP, wrong length, out-of-range HP/position/yaw/body/animation/selectors/effect) and runtime P2P status visible without creating an offline mimic. Java clock now carries fractional milliseconds for 18 Hz rather than a fixed 55 ms. Slot-manager alias checks across offline and remote probes. Tests require CI; no multi-device result yet.

Host visibility hardening: host includes its own fresh snapshot explicitly as the first relay row, and clients reserve logical remote slot 0 for the host before allocating guest slots. Same map, valid native state, connected peer and available native profile are still required; verify on two devices.

### Online spawn diagnostics and baseline recovery
Reported room/HP/chat work but no native remote actors. No device log or map IDs supplied yet; root cause not confirmed. Decouple mandatory map/HP/pose/body from transient equipment acquisition (unknown selectors -1 and gear -2, never clear equipment for missing data), read source pose with Runtime reader's range checks instead of requiring target physics-write flag, expose acquisition/accepted JNI/spawn counts and each remote map/last spawn failure. Java exposes TX/RX, invalid frames, per-peer map and age; supplement 18 Hz state channel with latest valid state on working 2 Hz HP messages, retaining sender/room/sequence validation. First remote slot can reuse offline-proven 32766 when unclaimed; other actors keep separate keys. Same-map requirement remains, no teleport. Test both devices on same build and exact map; send Runtime reports from both sides. 

### Phase 3B — Remote appearance and locomotion (PSV2)
The online path formerly filtered gear by the receiving player's equipped IDs and omitted face data. PSV2 adds native appearance scalars, gender, the 132-byte face payload (8 floats + 100 bytes), behavior ID and resolved lower-body ID/slot. Native parameter lookups for weapon, protector, accessory and goods rows replace the local-only filter; unsupported slot 12 or missing rows fall back to empty/default, and absent samples retain previous values. Native import and isolated actor refresh are change-triggered after the existing proven spawn. Lower-body playback uses resolved ID/slot or behavior fallback and records the returned native controller handle; original event-slot playback remains for other slots. Native/Java/JNI sizes updated together (110 words, 565-word bridge, PSV2); both peers need the new APK. State message cap increased to 8192 while preserving backpressure. Exact loop behavior, all visual fields and gear categories remain experimental pending device validation; no server/save changes.


### Phase 3B — Hair and animation timelines (PSV3)
HairType and HairEyesColor are profile bytes +145/+146; native character creator maps hairstyle/gender through main+4b58b4 to equipment slot 12 (not a PARAM row). Transmit bounded type/color, initialize hairstyle before native spawn, update through isolated profile refresh, restore saved bytes on removal. PSV3 adds upper-body resolved ID/slot and per-layer actual clip clock, native duration, observed rate, loop/state and clip generation. Duration chain corroborated by main+9c7c4; clock field by main+9c6fc/9c708. The rate is estimated from sampled clock movement, not guessed from blend-weight fields. Matched native clips receive bounded phase corrections, repeated IDs can restart on new generation, fading/stopping clips are not forcibly restarted. Native/Java/JNI use 123 words and 630-word bridge; both peers must update. No server/save changes. Device validation required; actual native timebase, loop behavior, phase correction, hair color and short missed events remain experimental.


## Remote combat attribute replication (Switch 1.0.0)

The native attack path at `main+0x30b864` calls `main+0x379564`, which reads five signed 32-bit profile inputs at offsets `0x58`, `0x60`, `0x68`, `0x70`, `0x84`. The existing player state now carries these bounded values as an optional `combat` JSON array, leaving the 123-word PSV3 payload and landing/loop fields unchanged. The JNI bridge accepts both previous and new frame sizes. Only the reserved remote profile is updated, before actor creation and when values change, with original scalars restored on normal profile release. Missing or malformed attributes do not reject the rest of the snapshot. Update every participant, including the host; an older relay can discard the optional field.

This is attribute replication, not authoritative hit replication. Native attack resolution also depends on weapon parameters, durability, effects, contact and target defenses; the new module does not synthesize hits or subtract target HP. PvP damage authority, object damage and cross-world hit events remain unverified. The runtime report exposes valid samples and attribute update counts. Test differing builds/weapon upgrades, one/two-handed attacks, stat changes and humanity, shields, durability and breakable objects on two devices; compare damage on equivalent targets. No animation controller, pose interpolation or warp logic is changed.


## Direct native attack replication (supersedes attribute replication)

The XML relocations at `0x1b02cd8` and `0x1b03560` independently identify the two player vtable entries at +0x1b8 targeting `0x30b864`. The native attack resolver `0x378fa0` dispatches this exact seven-register signature. The wrapper calls the original and observes its five outputs. `0x307e1c` also invokes the resolver with row 101/table 1 for four equipment slots, storing their summed attack ratings. For ordinary single-weapon contexts the bridge extracts four native weapon-power components by removing the observed context additive/rate and the native attack-row percentage (row offsets 0x3e..0x44, evidence `0x379564`). It then composes them using the receiving game's actual attack-row/effect context. No character attribute writes. The fifth output is preserved natively in this fallback; recent exact matching attack results replace all five outputs. Paired/special attack contexts require an exact match. No forced hit, target HP write, or enemy authority change. A missing match, stale record, invalid value, unsupported context, or unavailable hook keeps original native behavior. This is an experimental native gameplay integration: first attacks without a fresh base, projectile/spell and unusual weapons, unmirrored effects, collision/PvP authority and actual damage equality require device testing. The optional base64 attack field is independent of old PSV3 snapshots; older attribute packets are ignored, old JNI sizes accepted. Both devices and relay host should run the updated APK.


### Revision: direct status and hit-payload call sites

The original virtual hooks could miss the generic branch of `0x378fa0`; exact context fingerprints could fail on a remote actor even with matching equipment. This revision locates the unique verified BL in each of `0x307e1c..0x308094` (four-slot ratings) and `0x5f38fc..0x5f3d90` (hit data construction). It explicitly refreshes the local native rating routine at 4 Hz, captures the four damage channels into slot-keyed records and replaces those four channels immediately after the actual hit resolver returns, before native defence calculations. Zero-valued elemental channels are accepted; expired or legacy hashed records, invalid slot/row and unsupported alternate spell contexts remain native. Packet/JNI sizes remain unchanged. Update both devices. Diagnostic counters now distinguish installation, refresh, local reads, remote attacks, successful application, missing samples, invalid slots and invalid parameters. Gameplay validation remains necessary, especially special attack paths and target defence.


### Revision: native attack inputs (supersedes output interception)

Static decompilation confirms `0x269730` imports all twenty gear entries through `0x2518f4` with inventory index -1. `0x254c78` then returns zero for negative inventory indices, which the native attack path `0x30b864` passes to the durability-factor function `0x378f38`; the zero-durability factor can heavily reduce damage. `0x379564` reads the five scalar fields at profile offsets 0x58, 0x60, 0x68, 0x70, 0x84 for requirements/scaling. Restore validated scalar synchronization only on the reserved remote profile, backing up/restoring original values. Send actual durability for the four equipped weapon slots, tagged with weapon ID; replace the return of `0x254c78` only at its verified player attack call sites and only for the matching remote inventory, slot and fresh sample. Do not create fake inventory entries, copy pointers, or override the native output. No extra native status refresh. Keep the existing 64-word extension and reject old records by tag. Zero durability is a valid owner value, not an absent sample. Actual in-game impact remains unverified; inspect the debug counters for any remaining native path mismatch.


### Offline combat parity

The diagnostic offline actor uses `Tick`/`Mirror`, not `TickNetwork`; previously neither attributes nor durability samples reached this actor, and the durability hook returned early whenever P2P was disabled. Offline spawn now initializes the isolated reserved profile with the same local input packet before native construction; a dedicated offline binding is refreshed at 10 Hz before animation replay. The hook accepts that identity independently of the P2P state. Disconnect/reset only clears remote bindings; offline world transitions, despawn and disable explicitly clear the offline binding. Existing ownership checks and native attack calculation are retained. `Combate Mimic` in offline/animation diagnostics shows offline samples, installed durability hooks and offline durability use. Device validation of actual damage remains necessary.
