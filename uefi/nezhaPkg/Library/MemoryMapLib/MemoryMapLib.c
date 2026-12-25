// SPDX-License-Identifier: BSD-2-Clause-Patent
// nezha UEFI memory map. Maintained by hand from the N0 live DTB (/memory, /reserved-memory)
// and iomem. Every RAM region here is System RAM outside all reserved-memory nodes.
#include <Library/MemoryMapLib.h>
#include <NezhaPlatform.h>

STATIC EFI_MEMORY_REGION_DESCRIPTOR mRegions[] = {
  {"DXE Heap", NEZHA_HEAP_BASE, NEZHA_HEAP_SIZE, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK},
  {"UEFI FD", NEZHA_FD_BASE, NEZHA_FD_SIZE, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK},
  {"dtb_copy", NEZHA_FDT_BASE, NEZHA_FDT_SIZE, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_XP},
  {"UEFI Stack", NEZHA_STACK_BASE, NEZHA_STACK_SIZE, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_XP},
  {"boot_log", NEZHA_LOG_BASE, NEZHA_LOG_SIZE, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, ARM_MEMORY_REGION_ATTRIBUTE_UNCACHED_UNBUFFERED},
  // ABL load window: kernel Image with the embedded payload (read in place), DTB, ramdisks.
  {"kernel_input", NEZHA_KERNEL_BASE, NEZHA_KERNEL_SIZE, AddMem, MEM_RES, SYS_MEM_CAP, Reserv, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_XP},
  {"Display Reserved", NEZHA_SPLASH_BASE, NEZHA_SPLASH_SIZE, AddMem, MEM_RES, UNCACHEABLE, Reserv, ARM_MEMORY_REGION_ATTRIBUTE_UNCACHED_UNBUFFERED},
  // XNU owned window: /memory bank 0x8c0000000 + 5 GiB, no reserved-memory node inside.
  {"Darwin High RAM", 0x8c0000000ULL, 0x140000000ULL, AddMem, SYS_MEM, SYS_MEM_CAP, Conv, ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_XP},
  // Read-only pinned payload transport. No UFS PHY/GCC or SMMU programming.
  {"ufs-hc", 0x01d84000, 0x3000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE},
  {"apps-smmu-ufs", 0x15000000, 0x100000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE},
  // SPMI arbiter v8: core, APID map and bus 0 owner table; EE0 observer channels.
  {"spmi-core", 0x0c400000, 0x40000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE},
  {"spmi-observer", 0x0c4c0000, 0x40000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE},
  // TLMM GPIO 101 only (volume up). Other TLMM pages stay unmapped.
  {"tlmm-gpio101", 0x0f165000, 0x1000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE},
  {"gicd", NEZHA_GICD_BASE, 0x10000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE},
  {"gicr", NEZHA_GICR_BASE, 0x200000, AddDev, MMAP_IO, UNCACHEABLE, MmIO, ARM_MEMORY_REGION_ATTRIBUTE_DEVICE},
};

VOID GetMemoryMap (EFI_MEMORY_REGION_DESCRIPTOR **Map, UINT8 *Count) {
  *Map = mRegions;
  *Count = ARRAY_SIZE (mRegions);
}
