// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host build: cc -fsanitize=address,undefined -Wall -Wextra -Werror PinnedPolicyTests.c
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef size_t UINTN;
typedef int BOOLEAN;
#define STATIC static
#define CONST const
#define TRUE 1
#define FALSE 0
#define CopyMem memcpy
#include "PinnedPolicy.h"
#include "PinnedSha256.h"

static void sha_vector(const unsigned char *data, size_t n, const char *expected) {
  struct sha256 state;
  unsigned char digest[32];
  char hex[65];
  sha256_init(&state);
  // Deliberately split across the SHA-256 block and final padding boundaries.
  size_t at = 0;
  while (at < n) { size_t take = n - at < 17 ? n - at : 17; sha256_update(&state, data + at, take); at += take; }
  sha256_final(&state, digest);
  for (unsigned i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  assert(!strcmp(hex, expected));
}
int main(void) {
  PINNED_EXTENT good[] = {{0, 100, 3}, {3, 900, 2}, {5, 200, 7}};
  UINT64 physical;
  UINT32 take;
  assert(PinnedMapValid(good, 3, 12, 1000));
  for (UINT64 start = 0; start < 12; ++start) for (UINT32 n = 1; n <= 12 - start; ++n) {
    assert(PinnedTranslate(good, 3, 12, start, n, &physical, &take));
    assert(take && take <= n && physical < 1000 && take <= 1000 - physical);
    UINT64 offset = start < 3 ? start : start < 5 ? start - 3 : start - 5;
    assert(physical == (start < 3 ? 100 : start < 5 ? 900 : 200) + offset);
  }
  assert(!PinnedTranslate(good, 3, 12, 12, 1, &physical, &take));
  assert(!PinnedTranslate(good, 3, 12, UINT64_MAX, UINT32_MAX, &physical, &take));
  assert(!PinnedTranslate(good, 3, 12, 11, UINT32_MAX, &physical, &take));
  PINNED_EXTENT bad[] = {{0, 999, 2}};
  assert(!PinnedMapValid(bad, 1, 2, 1000));
  bad[0] = (PINNED_EXTENT){0, UINT64_MAX, 2};
  assert(!PinnedMapValid(bad, 1, 2, UINT64_MAX));
  bad[0] = (PINNED_EXTENT){1, 0, 2};
  assert(!PinnedMapValid(bad, 1, 2, 1000));
  good[2].PartitionBlock = 101;
  assert(!PinnedMapValid(good, 3, 12, 1000));
  good[2].PartitionBlock = 200;
  good[2].FileBlock = 6;
  assert(!PinnedMapValid(good, 3, 12, 1000));
  // Exhaust all SCSI opcodes. All media-write opcodes and all other LUNs fail.
  for (unsigned opcode = 0; opcode < 256; ++opcode) for (unsigned lun = 0; lun < 256; ++lun) {
    UINT8 cdb[16] = {0}; cdb[0] = opcode;
    assert(PinnedScsiAllowed(lun, cdb, 4096) == (lun == 0 && opcode == 0x28));
    assert(PinnedScsiAllowed(lun, cdb, 0) == (lun == 0 && opcode == 0));
  }
  UINT8 wake[16] = {0x1b,0,0,0,0x10};
  assert(PinnedScsiAllowed(0xd0, wake, 0));
  assert(!PinnedScsiAllowed(0xd0, wake, 4096));
  UINT8 read[16] = {0x28};
  assert(!PinnedScsiAllowed(0, read, 131076));
  assert(!PinnedScsiAllowed(0, read, 512));
  sha_vector((const unsigned char *)"", 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  sha_vector((const unsigned char *)"abc", 3, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  static unsigned char million[1000000]; memset(million, 'a', sizeof(million));
  sha_vector(million, sizeof(million), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  puts("PASS: extent boundaries/overflow/overlap; all 65536 SCSI opcode/LUN combinations; SHA-256 standard vectors");
}
