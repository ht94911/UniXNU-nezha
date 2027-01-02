#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build all open-source iOS 27 (arm64e) userland components on macOS from this repository.

Outputs a ready-to-pack --userland-dir tree matching pack_gpuaddon.py's NGPUADD2 layout:
  addons/NativeAdrenoMetal.bundle/       (pure-native Adreno 840 Metal UMD via Mesa ir3)
  videoencoders/H264H7.videoencoder      (system HEVC / tile encoder plugin)
  sensors-bin/nezha-iris-test            (Iris VPU4 diagnostic CLI)
  audio/NezhaAudio27.driver/             (CoreAudio HAL plugin)
  haptics-hal/NezhaHaptics27.driver/     (CoreAudio Actuator HAL plugin)
  bluetooth-bin/BlueTool                 (QCA WCN7860 Bluetooth XPC helper)
  bluetooth-lib/QcaBTType0.dylib         (bluetoothd native capability adapter)
  appsync/lib/UniXNUAppSync.dylib        (user-app signing & trust adapter)
  appsync/lib/libunixnu-ldid.dylib       (in-process ad-hoc signer library)
  appsync/lib/libNezhaIsland27.dylib     (Dynamic Island geometry adapter)
  appsync/libexec/unixnu-appinst         (IPA installer CLI)
  appsync/libexec/unixnu-wpa_supplicant  (Wi-Fi 7 wpa_supplicant 2.12 for Ath12kWifi)
  camera-media/libNezhaCamera27.dylib    (FigCapture + Metal ISP camera provider)
  camera-media/libNezhaCameraDiscovery27.dylib
  camera-media/libNezhaCameraLS27.dylib
  camera-media/NezhaCameraModel.plist
  gnss-apps/NezhaLocation.app/           (optional CoreLocation foreground app)
  gnss-bin/nezha-location-launch
