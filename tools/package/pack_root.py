#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Assemble the SHNGROOT pinned root image (root.img) from owner-decrypted iOS 27.0.1
(24A446, iPhone14,4) OS and Cryptex1,SystemOS raw APFS disk images.

Layout (little-endian, 1 MiB window alignment):
  0x000000  4 KiB SHNGROOT manifest header + SHA-256 (bytes 0..4063), zero-padded to 1 MiB
  0x100000  "OS"       raw APFS OS image
  ...       "SystemOS" raw APFS Cryptex1,SystemOS image (1 MiB aligned)
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

MIB = 1 << 20
CHUNK = 8 * MIB


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) // alignment * alignment


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--os-image", type=Path, required=True, help="Decrypted raw APFS OS image (043-69531-664.dmg)")
    p.add_argument("--systemos-image", type=Path, required=True, help="Decrypted raw APFS Cryptex1,SystemOS image (043-70042-713.dmg)")
    p.add_argument("--out", type=Path, required=True, help="Output SHNGROOT root.img path")
    p.add_argument("--manifest-out", type=Path, help="Optional JSON summary output path")
    args = p.parse_args()

    sources = [("OS", args.os_image), ("SystemOS", args.systemos_image)]
    layout = []
    cursor = MIB
    for name, src in sources:
        if not src.is_file():
            raise SystemExit(f"Missing raw image: {src}")
        size = src.stat().st_size
        if size <= 0 or size % 4096 != 0:
            raise SystemExit(f"{src}: size {size} must be positive and 4 KiB aligned")
        layout.append((name, src, cursor, size))
        cursor += align_up(size, MIB)
    total = align_up(cursor, 2 * MIB)  # 2 MiB aligned for `pinfile create`

    args.out.parent.mkdir(parents=True, exist_ok=True)
    entries = []
    with args.out.open("wb") as dst:
        dst.truncate(total)
        for name, src, offset, size in layout:
            h = hashlib.sha256()
            dst.seek(offset)
            written = 0
            with src.open("rb") as sf:
                while True:
                    buf = sf.read(CHUNK)
                    if not buf:
                        break
                    h.update(buf)
                    dst.write(buf)
                    written += len(buf)
            if written != size:
                raise SystemExit(f"Short copy for {name}: {written} != {size}")
            entries.append((name, offset, size, h.digest()))
            print(f"[ROOT] {name:10s} offset={offset:#x} size={size:,} B sha256={h.hexdigest()[:16]}")

        header = bytearray(4096)
        header[0:8] = b"SHNGROOT"
        struct.pack_into("<IIQ", header, 8, 1, len(entries), total)
        for idx, (name, offset, size, digest) in enumerate(entries):
            struct.pack_into(
                "<32sQQII32s40s",
                header,
                24 + 128 * idx,
                name.encode("ascii"),
                offset,
                size,
                512,
                1,
                digest,
                bytes(40),
            )
        header[4064:4096] = hashlib.sha256(bytes(header[:4064])).digest()
        dst.seek(0)
        dst.write(header)

    summary = {
        "format": "SHNGROOT",
        "image_bytes": total,
        "manifest_sha256": hashlib.sha256(bytes(header)).hexdigest(),
        "windows": [
            {"name": n, "offset": o, "size": s, "sha256": d.hex()}
            for n, o, s, d in entries
        ],
    }
    if args.manifest_out:
        args.manifest_out.parent.mkdir(parents=True, exist_ok=True)
        args.manifest_out.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"[ROOT] Wrote {args.out}: {total:,} B ({total / (1 << 30):.2f} GiB), manifest_sha256={summary['manifest_sha256'][:16]}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
