#!/usr/bin/env python3
"""Unpack DSR NE translator diagnostics into SPIR-V and a JSON manifest."""
import argparse
import hashlib
import json
import struct
from pathlib import Path

HEADER = struct.Struct("<82I")
MAX_BYTES = 256 * 1024 * 1024

def unpack(source, out):
    out.mkdir(parents=True, exist_ok=True)
    records = []
    with source.open("rb") as f:
        while True:
            offset = f.tell()
            raw = f.read(HEADER.size)
            if not raw:
                break
            if len(raw) != HEADER.size:
                raise ValueError(f"Truncated header at {offset}")
            w = HEADER.unpack(raw)
            if w[:3] != (0x31565344, 1, 82):
                raise ValueError(f"Invalid DSV1 header at {offset}")
            n, e = w[9] * 4, w[10]
            if n > MAX_BYTES or e > 65536 or n + e > source.stat().st_size - f.tell():
                raise ValueError(f"Invalid or incomplete record at {offset}")
            spv, error = f.read(n), f.read(e).decode("utf-8", errors="replace")
            shader = f"{w[4]:08x}{w[3]:08x}"
            variant = f"{w[6]:08x}{w[5]:08x}"
            stage = {0: "vertex", 1: "fragment"}.get(w[7], "unknown")
            valid = len(spv) >= 20 and spv[:4] == b"\x03\x02\x23\x07"
            digest = hashlib.sha256(spv).hexdigest()
            name = None
            if valid:
                name = f"{stage}_{shader}_{variant}_{digest[:16]}.spv"
                (out / name).write_bytes(spv)
            records.append(dict(shader=shader, variant=variant, stage=stage,
                translated=bool(w[8]), valid_spirv_header=valid, file=name,
                sha256=digest, bytes=n, error=error, cbuf_mask=w[11],
                texture_mask=w[12], shadow_mask=w[13], image_mask=w[14],
                input_mask=w[15], flat_mask=w[16], output_mask=w[17],
                flags=w[18], instruction_count=w[19], int_attrib_mask=w[20],
                signed_attrib_mask=w[21], options=w[22], debug_slot=w[23],
                cbuf_bytes=w[24:42], texture_dims=w[42:74], image_dims=w[74:82]))
    (out / "manifest.json").write_text(json.dumps(records, indent=2), encoding="utf-8")
    print(f"{len(records)} records; {sum(r['valid_spirv_header'] for r in records)} SPIR-V records")

if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("out", type=Path)
    a = p.parse_args()
    unpack(a.source, a.out)
