// SPDX-License-Identifier: BSD-2-Clause-Patent
// Execute the actual driver command/read paths against a memory-only UFS port.
// Private PinnedConfig.h and the corresponding local payload/GPT are required.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#undef NULL
#include "NezhaPinnedBootDxe.c"

static UINT32 registers[0x400 / 4];
static unsigned mode, commands, mediaWrites;
static UINT8 *payload, *gpt;
EFI_BOOT_SERVICES services;
EFI_BOOT_SERVICES *gBS = &services;
EFI_RUNTIME_SERVICES *gRT;

VOID *EFIAPI CopyMem(VOID *d, CONST VOID *s, UINTN n) { return memcpy(d, s, n); }
VOID *EFIAPI ZeroMem(VOID *d, UINTN n) { return memset(d, 0, n); }
INTN EFIAPI CompareMem(CONST VOID *a, CONST VOID *b, UINTN n) { return memcmp(a, b, n); }
UINT32 EFIAPI ReadUnaligned32(CONST VOID *p) { UINT32 v; memcpy(&v, p, 4); return v; }
UINT64 EFIAPI ReadUnaligned64(CONST VOID *p) { UINT64 v; memcpy(&v, p, 8); return v; }
VOID EFIAPI MemoryFence(VOID) {}
UINTN EFIAPI MicroSecondDelay(UINTN us) { return us; }
VOID *EFIAPI WriteBackInvalidateDataCacheRange(VOID *p, UINTN n) { (VOID)n; return p; }
VOID *EFIAPI InvalidateDataCacheRange(VOID *p, UINTN n) { (VOID)n; return p; }
VOID *EFIAPI AllocatePool(UINTN n) { return malloc(n); }
VOID *EFIAPI AllocatePages(UINTN n) { return aligned_alloc(4096, n * 4096); }
VOID EFIAPI FreePool(VOID *p) { free(p); }
VOID EFIAPI DebugPrint(UINTN level, CONST CHAR8 *format, ...) { (VOID)level; (VOID)format; }
BOOLEAN EFIAPI DebugPrintEnabled(VOID) { return FALSE; }
BOOLEAN EFIAPI DebugPrintLevelEnabled(CONST UINTN level) { (VOID)level; return FALSE; }

