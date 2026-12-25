# Xiaomi 17 Ultra (`nezha`, SM8850) UniXNU Architecture

## Repository Layout

| Path | Responsibility |
| --- | --- |
| `board.toml`, `porting.toml`, `feeds.toml`, `unixnu.lock` | UniXNU Format 2 board definition, structured porting record, and pinned upstream component versions |
| `configs/`, `dts/` | Kernel defconfigs (`nezha_ios27_defconfig`, `nezha_defconfig`), ADT profiles, and board DTS (`nezha.dts`) |
| `soc/` | Shared Qualcomm SM8850 (Kaanapali) platform layer: `soc.toml`, `sm8850.dtsi`, `Sm8850SpmiV8`, SMP/PMGR patches |
| `patches/` | Ordered XNU kernel patch series (`patches/xnu-12377/` for iOS 27, `patches/xnu/` for iPadOS 17) and framework adapters (`patches/framework/`) |
| `package/` | Board-owned XNU kernel packages (`kits/nezha`): Wi-Fi 7 (`NezhaAth12k`), Audio (`audio27`), Baseband (`baseband27`), Bluetooth (`bluetooth27`), Camera (`camera`), CPU/Thermal (`cpu`), GNSS (`gnss27`), GPU/DPU (`gpu`), Haptics (`haptics27`), Touch/Buttons (`nezha27-input`), Iris VPU 4.0 (`iris_vpu4`), Power/SC8585 (`power27`), Sensors (`sensors`), ALS/Backlight (`als`, `backlight`), MiniACM (`NezhaMiniAcm.*`), SourceStorage |
| `components/` | Board-adapted component overlays (`AppleKeyStoreState`, `PaganiHaptics`, `QcaBluetooth`, `QcomSscSensors`, `SoftwareAES`, `sm8850`) |
| `drivers/` | Board-owned kernel and userspace driver sources: `Adreno840` (KMD), `NativeMetalA840` (Pure-Native Metal V2 UMD), `IrisVideoDecoders` (AVD/HEVCH8), `NezhaCamera27` (Camera 186 + Metal Compute ISP), `NezhaCameraLS27` (LaunchServices `.csstore` & icon cache persistence), `NezhaIsland27` (Dynamic Island UI), `NezhaLocation`, plus board-adapted `GopFramebuffer`, `RamBlock`, `ShengUfs`, `QcomXnuUsbDebug`, `SoftwareAES` |
| `uefi/` | Source-only Mu-Silicium `nezhaPkg` (`BootShim`, SEC, GOP, Keys, BDS, `NezhaPinnedBootDxe` with `PinnedUsbBringup.h`) and Android-side `nezha_ios_switch.c` |
| `scripts/`, `tests/`, `tools/` | Build/verification/ADT/packaging scripts (`scripts/package.sh`), host unit tests, and `pinfile` C source |

## Key Technical Subsystems

### 1. Pure-Native Metal V2 for Adreno 840 (`drivers/NativeMetalA840/` + `drivers/Adreno840/`)
- Direct compilation pipeline `AIR -> NIR -> IR3 -> Adreno Gen8 PM4` with zero Turnip, Vulkan, or MoltenVK runtime layers.
- Native arm64e PAC compatibility, hardware GPU IRQ (INTID 332), lockless BO reclamation, `TILE6_3` depth/stencil mipmap pyramids, XR10 fallback, indirect argument buffer encoding, and ARM64 NEON `YCbCr -> RGBA8` conversion.
- Paired with SM8850 DPU zero-copy direct scanout (`package/gpu/`, `package/legacy-display/`) driven by a 120.2 Hz hardware scanline PLL.

### 2. Multimedia: Iris VPU 4.0 & Camera 186
- **Video (`package/iris_vpu4/`, `drivers/IrisVideoDecoders/`)**: Qualcomm Iris VPU 4.0 hardware H.264/HEVC video decoding and hardware HEVC screen-recording encode with VTPV GPU->VPU fence synchronization.
- **Camera (`package/camera/`, `drivers/NezhaCamera27/`)**: Multi-sensor CSI/IFE/CCI bring-up (`OVX10500U` 1x, `JN5` 0.6x, `HPE` 3.2x, `OV50M` front), `AK7316`/`SEM1218S` VCM autofocus, `PMH0101` flash/10-step torch, and Metal Compute ISP.

### 3. Connectivity & Peripherals
- **Wi-Fi 7 (`package/NezhaAth12k/`)**: WCN7860 / Peach HW2.0 ported from Linux v7.0.14 `ath12k` (`mac80211`/`cfg80211`/`mhi`/`qrtr`/`qmi`), supporting 160 MHz 802.11be MCS 13.
- **Cellular (`package/baseband27/`)**: SM8850 modem QRTR/QMI/IPA bridge supporting dual-SIM VoLTE voice, SMS, and cellular data.
- **Audio, Bluetooth, GNSS, Sensors, Haptics, Power**: Full board integration for AudioReach/TAS amps, WCN7860 GENI UART BT, QMI LOC GNSS, `LSM6DSV`+`TCS3760`, `HAP530`, and `SC8585` 4:1 fast charging.

### 4. System Experience & Desktop Stability
- **LaunchServices & Widgets (`drivers/NezhaCameraLS27/`)**: Stabilizes `.csstore` and `IconsCache` persistence across reboots on union/bindfs system volumes, eliminating broken built-in `.app/` plugin entries so Home Screen widgets and Settings icons load cleanly without re-rendering.
- **Dynamic Island (`drivers/NezhaIsland27/`)**: Provides Dynamic Island aperture layout, 62 pt corner geometry, landscape/fullscreen auto-hide, and capture exclusion when running with `iPhone19,3` ADT presentation.
- **Minimal ACM (`package/NezhaMiniAcm.cpp`)**: Lightweight `AppleCredentialManager` IOKit stand-in (`sheng-aks-sls=3`) enabling `LocalAuthentication` / `nehelper` VPN configuration without Apple SEP hardware.

## High-Level Note on Apple Account & App Store Compatibility (No Source Included)

Per repository policy, **this repository intentionally excludes all source code, patches, daemons, hooks, credentials, and binaries related to Apple ID login, App Store authentication/downloads, GSA/ADI/Anisette, Mescal signing, SINF handling, and FairPlay decryption**.

At a conceptual level only:
- Non-Apple ARM64 hardware lacks Apple's hardware Secure Enclave (SEP), FairPlay key hierarchy, and factory provisioning certificates, so stock iOS authentication daemons (`akd`, `appstored`, `amsaccountsd`, `installd`, `fairplayd`, WeatherKit Mescal) cannot complete hardware-attested handshakes out of the box.
- In research environments, compatibility typically involves external/local provisioning services, runtime compatibility shims, and user-owned App Store app installation workflows outside the open-source hardware port.
- Because those mechanisms touch Apple account authentication and DRM/signing flows, **none of their source code is distributed here**. The open-source repository focuses strictly on UEFI firmware, SM8850 hardware enablement, XNU kernel/driver porting, graphics/multimedia, and system stability.
