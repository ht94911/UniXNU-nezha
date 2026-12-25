// SPDX-License-Identifier: BSD-2-Clause-Patent
// Actual RootCommands and extent translators; only the controller and DMA are modeled.
#include "RootCommandsBridge.cpp"
#include <array>
#include <vector>
#include <algorithm>
static std::array<uint8_t,kDmaBytes> device;
static std::array<uint32_t,64> regs;
static uint64_t now;
static unsigned mmioWrites,doorbells;
static int fault;
struct Sent {uint32_t lba,blocks;uint8_t opcode,fua;};
static std::vector<Sent> sent;
static uint64_t io(unsigned op,uint64_t address,uint64_t value,void *bytes) {
 if(op==0)return regs.at(address/4);
 if(op==1) {
  ++mmioWrites;
  if(address==0x20)regs[address/4]&=~uint32_t(value);else regs.at(address/4)=uint32_t(value);
  if(address==0x58) {
   ++doorbells;
   if(fault==1){regs[0x58/4]=0;return 0;}
   if(fault==2){regs[0x20/4]=0x20000;return 0;}
   uint8_t *cmd=device.data()+kUcdOffset,*rsp=cmd+kRspOffset;
   auto *c=cmd+16;
   sent.push_back({loadBe32(c+2),uint32_t(c[7])*256+c[8],c[0],uint8_t(c[1]&8)});
   assert(cmd[0]==1 && cmd[2]==0);
   if(c[0]==0x2a)assert(c[1]==8 && cmd[1]==0x20);
   else assert(c[0]==0x28 && cmd[1]==0x40);
   memset(rsp,0,512);rsp[0]=fault==3?0x3f:0x21;regs[0x58/4]=0;
   *reinterpret_cast<uint32_t *>(device.data()+8)=0;
  }
 }
 if(op==2 || op==3) {
  assert(address>=gHost.phys && address-gHost.phys+value<=device.size());
  auto at=device.data()+address-gHost.phys;
  if(op==2)memcpy(at,bytes,value);else memcpy(bytes,at,value);
 }
 if(op==4)return now;
 if(op==5)now+=value;
 return 0;
}
static UfsExtent re[8],de[8],pe[8];static uint32_t ri[8],di[8],pi[8];
static void reset() {
 device.fill(0);regs.fill(0);now=0;mmioWrites=doorbells=0;fault=0;sent.clear();
 ufs_test_reset(io,0x8cb5e9000);
 gExtentMap.ext=re;gExtentMap.byPart=ri;
 gDataExtentMap.ext=de;gDataExtentMap.byPart=di;
 gProtectedExtentMap.ext=pe;gProtectedExtentMap.byPart=pi;
 const uint64_t root[]={0,40,8,8,60,8},data[]={0,80,2,2,120,6},protect[]={0,40,8,8,60,8,16,200,16};
 assert(!ufsExtentLoad(gExtentMap,root,6,16));assert(!ufsExtentBind(gExtentMap,1000,100000));
 assert(!ufsExtentLoad(gDataExtentMap,data,6,8));assert(!ufsExtentLoad(gProtectedExtentMap,protect,9,32));
 assert(!ufsBindDataWindow(gDataExtentMap,gProtectedExtentMap,gExtentMap));
}
static IOReturn writePages(uint64_t rel,uint32_t n,const uint8_t *bytes) {
 return ufsDataTransfer(gDataExtentMap,gExtentMap,gProtectedExtentMap,gStoreBlocks,rel,n,bytes,
  [](uint64_t l,uint32_t n,const uint8_t *p){return hostWrite4k(0,l,n,p,true);});
}

