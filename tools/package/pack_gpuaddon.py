#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Assemble NGPUADD2 kernel.macho.gpuaddon and matching multi-module kernel.macho.trustcache.

Features:
  - Pure-Python in-place arm64e Mach-O dylib injection (Foundation adapter swap or
    header-padding LC_LOAD_DYLIB / LC_LOAD_WEAK_DYLIB append) with ad-hoc SHA-256
    CodeDirectory page-hash re-signing (works on Linux and macOS, zero ldid/Xcode needed).
  - Merges LaunchDaemon plists into owner's 24A446 System/Library/xpc/launchd.plist and
    re-signs xpc/launchd.plist.sig (ad-hoc detached SuperBlob).
  - Generates audio-tunings plists from package/audio27/tunings/*.dspg.
  - Unwraps Apple IM4P .trustcache files from the owner's IPSW, preserves exact donor
    launch-constraint metadata for patched OS binaries, and appends a fresh TCv2 module
    covering every Mach-O in the final gpuaddon plus xpc/launchd.plist.sig.
"""
import argparse
import hashlib
import plistlib
import struct
import uuid
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
AUDIO_TUNINGS_DIR = REPO_ROOT / "package" / "audio27" / "tunings"
DEFAULT_DAEMONS_DIR = REPO_ROOT / "package" / "daemons"

MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64 = 0x19
LC_CODE_SIGNATURE = 0x1D
LC_LOAD_DYLIB = 0x0C
LC_LOAD_WEAK_DYLIB = 0x80000018
CSMAGIC_EMBEDDED_SIGNATURE = 0xFADE0CC0
CSMAGIC_CODEDIRECTORY = 0xFADE0C02

FOUNDATION_PATH = b"/System/Library/Frameworks/Foundation.framework/Foundation"

STRIP_PERSONAL_PATHS = {
    "wifi-test.txt",
    "appsync/probe/wifi-install.plist",
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_code_signature(data: bytes) -> dict:
    if len(data) < 32 or struct.unpack_from("<II", data, 0) != (MH_MAGIC_64, 0x0100000C):
        raise ValueError("Expected thin 64-bit ARM64/ARM64e Mach-O")
    ncmds, _ = struct.unpack_from("<II", data, 16)
    cur = 32
    sigs = []
    for _ in range(ncmds):
        cmd, sz = struct.unpack_from("<II", data, cur)
        if cmd == LC_CODE_SIGNATURE:
            sigs.append(struct.unpack_from("<II", data, cur + 8))
        cur += sz
    if len(sigs) != 1:
        raise ValueError(f"Expected 1 LC_CODE_SIGNATURE, got {len(sigs)}")
    sig_off, sig_cap = sigs[0]
    sb_magic, sb_len, sb_cnt = struct.unpack_from(">III", data, sig_off)
    if sb_magic != CSMAGIC_EMBEDDED_SIGNATURE or sb_len > sig_cap:
        raise ValueError("Invalid SuperBlob header")
    for i in range(sb_cnt):
        _, rel = struct.unpack_from(">II", data, sig_off + 12 + i * 8)
        pos = sig_off + rel
        cmagic, clen = struct.unpack_from(">II", data, pos)
        if cmagic == CSMAGIC_CODEDIRECTORY and data[pos + 37] == 2:
            cd = data[pos:pos + clen]
            _, _, _, flags, digest_off, name_off, _, pages, limit = struct.unpack_from(">9I", cd, 0)
            ident = cd[name_off:].split(b"\x00", 1)[0].decode("utf-8", "replace")
            return {
                "pos": pos, "len": clen, "cd": cd, "flags": flags,
                "digest_off": digest_off, "pages": pages, "limit": limit,
                "identifier": ident, "cdhash20": hashlib.sha256(cd).digest()[:20],
            }
    raise ValueError("No SHA-256 CodeDirectory found")


def extract_macho_cdhash20(data: bytes) -> bytes | None:
    if len(data) < 32 or struct.unpack_from("<I", data, 0)[0] != MH_MAGIC_64:
        return None
    try:
        return parse_code_signature(data)["cdhash20"]
    except ValueError:
        return None


def update_cd_page_hashes(orig: bytes, patched: bytearray) -> tuple[bytes, bytes, bytes]:
    info = parse_code_signature(orig)
    limit = info["limit"]
    if len(patched) != len(orig):
        raise ValueError("In-place patch must preserve Mach-O file length")
    for i, off in enumerate(range(0, limit, 4096)):
        end = min(off + 4096, limit)
        if orig[off:end] != patched[off:end]:
            at = info["pos"] + info["digest_off"] + i * 32
            patched[at:at + 32] = hashlib.sha256(patched[off:end]).digest()
    after = parse_code_signature(bytes(patched))
    return bytes(patched), info["cdhash20"], after["cdhash20"]


def macho_list_dylibs(data: bytes) -> list[str]:
    ncmds = struct.unpack_from("<I", data, 16)[0]
    cur = 32
    out = []
    for _ in range(ncmds):
        cmd, sz = struct.unpack_from("<II", data, cur)
        if cmd in (LC_LOAD_DYLIB, LC_LOAD_WEAK_DYLIB, 0x8000001F, 0x80000023):
            soff = struct.unpack_from("<I", data, cur + 8)[0]
            out.append(data[cur + soff:cur + sz].split(b"\x00", 1)[0].decode("utf-8", "replace"))
        cur += sz
    return out


def replace_foundation_dylib(data: bytes, dylib_path: str) -> bytes:
    if dylib_path in macho_list_dylibs(data):
        return data
    ncmds, _ = struct.unpack_from("<II", data, 16)
    cur = 32
    out = bytearray(data)
    replaced = 0
    raw_name = dylib_path.encode("utf-8") + b"\x00"
    for _ in range(ncmds):
        cmd, sz = struct.unpack_from("<II", data, cur)
        if cmd == LC_LOAD_DYLIB:
            soff = struct.unpack_from("<I", data, cur + 8)[0]
            existing = data[cur + soff:cur + sz].split(b"\x00", 1)[0]
            if existing == FOUNDATION_PATH:
                avail = sz - soff
                if len(raw_name) > avail:
                    raise ValueError(f"Replacement dylib {dylib_path} ({len(raw_name)} B) exceeds {avail} B")
                out[cur + soff:cur + sz] = raw_name.ljust(avail, b"\x00")
                replaced += 1
        cur += sz
    if replaced != 1:
        raise ValueError(f"Expected 1 Foundation dependency to replace, found {replaced}")
    return bytes(out)


def append_load_dylib(data: bytes, dylib_path: str, weak: bool = False) -> bytes:
    if dylib_path in macho_list_dylibs(data):
        return data
    ncmds, cmd_sz = struct.unpack_from("<II", data, 16)
    cur = 32
    end = 32 + cmd_sz
    min_sect_off = len(data)
    for _ in range(ncmds):
        cmd, sz = struct.unpack_from("<II", data, cur)
        if cmd == LC_SEGMENT_64:
            nsects = struct.unpack_from("<I", data, cur + 64)[0]
            for s in range(nsects):
                soff = struct.unpack_from("<I", data, cur + 72 + s * 80 + 48)[0]
                if 0 < soff < min_sect_off:
                    min_sect_off = soff
        cur += sz
    name_b = dylib_path.encode("utf-8") + b"\x00"
    lc_len = ((24 + len(name_b)) + 7) & ~7
    if end + lc_len > min_sect_off or data[end:end + lc_len] != bytes(lc_len):
        raise ValueError(f"Insufficient zeroed Mach-O header padding for {dylib_path}")
    cmd_id = LC_LOAD_WEAK_DYLIB if weak else LC_LOAD_DYLIB
    lc = struct.pack("<IIIIII", cmd_id, lc_len, 24, 2, 0x00010000, 0x00010000) + name_b.ljust(lc_len - 24, b"\x00")
    out = bytearray(data)
    out[end:end + lc_len] = lc
    struct.pack_into("<II", out, 16, ncmds + 1, cmd_sz + lc_len)
    return bytes(out)


def patch_macho_in_place(orig: bytes, foundation_swap: str | None = None,
                         append_dylibs: list[tuple[str, bool]] | None = None) -> tuple[bytes, bytes, bytes]:
    work = orig
    if foundation_swap:
        work = replace_foundation_dylib(work, foundation_swap)
    for path, weak in (append_dylibs or []):
        work = append_load_dylib(work, path, weak=weak)
    return update_cd_page_hashes(orig, bytearray(work))


def resign_detached_sig(template_sig: bytes, new_data: bytes) -> tuple[bytes, bytes]:
    sb_magic, _, sb_cnt = struct.unpack_from(">3I", template_sig, 0)
    if sb_magic != CSMAGIC_EMBEDDED_SIGNATURE or sb_cnt < 1:
        raise ValueError("Invalid detached signature SuperBlob")
    slots = []
    for i in range(sb_cnt):
        bt, bo = struct.unpack_from(">2I", template_sig, 12 + i * 8)
        _, cl = struct.unpack_from(">2I", template_sig, bo)
        slots.append((bt, template_sig[bo:bo + cl]))
    cd0 = bytearray(slots[0][1])
    cm, _, _, fl, hoff, _, _, _, _ = struct.unpack_from(">9I", cd0, 0)
    if cm != CSMAGIC_CODEDIRECTORY or not (fl & 0x2):
        raise ValueError("Expected ad-hoc CodeDirectory in template signature")
    new_limit = len(new_data)
    new_ncode = (new_limit + 4095) // 4096
    prefix = bytearray(cd0[:hoff])
    new_cd_len = hoff + new_ncode * 32
    struct.pack_into(">I", prefix, 4, new_cd_len)
    struct.pack_into(">I", prefix, 12, 0x2)  # CS_ADHOC only (matches Apple codesign)
    struct.pack_into(">II", prefix, 28, new_ncode, new_limit)
    if len(prefix) >= 64 and struct.unpack_from(">Q", prefix, 56)[0] != 0:
        struct.pack_into(">Q", prefix, 56, new_limit)
    page_hashes = b"".join(
        hashlib.sha256(new_data[i * 4096:(i + 1) * 4096]).digest()
        for i in range(new_ncode)
    )
    new_cd = bytes(prefix) + page_hashes
    kept_tail = [(bt, b) for bt, b in slots[1:] if bt <= 0x10000]
    new_slots = [(slots[0][0], new_cd)] + kept_tail
    cur = 12 + 8 * len(new_slots)
    index, body = bytearray(), bytearray()
    for bt, blob in new_slots:
        index += struct.pack(">2I", bt, cur)
        body += blob
        cur += len(blob)
    out_sig = struct.pack(">3I", sb_magic, cur, len(new_slots)) + bytes(index) + bytes(body)
    return out_sig, hashlib.sha256(new_cd).digest()[:20]


def extract_detached_sig_cdhash20(sig: bytes) -> bytes:
    sb_magic, _, sb_cnt = struct.unpack_from(">3I", sig, 0)
    if sb_magic != CSMAGIC_EMBEDDED_SIGNATURE:
        raise ValueError("Invalid detached signature SuperBlob")
    for i in range(sb_cnt):
        _, bo = struct.unpack_from(">2I", sig, 12 + i * 8)
        cm, cl = struct.unpack_from(">2I", sig, bo)
        if cm == CSMAGIC_CODEDIRECTORY and sig[bo + 37] == 2:
            return hashlib.sha256(sig[bo:bo + cl]).digest()[:20]
    raise ValueError("No SHA-256 CodeDirectory in detached signature")


def read_ngpuadd2(path: Path) -> dict[str, tuple[int, bytes]]:
    data = path.read_bytes()
    magic, count, total = struct.unpack_from("<8sQQ", data, 0)
    if magic != b"NGPUADD2" or total != len(data):
        raise ValueError(f"Invalid NGPUADD2 header in {path}")
    files: dict[str, tuple[int, bytes]] = {}
    at = 24
    for _ in range(count):
        nlen, mode, size, packed = struct.unpack_from("<IIQQ", data, at)
        at += 24
        name = data[at:at + nlen - 1].decode("utf-8")
        at += (nlen + 7) & ~7
        content = zlib.decompress(data[at:at + packed])
        if len(content) != size:
            raise ValueError(f"Size mismatch decompressing {name}")
        files[name] = (mode, content)
        at += (packed + 7) & ~7
    if at != len(data):
        raise ValueError("Trailing bytes in NGPUADD2")
    return files


def write_ngpuadd2(path: Path, files: dict[str, tuple[int, bytes]]) -> None:
    chunks = []
    for name in sorted(files.keys()):
        mode, content = files[name]
        name_b = name.encode("utf-8") + b"\x00"
        if len(name_b) > 160 or ".." in name.split("/") or name.startswith("/"):
            raise ValueError(f"Invalid NGPUADD2 path: {name}")
        packed = zlib.compress(content, level=6)
        hdr = struct.pack("<IIQQ", len(name_b), mode, len(content), len(packed))
        name_pad = name_b + bytes(((len(name_b) + 7) & ~7) - len(name_b))
        data_pad = packed + bytes(((len(packed) + 7) & ~7) - len(packed))
        chunks.append(hdr + name_pad + data_pad)
    body = b"".join(chunks)
    total = 24 + len(body)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(struct.pack("<8sQQ", b"NGPUADD2", len(files), total) + body)


def _der_read_tl(buf: bytes, pos: int) -> tuple[int, int, int]:
    tag = buf[pos]
    first = buf[pos + 1]
    pos += 2
    if first < 0x80:
        return tag, first, pos
    nb = first & 0x7F
    return tag, int.from_bytes(buf[pos:pos + nb], "big"), pos + nb


def load_trustcache_modules(path: Path) -> list[bytes]:
    raw = path.read_bytes()
    if raw[0] == 0x30:
        _, seq_len, pos = _der_read_tl(raw, 0)
        end = pos + seq_len
        while pos < end:
            t, l, p = _der_read_tl(raw, pos)
            if t == 0x04:
                payload = raw[p:p + l]
                ver, _, nent = struct.unpack_from("<I16sI", payload, 0)
                if ver == 2 and len(payload) == 24 + nent * 24:
                    return [payload]
            pos = p + l
        raise ValueError(f"Could not locate TCv2 OCTET STRING inside IM4P: {path}")
    if len(raw) >= 24:
        ver, _, nent = struct.unpack_from("<I16sI", raw, 0)
        if ver == 2 and len(raw) == 24 + nent * 24:
            return [raw]
    cnt, = struct.unpack_from("<I", raw, 0)
    if 1 <= cnt <= 64 and len(raw) >= 4 * (cnt + 1):
        offs = (*struct.unpack_from(f"<{cnt}I", raw, 4), len(raw))
        if offs[0] == 4 * (cnt + 1):
            mods = [raw[l:r] for l, r in zip(offs, offs[1:])]
            for m in mods:
                ver, _, nent = struct.unpack_from("<I16sI", m, 0)
                if ver != 2 or len(m) != 24 + nent * 24:
                    raise ValueError(f"Invalid TCv2 module inside multi-module {path}")
            return mods
    raise ValueError(f"Unrecognized TrustCache format: {path}")


def build_multi_trustcache(base_modules: list[bytes], cdhash_meta: dict[bytes, bytes], out_path: Path) -> dict:
    existing_all = set()
    for m in base_modules:
        _, _, nent = struct.unpack_from("<I16sI", m, 0)
        for i in range(nent):
            existing_all.add(m[24 + i * 24:24 + i * 24 + 20])
    entries = {}
    for h20, meta4 in cdhash_meta.items():
        if h20 not in existing_all:
            entries[h20] = h20 + meta4
    sorted_recs = b"".join(entries[k] for k in sorted(entries.keys()))
    mod_uuid = uuid.uuid5(uuid.NAMESPACE_OID, hashlib.sha256(sorted_recs).hexdigest()).bytes
    user_mod = struct.pack("<I16sI", 2, mod_uuid, len(entries)) + sorted_recs
    modules = list(base_modules) + [user_mod]
    cur = 4 * (len(modules) + 1)
    offs = []
    for m in modules:
        offs.append(cur)
        cur += len(m)
    blob = struct.pack(f"<I{len(modules)}I", len(modules), *offs) + b"".join(modules)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(blob)
    return {"modules": len(modules), "user_entries": len(entries), "total_bytes": len(blob), "sha256": sha256_bytes(blob)}


def build_default_audio_tunings() -> dict[str, tuple[int, bytes]]:
    out: dict[str, tuple[int, bytes]] = {}
    pb_roles = ("speaker_general", "speaker_latenight_general", "speaker_movie", "speaker_latenight_movie",
                "speaker_alarm", "speaker_measurement", "speaker_raw", "speaker_ringtone")
    mic_roles = ("front_mic_general", "bottom_mic_general", "bottom_mic_hearing_accessibility",
                 "bottom_mic2_general", "back_mic_general", "beamformed_mic_general",
                 "front_mic_measurement", "bottom_mic_measurement", "bottom_mic2_measurement",
                 "back_mic_measurement", "beamformed_mic_measurement", "bottom_mic_voice_messages",
                 "bottom_mic_voice_recognition", "beamformed_mic_voice_messages",
                 "beamformed_mic_voice_recognition", "siri_barge_in", "beamformed_mic_video_recording",
                 "spatial_video_recording", "multicam_recording", "stereo_recording",
                 "mic_peripheral", "mic_peripheral_allmics")
    cfgs = {r: {"graph": "nezha_playback", "austrip": "nezha_playback", "propstrip": "nezha_playback",
                "chainType": "dflt", "busChannelCounts": [[2, 2]]} for r in pb_roles}
    for r in mic_roles:
        cfgs[r] = {"graph": "nezha_microphone", "austrip": "nezha_microphone", "propstrip": "nezha_microphone",
                   "chainType": "dflt", "busChannelCounts": [[1, 1]]}
    cfgs["actuator_general"] = {"graph": "actuator_general", "austrip": "actuator_general",
                                "chainType": "dflt", "busChannelCounts": [[2, 1]]}
    graph_cfg = {"CommonData": {"tuningPath": "/Library/Audio/Tunings/AID8001/VAD",
                                "presetPath": "/Library/Audio/Tunings/AID8001/AU", "tuningFilePrefix": ""},
                 "Configurations": cfgs}
    out["audio-tunings/graph_configurations.plist"] = (0o644, plistlib.dumps(graph_cfg, fmt=plistlib.FMT_BINARY))
    for role in ("nezha_microphone", "nezha_playback"):
        out[f"audio-tunings/{role}.austrip"] = (0o644, plistlib.dumps({"strips": [{"effects": []}]}, fmt=plistlib.FMT_BINARY))
        out[f"audio-tunings/{role}.propstrip"] = (0o644, plistlib.dumps({"Boxes": []}, fmt=plistlib.FMT_BINARY))
        dspg = AUDIO_TUNINGS_DIR / f"{role}.dspg"
        if dspg.is_file():
            out[f"audio-tunings/{role}.dspg"] = (0o644, dspg.read_bytes())
    return out


def infer_mode(path: Path, data: bytes) -> int:
    if len(data) >= 4 and struct.unpack_from("<I", data, 0)[0] in (MH_MAGIC_64, 0xCAFEBABE, 0xBEBAFECA, 0xFEEDFACE):
        return 0o755
    if data.startswith(b"#!"):
        return 0o755
    return 0o644


def overlay_directory(files: dict[str, tuple[int, bytes]], root: Path, prefix: str = "") -> int:
    added = 0
    for p in sorted(root.rglob("*")):
        if not p.is_file() or p.is_symlink() or p.name in ("SHA256SUMS.txt", ".DS_Store", "USERLAND-MANIFEST.json"):
            continue
        rel = p.relative_to(root).as_posix()
        key = f"{prefix}/{rel}" if prefix else rel
        if key in STRIP_PERSONAL_PATHS:
            continue
        data = p.read_bytes()
        files[key] = (infer_mode(p, data), data)
        added += 1
    return added


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--base-addon", type=Path)
    p.add_argument("--userland-dir", type=Path)
    p.add_argument("--vendor-firmware-dir", type=Path)
    p.add_argument("--extra-userland", type=Path, action="append", default=[])
    p.add_argument("--os-root", type=Path)
    p.add_argument("--patch-dylib", action="append", default=[],
                   help="Generic Mach-O dylib injection: OS_REL:ADDON_REL:DYLIB_PATH:weak|required")
    p.add_argument("--ipsw-trustcaches", type=Path, nargs="+", required=True)
    p.add_argument("--out-addon", type=Path, required=True)
    p.add_argument("--out-trustcache", type=Path, required=True)
    args = p.parse_args()

    files: dict[str, tuple[int, bytes]] = {}
    if args.base_addon:
        files = read_ngpuadd2(args.base_addon)
        for bad in list(STRIP_PERSONAL_PATHS):
            files.pop(bad, None)
        print(f"[ADDON] Loaded base addon: {len(files)} entries")

    for k, v in build_default_audio_tunings().items():
        files.setdefault(k, v)
    files.setdefault("appsync/libexec/unixnu-wpa_supplicant.conf", (0o644, b"ap_scan=1\n"))

    if args.userland_dir:
        print(f"[ADDON] Overlaid userland-dir: {overlay_directory(files, args.userland_dir)} files")
    if args.vendor_firmware_dir:
        prefix = "" if (args.vendor_firmware_dir / "firmware").is_dir() else "firmware"
        print(f"[ADDON] Overlaid vendor-firmware-dir: {overlay_directory(files, args.vendor_firmware_dir, prefix=prefix)} files")
    for extra in args.extra_userland:
        print(f"[ADDON] Overlaid extra-userland ({extra.name}): {overlay_directory(files, extra)} files")

    if DEFAULT_DAEMONS_DIR.is_dir():
        for plist in sorted(DEFAULT_DAEMONS_DIR.glob("*.plist")):
            if plist.name == "org.unixnu.nezha.appsync-probe.plist" and "appsync/libexec/unixnu-appsync-probe" not in files:
                continue
            files.setdefault(f"daemons/{plist.name}", (0o644, plist.read_bytes()))

    if "addons/NativeAdrenoMetal.bundle/NativeAdrenoMetal" in files:
        files.setdefault("addons/NativeAdrenoMetal.publish", (0o644, b"1\n"))
    if "bluetooth-lib/QcaBTType0.dylib" in files or "bluetooth-bin/BlueTool" in files:
        files.setdefault("bluetooth-bin/QcaBluetooth.runtime", (0o644, b"org.unixnu.nezha.bluetooth27.runtime=1\n"))

    # Link Dynamic Island adapter into UniXNUAppSync.dylib so SpringBoard loads it automatically.
    if "appsync/lib/UniXNUAppSync.dylib" in files and "appsync/lib/libNezhaIsland27.dylib" in files:
        as_bytes = files["appsync/lib/UniXNUAppSync.dylib"][1]
        if "/usr/lib/libNezhaIsland27.dylib" not in macho_list_dylibs(as_bytes):
            patched, _, _ = patch_macho_in_place(as_bytes, append_dylibs=[("/usr/lib/libNezhaIsland27.dylib", False)])
            files["appsync/lib/UniXNUAppSync.dylib"] = (0o755, patched)
            print("[ADDON] Linked /usr/lib/libNezhaIsland27.dylib into UniXNUAppSync.dylib")

    extra_patches: dict[str, list[tuple[str, str, bool]]] = {}
    for spec in args.patch_dylib:
        parts = spec.split(":")
        if len(parts) != 4 or parts[3] not in ("weak", "required"):
            raise SystemExit(f"Invalid --patch-dylib spec: {spec}")
        extra_patches.setdefault(parts[1], []).append((parts[0], parts[2], parts[3] == "weak"))

    donor_orig_cdhash: dict[bytes, bytes] = {}
    if args.os_root:
        os_root = args.os_root
        if "appsync/lib/UniXNUAppSync.dylib" in files:
            sb_src = os_root / "System/Library/CoreServices/SpringBoard.app"
            if sb_src.is_dir():
                overlay_directory(files, sb_src, prefix="appsync/coreservices/SpringBoard.app")
                files["appsync/coreservices/SpringBoard.app/UniXNUAppSync.runtime"] = (0o644, b"24A446\n")
                patched, orig_cd, new_cd = patch_macho_in_place((sb_src / "SpringBoard").read_bytes(), foundation_swap="/usr/lib/UniXNUAppSync.dylib")
                files["appsync/coreservices/SpringBoard.app/SpringBoard"] = (0o755, patched)
                donor_orig_cdhash[new_cd] = orig_cd

            hlp_src = os_root / "System/Library/PrivateFrameworks/MobileInstallation.framework/XPCServices/com.apple.MobileInstallationHelperService.xpc"
            if not hlp_src.is_dir():
                hlp_src = os_root / "System/Library/Frameworks/MobileInstallation.framework/XPCServices/com.apple.MobileInstallationHelperService.xpc"
            if hlp_src.is_dir():
                overlay_directory(files, hlp_src, prefix="appsync/helper")
                files["appsync/helper/UniXNUAppSync.runtime"] = (0o644, b"24A446\n")
                patched, orig_cd, new_cd = patch_macho_in_place((hlp_src / "com.apple.MobileInstallationHelperService").read_bytes(), foundation_swap="/usr/lib/UniXNUAppSync.dylib")
                files["appsync/helper/com.apple.MobileInstallationHelperService"] = (0o755, patched)
                donor_orig_cdhash[new_cd] = orig_cd

            inst_src = os_root / "usr/libexec/installd"
            if inst_src.is_file():
                extra_inst = [(d, w) for (_, d, w) in extra_patches.pop("appsync/libexec/installd", [])]
                patched, orig_cd, new_cd = patch_macho_in_place(inst_src.read_bytes(), foundation_swap="/usr/lib/UniXNUAppSync.dylib", append_dylibs=extra_inst)
                files["appsync/libexec/installd"] = (0o755, patched)
                donor_orig_cdhash[new_cd] = orig_cd

        if "bluetooth-lib/QcaBTType0.dylib" in files:
            bt_src = os_root / "usr/sbin/bluetoothd"
            if bt_src.is_file():
                orig_bt = bt_src.read_bytes()
                bt_work = orig_bt
                qbt_tools = REPO_ROOT / "components" / "QcaBluetooth" / "tools"
                if (qbt_tools / "native_ios27.py").is_file():
                    import sys as _sys
                    if str(qbt_tools) not in _sys.path:
                        _sys.path.insert(0, str(qbt_tools))
                    from native_ios27 import NativeImage
                    bt_img = NativeImage(bt_src).vendor_routing().volatile_root_keys().h4_shutdown().capability_adapter()
                    bt_work = bytes(bt_img.data)
                bt_work = append_load_dylib(bt_work, "/usr/lib/QcaBTType0.dylib", weak=False)
                patched, orig_cd, new_cd = update_cd_page_hashes(orig_bt, bytearray(bt_work))
                files["bluetooth-bin/bluetoothd"] = (0o755, patched)
                donor_orig_cdhash[new_cd] = orig_cd

        vt_mlib = os_root / "System/Library/Frameworks/VideoToolbox.framework/default.metallib"
        if vt_mlib.is_file() and any(k.startswith("camera-media/") for k in files):
            files.setdefault("camera-media/VideoToolbox.metallib", (0o644, vt_mlib.read_bytes()))

        for addon_rel, spec_list in extra_patches.items():
            if addon_rel in files:
                src_bin = files[addon_rel][1]
                prev_cd = extract_macho_cdhash20(src_bin)
                prev_orig = donor_orig_cdhash.pop(prev_cd, None) if prev_cd else None
            else:
                src_bin = (os_root / spec_list[0][0]).read_bytes()
                prev_orig = None
            existing = set(macho_list_dylibs(src_bin))
            todo = [(d, w) for (_, d, w) in spec_list if d not in existing]
            if todo:
                patched, orig_cd, new_cd = patch_macho_in_place(src_bin, append_dylibs=todo)
                files[addon_rel] = (0o755, patched)
                donor_orig_cdhash[new_cd] = prev_orig or orig_cd

        lp_src = os_root / "System/Library/xpc/launchd.plist"
        sig_src = os_root / "System/Library/xpc/launchd.plist.sig"
        if lp_src.is_file() and sig_src.is_file():
            lp = plistlib.loads(lp_src.read_bytes())
            ld = lp.setdefault("LaunchDaemons", {})
            if "bluetooth-bin/BlueTool" in files:
                bt_key = "/System/Library/LaunchDaemons/com.apple.BlueTool.plist"
                if isinstance(ld.get(bt_key), dict):
                    bt_job = dict(ld[bt_key])
                    bt_job["UserName"] = "root"
                    bt_job["EnablePressuredExit"] = False
                    bt_job["EnableTransactions"] = True
                    bt_job["ThrottleInterval"] = 3
                    ld[bt_key] = bt_job
            for k in sorted(files.keys()):
                if k.startswith("daemons/") and k.endswith(".plist"):
                    ld[f"/System/Library/LaunchDaemons/{Path(k).name}"] = plistlib.loads(files[k][1])
            new_lp_bytes = plistlib.dumps(lp, fmt=plistlib.FMT_BINARY)
            new_sig_bytes, _ = resign_detached_sig(sig_src.read_bytes(), new_lp_bytes)
            files["xpc/launchd.plist"] = (0o644, new_lp_bytes)
            files["xpc/launchd.plist.sig"] = (0o644, new_sig_bytes)
            print(f"[ADDON] Re-signed xpc/launchd.plist ({len(new_lp_bytes):,} B)")
    else:
        for addon_rel, spec_list in extra_patches.items():
            if addon_rel in files:
                patched, orig_cd, new_cd = patch_macho_in_place(
                    files[addon_rel][1],
                    append_dylibs=[(d, w) for (_, d, w) in spec_list],
                )
                files[addon_rel] = (0o755, patched)
                donor_orig_cdhash[new_cd] = orig_cd
        if "xpc/launchd.plist" in files and "xpc/launchd.plist.sig" in files:
            lp = plistlib.loads(files["xpc/launchd.plist"][1])
            ld = lp.setdefault("LaunchDaemons", {})
            changed = False
            for k in sorted(files.keys()):
                if k.startswith("daemons/") and k.endswith(".plist"):
                    job = plistlib.loads(files[k][1])
                    ld_key = f"/System/Library/LaunchDaemons/{Path(k).name}"
                    if ld.get(ld_key) != job:
                        ld[ld_key] = job
                        changed = True
            if changed:
                new_lp_bytes = plistlib.dumps(lp, fmt=plistlib.FMT_BINARY)
                new_sig_bytes, _ = resign_detached_sig(files["xpc/launchd.plist.sig"][1], new_lp_bytes)
                files["xpc/launchd.plist"] = (0o644, new_lp_bytes)
                files["xpc/launchd.plist.sig"] = (0o644, new_sig_bytes)
                print(f"[ADDON] Updated & re-signed xpc/launchd.plist ({len(new_lp_bytes):,} B)")
    write_ngpuadd2(args.out_addon, files)
    print(f"[ADDON] Wrote {args.out_addon}: {len(files)} entries, {args.out_addon.stat().st_size:,} B")

    base_modules: list[bytes] = []
    for tc_path in args.ipsw_trustcaches:
        base_modules.extend(load_trustcache_modules(tc_path))
    donor_meta: dict[bytes, bytes] = {}
    for m in base_modules:
        _, _, nent = struct.unpack_from("<I16sI", m, 0)
        for i in range(nent):
            donor_meta.setdefault(m[24 + i * 24:24 + i * 24 + 20], m[24 + i * 24 + 20:24 + i * 24 + 24])

    cdhash_meta: dict[bytes, bytes] = {}
    default_meta = bytes((2, 0, 0, 0))
    for name, (_, content) in sorted(files.items()):
        if name == "xpc/launchd.plist.sig":
            cdhash_meta[extract_detached_sig_cdhash20(content)] = default_meta
            continue
        h20 = extract_macho_cdhash20(content)
        if h20 is not None:
            orig_cd = donor_orig_cdhash.get(h20)
            fallback_meta = {
                "appsync/coreservices/SpringBoard.app/SpringBoard": bytes((2, 0, 1, 0)),
                "appsync/helper/com.apple.MobileInstallationHelperService": bytes((2, 0, 5, 0)),
            }.get(name, default_meta)
            cdhash_meta[h20] = donor_meta.get(orig_cd, fallback_meta) if orig_cd else fallback_meta

    tc_info = build_multi_trustcache(base_modules, cdhash_meta, args.out_trustcache)
    print(f"[TRUST] Wrote {args.out_trustcache}: {tc_info}")


if __name__ == "__main__":
    main()