"""
import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
MESA_COMMIT = "85fda3b36405bcaea8bffc64aa4f2651dc90770d"
MESA_TREE = "b72ff1eb2138026ed6aba524770899faabf7d7c8"
MESA_PATCHES = [
    "ir3-darwin-build-id.patch",
    "freedreno-tools-nir.patch",
    "ir3-gen8-immediates-via-preamble.patch",
    "ir3-a840-opt-preamble-global.patch",
    "ir3-a840-array-to-ssa-phi.patch",
]

ALL_TARGETS = [
    "metal",
    "iris",
    "audio",
    "haptics",
    "bluetooth",
    "appsync",
    "island",
    "camera",
    "location",
    "wifi",
]


def run(cmd: list, cwd: Path | None = None, env: dict | None = None) -> str:
    cmd_s = [str(c) for c in cmd]
    print("+", " ".join(cmd_s), flush=True)
    res = subprocess.run(cmd_s, cwd=str(cwd) if cwd else None, env=env, capture_output=True, text=True)
    if res.returncode != 0:
        if res.stdout:
            print(res.stdout[-4000:], file=sys.stderr)
        if res.stderr:
            print(res.stderr[-4000:], file=sys.stderr)
        raise SystemExit(f"Command failed (rc={res.returncode}): {' '.join(cmd_s)}")
    return res.stdout


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def codesign_4k(target: Path, identifier: str, entitlements: Path | None = None) -> None:
    cmd = ["codesign", "--force", "--sign", "-", "--pagesize", "4096", "--identifier", identifier]
    if entitlements is not None:
        cmd += ["--entitlements", str(entitlements)]
    cmd.append(str(target))
    run(cmd)
    run(["codesign", "--verify", "--strict", str(target)])


def copy_clean_dir(src: Path, dst: Path) -> None:
    if dst.exists():
        shutil.rmtree(dst)
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(src, dst)


def make_coreaudio_header_dir(mac_sdk: str, tmp: Path) -> Path:
    headers = tmp / "CoreAudio"
    headers.mkdir(parents=True, exist_ok=True)
    src_dir = Path(mac_sdk) / "System/Library/Frameworks/CoreAudio.framework/Headers"
    for name in ("AudioServerPlugIn.h", "AudioHardwareBase.h", "AudioHardware.h", "AudioHardwareDeprecated.h"):
        dst = headers / name
        if not dst.exists():
            dst.symlink_to(src_dir / name)
    return tmp


def build_metal(out_dir: Path, work_dir: Path, args) -> None:
    metal_repo = REPO_ROOT / "drivers" / "NativeMetalA840"
    mesa_dir = args.mesa
    if mesa_dir is None:
        mesa_dir = work_dir / "mesa"
        if not (mesa_dir / ".git").exists():
            mesa_dir.mkdir(parents=True, exist_ok=True)
            run(["git", "-C", str(mesa_dir), "init", "-q"])
            run(["git", "-C", str(mesa_dir), "remote", "add", "origin",
                 "https://chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa"])
            try:
                run(["git", "-C", str(mesa_dir), "fetch", "--depth=1", "origin", MESA_COMMIT])
            except SystemExit:
                run(["git", "-C", str(mesa_dir), "remote", "set-url", "origin",
                     "https://gitlab.freedesktop.org/mesa/mesa.git"])
                run(["git", "-C", str(mesa_dir), "fetch", "--depth=1", "origin", MESA_COMMIT])
            run(["git", "-C", str(mesa_dir), "checkout", "--detach", "FETCH_HEAD"])
            head = run(["git", "-C", str(mesa_dir), "rev-parse", "HEAD"]).strip()
            tree = run(["git", "-C", str(mesa_dir), "rev-parse", "HEAD^{tree}"]).strip()
            if head != MESA_COMMIT or tree != MESA_TREE:
                raise SystemExit(f"Mesa pin mismatch: {head} / {tree}")
            for patch in MESA_PATCHES:
                run(["git", "-C", str(mesa_dir), "apply", str(metal_repo / "mesa" / "patches" / patch)])

    meson_bin = args.meson or shutil.which("meson")
    if not meson_bin:
        raise SystemExit("meson not found; pass --meson /path/to/meson or install meson")

    metal_out = work_dir / "metal-out"
    metal_work = work_dir / "metal-work"
    metal_out.mkdir(parents=True, exist_ok=True)
    metal_work.mkdir(parents=True, exist_ok=True)
    cmd = [
        sys.executable, "-B",
        str(metal_repo / "tools" / "build_ios27_bundle_macos.py"),
        "--repo", str(metal_repo),
        "--mesa", str(mesa_dir),
        "--meson", str(meson_bin),
        "--work", str(metal_work),
        "--out", str(metal_out),
        "--jobs", str(args.jobs),
    ]
    if args.mesa_cache:
        cmd += ["--mesa-cache", str(args.mesa_cache)]
    run(cmd)
    copy_clean_dir(metal_out / "NativeAdrenoMetal.bundle", out_dir / "addons" / "NativeAdrenoMetal.bundle")
    (out_dir / "addons" / "NativeAdrenoMetal.publish").write_text("1\n", encoding="utf-8")


def build_iris(out_dir: Path) -> None:
    iris_dir = REPO_ROOT / "drivers" / "IrisVideoDecoders"
    run([sys.executable, str(iris_dir / "scripts" / "build_videodecoders.py")])
    ve_dir = out_dir / "videoencoders"
    ve_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(iris_dir / "out" / "H264H7.videoencoder", ve_dir / "H264H7.videoencoder")
    sb_dir = out_dir / "sensors-bin"
    sb_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(iris_dir / "out" / "nezha-iris-test", sb_dir / "nezha-iris-test")


def build_audio(out_dir: Path, ios_sdk: str, mac_sdk: str) -> None:
    src = REPO_ROOT / "package" / "audio27"
    bundle = out_dir / "audio" / "NezhaAudio27.driver"
    if bundle.exists():
        shutil.rmtree(bundle)
    bundle.mkdir(parents=True, exist_ok=True)
    exe = bundle / "NezhaAudio27"
    with tempfile.TemporaryDirectory(prefix="audio-hdr-") as tmp:
        inc = make_coreaudio_header_dir(mac_sdk, Path(tmp))
        run([
            "xcrun", "clang", "-target", "arm64e-apple-ios27.0", "-isysroot", ios_sdk,
            "-I", str(inc), "-O2", "-g0", "-Wall", "-Wextra", "-Werror",
            "-bundle", "-fvisibility=hidden",
            "-framework", "CoreFoundation", "-framework", "IOKit", "-framework", "CoreAudio",
            str(src / "hal" / "NezhaAudioPlugIn.c"),
            str(src / "hal" / "AudioClock.c"),
            str(src / "core" / "AudioRing.c"),
            "-o", str(exe),
        ])
    shutil.copy2(src / "hal" / "Info.plist", bundle / "Info.plist")
    codesign_4k(bundle, "org.unixnu.nezha.audio27")


def build_haptics(out_dir: Path, ios_sdk: str, mac_sdk: str) -> None:
    src = REPO_ROOT / "package" / "haptics27"
    bundle = out_dir / "haptics-hal" / "NezhaHaptics27.driver"
    if bundle.exists():
        shutil.rmtree(bundle)
    bundle.mkdir(parents=True, exist_ok=True)
    exe = bundle / "NezhaHaptics"
    with tempfile.TemporaryDirectory(prefix="haptics-hdr-") as tmp:
        inc = make_coreaudio_header_dir(mac_sdk, Path(tmp))
        run([
            "xcrun", "clang", "-target", "arm64e-apple-ios27.0", "-isysroot", ios_sdk,
            "-I", str(inc), "-O2", "-g0", "-Wall", "-Wextra", "-Werror",
            "-bundle", "-fvisibility=hidden",
            "-framework", "CoreFoundation", "-framework", "CoreAudio",
            str(src / "hal" / "NezhaHapticsPlugIn.c"),
            "-o", str(exe),
        ])
    shutil.copy2(src / "hal" / "Info.plist", bundle / "Info.plist")
    codesign_4k(bundle, "org.unixnu.nezha.haptics27")


def build_bluetooth(out_dir: Path, work_dir: Path, ios_sdk: str) -> None:
    qbt = REPO_ROOT / "components" / "QcaBluetooth" / "tools"
    bt_out = work_dir / "bt-out"
    bt_out.mkdir(parents=True, exist_ok=True)
    run([sys.executable, str(qbt / "build-bluetool.py"), "--output", str(bt_out), "--sdk", ios_sdk])
    run([sys.executable, str(qbt / "build-type0.py"), "--output", str(bt_out), "--sdk", ios_sdk])
    (out_dir / "bluetooth-bin").mkdir(parents=True, exist_ok=True)
    (out_dir / "bluetooth-lib").mkdir(parents=True, exist_ok=True)
    shutil.copy2(bt_out / "BlueTool", out_dir / "bluetooth-bin" / "BlueTool")
    shutil.copy2(bt_out / "QcaBTType0.dylib", out_dir / "bluetooth-lib" / "QcaBTType0.dylib")


def build_appsync(out_dir: Path, work_dir: Path) -> None:
    as_out = work_dir / "appsync-out"
    if as_out.exists():
        shutil.rmtree(as_out)
    run([sys.executable, str(REPO_ROOT / "drivers" / "AppSync27" / "build.py"),
         "--runtime-only", "--output", str(as_out)])
    for sub in ("lib", "libexec"):
        src = as_out / sub
        if src.is_dir():
            for p in src.rglob("*"):
                if p.is_file():
                    rel = p.relative_to(as_out)
                    dst = out_dir / "appsync" / rel
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(p, dst)


def build_island(out_dir: Path, ios_sdk: str) -> None:
    src = REPO_ROOT / "drivers" / "NezhaIsland27" / "NezhaIsland27.m"
    lib_dir = out_dir / "appsync" / "lib"
    lib_dir.mkdir(parents=True, exist_ok=True)
    lib = lib_dir / "libNezhaIsland27.dylib"
    run([
        "xcrun", "--sdk", "iphoneos", "clang",
        "-target", "arm64e-apple-ios27.0", "-isysroot", ios_sdk,
        "-fobjc-arc", "-fblocks", "-Wall", "-Wextra", "-Werror", "-O2",
        "-dynamiclib", "-install_name", "/usr/lib/libNezhaIsland27.dylib",
        str(src), "-framework", "Foundation", "-o", str(lib),
    ])
    otool = run(["xcrun", "otool", "-L", str(lib)])
    for forbidden in ("UIKit", "QuartzCore", "CoreGraphics"):
        if forbidden in otool:
            raise SystemExit(f"libNezhaIsland27.dylib unexpectedly links {forbidden}")
    codesign_4k(lib, "org.unixnu.nezha.island27")


def build_camera(out_dir: Path, work_dir: Path, ios_sdk: str) -> None:
    cam_root = REPO_ROOT / "drivers" / "NezhaCamera27"
    cam_user = cam_root / "userland"
    cam_ls = REPO_ROOT / "drivers" / "NezhaCameraLS27" / "NezhaCameraLSRegistration.m"
    cam_work = work_dir / "camera-work"
    cam_work.mkdir(parents=True, exist_ok=True)
    media_dir = out_dir / "camera-media"
    media_dir.mkdir(parents=True, exist_ok=True)

    # 1. Compile NezhaIsp.metal -> NezhaIspLibrary.h
    air = cam_work / "isp.air"
    mtlb = cam_work / "isp.metallib"
    run(["xcrun", "--sdk", "iphoneos", "metal", "-std=ios-metal2.4", "-fno-fast-math",
         "-c", str(cam_user / "NezhaIsp.metal"), "-o", str(air)])
    run(["xcrun", "--sdk", "iphoneos", "metallib", str(air), "-o", str(mtlb)])
    blob = mtlb.read_bytes()
    if blob[:4] != b"MTLB":
        raise SystemExit("Compiled NezhaIsp metallib missing MTLB header")
    (cam_work / "NezhaIspLibrary.h").write_text(
        "static const unsigned char nz_metallib[]={" + ",".join(map(str, blob)) + "};\n",
        encoding="utf-8",
    )

    # 2. Compile libNezhaCamera27.dylib
    units = [
        "NezhaCameraZoom.c", "NezhaIspMetal.m", "NezhaIspParams.c",
        "NezhaCameraPreview.c", "NezhaCameraPixelBuffer.c", "NezhaCameraGraphOutput.c",
        "NezhaFigCapture24A446.c", "NezhaCameraFigProvider.c", "NezhaCameraFormats.c",
        "NezhaCameraFactory.c", "NezhaCameraDeviceBackend.c", "NezhaCameraSystemVendor.m",
        "NezhaCameraRenderer.m", "upstream/hakios/camera_isp.c",
    ]
    flags = [
        "xcrun", "--sdk", "iphoneos", "clang",
        "-target", "arm64e-apple-ios27.0", "-isysroot", ios_sdk,
        "-std=gnu11", "-O2", "-fblocks", "-fPIC", "-Wall", "-Wextra", "-Werror",
        "-I", str(cam_user), "-I", str(cam_work),
        "-DNEZHA_METAL_ISP=1", "-DNEZHA_CAMERA_LIGHT=1",
    ]
    objs = []
    for u in units:
        obj = cam_work / (Path(u).stem + ".o")
        extra = []
        if u == "NezhaIspMetal.m":
            extra.append("-fobjc-arc")
        if u.startswith("upstream/"):
            extra.append("-Wno-unused-parameter")
        run([*flags, *extra, "-c", str(cam_user / u), "-o", str(obj)])
        objs.append(obj)
    provider = media_dir / "libNezhaCamera27.dylib"
    run([
        *flags, "-dynamiclib", "-install_name", "@rpath/libNezhaCamera27.dylib",
        *objs, "-framework", "Metal", "-framework", "Foundation", "-framework", "CoreFoundation",
        "-framework", "CoreMedia", "-framework", "CoreVideo", "-framework", "IOSurface",
        "-framework", "CoreGraphics", "-lobjc", "-o", str(provider),
    ])
    codesign_4k(provider, "org.unixnu.nezha.camera27")

    # 3. Compile libNezhaCameraDiscovery27.dylib
    disc = media_dir / "libNezhaCameraDiscovery27.dylib"
    run([
        "xcrun", "--sdk", "iphoneos", "clang",
        "-target", "arm64e-apple-ios27.0", "-isysroot", ios_sdk,
        "-fno-objc-arc", "-fblocks", "-Wall", "-Wextra", "-Werror", "-O2",
        "-dynamiclib", "-install_name", "@rpath/libNezhaCameraDiscovery27.dylib",
        str(cam_root / "NezhaCameraDiscovery.m"),
        "-framework", "Foundation", "-framework", "CoreMedia", "-o", str(disc),
    ])
    codesign_4k(disc, "org.unixnu.nezha.camera-discovery")

    # 4. Compile libNezhaCameraLS27.dylib
    ls_lib = media_dir / "libNezhaCameraLS27.dylib"
    run([
        "xcrun", "--sdk", "iphoneos", "clang",
        "-target", "arm64e-apple-ios27.0", "-isysroot", ios_sdk,
        "-fobjc-arc", "-fblocks", "-Wall", "-Wextra", "-Werror", "-O2",
        "-dynamiclib", "-install_name", "@rpath/libNezhaCameraLS27.dylib",
        str(cam_ls), "-framework", "Foundation", "-o", str(ls_lib),
    ])
    codesign_4k(ls_lib, "org.unixnu.nezha.camera-ls")

    # 5. Generate NezhaCameraModel.plist
    run([sys.executable, str(cam_root / "make-camera-model.py"),
         "--front", "--light",
         "--out", str(media_dir / "NezhaCameraModel.plist")])


def build_location(out_dir: Path, ios_sdk: str) -> None:
    loc_src = REPO_ROOT / "drivers" / "NezhaLocation"
    app = out_dir / "gnss-apps" / "NezhaLocation.app"
    if app.exists():
        shutil.rmtree(app)
    app.mkdir(parents=True, exist_ok=True)
    run([
        "xcrun", "--sdk", "iphoneos", "clang",
        "-target", "arm64e-apple-ios27.0", "-isysroot", ios_sdk,
        "-fobjc-arc", "-Wall", "-Wextra", "-Werror", "-O2",
        str(loc_src / "NezhaLocation.m"),
        "-framework", "UIKit", "-framework", "CoreLocation", "-framework", "Foundation",
        "-o", str(app / "NezhaLocation"),
    ])
    shutil.copy2(loc_src / "Info.plist", app / "Info.plist")
    codesign_4k(app, "org.unixnu.nezha.location", loc_src / "NezhaLocation.entitlements.plist")

    gbin = out_dir / "gnss-bin"
    gbin.mkdir(parents=True, exist_ok=True)
    launcher = gbin / "nezha-location-launch"
    run([
        "xcrun", "--sdk", "iphoneos", "clang",
        "-target", "arm64e-apple-ios27.0", "-isysroot", ios_sdk,
        "-fobjc-arc", "-Wall", "-Wextra", "-Werror", "-O2",
        str(loc_src / "NezhaLocationLaunch.m"),
        "-framework", "Foundation", "-o", str(launcher),
    ])
    codesign_4k(launcher, "org.unixnu.nezha.location-launch", loc_src / "NezhaLocationLaunch.entitlements.plist")


def build_wifi(out_dir: Path, work_dir: Path, args) -> None:
    dst = out_dir / "appsync" / "libexec" / "unixnu-wpa_supplicant"
    dst.parent.mkdir(parents=True, exist_ok=True)
    if args.wpa_supplicant:
        shutil.copy2(args.wpa_supplicant, dst)
        codesign_4k(dst, "org.unixnu.wpa_supplicant")
        return

    comp_src = REPO_ROOT / "package" / "NezhaAth12k" / "component"
    mod = work_dir / "ath12k-supplicant"
    if mod.exists():
        shutil.rmtree(mod)
    shutil.copytree(comp_src, mod)
    lock = json.loads((mod / "tools" / "source-lock.json").read_text(encoding="utf-8"))
    deps = mod / "deps"
    deps.mkdir(parents=True, exist_ok=True)
    sup = lock["supplicant"]
    tgz = work_dir / sup["archive"]
    if not tgz.is_file() or sha256_file(tgz) != sup["sha256"]:
        print(f"[wifi] Downloading {sup['url']} ...", flush=True)
        urllib.request.urlretrieve(sup["url"], tgz)
        if sha256_file(tgz) != sup["sha256"]:
            raise SystemExit("wpa_supplicant archive sha256 mismatch")
    with tarfile.open(tgz, "r:gz") as tf:
        tf.extractall(deps)
    # Apply the same SNR scan patch as scripts/build-nezha27-wifi.py
    wpa_scan_c = deps / "wpa_supplicant-2.12/wpa_supplicant/scan.c"
    if wpa_scan_c.is_file():
        wsc = wpa_scan_c.read_text(encoding="utf-8")
        snr_old = "snr_a = MIN(a->snr, GREAT_SNR);"
        if snr_old in wsc and "a->level > b->level" not in wsc:
            wsc = wsc.replace(
                snr_old,
                "if (a->level != b->level) return a->level > b->level ? -1 : 1;\n\t" + snr_old,
                1,
            )
            wpa_scan_c.write_text(wsc, encoding="utf-8")
    run([sys.executable, str(mod / "tools" / "build-supplicant.py"),
         "--target", "ios", "--jobs", str(args.jobs)])
    shutil.copy2(mod / "out/wpa-ios/bin/wpa_supplicant", dst)
    codesign_4k(dst, "org.unixnu.wpa_supplicant")


def main() -> int:
    if platform.system() != "Darwin":
        raise SystemExit("build_userland_macos.py must run on macOS with Xcode & iphoneos SDK installed.")
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, required=True, help="Output --userland-dir directory")
    p.add_argument("--work", type=Path, help="Working/build directory (default: <out>.work)")
    p.add_argument("--only", nargs="+", choices=ALL_TARGETS, help="Build only selected targets")
    p.add_argument("--skip", nargs="+", choices=ALL_TARGETS, default=[], help="Skip selected targets")
    p.add_argument("--mesa", type=Path, help="Existing patched Mesa checkout (auto-fetched if omitted)")
    p.add_argument("--meson", help="Path to meson executable")
    p.add_argument("--mesa-cache", type=Path, help="Optional Mesa ir3 build cache dir")
    p.add_argument("--wpa-supplicant", type=Path, help="Reuse unixnu-wpa_supplicant already built by m kernel")
    p.add_argument("--jobs", type=int, default=4)
    args = p.parse_args()

    targets = [t for t in (args.only or ALL_TARGETS) if t not in args.skip]
    out_dir = args.out.resolve()
    work_dir = (args.work or out_dir.with_suffix(".work")).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    work_dir.mkdir(parents=True, exist_ok=True)

    ios_sdk = run(["xcrun", "--sdk", "iphoneos", "--show-sdk-path"]).strip()
    mac_sdk = run(["xcrun", "--sdk", "macosx", "--show-sdk-path"]).strip()
    print(f"[USERLAND] targets={targets}\n  iphoneos SDK: {ios_sdk}\n  macosx SDK:   {mac_sdk}", flush=True)

    for t in targets:
        print(f"\n========== [USERLAND] Building {t} ==========", flush=True)
        if t == "metal":
            build_metal(out_dir, work_dir, args)
        elif t == "iris":
            build_iris(out_dir)
        elif t == "audio":
            build_audio(out_dir, ios_sdk, mac_sdk)
        elif t == "haptics":
            build_haptics(out_dir, ios_sdk, mac_sdk)
        elif t == "bluetooth":
            build_bluetooth(out_dir, work_dir, ios_sdk)
        elif t == "appsync":
            build_appsync(out_dir, work_dir)
        elif t == "island":
            build_island(out_dir, ios_sdk)
        elif t == "camera":
            build_camera(out_dir, work_dir, ios_sdk)
        elif t == "location":
            build_location(out_dir, ios_sdk)
        elif t == "wifi":
            build_wifi(out_dir, work_dir, args)

    manifest = {}
    for f in sorted(out_dir.rglob("*")):
        if f.is_file():
            manifest[f.relative_to(out_dir).as_posix()] = {
                "bytes": f.stat().st_size,
                "sha256": sha256_file(f),
            }
    (out_dir / "USERLAND-MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"\n[USERLAND] Built {len(manifest)} files into {out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
