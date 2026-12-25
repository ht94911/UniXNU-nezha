// SPDX-License-Identifier: BSD-2-Clause-Patent
// nezha buttons as EFI_SIMPLE_TEXT_INPUT_PROTOCOL. Read only, values from pandora
// (Xiaomi 17 Pro, same SM8850 board family), verified there under XNU:
//  - Power and volume down: PMK8850 PON (SID 0, PPID 0x013) RT_STS (+0x10), gen3 bits:
//    bit 7 KPDPWR, bit 6 RESIN. Read through the SPMI PMIC arbiter v8 observer channel.
//  - Volume up: TLMM GPIO 101, active low, IN_OUT bit 0 at 0x0f100000 + 0x1000 * 101.
//    (The DT says 0x0f000000; 0x0f0xxxxx hangs the bus. Never touch it.)
// The only stores are observer EXT_READL commands. Without the PMIC, volume up alone
// drives the menu: short press = down, hold 0.7 s = select.
#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimpleTextIn.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <NezhaDisplay.h>
#include <NezhaInput.h>

#define QUEUE_SIZE 16
STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL mInput;
STATIC EFI_EVENT mPollEvent, mExitEvent;
STATIC EFI_INPUT_KEY mQueue[QUEUE_SIZE];
STATIC UINTN mHead, mCount;
STATIC NEZHA_KEY_STATE mKeys;
STATIC UINT32 mPonApid = NEZHA_NO_APID;
STATIC BOOLEAN mGpioOk;
STATIC UINT32 mFailures;
STATIC NEZHA_INPUT_DIAG *mDiag = (VOID *)(UINTN)NEZHA_INPUT_DIAG_ADDRESS;
STATIC struct { VENDOR_DEVICE_PATH Vendor; EFI_DEVICE_PATH_PROTOCOL End; } mPath = {
  {{HARDWARE_DEVICE_PATH, HW_VENDOR_DP, {sizeof (VENDOR_DEVICE_PATH), 0}},
   {0x46d9e6a1, 0x3a0b, 0x4b66, {0xba, 0x7b, 0x57, 0xb9, 0x25, 0x75, 0xda, 0x39}}},
  {END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, {sizeof (EFI_DEVICE_PATH_PROTOCOL), 0}}
};

STATIC UINT32 FindPonApid (VOID) {
  UINT32 Count, I, Map, Owner, Found = NEZHA_NO_APID;
  mDiag->SpmiVersion = MmioRead32 (NEZHA_SPMI_CORE);
  Count = MmioRead32 (NEZHA_SPMI_CORE + 4) & 0x1fff;
  mDiag->ApidCount = Count;
  if (mDiag->SpmiVersion < 0x80000000u || Count == 0 || Count > NEZHA_SPMI_MAX_APIDS) { return NEZHA_NO_APID; }
  for (I = 0; I < Count; ++I) {
    Map = MmioRead32 (NEZHA_SPMI_MAP + 4 * I);
    if (Map == 0 || (Map & 0x1fff) != NEZHA_PON_PPID) { continue; }
    Owner = MmioRead32 (NEZHA_SPMI_OWNER + 4 * I) & 7;
    if (Found == NEZHA_NO_APID || Owner == 0) { Found = I; }
  }
  return Found;
}

STATIC BOOLEAN ReadPon (UINT32 Register, UINT32 *Value) {
  UINTN Channel = NEZHA_SPMI_OBSERVER + 0x20 * (UINTN)mPonApid;
  UINT32 Attempt, Status;
  *Value = 0;
  if (mPonApid == NEZHA_NO_APID) { return FALSE; }
  MemoryFence ();
  MmioWrite32 (Channel, (1u << 27) | ((Register & 0xff) << 4));  // EXT_READL, 1 byte
  MemoryFence ();
  for (Attempt = 0; Attempt < 1000; ++Attempt) {
    Status = MmioRead32 (Channel + 8);
    mDiag->LastStatus = Status;
    if (Status & 1) {
      if (Status & 0xe) { return FALSE; }
      *Value = MmioRead32 (Channel + 0x18) & 0xff;
      return TRUE;
    }
    MicroSecondDelay (1);
  }
  return FALSE;
}

STATIC BOOLEAN Sample (UINT32 *Raw) {
  UINT32 Pon = 0;
  *Raw = 0;
  if (mPonApid != NEZHA_NO_APID) {
    if (!ReadPon (NEZHA_PON_RT_STS, &Pon)) { ++mDiag->ReadErrors; return FALSE; }
    if (Pon & 0x80) { *Raw |= NezhaRawPower; }
    if (Pon & 0x40) { *Raw |= NezhaRawDown; }
  }
  if (mGpioOk && (MmioRead32 (NEZHA_VOLUP_GPIO + 4) & 1) == 0) { *Raw |= NezhaRawUp; }
  mDiag->LastRaw = *Raw;
  return TRUE;
}

STATIC VOID Push (UINT32 Event) {
  EFI_INPUT_KEY Key = {0, 0};
  if (Event == NezhaKeyFlush) { mHead = 0; mCount = 0; return; }
  if (Event == NezhaKeyNone) { return; }
  if (Event == NezhaKeyUp) { Key.ScanCode = SCAN_UP; }
  else if (Event == NezhaKeyDown) { Key.ScanCode = SCAN_DOWN; }
  else if (Event == NezhaKeyEscape) { Key.ScanCode = SCAN_ESC; }
  else if (Event == NezhaKeyEnter) { Key.UnicodeChar = L'\r'; }
  else { return; }
  if (mCount == QUEUE_SIZE) { ++mDiag->Dropped; return; }
  mQueue[(mHead + mCount) % QUEUE_SIZE] = Key; ++mCount; ++mDiag->Events;
  gBS->SignalEvent (mInput.WaitForKey);
}

