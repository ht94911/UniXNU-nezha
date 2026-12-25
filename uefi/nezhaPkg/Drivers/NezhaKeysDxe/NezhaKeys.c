// SPDX-License-Identifier: BSD-2-Clause-Patent
// Debounced single-key events (from the cas implementation). Power confirms on
// release and never repeats; holding it is Escape.
#include <NezhaInput.h>

NEZHA_INPUT_U32 NezhaKeysUpdate (NEZHA_KEY_STATE *S, NEZHA_INPUT_U32 Raw, NEZHA_INPUT_U64 Now,
                                 NEZHA_INPUT_U32 SingleKey) {
  NEZHA_INPUT_U32 Old;
  if (S == 0) { return NezhaKeyFlush; }
  if (Raw > 7) { S->Initialized = 0; S->Armed = 0; return NezhaKeyFlush; }
  if (!S->Initialized || Now < S->LastNow) {
    S->Initialized = 1; S->Armed = 0; S->Raw = Raw; S->Stable = Raw;
    S->LongDone = 0; S->Repeating = 0;
    S->LastNow = Now; S->RawSince = Now; S->PressSince = Now; S->RepeatSince = Now;
    return NezhaKeyNone;
  }
  S->LastNow = Now;
  if (Raw && (Raw & (Raw - 1))) {
    S->Armed = 0; S->Raw = Raw; S->Stable = Raw; S->RawSince = Now;
    return NezhaKeyFlush;
  }
  if (Raw != S->Raw) { S->Raw = Raw; S->RawSince = Now; return NezhaKeyNone; }
  if (Now - S->RawSince < NEZHA_KEY_DEBOUNCE_MS) { return NezhaKeyNone; }
  if (!S->Armed) {
    if (Raw == 0) { S->Armed = 1; S->Stable = 0; }
    return NezhaKeyNone;
  }
  if (SingleKey) {
    // Volume up only: act on release (short = down) or after the hold time (enter).
    if (Raw != S->Stable) {
      Old = S->Stable; S->Stable = Raw; S->PressSince = Now;
      if (Raw == NezhaRawUp) { S->LongDone = 0; return NezhaKeyNone; }
      if (Old == NezhaRawUp && !S->LongDone) { return NezhaKeyDown; }
      return NezhaKeyNone;
    }
    if (Raw == NezhaRawUp && !S->LongDone && Now - S->PressSince >= NEZHA_KEY_LONG_MS) {
      S->LongDone = 1; return NezhaKeyEnter;
    }
    return NezhaKeyNone;
  }
  if (Raw != S->Stable) {
    Old = S->Stable; S->Stable = Raw; S->PressSince = Now; S->RepeatSince = Now; S->Repeating = 0;
    if (Raw == NezhaRawPower) { S->LongDone = 0; return NezhaKeyNone; }
    if (Raw == NezhaRawUp) { return NezhaKeyUp; }
    if (Raw == NezhaRawDown) { return NezhaKeyDown; }
    if (Old == NezhaRawPower && !S->LongDone) { return NezhaKeyEnter; }
    return NezhaKeyNone;
  }
  if (Raw == NezhaRawPower && !S->LongDone && Now - S->PressSince >= NEZHA_KEY_LONG_MS) {
    S->LongDone = 1; return NezhaKeyEscape;
  }
  if ((Raw == NezhaRawUp || Raw == NezhaRawDown) &&
      Now - S->RepeatSince >= (S->Repeating ? NEZHA_KEY_REPEAT_MS : NEZHA_KEY_REPEAT_DELAY_MS)) {
    S->Repeating = 1; S->RepeatSince = Now;
    return Raw == NezhaRawUp ? NezhaKeyUp : NezhaKeyDown;
  }
  return NezhaKeyNone;
}
