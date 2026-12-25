# Non-Destructive Dual-Boot Architecture (`nezha`)

Xiaomi 17 Ultra (`nezha`) runs Android HyperOS as the primary operating system and boots iOS/iPadOS via UniXNU without repartitioning UFS or erasing Android user data.

## Core Safety Principles

1. **Zero Partition Modifications**: Android partitions (`userdata`, `boot_a`, `init_boot`, `vendor_boot`, `dtbo`, `vbmeta`, etc.) are never resized, formatted, or erased.
2. **Pinned-File Storage (`tools/pinfile/`)**:
   - iOS root (`root.img`), persistent APFS Data (`data-appsync.img`), and optional boot payload (`payload-main.img`) live as preallocated, immutable (`chattr +i`) files inside Android's `/data/unixnu/ios27/`.
   - Using `FS_IOC_FIEMAP` (via `tools/pinfile/pinfile.c`), the exact physical UFS block extents on `userdata` (LUN 0, 4 KiB LBA) are extracted.
   - `ShengUfs` (`drivers/ShengUfs/`) enforces strict extent-table bounds checking so XNU can only read the pinned read-only root extents and only write within the pinned persistent Data extents.
3. **Boot Modes**:
   - **Temporary Boot (Recommended)**: `fastboot boot boot.img` loads UEFI + embedded payload into RAM. Any reboot automatically returns to Android HyperOS.
   - **Optional Computer-Free Dual-Boot (`uefi/nezhaPkg/Drivers/NezhaPinnedBootDxe` + `uefi/dualboot/nezha_ios_switch.c`)**:
     - A small (~12.6 MiB) UEFI loader (`NezhaPinnedBootDxe`) is written only to the inactive boot slot (`boot_b`) while leaving the active Android slot (`boot_a`) untouched.
     - On cold boot from `boot_b`, `PinnedUsbBringup.h` initializes SM8850 USB3 QMP Combo PHY + M31 eUSB2 PHY, verifies the pinned `/data/unixnu/ios27/payload-main.img` chunk-by-chunk against SHA-256 digests (`PinnedConfig.h`, generated locally from `PinnedConfig.h.example`), and boots iOS.
     - `nezha_ios_switch.c` performs GPT attribute verification and one-shot slot switching from Android, so rebooting from iOS automatically falls back to Android on slot `_a`.
4. **Clean Shutdown**: Always exit iOS through a normal XNU shutdown (e.g., via `qcom-usb-ctl` / `nezha-usb-reboot=1` or iOS shutdown) so APFS flushes the persistent Data volume cleanly before returning to Android.
