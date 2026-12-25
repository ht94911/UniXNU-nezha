// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal source BDS for the nezha bring-up stage. Physical media absent.
#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Guid/Fdt.h>
#include <Guid/FdtHob.h>
#include <Protocol/Bds.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextOut.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>
#include <NezhaPlatform.h>
#include <NezhaDisplay.h>
#include <NezhaInput.h>
#include "NezhaBootOption.h"
STATIC EFI_HANDLE mImageHandle;

STATIC VOID EFIAPI EmptyNotify (EFI_EVENT Event, VOID *Context) { }

// nezha has no ConSplitter, so gST->ConOut stays NULL until BdsEntry selects the
// graphics console. Drivers dispatched before BDS (DarwinBoot prints from its
// entry point) would hit UefiLib's Console != NULL assertion; give them a sink.
STATIC EFI_SIMPLE_TEXT_OUTPUT_MODE mSinkMode = { 1, 0, EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK, 0, 0, FALSE };
STATIC EFI_STATUS EFIAPI SinkReset (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, BOOLEAN Extended) { return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI SinkString (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, CHAR16 *String) { return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI SinkQueryMode (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Mode, UINTN *Columns, UINTN *Rows) {
  if (Mode != 0) { return EFI_UNSUPPORTED; }
  *Columns = 80; *Rows = 25;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI SinkSetMode (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Mode) { return Mode == 0 ? EFI_SUCCESS : EFI_UNSUPPORTED; }
STATIC EFI_STATUS EFIAPI SinkSetAttribute (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Attribute) { return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI SinkClear (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This) { return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI SinkSetCursor (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, UINTN Column, UINTN Row) { return EFI_SUCCESS; }
STATIC EFI_STATUS EFIAPI SinkEnableCursor (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This, BOOLEAN Visible) { return EFI_SUCCESS; }
STATIC EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL mSinkOut = {
  SinkReset, SinkString, SinkString, SinkQueryMode, SinkSetMode,
  SinkSetAttribute, SinkClear, SinkSetCursor, SinkEnableCursor, &mSinkMode
};


STATIC VOID ConnectFirmwareHandles (VOID) {
  EFI_HANDLE *Handles;
  UINTN Count, Index, Pass;
  // Three bounded passes allow graphics driver binding and console children.
  // The FDF contains no physical storage or USB drivers.
  for (Pass = 0; Pass < 3; ++Pass) {
    if (!EFI_ERROR (gBS->LocateHandleBuffer (AllHandles, NULL, NULL, &Count, &Handles))) {
      for (Index = 0; Index < Count; ++Index) {
        gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
      }
      FreePool (Handles);
    }
  }
}

STATIC EFI_STATUS SetConsole (EFI_GUID *Protocol, EFI_HANDLE *Handle, VOID **Interface) {
  EFI_HANDLE *Handles;
  UINTN Count;
  EFI_STATUS Status = gBS->LocateHandleBuffer (ByProtocol, Protocol, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) { return Status; }
  if (Count == 0) { FreePool (Handles); return EFI_NOT_FOUND; }
  *Handle = Handles[0];
  Status = gBS->HandleProtocol (*Handle, Protocol, Interface);
  FreePool (Handles);
  return Status;
}

STATIC VOID DrawMenu (UINTN Selected) {
  gST->ConOut->SetAttribute (gST->ConOut, EFI_LIGHTGRAY | EFI_BACKGROUND_BLACK);
  gST->ConOut->ClearScreen (gST->ConOut);
  Print (L"Xiaomi 17 Ultra (nezha) UEFI bring-up\r\n\r\n");
  Print (L"%s Firmware information\r\n", Selected == 0 ? L">" : L" ");
  Print (L"%s Reboot to Android\r\n\r\n", Selected == 1 ? L">" : L" ");
  Print (L"Volume + / - : move    Tap Power : select\r\n");
  Print (L"Hold Power 0.7s : back\r\n");
}

STATIC VOID EFIAPI BdsEntry (EFI_BDS_ARCH_PROTOCOL *This) {
  EFI_EVENT Event;
  EFI_HOB_GUID_TYPE *Hob;
  EFI_STATUS OutputStatus, InputStatus;
  EFI_INPUT_KEY Key;
  UINTN Selected = 0, Index;
  volatile NEZHA_BOOT_INFO *Info = (VOID *)(UINTN)NEZHA_LOG_BASE;
  Info->Stage = NezhaStageBds;
  NezhaDisplayMark (NezhaStageBds);
  DEBUG ((DEBUG_WARN, "nezha BDS entered\n"));
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  Hob = GetFirstGuidHob (&gFdtHobGuid);
  if (Hob != NULL && GET_GUID_HOB_DATA_SIZE (Hob) == sizeof (UINT64)) {
    UINT64 Address;
    CopyMem (&Address, GET_GUID_HOB_DATA (Hob), sizeof (Address));
    if (Address == NEZHA_FDT_BASE) {
      gBS->InstallConfigurationTable (&gFdtTableGuid, (VOID *)(UINTN)Address);
    }
  }
  if (!EFI_ERROR (gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, EmptyNotify, NULL,
                                     &gEfiEndOfDxeEventGroupGuid, &Event))) {
    gBS->SignalEvent (Event);
    gBS->CloseEvent (Event);
  }
  ConnectFirmwareHandles ();
  OutputStatus = SetConsole (&gEfiSimpleTextOutProtocolGuid, &gST->ConsoleOutHandle, (VOID **)&gST->ConOut);
  InputStatus = SetConsole (&gEfiSimpleTextInProtocolGuid, &gST->ConsoleInHandle, (VOID **)&gST->ConIn);
  if (!EFI_ERROR (OutputStatus)) {
    gST->StandardErrorHandle = gST->ConsoleOutHandle;
    gST->StdErr = gST->ConOut;
  }
  gST->Hdr.CRC32 = 0;
  gBS->CalculateCrc32 (gST, gST->Hdr.HeaderSize, &gST->Hdr.CRC32);
  DEBUG ((DEBUG_WARN, "nezha BDS console: output=%r input=%r\n", OutputStatus, InputStatus));
  if (EFI_ERROR (OutputStatus) || EFI_ERROR (InputStatus)) {
    if (!EFI_ERROR (OutputStatus)) {
      NEZHA_INPUT_DIAG *Diag = (VOID *)(UINTN)NEZHA_INPUT_DIAG_ADDRESS;
      Print (L"Console driver missing: output=%r input=%r\r\n", OutputStatus, InputStatus);
      if (Diag->Magic == NEZHA_INPUT_DIAG_MAGIC) { Print (L"SPMI %08x, PON APID %u, gpio101 ctl %08x, status=%08x\r\n", Diag->SpmiVersion, Diag->PonApid, Diag->GpioCtl, Diag->LastStatus); }
    }
    // No way to choose: start UniXNU anyway (its timeout picks the default entry),
    // then return to Android.
    NezhaBootUniXnu (mImageHandle);
    gBS->Stall (20000000);
    gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
    for (;;) { gBS->Stall (100000); }
  }
  OutputStatus = NezhaBootUniXnu (mImageHandle);
  DrawMenu (Selected);
  Print (L"UniXNU returned: %r. Recovery menu ready.\r\n", OutputStatus);
  for (;;) {
    if (EFI_ERROR (gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Index)) ||
        EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) { continue; }
    if (Key.ScanCode == SCAN_UP || Key.ScanCode == SCAN_DOWN) {
      Selected ^= 1;
      DrawMenu (Selected);
    } else if (Key.ScanCode == SCAN_ESC) {
      Selected = 0; DrawMenu (Selected);
    } else if (Key.UnicodeChar == L'\r') {
      if (Selected == 1) {
        Print (L"Rebooting...\r\n");
        gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
        Print (L"PSCI reset returned; use physical recovery.\r\n");
      } else {
        DrawMenu (Selected);
        Print (L"\r\nSM8850; FD=0x%Lx; bounded RAM heap=%u MiB\r\n", (UINT64)NEZHA_FD_BASE, NEZHA_HEAP_SIZE >> 20);
        Print (L"Entry EL%Lu; FDT=%Lu bytes; RAM payload=%Lu bytes\r\n", Info->EntryEl, Info->FdtSize, Info->InitrdSize);
        Print (L"Variables are emulated in RAM.\r\n");
        {
          NEZHA_FRAMEBUFFER *F = &NezhaDisplayState ()->Framebuffer;
          NEZHA_INPUT_DIAG *Diag = (VOID *)(UINTN)NEZHA_INPUT_DIAG_ADDRESS;
          Print (L"Display: %ux%u, base=%Lx, stride=%u\r\n", F->Width, F->Height, F->Base, F->Stride);
          Print (L"SPMI %08x, PON APID %u, gpio101 ok=%u, key errors=%u\r\n", Diag->SpmiVersion, Diag->PonApid, Diag->GpioOk, Diag->ReadErrors);
        }
      }
    }
  }
}

STATIC EFI_BDS_ARCH_PROTOCOL mBds = { BdsEntry };

EFI_STATUS EFIAPI NezhaBdsInitialize (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  EFI_HANDLE Handle = NULL;
  mImageHandle = ImageHandle;
  ((volatile NEZHA_BOOT_INFO *)(UINTN)NEZHA_LOG_BASE)->Stage = NezhaStageDxe;
  NezhaDisplayMark (NezhaStageDxe);
  DEBUG ((DEBUG_WARN, "nezha DXE: BDS protocol installed\n"));
  if (gST->ConOut == NULL) {
    gST->ConOut = &mSinkOut;
    gST->Hdr.CRC32 = 0;
    gBS->CalculateCrc32 (gST, gST->Hdr.HeaderSize, &gST->Hdr.CRC32);
  }
  return gBS->InstallMultipleProtocolInterfaces (&Handle, &gEfiBdsArchProtocolGuid, &mBds, NULL);
}
