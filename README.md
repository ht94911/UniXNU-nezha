# YouNiXNU Device Tree — Xiaomi 17 Ultra (`nezha`)

[中文说明 (README.zh-CN.md)](README.zh-CN.md)

Device tree, board drivers, userspace HAL/Metal/codec stack, UEFI firmware, and packaging toolkit for running **iOS 27.0.1 (`24A446`, arm64e, 4 KiB pages)** on the **Xiaomi 17 Ultra (`nezha`, Qualcomm Snapdragon 8 Elite Gen 5 / SM8850)** under [YouNiXNU](https://github.com/YouNiXNU/docs) without repartitioning Android HyperOS.

## Hardware Support Matrix

| Subsystem | Hardware | Implementation | Status |
| --- | --- | --- | --- |
| SoC & CPU | Qualcomm SM8850 (6+2 Oryon, 8 cores) | PSCI 1.1 core + OSI cluster sleep (`0x01000054`), Canoe WALT governor | Working |
| Display & Touch | 1200×2608 120 Hz OLED, Goodix/HID | DPU zero-copy direct scanout, SDR gamma backlight, multitouch + volume/power keys | Working |
| GPU & Metal | Qualcomm Adreno 840 (`a840`) | Native Metal V2 (`AIR -> NIR -> IR3 -> Gen8 PM4`), HWCG, 160 MHz idle DCVS, WebGL 2.0 | Working |
| Video Codec | Qualcomm Iris VPU 4.0 | Hardware H.264/HEVC decode & HEVC encode (`VPU4` + `H264H7.videoencoder`) | Working |
| Storage | UFS 4.1 (LUN 0, 4 KiB LBA) | `ShengUfs` extent-bounded pinned-file root (`SHNGROOT`), persistent APFS Data, `VROOTB01` | Working |
| Wireless | Qualcomm WCN7860 (Peach) | Native Wi-Fi 7 (`NezhaWcn7860`) + Bluetooth (`QcaBluetooth`) | Working |
| Cellular & GNSS | SM8850 Modem + IPA v5.5 | `QcomBaseband` (`NBARCH01` archive, QMI/RMTFS/IPA) + GNSS provider | Working |
| Audio | LPASS ADSP + TAS25xx + WCD9395 | AudioReach GPR/APM/PRM, ACDB graph extraction, stereo speaker & mic capture, `NezhaAudio27.driver` | Working |
| Camera | OVX10500U + OV50M + S5KJN5 + S5KHPE | Quad-lens CAMSS/CSIPHY2.4/CCI/IFE + Metal ISP (`libNezhaCamera27.dylib`) | Working |
| Sensors & Haptics | SSC + TCS3760 + IMU + Linear Motor | Native SSC sensor bridge (`__nezsensor`) + haptics engine (`NezhaHaptics27`) | Working |
| Power & Thermal | PMIC SPMI v8 + Gen4 ADC + SC8585 | Telemetry, JEITA/CCCV buck control, low idle power (`~-90 mA`) | Working |
| Bootloader | EDK2 + DarwinBoot | `uefi/nezhaPkg` (`NezhaBootShim` + `SILICIUM_UEFI.fd`), RAM boot & pinned-UFS boot | Working |

## Repository Structure

```text
.
├── BoardConfig.toml          # Board boot arguments, memory map, and packaging defaults
├── device.toml               # YouNiXNU device manifest & kernel integration rules
├── products.toml             # YouNiXNU product definitions (uni_nezha-ios27-reference)
├── proprietary-files.txt     # Exact stock Xiaomi 17 Ultra & Apple IPSW input inventory
├── local_manifests/          # Repo manifest for YouNiXNU workspace initialization
├── profiles/                 # iOS 27.0.1 (24A446) OS profile and kernel symbol anchors
├── soc/                      # Qualcomm SM8850 (Kaanapali) platform layer
├── dts/ & adt/               # Device tree sources and ADT normalization configuration
├── patches/                  # YouNiXNU kernel integration series (uck-12377)
├── drivers/                  # Native kernel & userspace drivers (Adreno840, NativeMetalA840, Iris, Camera, USB, UFS, AppSync)
├── package/                  # Board subsystems (Audio27, Baseband27, Bluetooth27, Camera, Haptics27, Power27, Sensors, Wcn7860)
├── components/               # Modular component manifests
├── uefi/                     # EDK2 nezhaPkg firmware & non-destructive dual-boot helper
├── docs/                     # Architecture, dual-boot safety, and verification references
└── tools/
    ├── pinfile/              # Android pinned-file allocator, raw writer, and FIEMAP extent dumper
    ├── prelink/              # Strict 38-component arm64e fileset prelinker
    ├── trustcache/           # Multi-module TrustCache builder
    ├── vroot/                # RSA-3072 owner VerifiedRoot (VROOT01 / VROOTB01) generator
    └── package/              # End-to-end packaging pipeline:
        ├── extract_android_firmware.py  # Read-only ADB extractor for all Xiaomi 17 Ultra vendor inputs
        ├── pack_root.py                 # SHNGROOT root.img assembler (OS + SystemOS)
        ├── pack_baseband.py             # NBARCH01 baseband.img packer (modem + IPA + EFS)
        ├── pack_sensors.py              # 8 MiB __nezsensor ustar packer
        ├── pack_camera.py               # Pure-Python ELF64 + Chromatix __nezcam & __nezaux packer
        ├── pack_firmware.py             # 6-section firmware injector, ACDB graph builder, prelink & HMAC sealer
        ├── pack_adt.py                  # Bootable Apple DeviceTree (kernel.macho.adt) finalizer
        ├── pack_gpuaddon.py             # NGPUADD2 userspace overlay & TrustCache builder
        ├── pack_ramdisk.py              # DBRDISK1 scratch-data.img packer
        ├── pack_bootimg.py              # FAT32 payload.img & Android boot-final.img packer
        ├── build_userland_macos.py      # macOS arm64e userspace driver & plugin compiler
        ├── build_uefi.py                # Source-only EDK2 CLANGPDB UEFI builder
        ├── extract_os_files.py          # Stock iOS 27 file extractor from decrypted OS.dmg
        └── build_image.py               # Unified single-command image builder
```

> **Redistribution Notice**: This repository contains **source code and build tooling only**. No Apple binaries, IPSW files, vendor proprietary firmware blobs, or device-specific keys/identifiers are included.

## Build & Deployment Workflow

### Prerequisites

- **Linux host (x86_64/arm64, e.g. Ubuntu 24.04 / WSL2)**: Python 3.11+, `openssl`, `mtools` (`mkfs.vfat`, `mcopy`), `clang`/`lld` (for UEFI), Android NDK (for `pinfile`), Python packages `capstone` and `pyfsapfs`.
- **macOS host or runner (Xcode 16+ / iPhoneOS SDK)**: Required for compiling the XNU kernel (`m kernel`) and arm64e userspace components (`build_userland_macos.py`), and for decrypting Apple `.dmg.aea` images with `/usr/bin/aea`.
- **Target device**: Rooted Xiaomi 17 Ultra (`nezha`) running HyperOS with unlocked bootloader and `adb` / `fastboot`.
- **Apple donor IPSW**: Official `iPhone14,4` iOS 27.0.1 (`24A446`) IPSW.

### Step 1: Extract Vendor Inputs from Your Xiaomi 17 Ultra

Connect your rooted Xiaomi 17 Ultra over USB in Android HyperOS and extract all required vendor firmware, ACDB calibration, sensor registry, camera modules, and baseband firmware/EFS (strictly read-only):

```bash
python3 tools/package/extract_android_firmware.py \
    --out-dir ./work/vendor-inputs
```

### Step 2: Prepare Apple Donor Images & Owner VerifiedRoot Key

Decrypt the OS and Cryptex1,SystemOS images from your official `24A446` (`iPhone14,4`) IPSW on macOS, decompress `kernelcache.release.iphone14`, and copy the two IPSW `.trustcache` files.

Generate your own RSA-3072 owner keypair and sign your `OS.dmg` and `SystemOS.dmg`:

```bash
python3 tools/vroot/make_ios27_vroot_bundle.py \
    --gen-key \
    --private-key ./work/keys/owner-private.pem \
    --public-key ./work/keys/owner-public.pem \
    --os-image ./work/donor/043-69531-664.dmg \
    --systemos-image ./work/donor/043-70042-713.dmg \
    --out-dir ./work/vroot
```

Assemble the `SHNGROOT` root image and the `NBARCH01` baseband archive:

```bash
python3 tools/package/pack_root.py \
    --os-image ./work/donor/043-69531-664.dmg \
    --systemos-image ./work/donor/043-70042-713.dmg \
    --out ./work/images/root.img

python3 tools/package/pack_baseband.py \
    --baseband-dir ./work/vendor-inputs/baseband \
    --out ./work/images/baseband.img
```

Create a clean APFS scratch Data seed on macOS and pack it to `DBRDISK1`:

```bash
hdiutil create -size 512m -fs APFS -volname Data -layout NONE -format UDRW ./work/data-seed.dmg
python3 tools/package/pack_ramdisk.py pack \
    --input ./work/data-seed.dmg \
    --output ./work/images/scratch-data.img
```

### Step 3: Stage Pinned Files on Device & Dump Physical Extents

Build `tools/pinfile/pinfile.c` for Android `arm64`, push it to `/data/local/tmp/pinfile`, allocate preallocated pinned files under `/data/unixnu/ios27/` (zero repartitioning), write `root.img` and `baseband.img` directly to their blocks with `pinfile rawwrite`, mark read-only images immutable (`chattr +i`), and export their exact UFS extent maps:

```bash
# On device (root shell) — allocate pinned files, write images, lock read-only files, and export extents:
/data/local/tmp/pinfile create /data/unixnu/ios27/root.img 14920
/data/local/tmp/pinfile create /data/unixnu/ios27/baseband.img 176
/data/local/tmp/pinfile create /data/unixnu/ios27/data.img 65536
/data/local/tmp/pinfile extents /data/unixnu/ios27/root.img --json > root-extents.json
/data/local/tmp/pinfile extents /data/unixnu/ios27/data.img --json > data-extents.json
/data/local/tmp/pinfile extents /data/unixnu/ios27/baseband.img --json > baseband-extents.json
/data/local/tmp/pinfile extents /data/unixnu/ios27/payload.img --json > payload-extents.json
```

See [docs/DUALBOOT.md](docs/DUALBOOT.md) for the complete pinned-file allocation and protection checklist.

### Step 4: Build Kernel, Userspace Drivers, and UEFI from Source

#### 4a. XNU Kernel & Base DeviceTree (macOS)

```bash
mkdir -p younixnu-ws && cd younixnu-ws
repo init -u https://github.com/YouNiXNU/manifest.git -b main
mkdir -p .repo/local_manifests
cp /path/to/UniXNU-nezha/local_manifests/nezha.xml .repo/local_manifests/
repo sync -j8

# Embed your own RSA-3072 public key from Step 2
mkdir -p device/xiaomi/nezha/local
cp /path/to/work/keys/owner-public.pem device/xiaomi/nezha/local/ios27-root-owner-public.pem

source build/envsetup.sh
lunch uni_nezha-ios27-reference
m nothing
m dtb
m kernel-prep
m kernel --usb-debug
```

Outputs:
- `out/uni_nezha-ios27/global__reference/dtb/device-tree.normalized.adt`
- `out/uni_nezha-ios27/global__reference/kernel/raw-kernel.macho`

#### 4b. arm64e Userspace Drivers & HAL Plugins (macOS)

```bash
python3 tools/package/build_userland_macos.py \
    --out-dir ./work/userland
```

#### 4c. UEFI Firmware (Linux)

```bash
python3 tools/package/build_uefi.py \
    --out-dir ./work/uefi
```

### Step 5: Assemble the Complete Boot Image

Run the unified packager to inject all 6 firmware sections (including ACDB audio graphs, sensor ustar, and camera CSIPHY/Chromatix profiles), perform strict 38-component prelink + HMAC sealing, finalize `kernel.macho.adt`, build `kernel.macho.gpuaddon` + `kernel.macho.trustcache`, and emit `boot.img` + `payload.img`:

```bash
python3 tools/package/build_image.py \
    --raw-kernel ./work/kernel/raw-kernel.macho \
    --base-adt ./work/kernel/device-tree.normalized.adt \
    --vendor-inputs ./work/vendor-inputs \
    --donor-kernelcache ./work/donor/kernelcache.decompressed \
    --os-dmg ./work/donor/043-69531-664.dmg \
    --vroot ./work/vroot/kernel.macho.vroot \
    --scratch-data ./work/images/scratch-data.img \
    --ipsw-trustcaches \
        ./work/donor/043-69531-664.dmg.aea.trustcache \
        ./work/donor/043-70042-713.dmg.aea.trustcache \
    --userland-dir ./work/userland \
    --root-extents ./work/extents/root-extents.json \
    --data-extents ./work/extents/data-extents.json \
    --protected-extents ./work/extents/payload-extents.json \
    --baseband-extents ./work/extents/baseband-extents.json \
    --baseband-image ./work/images/baseband.img \
    --shim ./work/uefi/NezhaBootShim.bin \
    --uefi-fd ./work/uefi/SILICIUM_UEFI.fd \
    --out-dir ./work/out
```

> **Note on Baseband**: Omit `--baseband-extents` and `--baseband-image` to build a Wi-Fi-only image; `pack_adt.py` automatically disables `/baseband` when cellular is not configured.
>
> **Note on Optional Overlays**: External userspace overlays or dylib injections can be layered cleanly via `--extra-userland DIR`, `--patch-dylib <path-in-os-root>:<addon-rel-path>:<dylib-install-path>[:weak]`, and `--extra-boot-args <arg>` (all repeatable).

### Step 6: Non-Destructive Temporary Boot

Never flash `boot_a` or modify Android partitions. Boot directly into RAM:

```bash
adb reboot bootloader
fastboot boot ./work/out/image/boot.img
```

Rebooting or shutting down returns cleanly to Android HyperOS.

## Documentation

- [Architecture Overview](docs/ARCHITECTURE.md)
- [Non-Destructive Dual-Boot & Pinned Storage](docs/DUALBOOT.md)
- [Hardware Verification Summary](docs/HARDWARE-VERIFICATION.md)

## License

Board integration code, packaging tools, and documentation are licensed under [BSD-2-Clause-Patent](LICENSE) (or the SPDX license declared in individual files).
