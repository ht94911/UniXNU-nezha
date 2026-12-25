// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only SM8850 firmware UFS adoption. Derived from ShengUfs RootQueue.h,
// RootCommands.h, TransferPoll.h and nezha pinned-file-root.patch (pandora).
// No physical disk is published. Every payload read passes the extent map and
// a SHA-256 chunk check. The firmware queue/link are restored before XNU entry.
#include <Uefi.h>
#include <NezhaPinnedBoot.h>
#include <Guid/EventGroup.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include "PinnedPolicy.h"
#include "PinnedSha256.h"
// Private generated header: identities, extents and hashes never enter Git.
#include "PinnedConfig.h"
#include "PinnedUsbBringup.h"

STATIC CONST PINNED_PROFILE *mProfile;
#define PINNED_PAYLOAD_BYTES (mProfile->Bytes)
#define mPayloadExtents (mProfile->Extents)
#define mChunkHashes (mProfile->ChunkHashes)

#define HC 0x01d84000U
#define SMMU 0x15000000U
#define FATAL_STATUS 0x71880U
#define UCD 4096U
#define RESPONSE 512U
#define PRDT 1024U
#define DATA 8192U
#define CHUNK 131072U
#define DMA_BYTES (DATA + CHUNK)

STATIC UINT8 *mDma, *mChunk;
STATIC EFI_PHYSICAL_ADDRESS mDmaAddress;
STATIC UINT64 mCachedChunk = MAX_UINT64;
STATIC BOOLEAN mReady, mPoisoned, mOwnQueue, mLinkExited;
STATIC UINT32 mSavedListLow, mSavedListHigh, mSavedRun, mSavedInterrupts, mSavedAhit;
STATIC EFI_BLOCK_IO_MEDIA mMedia;
STATIC EFI_EVENT mExitEvent;
STATIC EFI_HANDLE mPayloadHandle;
STATIC BOOLEAN mAttempted;
STATIC EFI_STATUS mSelectionStatus = EFI_NOT_READY;
#if defined(PINNED_REGISTRY_TEST_ONLY) && !defined(PINNED_HOST_TEST)
STATIC volatile BOOLEAN mHostFixtureOnly = TRUE;
#endif

