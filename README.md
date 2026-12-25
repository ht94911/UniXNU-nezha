# UniXNU for Xiaomi 17 Ultra (`nezha`)

[简体中文](README.zh-CN.md)

UniXNU Format 2 device repository for running **iOS 27.0.1 (`24A446`, arm64e, 4 KiB pages)** (and legacy **iPadOS 17.7.11 / `21H461`**) on the **Xiaomi 17 Ultra** (`nezha`, Qualcomm Snapdragon 8 Elite Gen 5 / **SM8850**, Adreno 840) through [UniXNU](https://github.com/UniXNU/UniXNU) and [unixnu.com](https://unixnu.com/).

This repository contains **only the latest verified source code** on a single `main` branch. It contains **no Apple binaries**, **no proprietary vendor firmware blobs**, and **no Apple ID / App Store account-login source code**.

## Hardware Status (`ios27-main-volkeys27-002` + `loader023`)

| Subsystem | Status | Notes |
| --- | --- | --- |
| UEFI & Dual-Boot | `device-verified` | Source-only `uefi/nezhaPkg` + `NezhaPinnedBootDxe` (`PinnedUsbBringup.h` cold USB3 QMP/eUSB2 bring-up); non-destructive pinned files alongside Android HyperOS |
| CPU & Thermal | `device-verified` | All 8 SM8850 cores, native arm64e PAC, `fast_pri` Prime-core scheduling, 18-level DVFS, battery hysteresis thermal ladder |
| Memory & Storage | `device-verified` | 13 GiB RAM map, isolated SMMU banks, read-only verified UFS root, 128 GiB persistent APFS Data pinned file |
| GPU (Adreno 840) | `device-verified` | Pure-Native Metal V2 (`AIR -> NIR -> IR3 -> Gen8 PM4`, zero Turnip/Vulkan), hardware IRQ 332, NEON true-color `YCbCr -> RGBA8`, Safari WebGL 2.0, Weather app shaders |
| Touch & Physical Buttons | `device-verified` | Multi-touch HID + dedicated in-kernel `NativeNezhaButtons` Consumer Control (`0x0c/0x01`) physical volume up/down & power keys |
| Display & Dynamic Island | `device-verified` | SM8850 DPU zero-copy direct scanout (`120.2 Hz` scanline PLL), landscape Liquid Glass fix, brightness + ALS, Dynamic Island (`iPhone19,3` / 62 pt / auto-hide / capture exclusion) |
| Widgets & LaunchServices | `device-verified` | Persistent `.csstore` & `IconsCache` (`0` missing store units, `0` Metal re-renders, `301 -> 0` broken `.app/` plugins), Home Screen widgets & Weather interactive AQI map |
| Video Codec (Iris VPU 4.0) | `device-verified` | Hardware H.264/HEVC decode (`AVD`/`HEVCH8`) + hardware HEVC screen-recording encode (`7/7` silicon selftest) |
| Camera (`Camera 186`) | `device-verified` | Metal Compute ISP (zero CPU fallback), rear `0.6x` JN5 / `1x` OVX10500U / `3.2x` HPE + `OV50M` front, `AK7316`/`SEM1218S` AF, `PMH0101` flash & 10-step torch |
| Wi-Fi 7 (`WCN7860`) | `device-verified` | Linux v7.0.14 `ath12k` Peach HW2.0, 2.4/5 GHz 160 MHz 802.11be MCS 13 (`2882.3 Mbps` PHY; `827.5` up / `439.3` down Mbps LAN) |
| Cellular Baseband | `device-verified` | SM8850 QRTR/QMI/IPA bridge: dual-SIM bidirectional VoLTE voice, SMS, and cellular data |
| Audio | `device-verified` | AudioReach DSP + TAS amps: speaker, earpiece, and microphone PCM capture |
| Bluetooth & GNSS | `device-verified` | WCN7860 GENI UART Bluetooth (`3.2 Mbps`) and QMI LOC GNSS (`NezhaLocation`) |
| Sensors, Haptics & Power | `device-verified` | `LSM6DSV` CoreMotion + `TCS3760` proximity (manual sensor app), `HAP530` haptics, `SC8585` 4:1 fast charge + PMIC/ADC/SPMIv8 |
| Security & VPN | `device-verified` | `SoftwareAES` selector `0x8a4` (post-boot `AppleImage4` fix), `AppleKeyStoreState`, and `NezhaMiniAcm` (enables third-party VPN profiles) |


## Apple Account & App Store Compatibility (Overview Only — No Source Code)

By design, **no source code, binary, credential, or kernel/userspace hook related to Apple ID login, App Store authentication, GSA/ADI/Anisette, Mescal signing, SINF validation, or FairPlay decryption is included in this repository**.

At a high level, running Apple account services on non-Apple ARM64 hardware is constrained by the absence of Apple's Secure Enclave (SEP), hardware FairPlay key hierarchy, and factory provisioning certificates. While research builds can explore external/local compatibility layers for account and App Store workflows, all such authentication-related code is strictly excluded here. See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for a conceptual summary.

## Repository Layout

Follows the [UniXNU Format 2 device repository layout](https://unixnu.com/porting/device-repository):

- `board.toml`, `porting.toml`, `feeds.toml`, `unixnu.lock`, `local.toml.example`, `proprietary-files.txt`
- `configs/`, `dts/`, `soc/`, `patches/`, `package/`, `components/`
- `drivers/` — `Adreno840`, `NativeMetalA840`, `IrisVideoDecoders`, `NezhaCamera27`, `NezhaCameraLS27`, `NezhaIsland27`, `NezhaLocation`, `GopFramebuffer`, `RamBlock`, `ShengUfs`, `QcomXnuUsbDebug`, `SoftwareAES`
- `uefi/` — source-only `nezhaPkg` (`NezhaPinnedBootDxe` + `PinnedUsbBringup.h`) and `dualboot/nezha_ios_switch.c`
- `scripts/` (`scripts/package.sh`), `tests/`, `tools/` (`tools/pinfile/`), `docs/` ([ARCHITECTURE.md](docs/ARCHITECTURE.md), [DUALBOOT.md](docs/DUALBOOT.md), [HARDWARE-VERIFICATION.md](docs/HARDWARE-VERIFICATION.md))

## Prerequisites & Build

1. Follow the official [UniXNU Build Guide](https://unixnu.com/building) and [Device Repository Guide](https://unixnu.com/porting/device-repository).
2. Extract the non-redistributable vendor firmware listed in `proprietary-files.txt` from your own Xiaomi 17 Ultra into `.cache/firmware/` (gitignored), and obtain your own local Apple IPSW inputs.
3. Copy `local.toml.example` to `local.toml` and adjust local paths if needed.
4. From a sibling `UniXNU` checkout:

```sh
./unixnu defconfig nezha_ios27_defconfig -D ../UniXNU-nezha
./unixnu fetch -D ../UniXNU-nezha
./unixnu status --json -D ../UniXNU-nezha
./unixnu tree -D ../UniXNU-nezha
python3 scripts/porting-record.py check --device ../UniXNU-nezha
```

Or run the board packaging wrapper from this repository:

```sh
./scripts/package.sh --os 27 --unixnu ../UniXNU --check-only
./scripts/package.sh --os 27 --unixnu ../UniXNU
```

Boot non-destructively without flashing Android partitions:

```sh
fastboot boot boot.img
```

See [docs/DUALBOOT.md](docs/DUALBOOT.md) for the pinned-file storage layout and optional inactive-slot (`boot_b`) loader workflow.

## References & License

- [UniXNU Documentation](https://unixnu.com/) · [Device Repository Spec](https://unixnu.com/porting/device-repository) · [Porting Records](https://unixnu.com/porting/records)
- Reference ports and upstream projects: [UniXNU](https://github.com/UniXNU/UniXNU), [UniXNU-sheng](https://github.com/UniXNU/UniXNU-sheng), [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium), SM8850 community ports (`pandora`, `myron`), and Linux `ath12k` / Mesa Freedreno.
- Licensed under [BSD-2-Clause-Patent](LICENSE); reused upstream files retain their original licenses and notices.