STATIC VOID EFIAPI Poll (EFI_EVENT Event, VOID *Context) {
  EFI_TPL Tpl = gBS->RaiseTPL (TPL_NOTIFY);
  UINT32 Raw;
  UINT64 Now = GetTimeInNanoSecond (GetPerformanceCounter ()) / 1000000;
  if (!Sample (&Raw)) {
    if (++mFailures == 1) { DEBUG ((DEBUG_ERROR, "nezha keys: PON read failed, status=%x\n", mDiag->LastStatus)); }
    if (mFailures == 5) { gBS->SetTimer (mPollEvent, TimerPeriodic, 1000000); }
    Raw = MAX_UINT32;
  } else if (mFailures) {
    mFailures = 0; gBS->SetTimer (mPollEvent, TimerPeriodic, NEZHA_KEY_POLL_100NS);
  }
  Push (NezhaKeysUpdate (&mKeys, Raw, Now, mPonApid == NEZHA_NO_APID));
  gBS->RestoreTPL (Tpl);
}

STATIC EFI_STATUS EFIAPI Reset (EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, BOOLEAN ExtendedVerification) {
  EFI_TPL Tpl;
  if (This != &mInput) { return EFI_INVALID_PARAMETER; }
  Tpl = gBS->RaiseTPL (TPL_NOTIFY);
  mHead = 0; mCount = 0; ZeroMem (&mKeys, sizeof (mKeys));
  gBS->RestoreTPL (Tpl);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI ReadKey (EFI_SIMPLE_TEXT_INPUT_PROTOCOL *This, EFI_INPUT_KEY *Key) {
  EFI_TPL Tpl;
  if (This != &mInput || Key == NULL) { return EFI_INVALID_PARAMETER; }
  Tpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (!mCount) { gBS->RestoreTPL (Tpl); return EFI_NOT_READY; }
  *Key = mQueue[mHead]; mHead = (mHead + 1) % QUEUE_SIZE; --mCount;
  gBS->RestoreTPL (Tpl);
  return EFI_SUCCESS;
}

STATIC VOID EFIAPI Wait (EFI_EVENT Event, VOID *Context) {
  EFI_TPL Tpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (mCount) { gBS->SignalEvent (Event); }
  gBS->RestoreTPL (Tpl);
}
STATIC VOID EFIAPI Stop (EFI_EVENT Event, VOID *Context) {
  if (mPollEvent != NULL) { gBS->CloseEvent (mPollEvent); mPollEvent = NULL; }
}

EFI_STATUS EFIAPI NezhaKeysInitialize (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  EFI_HANDLE Handle = NULL;
  EFI_STATUS Status;
  UINT32 Raw, Value = 0;
  ZeroMem (mDiag, sizeof (*mDiag)); mDiag->Magic = NEZHA_INPUT_DIAG_MAGIC; mDiag->Version = 2;
  mPonApid = FindPonApid ();
  if (mPonApid != NEZHA_NO_APID && (!ReadPon (0x04, &Value) || (mDiag->PonType = Value, !ReadPon (0x05, &Value)))) {
    mPonApid = NEZHA_NO_APID;
  }
  mDiag->PonSubtype = Value; mDiag->PonApid = mPonApid;
  // GPIO 101 must be a plain GPIO input: FUNC (bits 2-5) 0 and OE (bit 9) clear.
  mDiag->GpioCtl = MmioRead32 (NEZHA_VOLUP_GPIO);
  mGpioOk = (mDiag->GpioCtl & 0x23c) == 0;
  mDiag->GpioOk = mGpioOk;
  DEBUG ((DEBUG_WARN, "nezha keys: SPMI %08x apids=%u PON APID=%u type=%x/%x gpio101 ctl=%x ok=%u\n",
          mDiag->SpmiVersion, mDiag->ApidCount, mPonApid, mDiag->PonType, mDiag->PonSubtype, mDiag->GpioCtl, mGpioOk));
  if (mPonApid == NEZHA_NO_APID && !mGpioOk) { return EFI_UNSUPPORTED; }
  Sample (&Raw);
  mInput.Reset = Reset; mInput.ReadKeyStroke = ReadKey;
  Status = gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_CALLBACK, Wait, NULL, &mInput.WaitForKey);
  if (EFI_ERROR (Status)) { return Status; }
  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_CALLBACK, Poll, NULL, &mPollEvent);
  if (EFI_ERROR (Status)) { goto Failure; }
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, Stop, NULL, &gEfiEventExitBootServicesGuid, &mExitEvent);
  if (EFI_ERROR (Status)) { goto Failure; }
  Status = gBS->SetTimer (mPollEvent, TimerPeriodic, NEZHA_KEY_POLL_100NS);
  if (EFI_ERROR (Status)) { goto Failure; }
  Status = gBS->InstallMultipleProtocolInterfaces (&Handle, &gEfiDevicePathProtocolGuid, &mPath, &gEfiSimpleTextInProtocolGuid, &mInput, NULL);
  if (EFI_ERROR (Status)) { goto Failure; }
  ((NEZHA_BOOT_INFO *)(UINTN)NEZHA_LOG_BASE)->Stage = NezhaStageKeys;
  NezhaDisplayMark (NezhaStageKeys);
  return EFI_SUCCESS;
Failure:
  if (mExitEvent != NULL) { gBS->CloseEvent (mExitEvent); mExitEvent = NULL; }
  if (mPollEvent != NULL) { gBS->CloseEvent (mPollEvent); mPollEvent = NULL; }
  gBS->CloseEvent (mInput.WaitForKey); mInput.WaitForKey = NULL;
  return Status;
}
