// SPDX-License-Identifier: BSD-2-Clause-Patent
// nezha (Xiaomi 17 Ultra, SM8850) firmware layout. Shared by BootShim, SEC and DXE.
// All regions are System RAM in the N0 live DTB / iomem and lie outside every
// /reserved-memory node. ABL (pandora measurement) loads the kernel at 0xC7800000
// and its DTB at 0xD5C80000, both inside the kernel input window below.
#ifndef NEZHA_PLATFORM_H
#define NEZHA_PLATFORM_H

#define NEZHA_HEAP_BASE       0xb0000000
#define NEZHA_HEAP_SIZE       0x13000000
#define NEZHA_FD_BASE         0xc4800000
#define NEZHA_FD_SIZE         0x00800000
#define NEZHA_FDT_BASE        0xc5000000
#define NEZHA_FDT_SIZE        0x00800000
#define NEZHA_STACK_BASE      0xc5800000
#define NEZHA_STACK_SIZE      0x00040000
#define NEZHA_LOG_BASE        0xc5840000
#define NEZHA_LOG_SIZE        0x00040000
#define NEZHA_BOOT_LOG_CLEAR_SIZE NEZHA_LOG_SIZE

// ABL load window: kernel Image (BootShim + FD + embedded payload), DTB, ramdisks.
#define NEZHA_KERNEL_BASE     0xc7800000
#define NEZHA_KERNEL_SIZE     0x10000000

#define NEZHA_SPLASH_BASE     0xfc800000
#define NEZHA_SPLASH_SIZE     0x02b00000
#define NEZHA_PANEL_WIDTH     1200
#define NEZHA_PANEL_HEIGHT    2608
#define NEZHA_PANEL_STRIDE    (NEZHA_PANEL_WIDTH * 4)

#define NEZHA_GICD_BASE       0x17000000
#define NEZHA_GICR_BASE       0x17080000
#define NEZHA_TIMER_HZ        19200000
#define NEZHA_BOOT_MAGIC      0x41485a4e  // "NZHA"
#define NEZHA_BOOT_VERSION    1
#define NEZHA_BOOT_INFO_SIZE  128

#ifndef __ASSEMBLER__
typedef struct {
  unsigned int       Magic;
  unsigned int       Version;
  unsigned int       Size;
  unsigned int       Stage;
  unsigned long long KernelBase;
  unsigned long long KernelSize;
  unsigned long long OriginalFdt;
  unsigned long long FdtSize;
  unsigned long long FdtCopy;
  unsigned long long OriginalInitrd;  // embedded payload inside the kernel Image
  unsigned long long InitrdSize;
  unsigned long long InitrdCopy;      // unused: the payload is used in place
  unsigned long long EntryEl;
  unsigned long long EntrySctlr;
  unsigned long long Error;
  unsigned long long Reserved[3];
} NEZHA_BOOT_INFO;

typedef char NEZHA_BOOT_INFO_SIZE_CHECK[(sizeof (NEZHA_BOOT_INFO) == NEZHA_BOOT_INFO_SIZE) ? 1 : -1];

enum {
  NezhaStageShimValidated = 1,
  NezhaStageFdCopied,
  NezhaStageFdtCopied,
  NezhaStageSec,
  NezhaStageMmu,
  NezhaStageHobs,
  NezhaStageDecompressed,
  NezhaStageDxe,
  NezhaStageGop,
  NezhaStageKeys,
  NezhaStageBds,
  NezhaStageApplication
};
#endif
#endif
