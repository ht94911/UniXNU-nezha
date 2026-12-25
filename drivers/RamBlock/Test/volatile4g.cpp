// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only: actual sparse I/O and identity at the2/4GiB boundaries. No store.
#include "../VolatileBacking.h"
#include "../SeedDisk.h"
#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstdio>
#include <vector>
struct Ops {
 std::vector<uint8_t> data;long allocations=-1;
 uint8_t *allocate(){if(allocations==0)return nullptr;if(allocations>0)--allocations;return (uint8_t *)calloc(1,4096);}
 uint64_t read(uint64_t at,void *p,uint64_t n){assert(at<=data.size()&&n<=data.size()-at);memcpy(p,data.data()+at,n);return n;}
 uint64_t copy(uint64_t at,const void *p,uint64_t n){assert(at<=data.size()&&n<=data.size()-at);memcpy(data.data()+at,p,n);return n;}
};
static void u32(std::vector<uint8_t>&v,size_t a,uint32_t x){memcpy(v.data()+a,&x,4);}
static void u64(std::vector<uint8_t>&v,size_t a,uint64_t x){memcpy(v.data()+a,&x,8);}
static void ids(RamSparseDisk &a,SeedDisk &b) {
 CC_SHA256_CTX c;uint8_t left[32],right[32];
 auto init=[](CC_SHA256_CTX &c){CC_SHA256_Init(&c);};
 auto update=[](CC_SHA256_CTX &c,const void *p,size_t n){CC_SHA256_Update(&c,p,(CC_LONG)n);};
 auto final=[](CC_SHA256_CTX &c,uint8_t *p){CC_SHA256_Final(p,&c);};
 ramArraySeedIdentity(a,c,init,update,final,left);seedIdentity(b,c,init,update,final,right);assert(!memcmp(left,right,32));
}

static void testChunkedBacking() {
 const uint64_t diskBytes = 4ULL << 30;
 const uint64_t writtenBytes = 13ULL << 28; // 3.25 GiB, beyond the failing 4 KiB zone.
 RamVolatilePagePool pool;
 pool.capacity = diskBytes / pool.pageBytes;
 std::vector<uint8_t *> chunks(pool.countChunks(pool.capacity));
 pool.chunks = chunks.data();
 std::vector<uint8_t *> pages(pool.capacity);
 RamSparseDisk disk = {pages.data(), diskBytes, 0};
 struct ChunkOps {
  RamVolatilePagePool &pool;
  std::vector<uint8_t> data;
  size_t calls = 0;
  bool fail = false;
  uint8_t *allocate() {
   return pool.allocate([&](size_t bytes) {
    assert(bytes == pool.chunkBytes);
    if (fail) return static_cast<uint8_t *>(nullptr);
    ++calls;
    return static_cast<uint8_t *>(calloc(1, bytes));
   });
  }
  uint64_t read(uint64_t offset, void *target, uint64_t length) {
   memcpy(target, data.data() + offset, length);
   return length;
  }
  uint64_t copy(uint64_t offset, const void *source, uint64_t length) {
   memcpy(data.data() + offset, source, length);
   return length;
  }
 } ops = {pool, std::vector<uint8_t>(pool.chunkBytes)};
 bool oom = false;
 ops.fail = true;
 assert(ramSparseIO(disk, true, 0, 512, ops, oom) == 0 && oom);
 assert(pool.used == 0 && !pages[0]);
 ops.fail = false;
 // Write sequential chunks in reverse disk order to separate disk offsets from pool offsets.
 for (uint64_t end = writtenBytes; end != 0; end -= pool.chunkBytes) {
  std::fill(ops.data.begin(), ops.data.end(), uint8_t(1 + (end / pool.chunkBytes) % 251));
  assert(ramSparseIO(disk, true, end - pool.chunkBytes, pool.chunkBytes, ops, oom) == pool.chunkBytes && !oom);
 }
 assert(pool.bytesAllocated() == writtenBytes && disk.resident == writtenBytes);
 assert(ops.calls == writtenBytes / pool.chunkBytes);
 for (uint64_t end : {uint64_t(pool.chunkBytes), uint64_t(2) << 30, writtenBytes}) {
  assert(ramSparseIO(disk, false, end - pool.chunkBytes, pool.chunkBytes, ops, oom) == pool.chunkBytes);
  for (auto byte : ops.data) assert(byte == uint8_t(1 + (end / pool.chunkBytes) % 251));
 }
 assert(ramSparseIO(disk, false, diskBytes - pool.chunkBytes, pool.chunkBytes, ops, oom) == pool.chunkBytes);
 for (auto byte : ops.data) assert(byte == 0);
 for (auto *chunk : chunks) free(chunk);
}

