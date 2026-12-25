/* SPDX-License-Identifier: MIT
 * Reuse the actual domain model and run the SAME production installer/restore.
 * Every write is checked by production policy; no global/bypass writes allowed.
 */
#define main strict_domain_model_main
#include "test_domain.c"
#undef main
static unsigned race_when,race_kind,race_done;
static QUSB_DOMAIN_LEASE *race_lease;
static unsigned scan_reads;
static int unstable_scan(void *cookie,QUSB_U64 a,QUSB_U32 *v)
{
 struct model *m=cookie;
 if(a==QUSB_SMMU_BASE+0x808&&++scan_reads==2)
  set(m,a,(m->ext?0:0x80000000U)|QUSB_STREAM_ID|(1U<<16));
 return r32(cookie,a,v);
}
static int unreadable_scan(void *cookie,QUSB_U64 a,QUSB_U32 *v)
{
 if(a==QUSB_SMMU_BASE+0x80c)return 0;
 return r32(cookie,a,v);
}
static int raced32(void *cookie,QUSB_U64 address,QUSB_U32 *value)
{
 struct model *m=cookie;QUSB_DOMAIN_LEASE *l=race_lease;
 if(!race_done&&race_kind&&((race_when==0&&m->cleaned)||
    (race_when&&m->writes>=race_when))) {
  race_done=1;
  if(race_kind==1) {set(m,QUSB_SMMU_BASE+0x80c,(m->ext?0:0x80000000U)|QUSB_STREAM_ID);set(m,QUSB_SMMU_BASE+0xc0c,1|(m->ext<<10));}
  if(race_kind==2)set(m,QUSB_SMMU_BASE+0x81000,0x1001); /* old bank activated */
  if(race_kind==3)set(m,QUSB_SMMU_BASE+0xc08,0x1234); /* own pair stolen */
  if(race_kind==4) {set(m,QUSB_SMMU_BASE+0x804,(m->ext?0:0x80000000U)|0x100);set(m,QUSB_SMMU_BASE+0xc04,l->cb|(m->ext<<10));}
  if(race_kind==5)set(m,QUSB_DWC3_BASE+0xc704,1U<<31);
  if(race_kind==6)set(m,QUSB_SMMU_BASE+0x81020,0x778899); /* disabled bank TTBR changed */
  if(race_kind==7) {set(m,QUSB_SMMU_BASE+0x1000,(1U<<16));set(m,QUSB_SMMU_BASE+0x80020,(QUSB_U64)l->asid<<48);}
  if(race_kind==8) {set(m,QUSB_SMMU_BASE+0x808,l->old_smr);set(m,QUSB_SMMU_BASE+0xc08,l->old_s2cr);}
  if(race_kind==9) {set(m,QUSB_SMMU_BASE+0x808,QUSB_STREAM_ID);set(m,QUSB_SMMU_BASE+0xc08,l->cb);}
 }
 return r32(cookie,address,value);
}
static void setup(struct model *m,QUSB_DOMAIN_LEASE *l,void *pt,unsigned ext)
{
 init(m,l,pt,ext);race_kind=race_when=race_done=0;race_lease=l;
 /* Retained USB uses CB1; the new domain must choose CB3, never old CB1. */
 set(m,QUSB_SMMU_BASE+0x804,0);set(m,QUSB_SMMU_BASE+0xc04,0);
 set(m,QUSB_SMMU_BASE+0x808,QUSB_STREAM_ID|(ext?0:0x80000000U));
 set(m,QUSB_SMMU_BASE+0xc08,1U|(ext<<10));
 set(m,QUSB_SMMU_BASE+0x1004,1U<<16); /* old S1 bank, SCTLR.M=0 */
 m->initial_count=m->count;memcpy(m->initial,m->cells,sizeof(m->cells));
}
static QUSB_DOMAIN_RESULT install_exact(struct model *m,QUSB_DOMAIN_LEASE *l,QUSB_DOMAIN_PLATFORM *p)
{return QcomUsbDomainInstallExactUsb(p,m->tables,m->table_pa,QUSB_DOMAIN_PT_BYTES,m->dma_pa,QUSB_DOMAIN_DMA_BYTES,QUSB_STREAM_ID,l);}
int main(void)
{
 void *pt=0;assert(!posix_memalign(&pt,4096,QUSB_DOMAIN_PT_BYTES));
 struct model m;QUSB_DOMAIN_LEASE l;QUSB_DOMAIN_PLATFORM p;unsigned total=0;
 for(unsigned ext=0;ext<2;ext++)for(unsigned format=0;format<2;format++) {
  model_forced_a64=format?0x80000520U:0;setup(&m,&l,pt,ext);p=platform(&m);
  assert(install_exact(&m,&l,&p)==QusbDomainOkay);unsigned iw=m.writes;
  assert(l.handoff&&l.active&&l.cb==3&&l.old_cb==1&&l.index==2&&l.stream.matches==1&&l.stream.complete);
  assert(l.stream.reason==QUD_STREAM_EXACT_IDLE&&l.stream.handed_off&&iw==16);
  assert(rawget(&m,QUSB_SMMU_BASE+0x81000)==0x1000);
  assert(QcomUsbDomainRestore(&p,&l)==QusbDomainOkay);unsigned rw=m.writes-iw;restored(&m);total++;
  /* Every install/restore write: before side effect and failed readback after
   * side effect. Restore exact SMR/S2CR + both original banks, or retain lease
   * on poisoned TLB; never reuse indeterminate resources. */
  for(unsigned step=1;step<=iw;step++)for(unsigned after=0;after<2;after++) {
   setup(&m,&l,pt,ext);p=platform(&m);m.fail_on=step;m.after=after;
   assert(install_exact(&m,&l,&p)!=QusbDomainOkay&&l.active);m.fail_on=0;
   unsigned before=m.writes;QUSB_DOMAIN_RESULT result=QcomUsbDomainRestore(&p,&l);
   if(l.tlb_poisoned)assert(result==QusbDomainTlbTimeout&&m.writes==before&&l.active);
   else {assert(result==QusbDomainOkay);restored(&m);}total++;
  }
  for(unsigned step=1;step<=rw;step++)for(unsigned after=0;after<2;after++) {
   setup(&m,&l,pt,ext);p=platform(&m);assert(install_exact(&m,&l,&p)==0);
   m.fail_on=m.writes+step;m.after=after;assert(QcomUsbDomainRestore(&p,&l)!=0&&l.active);
   m.fail_on=0;unsigned before=m.writes;QUSB_DOMAIN_RESULT result=QcomUsbDomainRestore(&p,&l);
   if(l.tlb_poisoned)assert(result==QusbDomainTlbTimeout&&m.writes==before);
   else {assert(result==0);restored(&m);}total++;
  }
  for(unsigned kind=1;kind<=10;kind++) {
   setup(&m,&l,pt,ext);p=platform(&m);unsigned reason=0;
   switch(kind) {
   case 1:set(&m,QUSB_SMMU_BASE+0x808,((ext?0:0x80000000U)|QUSB_STREAM_ID)|(1U<<16));reason=QUD_STREAM_MASKED;break;
   case 2:set(&m,QUSB_SMMU_BASE+0x80c,(ext?0:0x80000000U)|QUSB_STREAM_ID);set(&m,QUSB_SMMU_BASE+0xc0c,2|(ext<<10));reason=QUD_STREAM_MULTIPLE;break;
   case 3:set(&m,QUSB_SMMU_BASE+0x804,(ext?0:0x80000000U)|0x100);set(&m,QUSB_SMMU_BASE+0xc04,1|(ext<<10));reason=QUD_STREAM_SHARED;break;
   case 4:set(&m,QUSB_SMMU_BASE+0x81000,0x1001);reason=QUD_STREAM_BANK_ACTIVE;break;
   case 5:set(&m,QUSB_SMMU_BASE+0xc08,(1U<<16)|1|(ext<<10));reason=QUD_STREAM_TYPE_UNKNOWN;break;
   case 6:set(&m,QUSB_SMMU_BASE+0xc08,(2U<<16)|1|(ext<<10));reason=QUD_STREAM_TYPE_UNKNOWN;break;
   case 7:set(&m,QUSB_SMMU_BASE+0xc08,(2U<<20)|1|(ext<<10));reason=QUD_STREAM_UNPROVEN;break;
   case 8:set(&m,QUSB_SMMU_BASE+0x1008,(3U<<16)|(1U<<8));reason=QUD_STREAM_SHARED;break;
   case 9:set(&m,QUSB_SMMU_BASE+0x81058,2);reason=QUD_STREAM_TYPE_UNKNOWN;break;
   case 10:set(&m,QUSB_SMMU_BASE+0x1004,0);reason=QUD_STREAM_TYPE_UNKNOWN;break;
   }
   assert(install_exact(&m,&l,&p)==QusbDomainHandoffRefused&&!m.writes&&!l.active);
   assert(l.stream.reason==reason&&l.stream.complete&&l.stream.recorded>0);total++;
  }
  /* No board ownership declaration: even the exact/idle shape stays refused. */
  setup(&m,&l,pt,ext);p=platform(&m);
  assert(QcomUsbDomainInstall(&p,pt,m.table_pa,QUSB_DOMAIN_PT_BYTES,m.dma_pa,QUSB_DOMAIN_DMA_BYTES,&l)==QusbDomainStreamExists&&!m.writes);total++;
  /* Changes before first mutation and after taking the lease. No global
   * writes, foreign route or old bank is ever overwritten on rejection. */
  for(unsigned kind=1;kind<=7;kind++)for(unsigned when=0;when<2;when++) {
   setup(&m,&l,pt,ext);p=platform(&m);p.read32=raced32;race_kind=kind;race_when=when?12:0;
   assert(install_exact(&m,&l,&p)!=0&&race_done);
   if(!when)assert(!m.writes&&!l.active);
   else {
    assert(l.active);unsigned before=m.writes;
    assert(QcomUsbDomainRestore(&p,&l)!=0&&m.writes==before&&l.active);
   }total++;
  }
  setup(&m,&l,pt,ext);p=platform(&m);m.timeout=1;
  assert(install_exact(&m,&l,&p)==QusbDomainTlbTimeout&&l.tlb_poisoned&&l.active);
  unsigned before=m.writes;assert(QcomUsbDomainRestore(&p,&l)==QusbDomainTlbTimeout&&m.writes==before);total++;
  /* Five overlapping rules: count all, store only four, explicit truncation. */
  setup(&m,&l,pt,ext);p=platform(&m);
  set(&m,QUSB_SMMU_BASE+0x20,(1U<<30)|(1U<<27)|(ext<<8)|8U);
  for(unsigned i=3;i<7;i++) {set(&m,QUSB_SMMU_BASE+0x800+4*i,(ext?0:0x80000000U)|QUSB_STREAM_ID);set(&m,QUSB_SMMU_BASE+0xc00+4*i,1|(ext<<10));}
  assert(install_exact(&m,&l,&p)==QusbDomainHandoffRefused&&!m.writes);
  assert(l.stream.matches==5&&l.stream.recorded==4&&l.stream.truncated&&l.stream.complete);total++;
  setup(&m,&l,pt,ext);p=platform(&m);p.read32=unstable_scan;scan_reads=0;
  assert(install_exact(&m,&l,&p)==QusbDomainOwnershipChanged&&!m.writes&&!l.stream.complete&&l.stream.reason==QUD_STREAM_CHANGED);total++;
  setup(&m,&l,pt,ext);p=platform(&m);p.read32=unreadable_scan;
  assert(install_exact(&m,&l,&p)==QusbDomainReadFailed&&!m.writes&&!l.stream.complete&&l.stream.reason==QUD_STREAM_READ_FAILED);total++;
  /* A leased existing slot needs no spare SMR slot. Never choose its old CB. */
  setup(&m,&l,pt,ext);p=platform(&m);
  for(unsigned i=0;i<4;i++)if(i!=2) {set(&m,QUSB_SMMU_BASE+0x800+4*i,(ext?0:0x80000000U)|(0x100U+i));set(&m,QUSB_SMMU_BASE+0xc00+4*i,2|(ext<<10));}
  m.initial_count=m.count;memcpy(m.initial,m.cells,sizeof(m.cells));
  assert(install_exact(&m,&l,&p)==QusbDomainOkay&&l.cb==3&&l.index==2);
  assert(QcomUsbDomainRestore(&p,&l)==0);restored(&m);total++;
  setup(&m,&l,pt,ext);p=platform(&m);set(&m,QUSB_SMMU_BASE+0x83000,1);
  assert(install_exact(&m,&l,&p)==QusbDomainNoBank&&!m.writes&&!l.active&&l.stream.selected_cb==0xffffffffU);total++;
  for(unsigned kind=1;kind<=9;kind++) {
   setup(&m,&l,pt,ext);p=platform(&m);assert(install_exact(&m,&l,&p)==0);
   race_kind=kind;race_when=1;race_done=0;p.read32=raced32;before=m.writes;
   assert(QcomUsbDomainRestore(&p,&l)!=0&&l.active&&m.writes==before);total++;
  }
 }
 /* A real rejected domain observation is consumed by the actual SXNU/C
  * diagnostic provider -> Python test, rather than inventing a host response. */
 const char *fixture=getenv("QUD_STREAM_FIXTURE");
 if(fixture) {
  model_forced_a64=0;setup(&m,&l,pt,0);p=platform(&m);
  set(&m,QUSB_SMMU_BASE+0x808,0x80000040U|(3U<<16));
  assert(install_exact(&m,&l,&p)==QusbDomainHandoffRefused&&!m.writes);
  FILE *f=fopen(fixture,"wb");assert(f&&fwrite(&l.stream,1,sizeof(l.stream),f)==sizeof(l.stream));assert(!fclose(f));
 }
 free(pt);printf("PASS %u exact-stream ownership/rollback/race cases, legacy+EXIDS and forced TCR2 views; active/shared/masked/type/unproven rejected; no old bank/global/bypass writes\n",total);
}
