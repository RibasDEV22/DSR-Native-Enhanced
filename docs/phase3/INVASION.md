# Invasion Mimic — combat and local visual

The existing roster-role JNI trailer and P2P snapshot formats are unchanged.
The invasion policy is isolated in mimic_invasion.h; the local body visual is
isolated in mimic_invasion_runtime.h. Combat uses validated native actor bindings.

- Invader replicas and the local online invader cannot damage NPCs through the
  existing native hit process/apply hooks.
- Opposing player roles can use the native hit pipeline when one participant is
  local and the other is a validated registered replica. No forced HP subtraction,
  global protection overrides or PvP NPC receipts. The victim publishes its own HP.
- Replica-to-replica PvP is blocked; invader teammates cannot damage one another.
- The local online invader uses the existing body-2 candidate and guarded native
  refresh. The original body is preserved for the wire snapshot and restored on
  exit/death while the same local entity is valid. No explicit local profile write.
- The offline test still spawns an invader replica; the local player is its opponent.

## Device validation
Offline: Runtime > Modo: invasor (experimental) > Testar spawn do Mimic.
Verify NPC HP does not fall and local HP does fall when the replica hits.
Online: use an invasion-enabled room and reach the same map. Test both directions,
NPC damage rejection, ally NPC damage, two invaders, death and leave/rejoin.
Check Invasion combat counters and local visual status. Use a backup save.
Native collision/target selection, TeamType/AI allegiance, shader appearance,
HP reduction through actual PvP hits and body restoration on device are not yet
validated. Body 2 is a native candidate, not a proven shader or faction setter.
The animation module, warp and signaling protocol are untouched.

## Bonfire lock
A confirmed room roster with any invader (including the local invader) locks rest
until the last invader is removed. Roster updates use a separate local JNI flag,
not peer state freshness or P2P connectivity. Disconnect grace retains the lock;
explicit leave, room closure and shutdown clear it. Offline invasion diagnostics
also lock rest while the registered invader Mimic exists.

The exact Switch 1.0.0 NSO (build ID 5A797A3A...) was checked against the
original text: dispatcher case 0x36 calls body getter 2D32C0 at 1861B8
(instruction 94053442), then checks allowed types 0, 1, 8 before recovery
306AFC and reset 323130. A site-only hook returns the rejected type 2 while
locked; it does not mutate the actual character type or affect other callers.
The Java world-reset bridge cancels pending broadcasts/requests and rejects
invasion rest messages; the native queue is also guarded. Already-running
native reset cycles are allowed to finish rather than forcibly interrupted.

Device checks: try resting as host, ally and invader, across maps, during a
brief P2P reconnect, with two invaders and after both leave. Check Fogueira
diagnostic (hook ON, denied attempts, denied remote resets). The gate prevents
the identified recovery/reset branch; visual prompt, menu, sit animation and
other native interaction paths are not yet verified or patched. No changes
to animation, damage, warp, save or P2P wire formats.
