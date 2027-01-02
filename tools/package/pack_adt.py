#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Finalize a bootable Apple DeviceTree (kernel.macho.adt) from YouNiXNU `m dtb` output.

Takes `device-tree.normalized.adt` produced by `m dtb` and populates the runtime nodes
required by DarwinBoot + XNU 12377 on Xiaomi 17 Ultra (nezha / SM8850):
  - /timer (ARM generic timer 19.2 MHz, GICv3 PPIs 13/14/11/10)
  - /chosen/memory-map/{GpuAddon, PackedRAMDisk, RootPolicies, TrustCache}
  - /chosen/darwinboot-memory-size, /chosen/nezha-app-{machine,model,target}
  - /chosen/nezha-wifi-firmware-sha256 & /chosen/nezha-bt-* (from vendor Wi-Fi/BT firmware)
  - /chosen/nezha,backlight-profile (default SDR gamma-2.2 NBLNC001 or --backlight-profile)
  - /chosen/unixnu-{root,data,protected}-{extents,blocks} (from `pinfile extents --json`)
  - /chosen/nezha-baseband* + /baseband + /product/baseband-chipset (when baseband enabled)
  - /arm-io/isp, /product/*, /model-number, /region-info, /regulatory-model-number
"""
import argparse
import hashlib
import json
import os
import struct
from pathlib import Path

WIFI_FW_ORDER = [
    "amss20.bin",
    "regdb_xiaomi.bin",
    "bd_p1.elf",
    "phy_ucode20.elf",
    "aux_ucode20.elf",
    "qdss_trace_config_v2.cfg",
]

# ARMv8 generic timer PPIs on SM8850 GICv3: secure-phys 13, nonsec-phys 14, virt 11, hyp 10
DEFAULT_TIMER_INTERRUPTS = bytes.fromhex(
    "010000000d00000008ff0000"
    "010000000e00000008ff0000"
    "010000000b00000008ff0000"
    "010000000a00000008ff0000"
)

# 5 MiB low-memory carveout hint for QcomBaseband
BASEBAND_LOW_MEMORY = struct.pack("<QQ", 0, 5 * 1024 * 1024)


class AdtNode:
    def __init__(self, props: list[tuple[str, bytes]], children: list["AdtNode"]):
        self.props = props
        self.children = children

    def get_prop(self, name: str) -> bytes | None:
        for k, v in self.props:
            if k == name:
                return v
        return None

    def set_prop(self, name: str, val: bytes) -> None:
        for i, (k, _) in enumerate(self.props):
            if k == name:
                self.props[i] = (name, val)
                return
        self.props.append((name, val))

    def ensure_prop(self, name: str, val: bytes) -> None:
        if self.get_prop(name) is None:
            self.props.append((name, val))

    def del_prop(self, name: str) -> None:
        self.props = [(k, v) for k, v in self.props if k != name]

    def child(self, name: str, create: bool = False) -> "AdtNode | None":
        target = name.encode("utf-8") + b"\x00"
        for ch in self.children:
            if ch.get_prop("name") == target:
                return ch
        if not create:
            return None
        node = AdtNode([("name", target)], [])
        self.children.append(node)
        return node


def parse_adt(buf: bytes, off: int = 0) -> tuple[AdtNode, int]:
    nprops, nchildren = struct.unpack_from("<II", buf, off)
    off += 8
    props: list[tuple[str, bytes]] = []
    for _ in range(nprops):
        name = buf[off : off + 32].split(b"\x00", 1)[0].decode("utf-8")
        plen = struct.unpack_from("<I", buf, off + 32)[0] & 0x7FFFFFFF
        off += 36
        val = buf[off : off + plen]
        off += (plen + 3) & ~3
        props.append((name, val))
    children: list[AdtNode] = []
    for _ in range(nchildren):
        ch, off = parse_adt(buf, off)
        children.append(ch)
    return AdtNode(props, children), off


def serialize_adt(node: AdtNode) -> bytes:
    parts = [struct.pack("<II", len(node.props), len(node.children))]
    for name, val in node.props:
        nb = name.encode("utf-8")
        if len(nb) >= 32:
            raise ValueError(f"ADT property name too long: {name}")
        parts.append(nb.ljust(32, b"\x00"))
        parts.append(struct.pack("<I", len(val)))
        parts.append(val)
        pad = (-len(val)) & 3
        if pad:
            parts.append(b"\x00" * pad)
    for ch in node.children:
        parts.append(serialize_adt(ch))
    return b"".join(parts)


def u32(v: int) -> bytes:
    return struct.pack("<I", v)


def u64(v: int) -> bytes:
    return struct.pack("<Q", v)


def cstr(s: str, pad_len: int | None = None) -> bytes:
    raw = s.encode("utf-8") + b"\x00"
    if pad_len is not None:
        if len(raw) > pad_len:
            raise ValueError(f"String {s!r} exceeds padded length {pad_len}")
        raw = raw.ljust(pad_len, b"\x00")
    return raw


def parse_mac(s: str) -> bytes:
    parts = s.replace("-", ":").split(":")
    if len(parts) != 6:
        raise ValueError(f"Invalid MAC address: {s}")
    return bytes(int(p, 16) for p in parts)


def default_backlight_profile() -> bytes:
    """Clean SDR NBLNC001 curve (7..5460 DBV, 65 points, 2.0..600.0 nits gamma 2.2)."""
    count = 65
    min_nits, max_nits = 2.0, 600.0
    pts = []
    for i in range(count):
        t = i / (count - 1)
        nits = min_nits + (max_nits - min_nits) * (t ** 2.2)
        fx = max(1, int(round(nits * 65536.0)))
        if pts and fx <= pts[-1]:
            fx = pts[-1] + 1
        pts.append(fx)
    first, mid, last = pts[0], pts[count // 2], pts[-1]
    cal = [last, mid, first, last, mid, first]
    return b"NBLNC001" + struct.pack("<III6I", 7, 5460, count, *cal) + struct.pack(f"<{count}I", *pts)


def parse_pinfile_runs(path: Path, limit_bytes: int | None = None) -> tuple[list[tuple[int, int, int]], int]:
    """Parse `pinfile extents PATH --json` into merged 4 KiB (file_blk, phys_blk, count) runs."""
    tbl = json.loads(path.read_text(encoding="utf-8"))
    size = int(limit_bytes or tbl["size"])
    if size <= 0 or size % 4096:
        raise ValueError(f"{path}: size {size} must be positive and 4 KiB aligned")
    runs: list[list[int]] = []
    pos = 0
    for logical, physical, length, *_ in tbl["extents"]:
        if logical != pos or physical % 4096 or length % 4096 or length <= 0:
            raise ValueError(f"{path}: non-contiguous or unaligned extent at {logical:#x}")
        f, p, n = logical // 4096, physical // 4096, length // 4096
        if runs and runs[-1][0] + runs[-1][2] == f and runs[-1][1] + runs[-1][2] == p:
            runs[-1][2] += n
        else:
            runs.append([f, p, n])
        pos += length
    if pos < size:
        raise ValueError(f"{path}: extents cover {pos} B < required {size} B")
    need_blocks = size // 4096
    trimmed: list[tuple[int, int, int]] = []
    done = 0
    for f, p, n in runs:
        if done >= need_blocks:
            break
        take = min(n, need_blocks - done)
        trimmed.append((f, p, take))
        done += take
    return trimmed, need_blocks


def encode_runs(runs: list[tuple[int, int, int]]) -> bytes:
    return b"".join(struct.pack("<QQQ", f, p, n) for f, p, n in runs)


def merge_protected_extents(paths: list[Path]) -> tuple[list[tuple[int, int, int]], int]:
    """Concatenate one or more `pinfile extents --json` tables into a single protected extent map."""
    merged: list[tuple[int, int, int]] = []
    cursor = 0
    for path in paths:
        runs, blocks = parse_pinfile_runs(path)
        for f, p, n in runs:
            merged.append((cursor + f, p, n))
        cursor += blocks
    return merged, cursor


def verify_disjoint_maps(named_runs: dict[str, list[tuple[int, int, int]]]) -> None:
    def _check_pair(la: str, lb: str) -> None:
        if la not in named_runs or lb not in named_runs:
            return
        spans = [(p, p + n, la) for _, p, n in named_runs[la]] + [(p, p + n, lb) for _, p, n in named_runs[lb]]
        spans.sort()
        for (a0, a1, x), (b0, b1, y) in zip(spans, spans[1:]):
            if a1 > b0:
                raise SystemExit(
                    f"FATAL: Pinned UFS extent overlap between {x} ([{a0:#x}, {a1:#x})) and {y} ([{b0:#x}, {b1:#x}))"
                )
    for la, lb in (("data", "root"), ("data", "protected"), ("data", "baseband"),
                   ("baseband", "root"), ("baseband", "protected")):
        _check_pair(la, lb)


def sha256_file(path: Path) -> bytes:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.digest()


def build_bt_nvm_manifest(qca_dir: Path, prefix: str) -> bytes:
    entries = []
    for p in sorted(qca_dir.glob(f"{prefix}.*")):
        if not p.is_file():
            continue
        name_b = p.name.encode("ascii")
        if len(name_b) >= 60:
            raise ValueError(f"BT NVM filename too long: {p.name}")
        entries.append(name_b.ljust(60, b"\x00") + hashlib.sha256(p.read_bytes()).digest())
    return b"".join(entries)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--base-adt", type=Path, required=True, help="Normalized ADT from YouNiXNU `m dtb`")
    p.add_argument("--vendor-inputs", type=Path, help="Unified vendor-inputs directory (auto-locates wifi-bt/)")
    p.add_argument("--vendor-firmware-dir", type=Path, help="Wi-Fi/BT firmware directory containing wcn7860/ and qca/")
    p.add_argument("--root-extents", type=Path, help="`pinfile extents /data/unixnu/ios27/root.img --json`")
    p.add_argument("--root-bytes", type=int, help="Optional root image byte length override (4 KiB aligned)")
    p.add_argument("--data-extents", type=Path, help="`pinfile extents /data/unixnu/ios27/data.img --json`")
    p.add_argument("--data-volume-uuid", help="APFS Data volume UUID string (optional)")
    p.add_argument("--protected-extents", type=Path, action="append", default=[],
                   help="One or more `pinfile extents --json` files to protect from XNU writes (repeatable)")
    p.add_argument("--baseband-extents", type=Path, help="`pinfile extents /data/unixnu/ios27/baseband.img --json`")
    p.add_argument("--baseband-sha256", help="64-hex-char SHA-256 of NBARCH01 baseband.img")
    p.add_argument("--baseband-image", type=Path, help="Local NBARCH01 baseband.img (computes SHA-256 automatically)")
    p.add_argument("--chosen-json", type=Path, action="append", default=[],
                   help="Optional JSON {prop: hex_bytes} merged into /chosen")
    p.add_argument("--backlight-profile", type=Path, help="Optional raw NBLNC001 backlight profile binary")
    p.add_argument("--power-auth-material", type=Path, help="Optional raw NP18AUTH battery auth material binary")
    p.add_argument("--wifi-mac", default="02:00:00:00:00:01", help="6-byte Wi-Fi MAC (default locally-administered)")
    p.add_argument("--bt-mac", default="02:00:00:00:00:02", help="6-byte Bluetooth MAC (default locally-administered)")
    p.add_argument("--region-info", default="ZP/A", help="Region code (default ZP/A)")
    p.add_argument("--unique-chip-id", help="Optional 16-hex-char (8 nonzero bytes) unique-chip-id")
    p.add_argument("--memory-size", type=lambda x: int(x, 0), default=0x300000000, help="darwinboot-memory-size (default 12 GiB)")
    p.add_argument("--out", type=Path, required=True, help="Output bootable kernel.macho.adt path")
    args = p.parse_args()

    root, consumed = parse_adt(args.base_adt.read_bytes())
    if consumed != args.base_adt.stat().st_size:
        raise SystemExit(f"Trailing bytes in base ADT: parsed {consumed} / {args.base_adt.stat().st_size}")

    # 1. Root identity & region
    root.set_prop("model", cstr("iPhone19,3"))
    root.set_prop("model-number", cstr("MJXQ4", 32))
    root.set_prop("region-info", cstr(args.region_info, 32))
    root.set_prop("regulatory-model-number", cstr("A3717", 32))

    # 2. /timer (required by XNU arm64 generic timer)
    timer = root.child("timer", create=True)
    timer.set_prop("compatible", cstr("arm,armv8-timer"))
    timer.set_prop("clock-frequency", u32(19200000))
    timer.set_prop("interrupt-parent", u32(1))
    timer.set_prop("interrupts", DEFAULT_TIMER_INTERRUPTS)

    # 3. /arm-io/isp
    arm_io = root.child("arm-io", create=True)
    isp = arm_io.child("isp", create=True)
    isp.set_prop("camera-front", u32(1))
    isp.set_prop("camera-rear", u32(1))

    # 4. /product (iPhone 18 Pro Max / D16AP UI geometry & capabilities)
    prod = root.child("product", create=True)
    prod.del_prop("model")
    prod.del_prop("product-soc-name")
    prod.set_prop("artwork-device-idiom", cstr("phone"))
    prod.set_prop("artwork-device-subtype", u32(2868))
    prod.set_prop("artwork-scale-factor", u32(3))
    prod.set_prop("display-corner-radius", struct.pack("<II", 62, 1))
    prod.set_prop("oled-display", u32(1))
    prod.set_prop("product-description", cstr("iPhone 18 Pro Max"))
    prod.set_prop("product-name", cstr("iPhone 18 Pro Max"))
    prod.set_prop("udid-version", u32(2))
    prod.set_prop("unique-model", cstr("D16AP"))
    # Canonical iPhone14,4 (D16AP) product-id from donor DeviceTree.d16ap;
    # required by VirtualAudio routing/haptics, CommCenter, and locationd GNSS.
    prod.set_prop("product-id", bytes.fromhex("e153ccb9f39350dfd963a37f6de50e33b9f05607"))
    paudio = prod.child("audio", create=True)
    paudio.set_prop("acoustic-id", u32(0x1F41))
    pcam = prod.child("camera", create=True)
    pcam.set_prop("flash", u32(1))

    # 5. /chosen & /chosen/memory-map DarwinBoot slots
    chosen = root.child("chosen", create=True)
    mmap = chosen.child("memory-map", create=True)
    for slot in ("GpuAddon", "PackedRAMDisk", "RootPolicies", "TrustCache"):
        mmap.ensure_prop(slot, b"\x00" * 16)

    cur_seed = chosen.get_prop("random-seed")
    if not cur_seed or len(cur_seed) != 256 or cur_seed == bytes(256):
        chosen.set_prop("random-seed", os.urandom(256))
    if args.unique_chip_id:
        ucid = bytes.fromhex(args.unique_chip_id)
        if len(ucid) != 8 or 0 in ucid:
            raise SystemExit("--unique-chip-id must be 16 hex chars (8 nonzero bytes)")
        chosen.set_prop("unique-chip-id", ucid)
    else:
        cur_ucid = chosen.get_prop("unique-chip-id")
        if not cur_ucid or len(cur_ucid) != 8 or 0 in cur_ucid or cur_ucid == bytes.fromhex("4433221100000000"):
            chosen.set_prop("unique-chip-id", bytes((b if b != 0 else 1) for b in os.urandom(8)))

    chosen.set_prop("darwinboot-memory-size", u64(args.memory_size))
    chosen.set_prop("image4-allow-magazine-updates", u32(1))
    chosen.set_prop("nezha-app-machine", cstr("iPhone19,3"))
    chosen.set_prop("nezha-app-model", cstr("V64AP"))
    chosen.set_prop("nezha-app-target", cstr("V64"))
    chosen.set_prop("nezha-gnss", u32(1))
    chosen.set_prop("nezha-gnss-test-app", u32(1))

    wifi_mac = parse_mac(args.wifi_mac)
    bt_mac = parse_mac(args.bt_mac)
    chosen.set_prop("mac-address-wifi0", wifi_mac)
    chosen.set_prop("nezha-wifi-mac", wifi_mac)
    chosen.set_prop("mac-address-bluetooth0", bt_mac)

    if args.backlight_profile:
        chosen.set_prop("nezha,backlight-profile", args.backlight_profile.read_bytes())
    else:
        chosen.ensure_prop("nezha,backlight-profile", default_backlight_profile())

    if args.power_auth_material:
        chosen.set_prop("nezha-power-auth-material", args.power_auth_material.read_bytes())

    # 6. Vendor Wi-Fi 7 (WCN7860 Peach) & Bluetooth (QCA) firmware digests & manifests
    fw_root = args.vendor_firmware_dir
    if not fw_root and args.vendor_inputs and (args.vendor_inputs / "wifi-bt").is_dir():
        fw_root = args.vendor_inputs / "wifi-bt"
    if fw_root:
        if (fw_root / "firmware").is_dir():
            fw_root = fw_root / "firmware"
        peach_dir = fw_root / "wcn7860" / "peach"
        if peach_dir.is_dir():
            digests = bytearray()
            for fname in WIFI_FW_ORDER:
                fp = peach_dir / fname
                if not fp.is_file():
                    raise SystemExit(f"Missing Wi-Fi firmware file in {peach_dir}: {fname}")
                digests += hashlib.sha256(fp.read_bytes()).digest()
            chosen.set_prop("nezha-wifi-firmware-sha256", bytes(digests))
            print(f"[ADT] Computed nezha-wifi-firmware-sha256 ({len(digests)} B) from {peach_dir}")

        qca_dir = fw_root / "qca"
        if qca_dir.is_dir():
            bt_patch = qca_dir / "gngbtfw20.mbn"
            peri_patch = qca_dir / "gngperifw20.mbn"
            tme_patch = qca_dir / "tmel_peach_20.elf"
            if bt_patch.is_file():
                chosen.set_prop("nezha-bt-input-version", u32(3))
                chosen.set_prop("nezha-bt-product", u32(0x1E))
                chosen.set_prop("nezha-bt-rom", u32(0x200))
                chosen.set_prop("nezha-bt-soc", u32(0x40210200))
                chosen.set_prop("nezha-bt-baud-method", u32(2))
                chosen.set_prop("nezha-bt-initial-baud", u32(115200))
                chosen.set_prop("nezha-bt-operating-baud", u32(3200000))
                chosen.set_prop("nezha-bt-patch-name", cstr(bt_patch.name))
                chosen.set_prop("nezha-bt-patch-sha256", hashlib.sha256(bt_patch.read_bytes()).digest())
                chosen.set_prop("nezha-bt-nvm-prefix", cstr("gngbtnv20"))
                nvm_man = build_bt_nvm_manifest(qca_dir, "gngbtnv20")
                if nvm_man:
                    chosen.set_prop("nezha-bt-nvm-manifest", nvm_man)
            if peri_patch.is_file():
                chosen.set_prop("nezha-bt-peri-elf-config", u32(1))
                chosen.set_prop("nezha-bt-peri-elf-value", u32(0))
                chosen.set_prop("nezha-bt-peri-patch-name", cstr(peri_patch.name))
                chosen.set_prop("nezha-bt-peri-patch-sha256", hashlib.sha256(peri_patch.read_bytes()).digest())
                chosen.set_prop("nezha-bt-peri-nvm-prefix", cstr("gngperinv20"))
                peri_man = build_bt_nvm_manifest(qca_dir, "gngperinv20")
                if peri_man:
                    chosen.set_prop("nezha-bt-peri-nvm-manifest", peri_man)
            if tme_patch.is_file():
                chosen.set_prop("nezha-bt-tme-patch-name", cstr(tme_patch.name))
                chosen.set_prop("nezha-bt-tme-patch-sha256", hashlib.sha256(tme_patch.read_bytes()).digest())
            print(f"[ADT] Computed QCA Bluetooth firmware digests & NVM manifests from {qca_dir}")

    # 7. Pinned-file extents (root, data, protected, baseband) with strict disjoint check
    active_maps: dict[str, list[tuple[int, int, int]]] = {}
    if args.root_extents:
        runs, blks = parse_pinfile_runs(args.root_extents, args.root_bytes)
        active_maps["root"] = runs
        chosen.set_prop("unixnu-root-extents", encode_runs(runs))
        chosen.set_prop("unixnu-root-blocks", u64(blks))
        print(f"[ADT] Injected unixnu-root-extents ({len(runs)} runs, {blks} blocks)")
    if args.data_extents:
        runs, blks = parse_pinfile_runs(args.data_extents)
        active_maps["data"] = runs
        chosen.set_prop("unixnu-data-extents", encode_runs(runs))
        chosen.set_prop("unixnu-data-blocks", u64(blks))
        print(f"[ADT] Injected unixnu-data-extents ({len(runs)} runs, {blks} blocks)")
    if args.data_volume_uuid:
        chosen.set_prop("unixnu-data-volume-uuid", cstr(args.data_volume_uuid))
    prot_inputs = list(args.protected_extents)
    if args.root_extents and prot_inputs:
        root_res = args.root_extents.resolve()
        if all(p.resolve() != root_res for p in prot_inputs):
            prot_inputs.insert(0, args.root_extents)
    if prot_inputs:
        runs, blks = merge_protected_extents(prot_inputs)
        active_maps["protected"] = runs
        chosen.set_prop("unixnu-protected-extents", encode_runs(runs))
        chosen.set_prop("unixnu-protected-blocks", u64(blks))
        print(f"[ADT] Injected unixnu-protected-extents ({len(runs)} runs across {len(prot_inputs)} files, {blks} blocks)")
    if args.baseband_extents:
        bb_sha_bytes: bytes | None = None
        if args.baseband_sha256:
            bb_sha_bytes = bytes.fromhex(args.baseband_sha256)
        elif args.baseband_image:
            bb_sha_bytes = sha256_file(args.baseband_image)
        if not bb_sha_bytes or len(bb_sha_bytes) != 32:
            raise SystemExit("--baseband-extents requires --baseband-sha256 (64 hex chars) or --baseband-image PATH")
        runs, blks = parse_pinfile_runs(args.baseband_extents)
        active_maps["baseband"] = runs
        chosen.set_prop("nezha-baseband", u32(1))
        chosen.set_prop("nezha-baseband-extents", encode_runs(runs))
        chosen.set_prop("nezha-baseband-blocks", u64(blks))
        chosen.set_prop("nezha-baseband-sha256", bb_sha_bytes)
        chosen.set_prop("nezha-baseband-low-memory", BASEBAND_LOW_MEMORY)
        print(f"[ADT] Injected nezha-baseband ({len(runs)} runs, {blks} blocks, sha256={bb_sha_bytes.hex()[:12]})")

    if len(active_maps) >= 2:
        verify_disjoint_maps(active_maps)

    for cj in args.chosen_json:
        obj = json.loads(cj.read_text(encoding="utf-8"))
        for k, v in obj.items():
            chosen.set_prop(k, bytes.fromhex(v))
        print(f"[ADT] Merged {len(obj)} /chosen overrides from {cj}")

    # Only advertise /baseband and keep CommCenter text-fixups when /chosen/nezha-baseband == 1.
    bb_val = chosen.get_prop("nezha-baseband")
    bb_enabled = bool(bb_val and len(bb_val) >= 4 and struct.unpack_from("<I", bb_val, 0)[0] != 0)
    if bb_enabled:
        if chosen.get_prop("unixnu-protected-extents") is None:
            raise SystemExit(
                "Baseband requires /chosen/unixnu-protected-extents to be bound (pass --protected-extents PATH "
                "with at least one disjoint pinned file such as payload.img)."
            )
        bb = root.child("baseband", create=True)
        bb.set_prop("class", u32(3))
        bb.set_prop("compatible", cstr("baseband,n41"))
        bb.set_prop("device_type", cstr("baseband"))
        prod.set_prop("baseband-chipset", cstr("mav21"))
        print("[ADT] Baseband enabled (/chosen/nezha-baseband=1): advertising /baseband + mav21")
    else:
        root.children = [c for c in root.children if (c.get_prop("name") or b"").rstrip(b"\x00") != b"baseband"]
        prod.props = [(k, v) for (k, v) in prod.props if k != "baseband-chipset"]
        tf = chosen.get_prop("text-fixups")
        if tf:
            kept = [entry for entry in tf.split(b"\x00") if entry and not entry.startswith(b"CommCenter,")]
            chosen.set_prop("text-fixups", b"\x00".join(kept) + b"\x00")
            print(f"[ADT] Baseband inactive: omitted /baseband and stripped CommCenter text-fixups ({len(kept)} kept)")

    blob = serialize_adt(root)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(blob)
    print(f"[ADT] Wrote {args.out}: {len(blob):,} B, sha256={hashlib.sha256(blob).hexdigest()[:16]}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
