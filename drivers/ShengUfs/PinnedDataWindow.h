// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
// Uses the existing pinned-file translator. No partition-tail fallback.
static const char *ufsBindDataWindow(UfsExtentMap &data,UfsExtentMap &protectedFiles,
                                    const UfsExtentMap &root) {
  if(!root.bound)return "root map not bound";
  const uint64_t last=root.partFirst+root.partBlocks-1;
  const char *why=ufsExtentBind(data,root.partFirst,last);
  if(why)return why;
  why=ufsExtentBind(protectedFiles,root.partFirst,last);
  if(why)return why;
  if(!ufsExtentDisjoint(data,root) || !ufsExtentDisjoint(data,protectedFiles))return "Data overlaps protected file";
  for(uint32_t i=0;i<root.count;++i)
    if(!ufsExtentContains(protectedFiles,root.partFirst+root.ext[i].part,root.ext[i].count))
      return "protected map omits root extent";
  return nullptr;
}
static bool ufsDataWriteAllowed(const UfsExtentMap &data,const UfsExtentMap &root,
                               const UfsExtentMap &protectedFiles,uint64_t lba,uint64_t blocks) {
  return ufsExtentWritable(data,root,lba,blocks) && !ufsExtentIntersects(protectedFiles,lba,blocks);
}
template<class Transfer,class Byte>
static IOReturn ufsDataTransfer(const UfsExtentMap &data,const UfsExtentMap &root,
                               const UfsExtentMap &protectedFiles,uint64_t limit,
                               uint64_t rel,uint32_t blocks,Byte *buffer,Transfer transfer) {
  if(!buffer || !blocks || !limit || limit>data.fileBlocks || rel>=limit || blocks>limit-rel)
    return kIOReturnBadArgument;
  while(blocks) {
    uint64_t physical=0,run=0;
    if(!ufsExtentMapBlock(data,rel,&physical,&run))return kIOReturnNotPermitted;
    uint32_t n=run<blocks?static_cast<uint32_t>(run):blocks;
    if(!ufsDataWriteAllowed(data,root,protectedFiles,physical,n))return kIOReturnNotPermitted;
    IOReturn status=transfer(physical,n,buffer);
    if(status!=kIOReturnSuccess)return status;
    rel+=n;blocks-=n;buffer+=uint64_t(n)*4096;
  }
  return kIOReturnSuccess;
}