int main() {
 const uint64_t two=1ULL<<31,four=1ULL<<32;
 assert(ramUseArrayBacking(512ULL<<20,0,0)&&ramUseArrayBacking(two,0,0));
 assert(!ramUseArrayBacking(two+4096,0,0)&&ramUseArrayBacking(two+4096,1,0));
 assert(ramUseArrayBacking(four,1,0)&&!ramUseArrayBacking(four,1,1));
 assert(!ramUseArrayBacking(four,2,0)&&!ramUseArrayBacking(four+4096,1,0)&&!ramUseArrayBacking(UINT64_MAX,1,0));
 const uint64_t where[]={0,19, two/4096-1,two/4096,four/4096-1},count=5;
 std::vector<uint8_t> packed(32+count*16+count*4096);
 memcpy(packed.data(),"DBRDISK1",8);u32(packed,8,1);u32(packed,12,4096);u64(packed,16,four);u64(packed,24,count);
 for(uint64_t i=0;i<count;++i){u64(packed,32+i*16,where[i]*4096);u64(packed,40+i*16,4096);if(i!=1)memset(packed.data()+32+count*16+i*4096,(int)(0x21+i),4096);}
 uint64_t logical=0;assert(ramPackedLayout(packed.data(),packed.size(),&logical)&&logical==four);
 std::vector<uint8_t *> pages(four/4096);RamSparseDisk d={pages.data(),four,0};Ops ops;
 assert(ramSparseImport(d,packed.data(),packed.size(),ops)&&d.resident==4*4096&&!pages[19]);
 uint64_t nonzero=0;assert(seedCountNonzero(packed.data(),packed.size(),&nonzero)&&nonzero==4);
 std::vector<uint64_t> indexes(nonzero);std::vector<uint8_t *> seedPages(nonzero);SeedDisk seed;seed.bytes=four;seed.capacity=nonzero;seed.index=indexes.data();seed.page=seedPages.data();
 assert(seedImportSparse(seed,packed.data(),packed.size(),ops));ids(d,seed);
 pages[19]=ops.allocate();d.resident+=4096;ids(d,seed); // Explicit zero pages do not change sparse identity.
 bool oom=false;ops.data.assign(8192,0x6a);assert(ramSparseIO(d,true,two-32,8192,ops,oom)==8192&&!oom);
 ops.data.assign(8192,0);assert(ramSparseIO(d,false,two-32,8192,ops,oom)==8192&&!oom);for(auto x:ops.data)assert(x==0x6a);
 ops.data.assign(512,0x7c);assert(ramSparseIO(d,true,four-512,512,ops,oom)==512&&!oom);ops.data.assign(512,0);assert(ramSparseIO(d,false,four-512,512,ops,oom)==512&&!oom);for(auto x:ops.data)assert(x==0x7c);
 assert(ramSparseIO(d,true,four-511,512,ops,oom)==0&&!oom);assert(ramSparseIO(d,false,UINT64_MAX,1,ops,oom)==0&&!oom);
 ops.allocations=0;ops.data.assign(4096,0x55);assert(ramSparseIO(d,true,two+4096*20,4096,ops,oom)==0&&oom&&!pages[two/4096+20]);
 for(auto p:pages)free(p);for(auto p:seedPages)free(p);
 // Plain small-disk identity remains compatible with the existing seed helper.
 std::vector<uint8_t *> smallPages(8);RamSparseDisk small={smallPages.data(),8*4096,0};SeedDisk empty;empty.bytes=small.bytes;ids(small,empty);
 testChunkedBacking();
 puts("PASS actual4GiB sparse import/read/write,2GiB crossing,last sector,OOM/overflow,SHNGSEED2 equivalence and legacy plain identity; pointer table8MiB");
}