static void largeDataExtents() {
 const uint32_t count = 65539;
 const uint64_t pagesPerExtent = 512;
 const uint64_t first = 1000;
 std::vector<UfsExtent> extents(count);
 std::vector<uint32_t> byPart(count);
 std::vector<uint64_t> layout(count * 3);
 for (uint32_t index = 0; index < count; ++index) {
  layout[index * 3] = uint64_t(index) * pagesPerExtent;
  layout[index * 3 + 1] = uint64_t(count - index) * (pagesPerExtent + 1);
  layout[index * 3 + 2] = pagesPerExtent;
 }
 UfsExtentMap map = {};
 map.ext = extents.data();
 map.byPart = byPart.data();
 const uint64_t pages = uint64_t(count) * pagesPerExtent;
 assert(!ufsExtentLoad(map, layout.data(), layout.size(), pages));
 assert(!ufsExtentBind(map, first, first + uint64_t(count + 1) * (pagesPerExtent + 1)));
 assert(byPart.front() == count - 1);
 uint64_t physical, run;
 assert(ufsExtentMapBlock(map, pages - 1, &physical, &run));
 assert(run == 1 && physical == first + 2 * pagesPerExtent);
 assert(ufsExtentContains(map, physical, 1) && !ufsExtentContains(map, physical, 2));
 assert(!ufsExtentMapBlock(map, pages, &physical, &run));
 layout[1] = layout[4];
 assert(ufsExtentLoad(map, layout.data(), layout.size(), pages) && !map.armed);
}

int main() {
 largeDataExtents();
 std::array<uint8_t,5*4096> data;data.fill(0x5a);
 reset();auto initial=memory[0];assert(hostWrite4k(0,1080,1,data.data(),true)!=0);assert(!doorbells && memory[0]==initial);
 assert(!hostStoreOpen(1080,9));assert(!hostLogOpen(4000,2));assert(!doorbells);
 assert(hostStoreOpen(1080,8));assert(!hostStoreOpen(1080,8));
 assert(writePages(1,4,data.data())==0);assert(sent.size()==2);
 assert(sent[0].lba==1081 && sent[0].blocks==1 && sent[1].lba==1120 && sent[1].blocks==3);
 assert(sent[0].fua==8 && sent[1].fua==8);auto count=doorbells;
 for(uint64_t l:{1040ULL,1060ULL,1200ULL,1079ULL,1082ULL,1126ULL,0ULL,0xffffffffULL,~0ULL})
  assert(hostWrite4k(0,l,1,data.data(),true)!=0);
 assert(hostWrite4k(1,1080,1,data.data(),true)!=0);
 assert(hostWrite4k(0,1080,1,data.data(),false)!=0);
 assert(hostWrite4k(0,1081,2,data.data(),true)!=0);
 assert(writePages(8,1,data.data())!=0 && writePages(7,2,data.data())!=0 && writePages(~0ULL,1,data.data())!=0);
 assert(doorbells==count);assert(hostSyncCache()==0 && doorbells==count);
 gDataWritable=false;assert(writePages(0,1,data.data())!=0 && doorbells==count);
 reset();de[0].part=40;assert(ufsBindDataWindow(gDataExtentMap,gProtectedExtentMap,gExtentMap));
 reset();{const uint64_t overlap[]={0,200,2,2,120,6};assert(!ufsExtentLoad(gDataExtentMap,overlap,6,8));}
 assert(ufsBindDataWindow(gDataExtentMap,gProtectedExtentMap,gExtentMap));
 reset();pe[0].part=20;assert(ufsBindDataWindow(gDataExtentMap,gProtectedExtentMap,gExtentMap));
 reset();de[1].part=100000;assert(ufsBindDataWindow(gDataExtentMap,gProtectedExtentMap,gExtentMap));
 for(int f:{1,2,3}) {
  reset();assert(hostStoreOpen(1080,8));fault=f;assert(writePages(0,1,data.data())!=0 && gHost.poisoned);
  std::array<uint8_t,kDmaBytes> frozen;memcpy(frozen.data(),memory,sizeof(memory));count=mmioWrites;
  assert(writePages(1,1,data.data())!=0);assert(!memcmp(frozen.data(),memory,sizeof(memory)) && mmioWrites==count);
 }
 reset();assert(hostStoreOpen(1080,8));regs[0x58/4]=1;
 std::array<uint8_t,kDmaBytes> frozen;memcpy(frozen.data(),memory,sizeof(memory));
 assert(writePages(0,1,data.data())!=0 && gHost.poisoned && !doorbells && !memcmp(frozen.data(),memory,sizeof(memory)));
 puts("PASS actual pinned UFS: fragmented FUA, six-file exclusion, readonly, boundaries, no tail/log fallback, response/timeout quarantine and no DMA reuse");
}
