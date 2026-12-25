// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef NEZHA_INPUT_H
#define NEZHA_INPUT_H
#include <NezhaPlatform.h>

// SPMI PMIC arbiter v8 ("qcom,canoe-spmi-pmic-arb"), bus 0, EE 0.
#define NEZHA_SPMI_CORE       0x0c400000
#define NEZHA_SPMI_MAP        0x0c403000
#define NEZHA_SPMI_OWNER      0x0c42a000
#define NEZHA_SPMI_OBSERVER   0x0c4c0000
#define NEZHA_SPMI_MAX_APIDS  8192
#define NEZHA_PON_PPID        0x013
#define NEZHA_PON_RT_STS      0x10
#define NEZHA_NO_APID         0xffffffffu
#define NEZHA_VOLUP_GPIO      0x0f165000  // 0x0f100000 + 0x1000 * 101

#define NEZHA_KEY_DEBOUNCE_MS 20
#define NEZHA_KEY_REPEAT_DELAY_MS 500
#define NEZHA_KEY_REPEAT_MS 120
#define NEZHA_KEY_LONG_MS 700
#define NEZHA_KEY_POLL_100NS 50000
#define NEZHA_INPUT_DIAG_ADDRESS (NEZHA_LOG_BASE + 0x800)
#define NEZHA_INPUT_DIAG_MAGIC 0x59454b43

typedef unsigned int NEZHA_INPUT_U32;
typedef unsigned long long NEZHA_INPUT_U64;

enum { NezhaKeyNone, NezhaKeyUp, NezhaKeyDown, NezhaKeyEnter, NezhaKeyEscape, NezhaKeyFlush };
enum { NezhaRawUp = 1, NezhaRawDown = 2, NezhaRawPower = 4 };

typedef struct {
  NEZHA_INPUT_U32 Initialized, Armed, Raw, Stable, LongDone, Repeating;
  NEZHA_INPUT_U64 LastNow, RawSince, PressSince, RepeatSince;
} NEZHA_KEY_STATE;

typedef struct {
  NEZHA_INPUT_U32 Magic, Version, SpmiVersion, ApidCount, PonApid, PonType, PonSubtype;
  NEZHA_INPUT_U32 GpioCtl, GpioOk, LastStatus, LastRaw, ReadErrors, Dropped, Events;
} NEZHA_INPUT_DIAG;

typedef char NEZHA_INPUT_DIAG_FITS[(sizeof (NEZHA_INPUT_DIAG) <= 0x800) ? 1 : -1];

// SingleKey: only volume up exists; short press = down, hold = enter.
NEZHA_INPUT_U32 NezhaKeysUpdate (NEZHA_KEY_STATE *State, NEZHA_INPUT_U32 Raw, NEZHA_INPUT_U64 NowMs,
                                 NEZHA_INPUT_U32 SingleKey);
#endif
