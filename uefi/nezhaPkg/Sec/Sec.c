/**
  nezha SEC, adapted from the cas SEC (itself from the pinned Silicium SEC framework).
  Copyright (c) 2011-2017, ARM Limited. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <PiPei.h>
#include <Guid/DxeMemoryProtectionSettings.h>
#include <Guid/FdtHob.h>
#include <Library/ArmLib.h>
#include <Library/ArmMmuLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/PcdLib.h>
#include <Library/PrePiLib.h>
#include <Library/PrePiHobListPointerLib.h>
#include <Library/SerialPortLib.h>
#include <NezhaPlatform.h>
#include <NezhaDisplay.h>
#include "Sec.h"

extern EFI_GUID gNezhaBootInfoGuid;

// UniXNURamDiskDxe reads the FDT address from this HOB (Mu-Silicium entry argument).
STATIC CONST EFI_GUID mUniXNUEntryArgHobGuid = {
  0xDAEE82E6, 0x8090, 0x4E72, { 0xBF, 0xB9, 0x78, 0xC1, 0x3C, 0xD4, 0xE3, 0x59 }
};

STATIC VOID Stop (EFI_STATUS Status) {
  volatile NEZHA_BOOT_INFO *Info = (VOID *)(UINTN)NEZHA_LOG_BASE;
  Info->Error = Status;
  NezhaDisplayFault ((NEZHA_U64)Status);
  DEBUG ((DEBUG_ERROR, "nezha SEC stopped: %r, stage=%u\n", Status, Info->Stage));
  CpuDeadLoop ();
}

// Point /chosen initrd at the payload embedded in the kernel Image (used in place).
// The ABL values describe the vendor ramdisk and are replaced.
STATIC BOOLEAN PublishPayload (VOID *Fdt, CONST NEZHA_BOOT_INFO *Info) {
  INT32 Chosen;
  UINT64 Value;
  CONST UINT8 *Fat = (VOID *)(UINTN)Info->OriginalInitrd;
  if (Info->InitrdSize == 0) {
    return TRUE;
  }
  if (Info->InitrdSize % 512 != 0 || Fat[510] != 0x55 || Fat[511] != 0xaa) {
    return FALSE;
  }
  Chosen = FdtPathOffset (Fdt, "/chosen");
  if (Chosen < 0) {
    Chosen = FdtAddSubnode (Fdt, 0, "chosen");
  }
  if (Chosen < 0) {
    return FALSE;
  }
  Value = CpuToFdt64 (Info->OriginalInitrd);
  if (FdtSetProp (Fdt, Chosen, "linux,initrd-start", &Value, sizeof (Value)) != 0) {
    return FALSE;
  }
  Value = CpuToFdt64 (Info->OriginalInitrd + Info->InitrdSize);
  return FdtSetProp (Fdt, Chosen, "linux,initrd-end", &Value, sizeof (Value)) == 0;
}

VOID SecEntry (UINTN FdtAddress, UINTN InfoAddress) {
  EFI_STATUS Status;
  EFI_HOB_HANDOFF_INFO_TABLE *HobList;
  NEZHA_BOOT_INFO *Info = (VOID *)(UINTN)NEZHA_LOG_BASE;
  DXE_MEMORY_PROTECTION_SETTINGS Protection;
  UINT64 Dtb;

  // The only supported entry is the nezha shim; reject stale handoffs.
  if (InfoAddress != NEZHA_LOG_BASE || FdtAddress != NEZHA_FDT_BASE ||
      Info->Magic != NEZHA_BOOT_MAGIC || Info->Version != NEZHA_BOOT_VERSION ||
      Info->Size != sizeof (*Info) || Info->Stage != NezhaStageFdtCopied ||
      Info->FdtCopy != NEZHA_FDT_BASE || Info->FdtSize < 40 || Info->FdtSize > NEZHA_FDT_SIZE / 2) {
    CpuDeadLoop ();
  }
  ArmWriteVBar ((UINTN)SecVectorTable);
  Info->Stage = NezhaStageSec;
  NezhaDisplayInitialize ();
  NezhaDisplayMark (NezhaStageSec);
  SerialPortInitialize ();
  DEBUG ((DEBUG_WARN, "nezha SEC: EL%Lu kernel=%Lx/%Lx FDT=%Lx/%Lu payload=%Lx/%Lu CNTFRQ=%Lu\n",
          Info->EntryEl, Info->KernelBase, Info->KernelSize, Info->OriginalFdt, Info->FdtSize,
          Info->OriginalInitrd, Info->InitrdSize, (UINT64)ArmReadCntFrq ()));
  if (FdtCheckHeader ((VOID *)FdtAddress) != 0 || FdtTotalSize ((VOID *)FdtAddress) != Info->FdtSize) {
    Stop (EFI_COMPROMISED_DATA);
  }
  // Grow the copy in place so properties can be added.
  if (FdtOpenInto ((VOID *)FdtAddress, (VOID *)FdtAddress, NEZHA_FDT_SIZE) != 0) {
    Stop (EFI_BUFFER_TOO_SMALL);
  }
  if (!PublishPayload ((VOID *)FdtAddress, Info)) {
    Stop (EFI_VOLUME_CORRUPTED);
  }
  // Preserve the command-mode display and all SMMU state from ABL.

  // D-cache is still off. Discard old destination lines before writing RAM that
  // will later become cached by MemoryPeim.
  InvalidateDataCacheRange ((VOID *)(UINTN)NEZHA_HEAP_BASE, NEZHA_HEAP_SIZE);

  HobList = HobConstructor ((VOID *)(UINTN)NEZHA_HEAP_BASE, NEZHA_HEAP_SIZE,
                           (VOID *)(UINTN)NEZHA_HEAP_BASE, (VOID *)(UINTN)(NEZHA_HEAP_BASE + NEZHA_HEAP_SIZE));
  PrePeiSetHobList (HobList);
  Status = MemoryPeim (NEZHA_HEAP_BASE, NEZHA_HEAP_SIZE);
  if (EFI_ERROR (Status)) { Stop (Status); }
  ProcessLibraryConstructorList ();
  Status = ArmSetMemoryAttributes (NEZHA_LOG_BASE, NEZHA_LOG_SIZE, EFI_MEMORY_XP, EFI_MEMORY_XP);
  if (EFI_ERROR (Status)) { Stop (Status); }
  Status = ArmSetMemoryAttributes (NEZHA_SPLASH_BASE, NEZHA_SPLASH_SIZE, EFI_MEMORY_XP, EFI_MEMORY_XP);
  if (EFI_ERROR (Status)) { Stop (Status); }
  Info->Stage = NezhaStageMmu;
  NezhaDisplayMark (NezhaStageMmu);
  BuildStackHob (NEZHA_STACK_BASE, NEZHA_STACK_SIZE);
  BuildCpuHob (ArmGetPhysicalAddressBits (), PcdGet8 (PcdPrePiCpuIoSize));
  SetBootMode (BOOT_WITH_DEFAULT_SETTINGS);
  BuildFvHob (PcdGet64 (PcdFvBaseAddress), PcdGet32 (PcdFvSize));
  ZeroMem (&Protection, sizeof (Protection));
  Protection.StructVersion = DXE_MEMORY_PROTECTION_SETTINGS_CURRENT_VERSION;
  Protection.CpuStackGuard = TRUE;
  Protection.InstallMemoryAttributeProtocol = TRUE;
  Protection.ImageProtectionPolicy.Fields.ProtectImageFromUnknown = 1;
  Protection.ImageProtectionPolicy.Fields.ProtectImageFromFv = 1;
  Protection.ImageProtectionPolicy.Fields.RaiseErrorIfProtectionFails = 1;
  Protection.NxProtectionPolicy.Fields.EfiReservedMemoryType = 1;
  Protection.NxProtectionPolicy.Fields.EfiLoaderData = 1;
  Protection.NxProtectionPolicy.Fields.EfiBootServicesData = 1;
  Protection.NxProtectionPolicy.Fields.EfiRuntimeServicesData = 1;
  Protection.NxProtectionPolicy.Fields.EfiConventionalMemory = 1;
  Protection.NxProtectionPolicy.Fields.EfiUnusableMemory = 1;
  Protection.NxProtectionPolicy.Fields.EfiACPIReclaimMemory = 1;
  Protection.NxProtectionPolicy.Fields.EfiACPIMemoryNVS = 1;
  Protection.NxProtectionPolicy.Fields.EfiMemoryMappedIO = 1;
  Protection.NxProtectionPolicy.Fields.EfiMemoryMappedIOPortSpace = 1;
  if (BuildGuidDataHob (&gDxeMemoryProtectionSettingsGuid, &Protection, sizeof (Protection)) == NULL) {
    Stop (EFI_OUT_OF_RESOURCES);
  }
  Dtb = NEZHA_FDT_BASE;
  if (BuildGuidDataHob (&gFdtHobGuid, &Dtb, sizeof (Dtb)) == NULL ||
      BuildGuidDataHob (&gNezhaBootInfoGuid, Info, sizeof (*Info)) == NULL ||
      BuildGuidDataHob (&mUniXNUEntryArgHobGuid, &Dtb, sizeof (Dtb)) == NULL) {
    Stop (EFI_OUT_OF_RESOURCES);
  }
  Info->Stage = NezhaStageHobs;
  NezhaDisplayMark (NezhaStageHobs);
  DEBUG ((DEBUG_WARN, "nezha SEC: MMU/HOB ready; decompressing DXE FV\n"));
  Status = DecompressFirstFv ();
  if (EFI_ERROR (Status)) { Stop (Status); }
  Info->Stage = NezhaStageDecompressed;
  NezhaDisplayMark (NezhaStageDecompressed);
  DEBUG ((DEBUG_WARN, "nezha SEC: entering DXE core\n"));
  Status = LoadDxeCoreFromFv (NULL, 0);
  Stop (Status);
}
