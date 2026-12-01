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
