// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure bounds policy. The only exported disk is a registered pinned FAT image.
#ifndef NEZHA_PINNED_POLICY_H
#define NEZHA_PINNED_POLICY_H
typedef struct { UINT64 FileBlock, PartitionBlock, Blocks; } PINNED_EXTENT;
typedef struct {
  UINT32 Environment;
  UINT64 Bytes;
  CONST PINNED_EXTENT *Extents;
  UINTN ExtentCount;
  CONST UINT8 (*ChunkHashes)[32];
  UINTN ChunkCount;
} PINNED_PROFILE;
STATIC BOOLEAN PinnedMapValid (CONST PINNED_EXTENT *Map, UINTN Count, UINT64 Blocks, UINT64 PartitionBlocks) {
  UINT64 Next = 0;
  UINTN I, J;
  if (!Map || !Count || Count > 16384 || !Blocks || !PartitionBlocks) return FALSE;
  for (I = 0; I < Count; ++I) {
    CONST PINNED_EXTENT *E = &Map[I];
    if (E->FileBlock != Next || !E->Blocks || E->Blocks > Blocks - Next ||
        E->PartitionBlock >= PartitionBlocks || E->Blocks > PartitionBlocks - E->PartitionBlock) return FALSE;
    for (J = 0; J < I; ++J) {
      if (E->PartitionBlock < Map[J].PartitionBlock + Map[J].Blocks &&
          Map[J].PartitionBlock < E->PartitionBlock + E->Blocks) return FALSE;
    }
    Next += E->Blocks;
  }
  return Next == Blocks;
}
STATIC BOOLEAN PinnedRegistryValid (CONST PINNED_PROFILE *Profiles, UINTN Count, UINT64 PartitionBlocks) {
  UINTN I, J, A, B;
  if (!Profiles || !Count || Count > 16) return FALSE;
  for (I = 0; I < Count; ++I) {
    CONST PINNED_PROFILE *P = &Profiles[I];
    if (!P->Environment || P->Environment > 65535 || !P->Bytes || (P->Bytes & 4095) ||
        !P->ChunkHashes || P->ChunkCount != P->Bytes / 131072 + ((P->Bytes % 131072) != 0) ||
        !PinnedMapValid (P->Extents, P->ExtentCount, P->Bytes / 4096, PartitionBlocks)) return FALSE;
    for (J = 0; J < I; ++J) {
      if (P->Environment == Profiles[J].Environment) return FALSE;
      for (A = 0; A < P->ExtentCount; ++A) for (B = 0; B < Profiles[J].ExtentCount; ++B) {
        CONST PINNED_EXTENT *X = &P->Extents[A], *Y = &Profiles[J].Extents[B];
        if (X->PartitionBlock < Y->PartitionBlock + Y->Blocks &&
            Y->PartitionBlock < X->PartitionBlock + X->Blocks) return FALSE;
      }
    }
  }
  return TRUE;
}
STATIC BOOLEAN PinnedTranslate (CONST PINNED_EXTENT *Map, UINTN Count, UINT64 Blocks,
                               UINT64 FileBlock, UINT32 Wanted, UINT64 *PartBlock, UINT32 *Take) {
  UINTN I;
  if (!Wanted || !PartBlock || !Take || FileBlock >= Blocks || Wanted > Blocks - FileBlock) return FALSE;
  for (I = 0; I < Count; ++I) {
    if (FileBlock >= Map[I].FileBlock && FileBlock - Map[I].FileBlock < Map[I].Blocks) {
      UINT64 Offset = FileBlock - Map[I].FileBlock, Left = Map[I].Blocks - Offset;
      *PartBlock = Map[I].PartitionBlock + Offset;
      *Take = Left < Wanted ? (UINT32)Left : Wanted;
      return TRUE;
    }
  }
  return FALSE;
}
// No data-out command, query write, format, unmap, or cache flush is admitted.
STATIC BOOLEAN PinnedScsiAllowed (UINT8 Lun, CONST UINT8 *Cdb, UINT32 Bytes) {
  if (!Cdb) return FALSE;
  if (Lun == 0 && Cdb[0] == 0x28) return Bytes && Bytes <= 131072 && !(Bytes & 4095);
  if (Lun == 0 && Cdb[0] == 0x00) return Bytes == 0;
  return Lun == 0xd0 && Cdb[0] == 0x1b && Cdb[4] == 0x10 && Bytes == 0;
}
#endif
