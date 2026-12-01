# Foundation III — read-only foundation (WSV1)

Scope: native world metadata probe and host bootstrap diagnostics. No world mutations, native warp, reset, save redirection, save merge, enemy sync or loading gate are enabled. WSV1 is not a readiness signal. Existing PSV3 gameplay is unchanged.

- Native probe runs at 2 Hz through the exact-build PlayerMimic hook. Validates heap addresses, bounded bank sizes and freshness. Candidate bonfire byte and reset stage are diagnostic only. Object manager readiness only means a readable pointer, not loaded collision.
- P2P request/reply through the existing ordered channel, 1.5 s requests, per-member response limit, room and host validation. No pointers or raw personal flags on the wire.
- Confirmed static mappings: flag reads/writes (including multi-bit), manager bank allocation, object lookup and animation time; candidates: ObjAct reconstruction, native warp, event reset. Never call arbitrary remote addresses.
- Next gate: classify actual EMEVD/MSB flag IDs; prove both false and true reconciliation, native reset and warp readiness, then implement a temporary guest world context. Never treat unknown flag as false.
- Save isolation: host writes normally; guest world/location/checkpoint never enter persistent save. Prefer native serializer separation; fallback staged copy with verified selective personal merge. Existing fs.cpp writes directly using pwrite, so merely delaying CommitSaveData is NOT isolation. Do not activate world writes until a tested save barrier exists.
- Entry: capture original map, pose, checkpoint and slot; durable return journal; receive host snapshot and revisions; load with input blocked but runtime active; spawn safely by latest host position; release only after validation. Exit: remove override, reload personal world and original pose, preserve validated character gains.
- Destructibles and illusory walls: no dedicated synchronization. Enemies: deferred; HP/state first, then movement/behavior and AI.
- Required tests: open/closed flags both directions, host-only world persistence, guest item/level persistence, interrupted writes, crash recovery, other slots untouched, safe spawn/return, reconnect, map changes during loading, reset without personal teleport.
