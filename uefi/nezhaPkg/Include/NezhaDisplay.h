// SPDX-License-Identifier: BSD-2-Clause-Patent
// nezha display: the framebuffer ABL leaves in splash_region. The command-mode DSC
// panel is kept refreshed by the ABL-configured MDP autorefresh (pandora measurement),
// so CPU stores reach the panel without touching any MDSS register.
#ifndef NEZHA_DISPLAY_H
#define NEZHA_DISPLAY_H
#include <NezhaPlatform.h>

#define NEZHA_DISPLAY_ADDRESS (NEZHA_LOG_BASE + 0x100)
#define NEZHA_DISPLAY_MAGIC 0x50534443
#define NEZHA_DISPLAY_VERSION 2

typedef unsigned int NEZHA_U32;
typedef unsigned long long NEZHA_U64;

typedef struct {
  NEZHA_U64 Base, Bytes;
  NEZHA_U32 Width, Height, Stride;
  NEZHA_U32 RedMask, GreenMask, BlueMask, ReservedMask;
  NEZHA_U32 RedShift, GreenShift, BlueShift;
} NEZHA_FRAMEBUFFER;

typedef struct {
  NEZHA_U32 Magic, Version, Size, Error;
  NEZHA_U32 Ready, Stages, Stopped, LastStage;
  NEZHA_FRAMEBUFFER Framebuffer;
} NEZHA_DISPLAY_STATE;

typedef char NEZHA_DISPLAY_STATE_FITS[(sizeof (NEZHA_DISPLAY_STATE) <= 0x700) ? 1 : -1];

// Operations match UEFI GOP 0..3. Buffer pixels are little-endian B,G,R,reserved.
NEZHA_U32 NezhaDisplayBlt (const NEZHA_FRAMEBUFFER *F, NEZHA_U32 *Buffer, NEZHA_U32 Operation,
  NEZHA_U64 SourceX, NEZHA_U64 SourceY, NEZHA_U64 DestinationX, NEZHA_U64 DestinationY,
  NEZHA_U64 Width, NEZHA_U64 Height, NEZHA_U64 Delta);
NEZHA_U32 NezhaDisplayInitialize (void);
NEZHA_DISPLAY_STATE *NezhaDisplayState (void);
void NezhaDisplayRefresh (void);
void NezhaDisplayMark (NEZHA_U32 Stage);
void NezhaDisplayFault (NEZHA_U64 Error);
void NezhaDisplayStop (void);

#endif
