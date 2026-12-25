// SPDX-License-Identifier: BSD-2-Clause-Patent
// nezha BootShim. ABL loads this as an arm64 Linux Image (header v4 boot image, kernel
// only) and enters with x0 = DTB, MMU and D-cache off, at EL1 (pandora: Image at
// 0xC7800000, DTB at 0xD5C80000). Position independent: only PC-relative references.
//
// Image layout (built by the device repository's scripts/nezha_bootimg.py):
//   [this shim][pad to 4 KiB][UEFI FD, NEZHA_FD_SIZE bytes][pad to 4 KiB][FAT payload]
// The packer fills image_size and the parameter block below.
//
// The shim checks the load window and DTB, copies the FD and DTB to fixed addresses,
// writes NEZHA_BOOT_INFO at NEZHA_LOG_BASE and enters SEC with x0 = DTB copy,
// x1 = boot info. The payload stays in place inside the reserved kernel window.
// Top-of-screen bands: green = shim passed. On rejection a colored band is drawn,
// then the phone resets (PSCI SYSTEM_RESET) back to Android after about 8 s:
//   red = Image outside the window, magenta = bad DTB, yellow = MMU/D-cache on or not
//   EL1/EL2, cyan = bad parameter block.
#include <NezhaPlatform.h>

#define COLOR_GREEN   0xff20c040
#define COLOR_RED     0xffff2020
#define COLOR_MAGENTA 0xffff20ff
#define COLOR_YELLOW  0xffffff20
#define COLOR_CYAN    0xff20ffff
#define BAND_ROWS     96

.section .text, "ax"
_Head:
  b     _Start
  .long 0
  .quad 0                     // text_offset
  .quad 0                     // image_size: whole Image, set by the packer
  .quad 0xa                   // flags: little endian, 4 KiB pages, anywhere in RAM
  .quad 0, 0, 0
  .ascii "ARM\x64"
  .long 0
// Parameter block at offset 0x40, filled by the packer.
_Params:
  .ascii "NZSHIM01"
_FdOffset:      .quad 0
_PayloadOffset: .quad 0
_PayloadSize:   .quad 0

