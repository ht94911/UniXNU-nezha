# Xiaomi 17 Ultra (`nezha`, SM8850) Hardware Verification Summary

This document summarizes hardware verification results on a stock Xiaomi 17 Ultra (`nezha`, Snapdragon 8 Elite Gen 5 / SM8850, Adreno 840, WCN7860, 1200x2608 120 Hz OLED) running the latest promoted iOS 27 mainline source baseline (`ios27-main-volkeys27-002` + `loader023`, verified 2026-12-25) and the earlier iPadOS 17.7.11 baseline (`ios17-main-widgets003`).

All tests preserved the device's stock Android HyperOS partitions without repartitioning, using non-destructive pinned files inside `/data/unixnu/` and temporary `fastboot boot` (or optional verified inactive-slot `boot_b` handoff).

## Verified iOS 27 Baseline (`ios27-main-volkeys27-002` + `loader023`)

- **Target OS**: iOS 27.0.1 (build `24A446`, arm64e, 4 KiB pages, `iPhone14,4` / `D16AP` base with `iPhone19,3` presentation and Dynamic Island).
- **UEFI & Boot**: Source-only `uefi/nezhaPkg` (`NezhaBootShim.S`, SEC, GOP, Keys, BDS) + `NezhaPinnedBootDxe` (`PinnedUsbBringup.h` 168-item USB3 QMP Combo PHY + M31 eUSB2 PHY cold bring-up). Verified booting via temporary `fastboot boot` with zero UFS writes and clean return to Android (~24-46 s via single normal XNU USB shutdown).
- **CPU & Thermal**: All 8 SM8850 cores online (6 performance + 2 Prime cores), native arm64e PAC (`PACDA`/`PACIA1716`/`RETAB`), `fast_pri` Prime-core scheduling, full 18-level frequency tables, and battery centi-degree hysteresis thermal ladder (zero `gpu_tcap95` throttle collapse).
- **Memory & Storage**: 13 GiB usable RAM map; read-only owner-verified UFS root/SystemOS through `ShengUfs` pinned-file extent maps; 128 GiB persistent APFS Data volume (`sheng-data-persist=2`) with zero Android partition changes.
- **GPU (Adreno 840 Pure-Native Metal V2)**: Direct `AIR -> NIR -> IR3 -> Gen8 PM4` (`drivers/NativeMetalA840/` + `drivers/Adreno840/`), zero Turnip/Vulkan/MoltenVK. Hardware GPU IRQ INTID 332 (`rc=0`), lockless `BoFree`, `TILE6_3` depth/stencil mipmap pyramid, XR10 fallback, `air.amplification_id`, indirect argument buffer encoder, ARM64 NEON `YCbCr -> RGBA8` true-color Photos/Camera, Safari WebGL 2.0, zero glass flicker, and zero `PANIC` / `VMFAIL` / `RPCERR` across 31-minute soak tests (`2706/2706` GPU jobs retired).
- **Touch & Physical Buttons (`volkeys27-002`)**: Multi-touch HID plus dedicated `NativeNezhaButtons : NativeHidInput` Consumer Control (`0x0c/0x01`) backed directly by in-kernel `IOHIDEventDriver` (`matchPropertyTable()->false` blocking DriverKit `AppleUserHIDEventDriver::Close()`), pure 1-byte `reportID=0` reports, `volup_home=0` default, boot stuck-key guard, and FIFO key-edge drain. Physical volume up/down, system volume HUD, and audio volume control verified on hardware with zero touch regression.
- **Display & Dynamic Island**: SM8850 DPU hardware zero-copy direct scanout (`DPU DIRECT`, 120.2 Hz scanline VSYNC PLL, `8319-8322 us` period, 8000+ frames zero timeout/zero flicker), landscape Control Center Liquid Glass rotation fix (`0x6E44`), DSI brightness + ALS (`manual005` + `ALS017`), and Dynamic Island (`drivers/NezhaIsland27/`) with `SBSystemApertureWindow` dynamic expansion, 62 pt corner radius, landscape/fullscreen auto-hide, and capture exclusion (`0x12`).
- **LaunchServices & Widgets**: Self-healing persistent `.csstore` and `IconsCache` (`drivers/NezhaCameraLS27/`): `0` `Store Unit not found`, `0` Metal icon re-renders, `301 -> 0` broken `.app/` plugins, Home Screen widgets working, Weather app opening without crashes and interactive Air Quality map functional.
- **Video Codec (Iris VPU 4.0)**: Hardware H.264/HEVC decode (`drivers/IrisVideoDecoders/`, `package/iris_vpu4/`) and hardware HEVC screen-recording encode (`7/7` silicon selftest passing, IOMFB `ColorRemap`, VTPV GPU->VPU fence sync).
- **Camera 186**: Native Metal Compute ISP (`drivers/NezhaCamera27/` + `package/camera/`) supporting rear triple cameras (`0.6x` JN5, `1x` OVX10500U, `3.2x` HPE) + `OV50M` front camera, `AK7316` & `SEM1218S` autofocus, `PMH0101` photo flash & 10-step torch dimming (Control Center & lock screen), QR scanner, and warm standby lens switching (median drain-to-first-frame 108 ms / 145 ms / 118 ms, zero CPU ISP fallback).
- **Wi-Fi 7 (`Ath12kWifi` / WCN7860 Peach HW2.0)**: Linux v7.0.14 `ath12k` + `mac80211` + `cfg80211` + `mhi` + `qrtr` + `qmi`, 2.4/5 GHz 160 MHz 802.11be MCS 13 (`2882.3 Mbps` PHY), sustained LAN throughput `827.5 Mbps` up / `439.3 Mbps` down, `0` TX FW/TQM errors, `0` stalls.
- **Cellular, Audio, Bluetooth, GNSS, Sensors, Haptics, Power, Security**:
  - Dual-SIM cellular baseband (`package/baseband27/`): voice (bidirectional VoLTE), SMS, and cellular data verified.
  - Audio (`package/audio27/`): speaker, earpiece, and microphone PCM capture verified.
  - Bluetooth (`package/bluetooth27/` + `components/QcaBluetooth/`): GENI UART WCN7860 verified.
  - GNSS (`package/gnss27/` + `drivers/NezhaLocation/`): QMI LOC verified.
  - Sensors (`package/sensors/`): `LSM6DSV` accel/gyro/CoreMotion + `TCS3760` proximity + orientation HID verified (sensor test app starts manually only).
  - Haptics (`package/haptics27/` + `components/PaganiHaptics/`): `HAP530` + `NezhaHapticsApp.m` verified.
  - Power (`package/power27/`): `SC8585` 4:1 fast charge, PMIC/ADC/SPMIv8, and IOMFB screen-state linkage verified.
  - Security & VPN: `SoftwareAES` selector `0x8a4` (permanent fix for post-boot `AppleImage4` panic), `AppleKeyStoreState` (`sheng-aks-sls=3`), and `NezhaMiniAcm` (`package/NezhaMiniAcm.cpp`, enabling `nehelper` VPN configuration such as ClashMi).

## Scope Note

- **Apple Account / App Store Compatibility Excluded**: No Apple ID, GSA, ADI, Mescal, FairPlay, or App Store authentication source code is included in this repository (see [docs/ARCHITECTURE.md](ARCHITECTURE.md) for a high-level conceptual overview).
