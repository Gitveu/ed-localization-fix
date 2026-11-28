"""
Pack a UTF-8 JSON localization dictionary { "key": "value", ... }
into fast EDLP v1 binary format (ed_loc_base.bin) for XINPUT9_1_0.dll.

Usage:
    python pack_loc_bin.py input.json [ed_loc_base.bin]
"""
import json
import struct
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: python pack_loc_bin.py input.json [ed_loc_base.bin]")
        return 1

    src = Path(sys.argv[1])
    dst = Path(sys.argv[2]) if len(sys.argv) >= 3 else src.with_name("ed_loc_base.bin")

    with src.open("r", encoding="utf-8-sig") as f:
        data = json.load(f)

    if not isinstance(data, dict):
        raise ValueError("Root JSON value must be an object { key: value }")

    # Normalize keys to lowercase (matches Cobra OVL lookup keys)
    normalized = {}
    for k, v in data.items():
        if not isinstance(k, str) or not isinstance(v, str):
            continue
        lk = k.lower().encode("utf-8")
        if not lk or len(lk) > 0xFFFF:
            continue
        normalized[lk] = v.encode("utf-8")

    out = bytearray()
    out += struct.pack("<4sII", b"EDLP", 1, len(normalized))
    for kb, vb in normalized.items():
        out += struct.pack("<HI", len(kb), len(vb))
        out += kb
        out += vb

    dst.write_bytes(out)
    print(f"Packed {len(normalized)} entries ({len(out):,} bytes) -> {dst}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
