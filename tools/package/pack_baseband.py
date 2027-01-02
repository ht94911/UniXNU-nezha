#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pack Xiaomi 17 Ultra (SM8850) cellular modem firmware, IPA firmware, and owner EFS
partitions into the NBARCH01 read-only archive (baseband.img) loaded by QcomBaseband.

Archive layout (verified by package/baseband27/platform/NbArchive.c):
  0x0000  64-byte header:
            magic[8]      = "NBARCH01"
            version(u32)  = 1
            count(u32)    = number of entries (<= 1024, strictly sorted by ASCII path)
            entry_sz(u32) = 256
            block_sz(u32) = 4096
            total(u64)    = total archive size in bytes (4 KiB aligned)
            idx_sz(u64)   = count * 256
            data_off(u64) = align_up(64 + idx_sz, 4096)
            reserved[16]  = zeros
  0x0040  count x 256-byte entries:
            name[192]     = NUL-terminated relative POSIX path
            offset(u64)   = 4 KiB-aligned byte offset in archive
            size(u64)     = exact file byte length
            sha256[32]    = SHA-256 of file payload
            reserved[16]  = zeros
  data_off .. total: 4 KiB-aligned file payloads
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

NB_HEADER = 64
NB_ENTRY = 256
NB_BLOCK = 4096
NB_MAX_FILES = 1024

TOP_LEVEL_PREFIXES = (
    "adspr.jsn",
    "adsps.jsn",
    "adspua.jsn",
    "cdspr.jsn",
    "modemr.jsn",
    "modemuo.jsn",
    "fw_ipa_gsi_5.5_p.elf",
    "qdsp6_oemsw.mbn",
    "qdsp6m.qdb",
    "ipa_fws.",
    "modem.",
    "modem_dtb.",
)


def align_up(v: int, a: int) -> int:
    return (v + a - 1) & ~(a - 1)


def collect_baseband_files(modem_image_dir: Path, firmware_mnt_dir: Path | None, efs_dir: Path) -> dict[str, bytes]:
    files: dict[str, bytes] = {}

    def add_file(rel: str, src: Path) -> None:
        if len(rel.encode("ascii")) >= 192:
            raise ValueError(f"Archive path too long (>=192 B): {rel}")
        if rel in files:
            return
        files[rel] = src.read_bytes()

    # 1. Modem image tree (/vendor/modem_firmware/image)
    if not modem_image_dir.is_dir():
        raise FileNotFoundError(f"Missing modem image directory: {modem_image_dir}")

    for p in sorted(modem_image_dir.iterdir()):
        if p.is_file() and (p.name in TOP_LEVEL_PREFIXES or any(p.name.startswith(pref) for pref in TOP_LEVEL_PREFIXES if pref.endswith("."))):
            add_file(p.name, p)

    qdb_sub = modem_image_dir / "kaanapali" / "qdsp6m.qdb"
    if qdb_sub.is_file():
        add_file("kaanapali/qdsp6m.qdb", qdb_sub)

    for subdir in ("modem_oem", "modem_pr"):
        sd = modem_image_dir / subdir
        if sd.is_dir():
            for p in sorted(sd.rglob("*")):
                if p.is_file():
                    rel = p.relative_to(modem_image_dir).as_posix()
                    add_file(rel, p)

    # 2. IPA firmware and JSON descriptors (/vendor/firmware_mnt/image)
    if firmware_mnt_dir and firmware_mnt_dir.is_dir():
        for p in sorted(firmware_mnt_dir.iterdir()):
            if p.is_file() and (p.name in TOP_LEVEL_PREFIXES or any(p.name.startswith(pref) for pref in TOP_LEVEL_PREFIXES if pref.endswith("."))):
                add_file(p.name, p)

    # 3. Owner EFS partitions (fsc, fsg, modemst1, modemst2)
    for part in ("fsc", "fsg", "modemst1", "modemst2"):
        fp = efs_dir / part
        if not fp.is_file():
            raise FileNotFoundError(f"Missing EFS partition dump: {fp}")
        add_file(f"ram/{part}", fp)

    # Validate critical entries required by NbFirmware / NbRmtfs / NbIpa
    required = ("modem.mdt", "modem_dtb.mdt", "ipa_fws.mdt", "ram/fsc", "ram/fsg", "ram/modemst1", "ram/modemst2")
    missing = [r for r in required if r not in files]
    if missing:
        raise ValueError(f"Baseband inputs incomplete; missing: {missing}")

    return files


def build_nbarch01(files: dict[str, bytes]) -> tuple[bytes, str]:
    names = sorted(files.keys())
    if not names or len(names) > NB_MAX_FILES:
        raise ValueError(f"Archive file count {len(names)} outside 1..{NB_MAX_FILES}")

    idx_size = len(names) * NB_ENTRY
    data_off = align_up(NB_HEADER + idx_size, NB_BLOCK)

    cursor = data_off
    layout = []
    for name in names:
        payload = files[name]
        layout.append((name, cursor, payload))
        cursor = align_up(cursor + len(payload), NB_BLOCK)
    total = align_up(cursor, 2 << 20)  # 2 MiB aligned to match `pinfile create PATH SIZE_MB` (even MiB / F2FS segment)

    out = bytearray(total)
    struct.pack_into(
        "<8sIIIIQQQ16s",
        out,
        0,
        b"NBARCH01",
        1,
        len(names),
        NB_ENTRY,
        NB_BLOCK,
        total,
        idx_size,
        data_off,
        bytes(16),
    )

    for i, (name, off, payload) in enumerate(layout):
        nb = name.encode("ascii")
        struct.pack_into(
            "<192sQQ32s16s",
            out,
            NB_HEADER + i * NB_ENTRY,
            nb.ljust(192, b"\x00"),
            off,
            len(payload),
            hashlib.sha256(payload).digest(),
            bytes(16),
        )
        out[off : off + len(payload)] = payload

    blob = bytes(out)
    return blob, hashlib.sha256(blob).hexdigest()


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--baseband-dir", type=Path, help="vendor-inputs/baseband directory (contains modem_image/, firmware_mnt_image/, efs/)")
    p.add_argument("--modem-image-dir", type=Path, help="Extracted /vendor/modem_firmware/image directory")
    p.add_argument("--firmware-mnt-dir", type=Path, help="Extracted /vendor/firmware_mnt/image directory (for ipa_fws.* and *.jsn)")
    p.add_argument("--efs-dir", type=Path, help="Directory containing fsc, fsg, modemst1, modemst2 dumps")
    p.add_argument("--out", type=Path, required=True, help="Output NBARCH01 baseband.img path")
    p.add_argument("--manifest-out", type=Path, help="Optional JSON manifest output path")
    args = p.parse_args()

    modem_dir = args.modem_image_dir or (args.baseband_dir / "modem_image" if args.baseband_dir else None)
    fw_mnt = args.firmware_mnt_dir or (args.baseband_dir / "firmware_mnt_image" if args.baseband_dir else None)
    efs_dir = args.efs_dir or (args.baseband_dir / "efs" if args.baseband_dir else None)
    if not modem_dir or not efs_dir:
        p.error("Provide --baseband-dir or both --modem-image-dir and --efs-dir")

    files = collect_baseband_files(modem_dir, fw_mnt, efs_dir)
    blob, digest = build_nbarch01(files)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(blob)

    summary = {
        "format": "NBARCH01",
        "files": len(files),
        "bytes": len(blob),
        "blocks_4k": len(blob) // NB_BLOCK,
        "sha256": digest,
        "output": str(args.out),
    }
    if args.manifest_out:
        args.manifest_out.parent.mkdir(parents=True, exist_ok=True)
        args.manifest_out.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"[BASEBAND] Wrote {args.out}: {len(blob):,} B ({len(files)} files), sha256={digest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