static void copy_disk(UINT64 lba, UINT32 bytes, UINT8 *out) {
  while (bytes) {
    if (lba < 8) { memcpy(out, gpt + lba * 4096, 4096); }
    else {
      BOOLEAN found = FALSE;
      for (UINTN i = 0; i < ARRAY_SIZE(mPayloadExtents); ++i) {
        const PINNED_EXTENT *e = &mPayloadExtents[i];
        UINT64 start = PINNED_PARTITION_FIRST + e->PartitionBlock;
        if (lba >= start && lba - start < e->Blocks) {
          memcpy(out, payload + (e->FileBlock + lba - start) * 4096, 4096);
          found = TRUE; break;
        }
      }
      assert(found && "attempt to read outside GPT or the pinned payload");
    }
    out += 4096; bytes -= 4096; ++lba;
  }
}
UINT32 EFIAPI MmioRead32(UINTN address) {
  assert(address >= HC && address < HC + sizeof(registers));
  if (mode == 2 && address == HC + 0x20) return FATAL_STATUS;
  return registers[(address - HC) / 4];
}
UINT32 EFIAPI MmioWrite32(UINTN address, UINT32 value) {
  assert(address >= HC && address < HC + sizeof(registers));
  UINTN index = (address - HC) / 4;
  if (address == HC + 0x20) { registers[index] &= ~value; return value; }
  registers[index] = value;
  if (address == HC + 0x90 && value == 0x17) {
    if (mode != 7) { registers[0x20 / 4] |= (1U << 10) | (1U << 6); registers[0x98 / 4] = 0; }
    return value;
  }
  if (address != HC + 0x58 || value != 1) return value;
  ++commands;
  UINT32 *trd = (UINT32 *)mDma;
  UINT8 *request = mDma + UCD, *response = request + RESPONSE;
  UINT32 bytes = Be32(request + 12);
  assert(((trd[0] >> 25) & 3) != 1 && "data-out transfer admitted");
  if (mode == 1 || mode == 2) return value; // timeout/fatal, descriptor remains owned
  if (request[0] == 1) {
    UINT8 opcode = request[16];
    if (opcode == 0x2a || opcode == 0x42 || opcode == 0x04) ++mediaWrites;
    assert(opcode == 0x28 || opcode == 0 || opcode == 0x1b);
    if (bytes) copy_disk(Be32(request + 18), bytes, mDma + DATA);
    response[0] = 0x21; response[2] = request[2]; response[3] = 0;
    if (mode == 3) response[0] = 0; // malformed response
    if (mode == 4) response[7] = 2; // SCSI CHECK CONDITION, caller may retry
    if (mode == 5) PutBe32(response + 12, 4096); // short transfer
    if (mode == 6 && bytes) mDma[DATA] ^= 1; // corrupt media data
  } else assert(!"unexpected UPIU in read-path test");
  trd[2] = 0;
  registers[index] = 0; // completion can occur before software observes DB=1
  return value;
}
static EFI_STATUS EFIAPI crc32(VOID *data, UINTN size, UINT32 *out) {
  UINT32 crc = 0xffffffff;
  const UINT8 *p = data;
  while (size--) { crc ^= *p++; for (unsigned i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1))); }
  *out = ~crc; return EFI_SUCCESS;
}
static void reset(unsigned failure) {
  memset(registers, 0, sizeof(registers)); memset(mDma, 0, DMA_BYTES);
  mPoisoned = FALSE; mReady = TRUE; mCachedChunk = MAX_UINT64; mode = failure;
  mMedia.MediaId = 17; mMedia.MediaPresent = TRUE; mMedia.LastBlock = PINNED_PAYLOAD_BYTES / 512 - 1;
}
static UINT8 *read_file(const char *name, size_t bytes) {
  FILE *f = fopen(name, "rb"); assert(f);
  UINT8 *p = malloc(bytes); assert(p); assert(fread(p, 1, bytes, f) == bytes); assert(fgetc(f) == EOF); fclose(f); return p;
}
int main(int argc, char **argv) {
  assert(argc == 3);
  payload = read_file(argv[1], PINNED_PAYLOAD_BYTES); gpt = read_file(argv[2], 32768);
  mDma = aligned_alloc(4096, DMA_BYTES); assert(mDma); mDmaAddress = 0x10000000;
  mChunk = aligned_alloc(4096, CHUNK); assert(mChunk);
  services.CalculateCrc32 = crc32;
  reset(0); assert(CheckGpt() == EFI_SUCCESS);
  UINT8 *out = malloc(CHUNK); assert(out);
  for (UINT64 offset = 0; offset < PINNED_PAYLOAD_BYTES; offset += CHUNK) {
    UINTN n = MIN(CHUNK, PINNED_PAYLOAD_BYTES - offset);
    assert(BlockRead(&mBlockIo, 17, offset / 512, n, out) == EFI_SUCCESS);
    assert(!memcmp(out, payload + offset, n));
  }
  unsigned before = commands;
  assert(BlockWrite(&mBlockIo, 17, 0, 512, out) == EFI_WRITE_PROTECTED);
  assert(BlockRead(&mBlockIo, 99, 0, 512, out) == EFI_MEDIA_CHANGED);
  assert(BlockRead(&mBlockIo, 17, mMedia.LastBlock, 1024, out) == EFI_INVALID_PARAMETER);
  assert(commands == before);
  UINT8 cdb[16] = {0x2a};
  assert(Scsi(0, cdb, 4096) == EFI_ACCESS_DENIED); assert(commands == before);
  for (unsigned failure = 1; failure <= 5; ++failure) {
    reset(failure);
    EFI_STATUS status = ReadRaw(PINNED_PARTITION_FIRST + mPayloadExtents[0].PartitionBlock, 1, out);
    assert(EFI_ERROR(status));
    if (failure == 4) { assert(status == EFI_NOT_READY && !mPoisoned); }
    else {
      assert(mPoisoned); before = commands;
      assert(EFI_ERROR(ReadRaw(1, 1, out))); assert(commands == before);
    }
  }
  reset(6); memset(out, 0xcc, CHUNK);
  assert(BlockRead(&mBlockIo, 17, 0, 512, out) == EFI_CRC_ERROR);
  for (unsigned i = 0; i < 512; ++i) assert(out[i] == 0xcc);
  reset(0); gpt[8192] ^= 1; assert(CheckGpt() == EFI_CRC_ERROR);
  reset(0);
  registers[0x30 / 4] = 15;
  mSavedListLow = 0x12340000; mSavedListHigh = 0; mSavedRun = 1;
  mSavedInterrupts = 0x123; mSavedAhit = 0x456;
  mOwnQueue = TRUE; mLinkExited = TRUE;
  assert(RestoreController() == EFI_SUCCESS && !mOwnQueue && !mLinkExited && !mReady);
  assert(registers[0x50 / 4] == mSavedListLow && registers[0x54 / 4] == 0);
  assert(registers[0x24 / 4] == 0x123 && registers[0x18 / 4] == 0x456 && registers[0x60 / 4] == 1);
  reset(7); registers[0x30 / 4] = 15; mOwnQueue = TRUE; mLinkExited = TRUE;
  assert(RestoreController() == EFI_TIMEOUT && mOwnQueue && mLinkExited);
  assert(!mediaWrites);
  printf("PASS: actual UEFI transport read/verified %llu bytes through fragmented extents; timeout/fatal/header/residual/corruption/overrun/write rejection; media writes=0\n", (unsigned long long)PINNED_PAYLOAD_BYTES);
  free(out); free(mDma); free(mChunk); free(payload); free(gpt);
}
