#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""End-to-end L4b/L5 image packager for Xiaomi 17 Ultra (nezha) on YouNiXNU (iOS 27.0.1 / 24A446)."""
import argparse
import subprocess
import sys
import tomllib
from pathlib import Path

PKG_DIR = Path(__file__).resolve().parent
REPO_ROOT = PKG_DIR.parents[1]


def run_step(cmd: list[str]) -> None:
    print("[RUN]", " ".join(cmd))
    subprocess.run(cmd, check=True)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--board-config", type=Path, default=REPO_ROOT / "BoardConfig.toml")
    p.add_argument("--extra-boot-args", action="append", default=[])
    p.add_argument("--raw-kernel", type=Path, required=True)
    p.add_argument("--adt", type=Path, help="Pre-finalized bootable kernel.macho.adt")
    p.add_argument("--base-adt", type=Path, help="Normalized ADT from `m dtb` (auto-finalized via pack_adt.py)")
    p.add_argument("--vendor-inputs", type=Path, help="Unified vendor-inputs directory from extract_android_firmware.py")
    p.add_argument("--root-extents", type=Path, help="`pinfile extents root.img --json`")
    p.add_argument("--root-bytes", type=int, help="Optional SHNGROOT byte length override (4 KiB aligned)")
    p.add_argument("--data-extents", type=Path, help="`pinfile extents data.img --json`")
    p.add_argument("--data-volume-uuid", help="APFS Data volume UUID")
    p.add_argument("--protected-extents", type=Path, action="append", default=[],
                   help="One or more `pinfile extents --json` files for unixnu-protected-extents (repeatable)")
    p.add_argument("--baseband-extents", type=Path, help="`pinfile extents baseband.img --json`")
    p.add_argument("--baseband-sha256", help="64-hex-char SHA-256 of NBARCH01 baseband.img")
    p.add_argument("--baseband-image", type=Path, help="Local NBARCH01 baseband.img (auto-hashes SHA-256)")
    p.add_argument("--unique-chip-id", help="16-hex-char (8 nonzero bytes) unique-chip-id")
    p.add_argument("--wifi-mac", help="Optional 6-byte Wi-Fi MAC")
    p.add_argument("--bt-mac", help="Optional 6-byte Bluetooth MAC")
    p.add_argument("--region-info", default="ZP/A", help="Region code (default ZP/A)")
    p.add_argument("--chosen-json", type=Path, action="append", default=[], help="Extra /chosen hex JSON")
    p.add_argument("--donor-kernelcache", type=Path, required=True)
    p.add_argument("--vroot", type=Path, required=True)
    p.add_argument("--scratch-data", type=Path, required=True)
    p.add_argument("--ipsw-trustcaches", type=Path, nargs="+", required=True)
    p.add_argument("--gpu-fw-dir", type=Path)
    p.add_argument("--audio-fw-dir", type=Path)
    p.add_argument("--iris-fw", type=Path)
    p.add_argument("--sensors-dir", type=Path)
    p.add_argument("--camera-dir", type=Path)
    p.add_argument("--tele-variant", type=int, choices=[0, 1, 2], default=2)
    p.add_argument("--section-bin", action="append", default=[])
    p.add_argument("--allow-empty-optional", action="store_true")
    p.add_argument("--base-addon", type=Path)
    p.add_argument("--userland-dir", type=Path)
    p.add_argument("--vendor-firmware-dir", type=Path)
    p.add_argument("--extra-userland", type=Path, action="append", default=[])
    p.add_argument("--os-root", type=Path)
    p.add_argument("--os-dmg", type=Path, help="Decrypted iOS 27 OS.dmg (auto-extracted via extract_os_files.py)")
    p.add_argument("--extract-python", default=sys.executable, help="Python interpreter with pyfsapfs for --os-dmg")
    p.add_argument("--patch-dylib", action="append", default=[])
    p.add_argument("--boot-prefix", type=Path)
    p.add_argument("--shim", type=Path)
    p.add_argument("--uefi-fd", type=Path)
    p.add_argument("--prelink-python", default=sys.executable)
    p.add_argument("--out-dir", type=Path, required=True)
    args = p.parse_args()

    cfg = tomllib.loads(args.board_config.read_text(encoding="utf-8"))
    raw_args = cfg["board"]["boot_args"]
    boot_args = " ".join(raw_args) if isinstance(raw_args, list) else str(raw_args).strip()
    if args.extra_boot_args:
        boot_args = boot_args + " " + " ".join(args.extra_boot_args)
    if len(boot_args.encode("utf-8")) >= 1024:
        raise SystemExit(f"boot_args exceeds 1023 B XNU limit ({len(boot_args)} B)")

    args.out_dir.mkdir(parents=True, exist_ok=True)
    fw_out = args.out_dir / "kernel"
    addon_out = args.out_dir / "addon"
    boot_out = args.out_dir / "image"

    vendor_fw_dir = args.vendor_firmware_dir
    if not vendor_fw_dir and args.vendor_inputs and (args.vendor_inputs / "wifi-bt").is_dir():
        vendor_fw_dir = args.vendor_inputs / "wifi-bt"

    # 1. Finalize ADT if --base-adt was supplied
    adt_path = args.adt
    if not adt_path:
        if not args.base_adt:
            raise SystemExit("Provide either --adt (pre-finalized) or --base-adt (from `m dtb`)")
        adt_path = args.out_dir / "kernel.macho.adt"
        adt_cmd = [
            sys.executable, str(PKG_DIR / "pack_adt.py"),
            "--base-adt", str(args.base_adt),
            "--region-info", args.region_info,
            "--out", str(adt_path),
        ]
        if args.vendor_inputs:
            adt_cmd += ["--vendor-inputs", str(args.vendor_inputs)]
        if vendor_fw_dir:
            adt_cmd += ["--vendor-firmware-dir", str(vendor_fw_dir)]
        if args.root_extents:
            adt_cmd += ["--root-extents", str(args.root_extents)]
        if args.root_bytes:
            adt_cmd += ["--root-bytes", str(args.root_bytes)]
        if args.data_extents:
            adt_cmd += ["--data-extents", str(args.data_extents)]
        if args.data_volume_uuid:
            adt_cmd += ["--data-volume-uuid", args.data_volume_uuid]
        for pe in args.protected_extents:
            adt_cmd += ["--protected-extents", str(pe)]
        if args.baseband_extents:
            adt_cmd += ["--baseband-extents", str(args.baseband_extents)]
        if args.baseband_sha256:
            adt_cmd += ["--baseband-sha256", args.baseband_sha256]
        if args.baseband_image:
            adt_cmd += ["--baseband-image", str(args.baseband_image)]
        if args.unique_chip_id:
            adt_cmd += ["--unique-chip-id", args.unique_chip_id]
        if args.wifi_mac:
            adt_cmd += ["--wifi-mac", args.wifi_mac]
        if args.bt_mac:
            adt_cmd += ["--bt-mac", args.bt_mac]
        for cj in args.chosen_json:
            adt_cmd += ["--chosen-json", str(cj)]
        run_step(adt_cmd)

    # 2. Extract stock iOS files from --os-dmg if --os-root was not pre-extracted
    os_root_path = args.os_root
    if not os_root_path and args.os_dmg:
        os_root_path = args.out_dir / "os-root"
        run_step([
            args.extract_python, str(PKG_DIR / "extract_os_files.py"),
            "--os-dmg", str(args.os_dmg),
            "--out-dir", str(os_root_path),
        ])

    # 3. Firmware injection + strict 38-component prelink + HMAC sealing
    fw_cmd = [
        sys.executable, str(PKG_DIR / "pack_firmware.py"),
        "--raw-kernel", str(args.raw_kernel),
        "--donor-kernelcache", str(args.donor_kernelcache),
        "--out-dir", str(fw_out),
        "--kernel-args", boot_args,
        "--prelink-python", args.prelink_python,
        "--tele-variant", str(args.tele_variant),
    ]
    if args.vendor_inputs:
        fw_cmd += ["--vendor-inputs", str(args.vendor_inputs)]
    if args.gpu_fw_dir:
        fw_cmd += ["--gpu-fw-dir", str(args.gpu_fw_dir)]
    if args.audio_fw_dir:
        fw_cmd += ["--audio-fw-dir", str(args.audio_fw_dir)]
    if args.iris_fw:
        fw_cmd += ["--iris-fw", str(args.iris_fw)]
    if args.sensors_dir:
        fw_cmd += ["--sensors-dir", str(args.sensors_dir)]
    if args.camera_dir:
        fw_cmd += ["--camera-dir", str(args.camera_dir)]
    for sb in args.section_bin:
        fw_cmd += ["--section-bin", sb]
    if args.allow_empty_optional:
        fw_cmd.append("--allow-empty-optional")
    run_step(fw_cmd)

    # 4. NGPUADD2 gpuaddon + matching multi-module TrustCache
    addon_path = addon_out / "kernel.macho.gpuaddon"
    tc_path = addon_out / "kernel.macho.trustcache"
    ad_cmd = [
        sys.executable, str(PKG_DIR / "pack_gpuaddon.py"),
        "--out-addon", str(addon_path),
        "--out-trustcache", str(tc_path),
        "--ipsw-trustcaches", *[str(t) for t in args.ipsw_trustcaches],
    ]
    if args.base_addon:
        ad_cmd += ["--base-addon", str(args.base_addon)]
    if args.userland_dir:
        ad_cmd += ["--userland-dir", str(args.userland_dir)]
    if vendor_fw_dir:
        ad_cmd += ["--vendor-firmware-dir", str(vendor_fw_dir)]
    for ex in args.extra_userland:
        ad_cmd += ["--extra-userland", str(ex)]
    if os_root_path:
        ad_cmd += ["--os-root", str(os_root_path)]
    for pd in args.patch_dylib:
        ad_cmd += ["--patch-dylib", pd]
    run_step(ad_cmd)

    # 5. FAT32 payload.img + Android boot-final.img
    bt_cmd = [
        sys.executable, str(PKG_DIR / "pack_bootimg.py"),
        "--board-config", str(args.board_config),
        "--kernel", str(fw_out / "kernel.macho"),
        "--adt", str(adt_path),
        "--hmac-json", str(fw_out / "kernel.macho.crypto-hmac.json"),
        "--gpuaddon", str(addon_path),
        "--trustcache", str(tc_path),
        "--vroot", str(args.vroot),
        "--scratch-data", str(args.scratch_data),
        "--out-dir", str(boot_out),
    ]
    for ea in args.extra_boot_args:
        bt_cmd += ["--extra-boot-args", ea]
    if args.boot_prefix:
        bt_cmd += ["--boot-prefix", str(args.boot_prefix)]
    if args.shim and args.uefi_fd:
        bt_cmd += ["--shim", str(args.shim), "--uefi-fd", str(args.uefi_fd)]
    run_step(bt_cmd)

    print(f"\n[DONE] Clean-room image ready at: {boot_out / 'boot.img'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
