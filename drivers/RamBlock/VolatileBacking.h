// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "SparseDisk.h"
// Input layout is already validated. Preserve the historical2GiB default and
// large persistent disk path; the explicit4GiB option accepts only RAM mode.
static bool ramUseArrayBacking(uint64_t bytes,unsigned optIn,unsigned persistMode) {
  return bytes<=0x80000000ULL || (optIn==1 && persistMode==0 && bytes<=0x100000000ULL);
}

// Allocate written pages in order, regardless of their logical disk offsets.
// A 256 KiB allocation is VM-backed on iOS and avoids one zone object per page.
struct RamVolatilePagePool {
  static constexpr size_t pageBytes = 4096;
  static constexpr size_t pagesPerChunk = 64;
  static constexpr size_t chunkBytes = pageBytes * pagesPerChunk;
  uint8_t **chunks = nullptr;
  size_t capacity = 0;
  size_t used = 0;

  static size_t countChunks(size_t pages) {
    return (pages + pagesPerChunk - 1) / pagesPerChunk;
  }

  size_t tableBytes() const {
    return countChunks(capacity) * sizeof(*chunks);
  }

  uint64_t bytesAllocated() const {
    return countChunks(used) * chunkBytes;
  }

  template<class Allocate>
  uint8_t *allocate(Allocate allocateChunk) {
    if (used == capacity) return nullptr;
    const size_t index = used / pagesPerChunk;
    const size_t offset = used % pagesPerChunk;
    if (offset == 0) {
      uint8_t *chunk = allocateChunk(chunkBytes);
      if (!chunk) return nullptr;
      chunks[index] = chunk;
    }
    ++used;
    return chunks[index] + offset * pageBytes;
  }
};

// The imported seed must be hashed before writes. Keep the historical plain
// identity through2GiB, and the existing SHNGSEED2 identity above it.
template<class Ctx,class Init,class Update,class Final>
static void ramArraySeedIdentity(const RamSparseDisk &d,Ctx &ctx,Init init,Update update,Final fin,uint8_t out[32]) {
  static const uint8_t zero[4096]={};
  init(ctx);
  if(d.bytes<=0x80000000ULL) {
    for(uint64_t i=0;i<d.bytes/4096;++i)update(ctx,d.pages[i]?d.pages[i]:zero,4096);
  } else {
    uint8_t head[17]={'S','H','N','G','S','E','E','D','2'};
    for(unsigned k=0;k<8;++k)head[9+k]=(uint8_t)(d.bytes>>(k*8));
    update(ctx,head,sizeof(head));
    for(uint64_t i=0;i<d.bytes/4096;++i)if(d.pages[i]) {
      uint8_t any=0;for(unsigned k=0;k<4096;++k)any|=d.pages[i][k];
      if(!any)continue;
      uint8_t index[8];for(unsigned k=0;k<8;++k)index[k]=(uint8_t)(i>>(k*8));
      update(ctx,index,sizeof(index));update(ctx,d.pages[i],4096);
    }
  }
  fin(ctx,out);
}
