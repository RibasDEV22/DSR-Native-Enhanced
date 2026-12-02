# Ground items — experimental acquisition

Scope: original Switch ARM64 1.0.0 NSO only; no on-disk executable edits.
Static evidence: 336C80 allocates 0x100 bytes and copies 0x9c to +0x20; manager
count +0x18, head +0x20, tail +0x28; cap 30. 337710 unlinks next/previous at
+0/+8. 3397E0 traverses the list and compares handle +0x20. 339D08 tests
flags +0x48 bits 6/7 and copies 100 bytes from +0x4c before removal/collection.
339124 formats entries from the item data. Candidate global 22CF690 (data
slot 227DC48 contains its module-relative address). Position, floor and
auxiliary properties remain experimental pending gameplay validation.

This change adds a bounded read-only diagnostic using the existing lifecycle
and protected memory reader, not online replication. No native item mutation
or network receive path is enabled. Test on a backup save: empty list; drop
one item and a stack; two identical drops; pick up; change map; die; repeat
while loading. Record the developer runtime report. No native spawn/pickup
calls until ABI, ownership, thread, original discard provenance and inventory
commit are established. Never infer pickup from a missing entity.

The eventual network protocol should use room-scoped IDs, authenticated peer
identity, host serialized pickup reservations, idempotent revisions and
inventory-confirmed commits; no native handles/pointers cross the wire.