STATIC UINT32 HcRead (UINTN Offset) { return MmioRead32 (HC + Offset); }
STATIC VOID HcWrite (UINTN Offset, UINT32 Value) {
  MemoryFence (); MmioWrite32 (HC + Offset, Value); MemoryFence ();
}
STATIC UINT32 Le32 (CONST UINT8 *P) { return ReadUnaligned32 ((CONST UINT32 *)P); }
STATIC UINT64 Le64 (CONST UINT8 *P) { return ReadUnaligned64 ((CONST UINT64 *)P); }
STATIC UINT32 Be32 (CONST UINT8 *P) {
  return ((UINT32)P[0] << 24) | ((UINT32)P[1] << 16) | ((UINT32)P[2] << 8) | P[3];
}
STATIC VOID PutBe32 (UINT8 *P, UINT32 V) {
  P[0] = (UINT8)(V >> 24); P[1] = (UINT8)(V >> 16); P[2] = (UINT8)(V >> 8); P[3] = (UINT8)V;
}
STATIC BOOLEAN WaitRegister (UINTN Offset, UINT32 Mask, UINT32 Value) {
  UINTN I;
  for (I = 0; I < 10000; ++I) {
    if ((HcRead (Offset) & Mask) == Value) return TRUE;
    MicroSecondDelay (10);
  }
  return FALSE;
}
STATIC EFI_STATUS Fail (CONST CHAR8 *Reason, EFI_STATUS Status) {
  DEBUG ((DEBUG_ERROR, "PINBOOT: %a %r HCS=%x IS=%x DB=%x\n", Reason, Status, HcRead (0x30), HcRead (0x20), HcRead (0x58)));
  return Status;
}
STATIC BOOLEAN FirmwareDmaPassThrough (VOID) {
  UINT32 Id0 = MmioRead32 (SMMU + 0x20), Id1 = MmioRead32 (SMMU + 0x24);
  UINTN Groups = Id0 & 255, Banks = Id1 & 255, Pages = 1U << (((Id1 >> 28) & 7) + 1);
  UINTN I, Matches = 0;
  BOOLEAN Pass = FALSE;
  if ((Id1 >> 31) || !Groups || Groups > 128 || !Banks || Pages > 128 || (Pages + Banks) * 4096 > 0x100000) return FALSE;
  for (I = 0; I < Groups; ++I) {
    UINT32 Smr = MmioRead32 (SMMU + 0x800 + 4 * I), Mask = (Smr >> 16) & 0x7fff;
    UINT32 S2cr, Type, Bank;
    if (!(Smr & 0x80000000U) || ((Smr ^ 0x60U) & 0x7fff & ~Mask)) continue;
    ++Matches;
    S2cr = MmioRead32 (SMMU + 0xc00 + 4 * I); Type = (S2cr >> 16) & 3; Bank = S2cr & 255;
    Pass = Type == 1 || (Type == 0 && Bank < Banks && !(MmioRead32 (SMMU + (Pages + Bank) * 4096) & 1));
    DEBUG ((DEBUG_ERROR, "PINBOOT: firmware SMMU slot=%u SMR=%x S2CR=%x pass=%u\n", (UINT32)I, Smr, S2cr, Pass));
  }
  // Deliberately no SMMU/clock/PHY writes or fallback takeover.
  return Matches == 1 && Pass;
}
STATIC EFI_STATUS Uic (UINT32 Command, UINT32 EventBit) {
  if (!(HcRead (0x30) & 8) || HcRead (0x58)) return EFI_NOT_READY;
  HcWrite (0x20, (1U << 10) | EventBit);
  HcWrite (0x94, 0); HcWrite (0x98, 0); HcWrite (0x9c, 0);
  HcWrite (0x90, Command);
  if (!WaitRegister (0x20, 1U << 10, 1U << 10)) return EFI_TIMEOUT;
  if (HcRead (0x98) & 255) return EFI_DEVICE_ERROR;
  HcWrite (0x20, 1U << 10);
  if (!WaitRegister (0x20, EventBit, EventBit)) return EFI_TIMEOUT;
  HcWrite (0x20, EventBit);
  return EFI_SUCCESS;
}
STATIC EFI_STATUS Submit (UINT32 Bytes) {
  UINT32 *Trd = (UINT32 *)mDma, *Prd;
  UINT64 UcdAddress = mDmaAddress + UCD;
  UINTN I;
  if (mPoisoned || Bytes > CHUNK || (Bytes & 3) || HcRead (0x58) || (HcRead (0x20) & FATAL_STATUS)) {
    mPoisoned = TRUE; return EFI_DEVICE_ERROR;
  }
  ZeroMem (Trd, 32);
  // Direction is only device -> host, or no-data. No data-out encoding exists.
  Trd[0] = 0x10000000U | (Bytes ? (2U << 25) : 0);
  Trd[2] = 15; Trd[4] = (UINT32)UcdAddress; Trd[5] = (UINT32)(UcdAddress >> 32);
  Trd[6] = (512U >> 2) | ((RESPONSE >> 2) << 16);
  Trd[7] = (Bytes ? 1U : 0U) | ((PRDT >> 2) << 16);
  if (Bytes) {
    UINT64 Address = mDmaAddress + DATA;
    Prd = (UINT32 *)(mDma + UCD + PRDT);
    Prd[0] = (UINT32)Address; Prd[1] = (UINT32)(Address >> 32); Prd[2] = 0; Prd[3] = Bytes - 1;
  }
  WriteBackInvalidateDataCacheRange (mDma, DATA + Bytes);
  HcWrite (0x20, 1); HcWrite (0x58, 1);
  for (I = 0; I < 500000; ++I) {
    UINT32 Db = HcRead (0x58), Is = HcRead (0x20), Ocs;
    if (Is & FATAL_STATUS) break;
    if (!(Db & 1)) {
      InvalidateDataCacheRange (mDma, 64);
      Ocs = Trd[2] & 255;
      if (Ocs != 15) {
        InvalidateDataCacheRange (mDma, DATA + Bytes);
        return Ocs == 0 ? EFI_SUCCESS : EFI_DEVICE_ERROR;
      }
    }
    MicroSecondDelay (2);
  }
  // Retain the DMA allocation until cold reset. Never retry an uncertain DMA.
  mPoisoned = TRUE;
  return EFI_TIMEOUT;
}
STATIC BOOLEAN ClearCommand (VOID) {
  if (mPoisoned || HcRead (0x58) || (HcRead (0x20) & FATAL_STATUS)) { mPoisoned = TRUE; return FALSE; }
  ZeroMem (mDma + UCD, PRDT + 16);
  return TRUE;
}
STATIC EFI_STATUS ResponseHeader (UINT8 Type, UINT8 Lun, UINT8 Tag) {
  CONST UINT8 *R = mDma + UCD + RESPONSE;
  if (R[0] != Type || R[2] != Lun || R[3] != Tag || R[8] || (((UINT32)R[10] << 8) | R[11]) > 480) {
    mPoisoned = TRUE; return EFI_PROTOCOL_ERROR;
  }
  return EFI_SUCCESS;
}
STATIC EFI_STATUS Scsi (UINT8 Lun, CONST UINT8 *Cdb, UINT32 Bytes) {
  UINT8 *C = mDma + UCD;
  CONST UINT8 *R = C + RESPONSE;
  EFI_STATUS Status;
  if (!PinnedScsiAllowed (Lun, Cdb, Bytes)) return EFI_ACCESS_DENIED;
  if (!ClearCommand ()) return EFI_DEVICE_ERROR;
  C[0] = 1; C[1] = Bytes ? 0x40 : 0; C[2] = Lun;
  PutBe32 (C + 12, Bytes); CopyMem (C + 16, Cdb, 16);
  Status = Submit (Bytes);
  if (EFI_ERROR (Status)) return Status;
  Status = ResponseHeader (0x21, Lun, 0);
  if (EFI_ERROR (Status)) return Status;
  if (R[6] || R[7]) return EFI_NOT_READY;
  if ((R[1] & 0x60) || Be32 (R + 12)) { mPoisoned = TRUE; return EFI_PROTOCOL_ERROR; }
  return EFI_SUCCESS;
}
STATIC EFI_STATUS ReadRaw (UINT64 Lba, UINT32 Blocks, VOID *Output) {
  UINT8 Cdb[16] = {0x28};
  EFI_STATUS Status;
  if (!Output || !Blocks || Blocks > CHUNK / 4096 || Lba > MAX_UINT32 - (Blocks - 1)) return EFI_INVALID_PARAMETER;
  PutBe32 (Cdb + 2, (UINT32)Lba); Cdb[7] = (UINT8)(Blocks >> 8); Cdb[8] = (UINT8)Blocks;
  Status = Scsi (0, Cdb, Blocks * 4096);
  if (!EFI_ERROR (Status)) CopyMem (Output, mDma + DATA, Blocks * 4096);
  return Status;
}
STATIC EFI_STATUS RestoreController (VOID) {
  EFI_STATUS Status = EFI_SUCCESS;
  if (!mOwnQueue) return EFI_SUCCESS;
  if (mPoisoned || HcRead (0x58) || HcRead (0x78)) return EFI_DEVICE_ERROR;
  if (mLinkExited) {
    Status = Uic (0x17, 1U << 6); // DME_HIBERNATE_ENTER: XNU's existing path exits it.
    if (EFI_ERROR (Status)) return Status;
    mLinkExited = FALSE;
  }
  HcWrite (0x60, 0);
  if (!WaitRegister (0x60, 1, 0)) return EFI_TIMEOUT;
  HcWrite (0x50, mSavedListLow); HcWrite (0x54, mSavedListHigh);
  HcWrite (0x18, mSavedAhit); HcWrite (0x24, mSavedInterrupts); HcWrite (0x60, mSavedRun);
  if (HcRead (0x50) != mSavedListLow || HcRead (0x54) != mSavedListHigh ||
      (HcRead (0x60) & 1) != (mSavedRun & 1)) return EFI_DEVICE_ERROR;
  mOwnQueue = FALSE; mReady = FALSE;
  DEBUG ((DEBUG_ERROR, "PINBOOT: queue restored and link hibernated; disk writes=0\n"));
  return Status;
}
STATIC VOID EFIAPI OnExit (EFI_EVENT Event, VOID *Context) {
  EFI_STATUS Status;
  (VOID)Event; (VOID)Context;
  mMedia.MediaPresent = FALSE;
  Status = RestoreController ();
  if (EFI_ERROR (Status)) {
    // A callback cannot veto ExitBootServices. Park rather than enter XNU
    // with uncertain DMA ownership. No automatic or remote reset.
    CpuDeadLoop ();
  }
}
STATIC EFI_STATUS StartController (VOID) {
  UINT8 *C, *R;
  UINT8 Cdb[16] = {0};
  UINT32 Power;
  UINTN I;
  EFI_STATUS Status;
  if (!(HcRead (0x34) & 1) || (HcRead (0x30) & 15) != 15 || HcRead (0x58) || HcRead (0x78) ||
      (HcRead (0x20) & FATAL_STATUS) || ((HcRead (0) & (1U << 30)) && (HcRead (0x300) & 1))) return EFI_NOT_READY;
  if (!FirmwareDmaPassThrough ()) return EFI_UNSUPPORTED;
  mDmaAddress = MAX_UINT32;
  Status = gBS->AllocatePages (AllocateMaxAddress, EfiBootServicesData, EFI_SIZE_TO_PAGES (DMA_BYTES), &mDmaAddress);
  if (EFI_ERROR (Status)) return Status;
  mDma = (VOID *)(UINTN)mDmaAddress;
  mChunk = AllocatePages (EFI_SIZE_TO_PAGES (CHUNK));
  if (!mChunk) return EFI_OUT_OF_RESOURCES;
  ZeroMem (mDma, DMA_BYTES); WriteBackInvalidateDataCacheRange (mDma, DMA_BYTES);
  mSavedListLow = HcRead (0x50); mSavedListHigh = HcRead (0x54); mSavedRun = HcRead (0x60);
  mSavedInterrupts = HcRead (0x24); mSavedAhit = HcRead (0x18);
  mOwnQueue = TRUE;
  HcWrite (0x24, 0); HcWrite (0x18, 0); HcWrite (0x60, 0);
  if (!WaitRegister (0x60, 1, 0)) return EFI_TIMEOUT;
  HcWrite (0x50, (UINT32)mDmaAddress); HcWrite (0x54, (UINT32)(mDmaAddress >> 32));
  HcWrite (0x20, HcRead (0x20)); HcWrite (0x60, 1);
  if (!WaitRegister (0x60, 1, 1) || !WaitRegister (0x30, 3, 3)) return EFI_TIMEOUT;
  Status = Uic (0x18, 1U << 5);
  if (EFI_ERROR (Status)) return Fail ("hibernate exit", Status);
  mLinkExited = TRUE;
  C = mDma + UCD; R = C + RESPONSE;
  if (!ClearCommand ()) return EFI_DEVICE_ERROR;
  C[3] = 1; Status = Submit (0); // NOP OUT
  if (EFI_ERROR (Status)) return Status;
  Status = ResponseHeader (0x20, 0, 1);
  if (EFI_ERROR (Status) || R[6] || R[7] || R[10] || R[11]) return EFI_PROTOCOL_ERROR;
  if (!ClearCommand ()) return EFI_DEVICE_ERROR;
  C[0] = 0x16; C[3] = 1; C[5] = 1; C[12] = 3; C[13] = 2; // QUERY READ ATTRIBUTE only
  Status = Submit (0);
  if (EFI_ERROR (Status)) return Status;
  Status = ResponseHeader (0x36, 0, 1);
  if (EFI_ERROR (Status) || R[6] || R[7] || R[10] || R[11] || R[12] != 3 || R[13] != 2 || R[14] || R[15]) return EFI_PROTOCOL_ERROR;
  Power = Be32 (R + 20);
  if ((Power & 255) != 0x11) {
    Cdb[0] = 0x1b; Cdb[4] = 0x10;
    Status = Scsi (0xd0, Cdb, 0);
    if (EFI_ERROR (Status)) return Fail ("device ACTIVE", Status);
    MicroSecondDelay (50000);
  }
  ZeroMem (Cdb, sizeof (Cdb));
  for (I = 0; I < 20; ++I) {
    Status = Scsi (0, Cdb, 0);
    if (!EFI_ERROR (Status)) { mReady = TRUE; return EFI_SUCCESS; }
    if (mPoisoned) return Status;
    MicroSecondDelay (10000);
  }
  return EFI_NOT_READY;
}
STATIC EFI_STATUS CheckGpt (VOID) {
  UINT8 Header[4096], *Entries;
  UINT32 HeaderBytes, SavedCrc, Crc, Count, EntryBytes;
  UINT64 EntriesLba;
  UINTN I;
  EFI_STATUS Status;
  BOOLEAN Found = FALSE;
  Status = ReadRaw (1, 1, Header);
  if (EFI_ERROR (Status)) return Status;
  HeaderBytes = Le32 (Header + 12); SavedCrc = Le32 (Header + 16);
  if (CompareMem (Header, "EFI PART", 8) || HeaderBytes < 92 || HeaderBytes > 4096 ||
      Le64 (Header + 24) != 1 || CompareMem (Header + 56, mExpectedDiskGuid, 16)) return EFI_COMPROMISED_DATA;
  ZeroMem (Header + 16, 4);
  Status = gBS->CalculateCrc32 (Header, HeaderBytes, &Crc);
  if (EFI_ERROR (Status) || Crc != SavedCrc) return EFI_CRC_ERROR;
  EntriesLba = Le64 (Header + 72); Count = Le32 (Header + 80); EntryBytes = Le32 (Header + 84);
  if (EntriesLba != 2 || !Count || Count > 128 || EntryBytes != 128) return EFI_UNSUPPORTED;
  Entries = AllocatePool (16384);
  if (!Entries) return EFI_OUT_OF_RESOURCES;
  Status = ReadRaw (EntriesLba, (Count * 128 + 4095) / 4096, Entries);
  if (!EFI_ERROR (Status)) Status = gBS->CalculateCrc32 (Entries, Count * 128, &Crc);
  if (!EFI_ERROR (Status) && Crc != Le32 (Header + 88)) Status = EFI_CRC_ERROR;
  if (!EFI_ERROR (Status)) for (I = 0; I < Count; ++I) {
    CONST UINT8 *E = Entries + I * 128;
    if (CompareMem (E + 16, mExpectedUserdataGuid, 16)) continue;
    if (Found || Le64 (E + 32) != PINNED_PARTITION_FIRST || Le64 (E + 40) != PINNED_PARTITION_FIRST + PINNED_PARTITION_BLOCKS - 1 ||
        CompareMem (E + 56, L"userdata", sizeof (L"userdata"))) { Status = EFI_COMPROMISED_DATA; break; }
    Found = TRUE;
  }
  FreePool (Entries);
  return EFI_ERROR (Status) ? Status : Found ? EFI_SUCCESS : EFI_NOT_FOUND;
}
STATIC EFI_STATUS LoadChunk (UINT64 Index) {
  UINT64 FileBlock = Index * (CHUNK / 4096), End = PINNED_PAYLOAD_BYTES / 4096;
  UINT32 Left, Done = 0;
  UINT8 Digest[32];
  struct sha256 Hash;
  if (!mReady || Index >= mProfile->ChunkCount || FileBlock >= End) return EFI_INVALID_PARAMETER;
  Left = (UINT32)MIN ((UINT64)(CHUNK / 4096), End - FileBlock);
  while (Left) {
    UINT64 PartBlock;
    UINT32 Take;
    EFI_STATUS Status;
    if (!PinnedTranslate (mPayloadExtents, mProfile->ExtentCount, End, FileBlock, Left, &PartBlock, &Take)) return EFI_ACCESS_DENIED;
    Status = ReadRaw (PINNED_PARTITION_FIRST + PartBlock, Take, mChunk + Done * 4096);
    if (EFI_ERROR (Status)) return Status;
    FileBlock += Take; Left -= Take; Done += Take;
  }
  sha256_init (&Hash); sha256_update (&Hash, mChunk, Done * 4096); sha256_final (&Hash, Digest);
  if (CompareMem (Digest, mChunkHashes[Index], sizeof (Digest))) {
    mCachedChunk = MAX_UINT64; return Fail ("payload chunk SHA-256", EFI_CRC_ERROR);
  }
  mCachedChunk = Index;
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI BlockRead (EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN Bytes, VOID *Buffer) {
  UINT64 Offset;
  UINT8 *Out = Buffer;
  (VOID)This;
  if (MediaId != mMedia.MediaId) return EFI_MEDIA_CHANGED;
  if (!Bytes) return EFI_SUCCESS;
  if (!Buffer || !mReady || !mMedia.MediaPresent) return EFI_NOT_READY;
  if ((Bytes & 511) || Lba > mMedia.LastBlock || Bytes / 512 > mMedia.LastBlock + 1 - Lba) return EFI_INVALID_PARAMETER;
  Offset = Lba * 512;
  while (Bytes) {
    UINT64 Index = Offset / CHUNK;
    UINTN InChunk = (UINTN)(Offset % CHUNK), Take = MIN (Bytes, CHUNK - InChunk);
    EFI_STATUS Status;
    if (mCachedChunk != Index) {
      Status = LoadChunk (Index);
      if (EFI_ERROR (Status)) return Status;
    }
    CopyMem (Out, mChunk + InChunk, Take);
    Offset += Take; Out += Take; Bytes -= Take;
  }
  return EFI_SUCCESS;
}
STATIC EFI_STATUS EFIAPI BlockWrite (EFI_BLOCK_IO_PROTOCOL *T, UINT32 M, EFI_LBA L, UINTN N, VOID *B) {
  (VOID)T; (VOID)M; (VOID)L; (VOID)N; (VOID)B; return EFI_WRITE_PROTECTED;
}
STATIC EFI_STATUS EFIAPI BlockReset (EFI_BLOCK_IO_PROTOCOL *T, BOOLEAN E) { (VOID)T; (VOID)E; return mReady ? EFI_SUCCESS : EFI_NOT_READY; }
STATIC EFI_STATUS EFIAPI BlockFlush (EFI_BLOCK_IO_PROTOCOL *T) { (VOID)T; return EFI_SUCCESS; }
STATIC EFI_BLOCK_IO_PROTOCOL mBlockIo = { EFI_BLOCK_IO_PROTOCOL_REVISION, &mMedia, BlockReset, BlockRead, BlockWrite, BlockFlush };
#pragma pack(1)
STATIC struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} mPath = {
  {{HARDWARE_DEVICE_PATH, HW_VENDOR_DP, {sizeof (VENDOR_DEVICE_PATH), 0}},
   {0xccf82f9b, 0x9c86, 0x42cf, {0xa7,0x6d,0x20,0x17,0x00,0x00,0x00,0x01}}},
  {END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, {4, 0}}
};
#pragma pack()
STATIC EFI_STATUS EFIAPI SelectPayload (NEZHA_PINNED_BOOT_PROTOCOL *This, UINT32 Environment, EFI_HANDLE *Volume) {
  EFI_STATUS Status;
  UINTN Index;
  CONST PINNED_PROFILE *Profile = NULL;
  if (!This || This->Revision != NEZHA_PINNED_BOOT_REVISION || !Volume) return EFI_INVALID_PARAMETER;
  *Volume = NULL;
  for (Index = 0; Index < ARRAY_SIZE (mProfiles); ++Index)
    if (mProfiles[Index].Environment == Environment) Profile = &mProfiles[Index];
  if (!Profile) return EFI_NOT_FOUND;
  if (mAttempted) {
    if (mProfile != Profile) return EFI_ACCESS_DENIED;
    if (!EFI_ERROR (mSelectionStatus)) *Volume = mPayloadHandle;
    return mSelectionStatus;
  }
  mAttempted = TRUE;
  mProfile = Profile;
  mCachedChunk = MAX_UINT64;
  Status = StartController ();
  if (!EFI_ERROR (Status)) Status = CheckGpt ();
  if (!EFI_ERROR (Status)) Status = LoadChunk (0);
  if (EFI_ERROR (Status)) {
    EFI_STATUS Restore;
    Fail ("not publishing a disk", Status);
    Restore = RestoreController ();
    mSelectionStatus = Status;
    if (EFI_ERROR (Restore)) { CpuDeadLoop (); }
    return Status;
  }
  // Register the handoff before exposing any readable device.
  Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, OnExit, NULL, &gEfiEventExitBootServicesGuid, &mExitEvent);
  if (EFI_ERROR (Status)) {
    EFI_STATUS Restore = RestoreController ();
    mSelectionStatus = Status;
    if (EFI_ERROR (Restore)) { CpuDeadLoop (); }
    return Status;
  }
  mMedia.MediaId = Environment; mMedia.MediaPresent = TRUE; mMedia.ReadOnly = TRUE;
  mMedia.BlockSize = 512; mMedia.IoAlign = 1; mMedia.LastBlock = PINNED_PAYLOAD_BYTES / 512 - 1;
  Status = gBS->InstallMultipleProtocolInterfaces (&mPayloadHandle, &gEfiDevicePathProtocolGuid, &mPath,
                                                 &gEfiBlockIoProtocolGuid, &mBlockIo, NULL);
  if (EFI_ERROR (Status)) {
    if (EFI_ERROR (RestoreController ())) CpuDeadLoop ();
    mPayloadHandle = NULL;
  } else *Volume = mPayloadHandle;
  mSelectionStatus = Status;
  if (!EFI_ERROR (Status)) {
    NezhaColdUsbBringup ();
  }
  DEBUG ((DEBUG_ERROR, "PINBOOT: environment=%u bytes=%Lu readonly=1 %r\n", Environment, (UINT64)PINNED_PAYLOAD_BYTES, Status));
  return Status;
}

STATIC NEZHA_PINNED_BOOT_PROTOCOL mSelector = {NEZHA_PINNED_BOOT_REVISION, SelectPayload};
EFI_STATUS EFIAPI NezhaPinnedBootInitialize (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
  EFI_HANDLE Handle = NULL;
  (VOID)ImageHandle; (VOID)SystemTable;
#if defined(PINNED_REGISTRY_TEST_ONLY) && !defined(PINNED_HOST_TEST)
  // Synthetic geometry is for computer tests only, never real storage access.
  if (mHostFixtureOnly) return EFI_UNSUPPORTED;
#endif
  if (!PinnedRegistryValid (mProfiles, ARRAY_SIZE (mProfiles), PINNED_PARTITION_BLOCKS))
    return EFI_COMPROMISED_DATA;
  // Register only. No UFS read, queue takeover or payload publication before selection.
  return gBS->InstallMultipleProtocolInterfaces (&Handle, &gNezhaPinnedBootProtocolGuid, &mSelector, NULL);
}
