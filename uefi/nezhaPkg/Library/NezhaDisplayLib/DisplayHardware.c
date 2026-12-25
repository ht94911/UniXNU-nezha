// SPDX-License-Identifier: BSD-2-Clause-Patent
// Fixed ABL framebuffer: 1200x2608, 32 bpp x8r8g8b8 (B,G,R,A in memory), stride 4800.
// Used by SEC (MMU off or on) and DXE. No bootloader services, no MDSS access.
#include <NezhaDisplay.h>

NEZHA_DISPLAY_STATE *NezhaDisplayState (void) { return (NEZHA_DISPLAY_STATE *)(NEZHA_U64)NEZHA_DISPLAY_ADDRESS; }

NEZHA_U32 NezhaDisplayInitialize (void) {
  NEZHA_DISPLAY_STATE *State = NezhaDisplayState ();
  NEZHA_FRAMEBUFFER *F = &State->Framebuffer;
  NEZHA_U32 I;
  unsigned char *Bytes = (void *)State;
  if (State->Magic == NEZHA_DISPLAY_MAGIC && State->Version == NEZHA_DISPLAY_VERSION && State->Size == sizeof (*State)) {
    return State->Error;
  }
  for (I = 0; I < sizeof (*State); ++I) { Bytes[I] = 0; }
  State->Magic = NEZHA_DISPLAY_MAGIC; State->Version = NEZHA_DISPLAY_VERSION; State->Size = sizeof (*State);
  F->Base = NEZHA_SPLASH_BASE; F->Width = NEZHA_PANEL_WIDTH; F->Height = NEZHA_PANEL_HEIGHT;
  F->Stride = NEZHA_PANEL_STRIDE; F->Bytes = (NEZHA_U64)F->Stride * F->Height;
  F->RedMask = 0xff0000; F->GreenMask = 0xff00; F->BlueMask = 0xff; F->ReservedMask = 0xff000000;
  F->RedShift = 16; F->GreenShift = 8; F->BlueShift = 0;
  State->Ready = F->Bytes <= NEZHA_SPLASH_SIZE;
  __asm__ __volatile__ ("dsb sy" ::: "memory");
  return State->Error;
}

void NezhaDisplayRefresh (void) {
  // Autorefresh scans memory continuously; only publish CPU stores.
  __asm__ __volatile__ ("dsb sy" ::: "memory");
}

static void Rectangle (const NEZHA_FRAMEBUFFER *F, NEZHA_U32 X, NEZHA_U32 Y, NEZHA_U32 W, NEZHA_U32 H, NEZHA_U32 Rgb) {
  NEZHA_U32 Row, Col, Color;
  if (X > F->Width || Y > F->Height || W > F->Width - X || H > F->Height - Y) { return; }
  Color = (((Rgb >> 16) & 255) << F->RedShift) | (((Rgb >> 8) & 255) << F->GreenShift) |
          ((Rgb & 255) << F->BlueShift) | F->ReservedMask;
  for (Row = Y; Row < Y + H; ++Row) {
    volatile NEZHA_U32 *Dest = (void *)(F->Base + (NEZHA_U64)Row * F->Stride + X * 4);
    for (Col = 0; Col < W; ++Col) { Dest[Col] = Color; }
  }
}

static void HexDigit (const NEZHA_FRAMEBUFFER *F, NEZHA_U32 X, NEZHA_U32 Y, NEZHA_U32 Digit, NEZHA_U32 Color) {
  // Five 3-bit rows, 0..F, drawn with 6x6 pixel cells.
  static const NEZHA_U32 Glyphs[16] = {0x7b6f,0x2492,0x73e7,0x73cf,0x5bc9,0x79cf,0x79ef,0x7249,0x7bef,0x7bcf,0x7bed,0x6bae,0x7927,0x6b6e,0x79e7,0x79e4};
  NEZHA_U32 Row, Col;
  for (Row = 0; Row < 5; ++Row) {
    for (Col = 0; Col < 3; ++Col) {
      if (Glyphs[Digit & 15] & (1u << ((4 - Row) * 3 + 2 - Col))) { Rectangle (F, X + Col * 6, Y + Row * 6, 6, 6, Color); }
    }
  }
}

void NezhaDisplayMark (NEZHA_U32 Stage) {
  NEZHA_DISPLAY_STATE *S = NezhaDisplayState ();
  NEZHA_U32 I, Step;
  if (S->Magic != NEZHA_DISPLAY_MAGIC || !S->Ready || S->Stopped || Stage == 0 || Stage > NezhaStageApplication) { return; }
  S->Stages |= 1u << Stage; S->LastStage = Stage;
  Step = S->Framebuffer.Width / NezhaStageApplication;
  for (I = 1; I <= NezhaStageApplication; ++I) {
    NEZHA_U32 Color = (S->Stages & (1u << I)) ? 0x16a070 : 0x303540;
    Rectangle (&S->Framebuffer, (I - 1) * Step + 2, S->Framebuffer.Height - 60, Step - 4, 56, Color);
    HexDigit (&S->Framebuffer, (I - 1) * Step + 16, S->Framebuffer.Height - 47, I, 0xffffff);
  }
  NezhaDisplayRefresh ();
}

void NezhaDisplayFault (NEZHA_U64 Error) {
  NEZHA_DISPLAY_STATE *S = NezhaDisplayState ();
  NEZHA_U32 I;
  if (S->Magic != NEZHA_DISPLAY_MAGIC || !S->Ready || S->Stopped) { return; }
  Rectangle (&S->Framebuffer, 0, S->Framebuffer.Height - 130, 16 * 26 + 16, 60, 0xa00000);
  for (I = 0; I < 16; ++I) { HexDigit (&S->Framebuffer, 8 + I * 26, S->Framebuffer.Height - 115, (NEZHA_U32)(Error >> ((15 - I) * 4)), 0xffffff); }
  NezhaDisplayRefresh ();
}

void NezhaDisplayStop (void) { NezhaDisplayState ()->Stopped = 1; }