_Start:
  msr   daifset, #0xf
  mov   x20, x0                     // DTB from ABL
  adr   x21, _Head                  // load address
  ldr   x22, [x21, #16]             // image size

  // Image inside the reserved kernel window.
  mov   w26, #1
  ldr   x3, =NEZHA_KERNEL_BASE
  cmp   x21, x3
  b.lo  _RejectRange
  tst   x21, #0xfff
  b.ne  _RejectRange
  adds  x4, x21, x22
  b.cs  _RejectRange
  ldr   x3, =(NEZHA_KERNEL_BASE + NEZHA_KERNEL_SIZE)
  cmp   x4, x3
  b.hi  _RejectRange

  // Exception level and translation state.
  mrs   x24, CurrentEL
  cmp   x24, #4
  b.eq  1f
  cmp   x24, #8
  b.ne  _RejectState
  mrs   x25, sctlr_el2
  b     2f
1:mrs   x25, sctlr_el1
2:tbnz  x25, #0, _RejectState       // MMU on
  tbnz  x25, #2, _RejectState       // D-cache on
  tbnz  x25, #25, _RejectState      // big endian

  // DTB: 8-byte aligned, magic, size, outside every destination we write.
  tst   x20, #7
  b.ne  _RejectDtb
  ldr   w3, [x20]
  ldr   w4, =0xedfe0dd0
  cmp   w3, w4
  b.ne  _RejectDtb
  ldr   w23, [x20, #4]
  rev   w23, w23                    // x23 = DTB size
  cmp   x23, #40
  b.lo  _RejectDtb
  ldr   x3, =(NEZHA_FDT_SIZE / 2)
  cmp   x23, x3
  b.hi  _RejectDtb
  add   x4, x20, x23                // DTB end
  ldr   x3, =NEZHA_FD_BASE
  cmp   x4, x3
  b.ls  3f
  ldr   x3, =(NEZHA_LOG_BASE + NEZHA_LOG_SIZE)
  cmp   x20, x3
  b.lo  _RejectDtb
3:
  // Parameter block.
  ldr   x3, _Params
  ldr   x4, =0x31304d4948535a4e     // "NZSHIM01"
  cmp   x3, x4
  b.ne  _RejectParams
  ldr   x27, _FdOffset
  tst   x27, #0xfff
  b.ne  _RejectParams
  ldr   x3, =NEZHA_FD_SIZE
  add   x4, x27, x3
  cmp   x4, x22
  b.hi  _RejectParams
  ldr   x28, _PayloadOffset
  ldr   x19, _PayloadSize
  cbz   x19, 4f
  tst   x28, #0xfff
  b.ne  _RejectParams
  tst   x19, #0x1ff
  b.ne  _RejectParams
  cmp   x28, x4
  b.lo  _RejectParams
  add   x5, x28, x19
  cmp   x5, x22
  b.hi  _RejectParams
4:
  mov   x0, #0
  mov   x1, #BAND_ROWS
  ldr   w2, =COLOR_GREEN
  bl    _Band

  // Discard stale cache lines over FD, DTB copy, stack and log before writing them.
  mrs   x9, ctr_el0
  ubfx  x9, x9, #16, #4
  mov   x10, #4
  lsl   x9, x10, x9
  ldr   x8, =NEZHA_FD_BASE
  ldr   x7, =(NEZHA_LOG_BASE + NEZHA_LOG_SIZE)
5:dc    ivac, x8
  add   x8, x8, x9
  cmp   x8, x7
  b.lo  5b
  dsb   sy

  // Clear the log region, then fill the boot info.
  ldr   x4, =NEZHA_LOG_BASE
  ldr   x5, =NEZHA_LOG_SIZE
6:stp   xzr, xzr, [x4], #16
  subs  x5, x5, #16
  b.ne  6b
  ldr   x8, =NEZHA_LOG_BASE
  ldr   w3, =NEZHA_BOOT_MAGIC
  str   w3, [x8, #0]
  mov   w3, #NEZHA_BOOT_VERSION
  str   w3, [x8, #4]
  mov   w3, #NEZHA_BOOT_INFO_SIZE
  str   w3, [x8, #8]
  mov   w3, #1
  str   w3, [x8, #12]
  str   x21, [x8, #16]              // KernelBase
  str   x22, [x8, #24]              // KernelSize
  str   x20, [x8, #32]              // OriginalFdt
  str   x23, [x8, #40]              // FdtSize
  ldr   x3, =NEZHA_FDT_BASE
  str   x3, [x8, #48]               // FdtCopy
  cbz   x19, 7f
  add   x3, x21, x28
  str   x3, [x8, #56]               // OriginalInitrd = payload in place
  str   x19, [x8, #64]              // InitrdSize
7:lsr   x3, x24, #2
  str   x3, [x8, #96]               // EntryEl
  str   x25, [x8, #104]             // EntrySctlr

  // Copy the FD.
  add   x3, x21, x27
  ldr   x4, =NEZHA_FD_BASE
  ldr   x5, =NEZHA_FD_SIZE
8:ldp   x6, x7, [x3], #16
  stp   x6, x7, [x4], #16
  subs  x5, x5, #16
  b.ne  8b
  mov   w3, #2
  str   w3, [x8, #12]

  // Copy the DTB.
  mov   x3, x20
  ldr   x4, =NEZHA_FDT_BASE
  mov   x5, x23
9:ldrb  w6, [x3], #1
  strb  w6, [x4], #1
  subs  x5, x5, #1
  b.ne  9b
  mov   w3, #3
  str   w3, [x8, #12]

  // Publish the FD to instruction fetch.
  dsb   sy
  mrs   x9, ctr_el0
  ubfx  x9, x9, #16, #4
  mov   x10, #4
  lsl   x9, x10, x9
  ldr   x8, =NEZHA_FD_BASE
  ldr   x7, =(NEZHA_FD_BASE + NEZHA_FD_SIZE)
10:dc   cvac, x8
  add   x8, x8, x9
  cmp   x8, x7
  b.lo  10b
  dsb   sy
  ic    iallu
  dsb   sy
  isb
  ldr   x0, =NEZHA_FDT_BASE
  ldr   x1, =NEZHA_LOG_BASE
  ldr   x5, =NEZHA_FD_BASE
  br    x5

_RejectRange:
  ldr   w2, =COLOR_RED
  b     _Reject
_RejectDtb:
  ldr   w2, =COLOR_MAGENTA
  b     _Reject
_RejectState:
  ldr   w2, =COLOR_YELLOW
  b     _Reject
_RejectParams:
  ldr   w2, =COLOR_CYAN
_Reject:
  // Nothing outside the framebuffer has been written. Show the band, wait, reset.
  mov   x0, #0
  mov   x1, #BAND_ROWS
  bl    _Band
  mrs   x9, cntfrq_el0
  mov   x10, #8
  mul   x9, x9, x10
  mrs   x10, cntvct_el0
11:mrs  x11, cntvct_el0
  sub   x11, x11, x10
  cmp   x11, x9
  b.lo  11b
  movz  x0, #9
  movk  x0, #0x8400, lsl #16        // PSCI SYSTEM_RESET
  mov   x1, xzr
  mov   x2, xzr
  mov   x3, xzr
  smc   #0
12:wfe
  b     12b

// x0 = first row, x1 = rows, w2 = ARGB color. Clobbers x9-x11.
_Band:
  ldr   x9, =NEZHA_SPLASH_BASE
  mov   x10, #NEZHA_PANEL_STRIDE
  madd  x9, x0, x10, x9
  mul   x11, x1, x10
  add   x11, x9, x11
13:str  w2, [x9], #4
  cmp   x9, x11
  b.lo  13b
  dsb   sy
  ret

  .ltorg
  .balign 16
_ShimEnd:
