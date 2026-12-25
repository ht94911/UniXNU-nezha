/* SPDX-License-Identifier: MIT
 * Includes the production native C adapter, with only CPU instructions/OS
 * declarations replaced by check_init_context.py. Fake map represents an
 * allocating/blocking XNU call and interrupts it with real public entrances.
 * DWC3/domain algorithms are unchanged and have separate existing checks.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
static _Thread_local uint64_t test_daif;
static uint64_t test_ticks;
static _Thread_local unsigned test_cpu, test_irq_context;
static uint64_t test_counter(void) { test_ticks += 50; return test_ticks; }
static void test_yield(void);
#include "native-host.inc"
int master_cpu;
int (*PE_halt_restart)(unsigned int);
static unsigned maps, unmaps, mutations, callbacks, polls, stop_calls, restore_calls, injections;
static unsigned fail_map, qualify_fail, halt_fail, core_fail, start_fail, poll_fail, stop_fail, domain_fail;
static unsigned host_ready = 3, disabled;
static unsigned concurrent_mode, observer_done;
static uint8_t gcc_memory[QUD_GCC_BYTES] __attribute__((aligned(4096)));
static uint8_t usb_memory[QUD_DWC3_BYTES] __attribute__((aligned(4096)));
static uint8_t smmu_memory[QUD_SMMU_BYTES] __attribute__((aligned(4096)));
static uintptr_t live_maps[3], unmap_order[3];

int cpu_number(void) { return (int)test_cpu; }
int ml_get_interrupts_enabled(void) { return !(test_daif & 0x80); }
int ml_at_interrupt_context(void) { return (int)test_irq_context; }
static void normal_contract(void)
{
 assert(ml_get_interrupts_enabled() && !(test_daif & 0x40));
 assert(!usb_busy && usb_preparing && !test_irq_context);
}
static void test_yield(void)
{
 if(usb_preparing) normal_contract();
}
static void preparing_observers(void)
{
 struct qcom_usb_debug_status status = {0};
 unsigned before = polls, count = maps;
 assert(usb_preparing && public_phase() != QCOM_USB_DEBUG_ACTIVE);
 qcom_usb_debug_get_status(&status);
 assert(status.phase == QCOM_USB_DEBUG_PREPARING || status.phase == QCOM_USB_DEBUG_STOPPING);
 assert(status.buffer_capacity == SOC_USB_LOG_BUFFER_BYTES);
 assert(!qcom_usb_debug_init() && maps == count);
 qcom_usb_debug_poll();qcom_usb_debug_putc('x');qcom_usb_debug_enqueue_putc('y');
 qcom_usb_debug_panic_prepare();qcom_usb_debug_panic_drain();
 qcom_usb_debug_worker_ready();qcom_usb_debug_control_work();
 assert(!qcom_usb_debug_control_start() && !qcom_usb_debug_stop());
 assert(!qcom_usb_debug_wait_drained(1) && !qcom_usb_debug_try_record("z",1));
 assert(polls == before && !usb_worker_ready && maps == count);
 /* A real IRQ on the preparing CPU may log/query but never touch hardware. */
 uint64_t saved = test_daif;test_daif |= 0xc0;test_irq_context=1;
 qcom_usb_debug_putc('i');qcom_usb_debug_poll();qcom_usb_debug_panic_drain();
 assert(!qcom_usb_debug_init());test_daif=saved;test_irq_context=0;
 /* Other CPU gets only a stable published snapshot; reentry cannot map. */
 test_cpu=1;qcom_usb_debug_get_status(&status);assert(status.phase==public_phase());
 assert(!qcom_usb_debug_init());qcom_usb_debug_poll();test_cpu=0;
 /* Contended snapshot has an explicit busy status, not silent zero-success. */
 uint64_t flags;assert(state_acquire(&flags));
 qcom_usb_debug_get_status(&status);assert(status.error==QCOM_USB_DEBUG_STATUS_BUSY);
 state_release(flags);
 assert(test_daif==saved && polls==before);injections++;
}
int PE_parse_boot_argn(const char *name,void *out,int n)
{
 assert(n==4);normal_contract();
 if(strcmp(name,"qcom-usb-debug"))return 0;
 *(int *)out=disabled?0:1;return 1;
}
static void *parallel_observer(void *unused)
{
 (void)unused;test_cpu=1;
 for(unsigned i=0;i<2000;i++) {
  struct qcom_usb_debug_status s={0};qcom_usb_debug_get_status(&s);
  assert(s.phase==QCOM_USB_DEBUG_PREPARING);
  assert(s.error==0||s.error==QCOM_USB_DEBUG_STATUS_BUSY);
  assert(!qcom_usb_debug_init());qcom_usb_debug_poll();qcom_usb_debug_putc('p');
  qcom_usb_debug_panic_drain();assert(!test_daif);
 }
 __atomic_store_n(&observer_done,1u,__ATOMIC_RELEASE);return 0;
}
static uintptr_t modeled_io_map(uintptr_t physical,size_t bytes)
{
 normal_contract();maps++;preparing_observers();
 if(concurrent_mode&&maps==1) {
  pthread_t thread;assert(!pthread_create(&thread,0,parallel_observer,0));
  while(!__atomic_load_n(&observer_done,__ATOMIC_ACQUIRE))publish_preparing();
  assert(!pthread_join(thread,0));assert(!polls&&!test_daif&&!usb_busy);
 }
 if(maps==fail_map)return 0;
 void *result=0;unsigned slot;
 if(physical==QUSB_GCC_BASE) {result=gcc_memory;slot=0;assert(bytes==sizeof(gcc_memory));}
 else if(physical==QUSB_DWC3_BASE) {result=usb_memory;slot=1;assert(bytes==sizeof(usb_memory));}
 else {result=smmu_memory;slot=2;assert(physical==QUSB_SMMU_BASE&&bytes==sizeof(smmu_memory));}
 assert(!live_maps[slot]);live_maps[slot]=(uintptr_t)result;
 return (uintptr_t)result;
}
uintptr_t ml_io_map(uintptr_t physical,size_t bytes)
{
#if QUD_XNU_IO_MAP_UNMAPPABLE
 assert(!"permanent mapping used in removable-map profile");
#endif
 return modeled_io_map(physical,bytes);
}
uintptr_t ml_io_map_unmappable(uintptr_t physical,size_t bytes,unsigned int flags)
{
 assert(QUD_XNU_IO_MAP_UNMAPPABLE && flags==VM_WIMG_IO);
 return modeled_io_map(physical,bytes);
}
void ml_io_unmap(uintptr_t address,size_t bytes)
{
 normal_contract();preparing_observers();assert(unmaps<3);unmap_order[unmaps++]=address;
 unsigned slot=address==(uintptr_t)gcc_memory?0:address==(uintptr_t)usb_memory?1:2;
 assert(live_maps[slot]==address);assert(bytes==(slot?QUD_DWC3_BYTES:QUD_GCC_BYTES));live_maps[slot]=0;
}
uintptr_t ml_static_vtop(uintptr_t address)
{
 normal_contract();
 if(address>=(uintptr_t)usb_dma&&address<(uintptr_t)usb_dma+sizeof(usb_dma))
  return 0x90000000+(address-(uintptr_t)usb_dma);
 assert(address>=(uintptr_t)usb_tables&&address<(uintptr_t)usb_tables+sizeof(usb_tables));
 return 0x91000000+(address-(uintptr_t)usb_tables);
}
QUSB_RESULT QcomUsbInspectInherited(QUSB_READ32 read,void *cookie,QUSB_INHERITED *v)
{
 normal_contract();preparing_observers();callbacks++;
 QUSB_U32 value;assert(read(cookie,QUSB_GCC_BASE,&value));
 memset(v,0,sizeof(*v));v->gctl=2u<<12;
 return qualify_fail?QusbBadArgument:QusbQualified;
}
QUSB_DOMAIN_RESULT QcomUsbDomainInstall(const QUSB_DOMAIN_PLATFORM *p,void *tables,QUSB_U64 table_pa,
 QUSB_U32 tb,QUSB_U64 dma_pa,QUSB_U32 db,QUSB_DOMAIN_LEASE *l)
{
 normal_contract();preparing_observers();callbacks++;mutations++;
 assert(p&&tables&&tb==sizeof(usb_tables)&&db==sizeof(usb_dma));
 l->active=1;l->iova=QUSB_DOMAIN_IOVA;l->dma_pa=dma_pa;l->table_pa=table_pa;
 l->cb=1;l->index=0;l->stream_count=128;l->cb_base=QUSB_SMMU_BASE+0x81000;l->original_cr0=0x400;
 *(uint32_t *)(smmu_memory+0x81000)=1;*(uint32_t *)(smmu_memory+0xc00)=1;
 return domain_fail?QusbDomainBadArgument:QusbDomainOkay;
}
QUSB_DOMAIN_RESULT QcomUsbDomainInstallExactUsb(const QUSB_DOMAIN_PLATFORM *p,void *t,QUSB_U64 tp,
 QUSB_U32 tb,QUSB_U64 d,QUSB_U32 db,QUSB_U32 owner,QUSB_DOMAIN_LEASE *l)
{assert(owner==QUSB_STREAM_ID);return QcomUsbDomainInstall(p,t,tp,tb,d,db,l);}
QUSB_DOMAIN_RESULT QcomUsbDomainRestore(const QUSB_DOMAIN_PLATFORM *p,QUSB_DOMAIN_LEASE *l)
{normal_contract();assert(p);restore_calls++;l->active=0;return QusbDomainOkay;}
int QcomUsbDomainWriteAllowed(const QUSB_DOMAIN_LEASE *l,QUSB_U64 a,QUSB_U64 v,QUSB_U32 width)
{(void)l;(void)a;(void)v;(void)width;return 1;}
size_t dwc3_context_bytes(void) { return DWC3_CONTEXT_BYTES; }
int dwc3_init(void *context,size_t n,const struct dwc3_platform *p,const struct dwc3_identity *id,
 void *dma,uint64_t address,size_t bytes)
{
 normal_contract();preparing_observers();callbacks++;
 assert(context&&n==sizeof(usb_context)&&id&&dma&&address==QUSB_DOMAIN_IOVA&&bytes==sizeof(usb_dma));
 p->barrier(p->cookie);p->delay_us(p->cookie,1000);p->dma_sync(p->cookie,dma,64,DWC3_TO_DEVICE);
 p->trace(p->cookie,DWC3_TRACE_COMMAND,1,2);return core_fail?-2:0;
}
int dwc3_start(struct dwc3 *d)
{normal_contract();assert(d);preparing_observers();callbacks++;return start_fail?-3:0;}
int dwc3_poll(struct dwc3 *d,unsigned budget)
{
 normal_contract();assert(d&&budget<=64);polls++;if(polls==1||polls%1000==0)preparing_observers();
 return poll_fail?-4:0;
}
int dwc3_ready(const struct dwc3 *d){assert(d);return host_ready&&polls>=host_ready;}
int dwc3_stop(struct dwc3 *d){normal_contract();preparing_observers();assert(d);stop_calls++;return stop_fail?-5:0;}
size_t dwc3_queue(struct dwc3 *d,const void *p,size_t n){normal_contract();assert(d&&p);return n;}
size_t dwc3_queued(const struct dwc3 *d){(void)d;return 0;}
uint64_t dwc3_dropped(const struct dwc3 *d){(void)d;return 0;}
size_t dwc3_rx_pending(const struct dwc3 *d){(void)d;return 0;}
uint64_t dwc3_rx_overflow(const struct dwc3 *d){(void)d;return 0;}
uint32_t dwc3_rx_generation(const struct dwc3 *d){(void)d;return 1;}
size_t dwc3_read(struct dwc3 *d,void *p,size_t n){(void)d;(void)p;(void)n;return 0;}
void dwc3_progress(const struct dwc3 *d,struct dwc3_progress *p){(void)d;memset(p,0,sizeof(*p));}
int qcom_usb_diag_enqueue(uint64_t a,uint32_t b,const struct qud_diag_request *c,uint32_t d)
{(void)a;(void)b;(void)c;(void)d;return 0;}
int qcom_usb_diag_result(uint64_t a,uint32_t b,uint32_t c,struct qud_diag_view *d)
{(void)a;(void)b;(void)c;(void)d;return QUD_UNSUPPORTED;}

int main(int argc,char **argv)
{
 assert(argc==2);const char *mode=argv[1];
 *(uint32_t *)(usb_memory+USB_DSTS)=USB_HALTED;
 *(uint32_t *)(usb_memory+USB_GHWPARAMS0)=48u<<24;
 *(uint32_t *)smmu_memory=0x400;
 if(!strncmp(mode,"map",3))fail_map=(unsigned)atoi(mode+3);
 else if(!strcmp(mode,"qualify"))qualify_fail=1;
 else if(!strcmp(mode,"halt")){halt_fail=1;*(uint32_t *)(usb_memory+USB_DSTS)=0;}
 else if(!strcmp(mode,"domain"))domain_fail=1;
 else if(!strcmp(mode,"core"))core_fail=1;
 else if(!strcmp(mode,"start"))start_fail=1;
 else if(!strcmp(mode,"poll"))poll_fail=1;
 else if(!strcmp(mode,"failed-cleanup")){poll_fail=1;stop_fail=1;}
 else if(!strcmp(mode,"no-host"))host_ready=0;
 else if(!strcmp(mode,"disabled"))disabled=1;
 else if(!strcmp(mode,"concurrent"))concurrent_mode=1;
 else assert(!strcmp(mode,"success")||!strcmp(mode,"context"));
 if(!strcmp(mode,"context")) {
  test_daif=0x80;assert(!qcom_usb_debug_init()&&!maps&&public_phase()==0&&test_daif==0x80);
  test_daif=0;test_irq_context=1;assert(!qcom_usb_debug_init()&&!maps&&public_phase()==0);
  test_irq_context=0;test_cpu=1;assert(!qcom_usb_debug_init()&&!maps&&public_phase()==0);test_cpu=0;
 }
 int ret=qcom_usb_debug_init();struct qcom_usb_debug_status status;
 qcom_usb_debug_get_status(&status);assert(!usb_preparing&&!usb_busy&&!test_daif);
 unsigned count=maps,free_count=unmaps;
 assert(qcom_usb_debug_init()==ret&&maps==count&&unmaps==free_count);
 if(fail_map) {
  assert(!ret&&maps==fail_map&&unmaps==fail_map-1&&status.error==QCOM_USB_DEBUG_MAP_FAILED);
  assert(!native.gcc_va&&!native.usb_va&&!native.smmu_va&&!mutations&&!polls);
  if(unmaps==2)assert(unmap_order[0]==(uintptr_t)usb_memory&&unmap_order[1]==(uintptr_t)gcc_memory);
 } else if(disabled)assert(!ret&&!maps&&!unmaps&&status.phase==QCOM_USB_DEBUG_DISABLED);
 else if(qualify_fail)assert(!ret&&maps==3&&unmaps==3&&!mutations&&status.phase==QCOM_USB_DEBUG_REFUSED);
 else if(halt_fail||domain_fail||core_fail||start_fail||poll_fail) {
  assert(!ret&&maps==3&&!unmaps&&status.phase==QCOM_USB_DEBUG_REFUSED);
  if(stop_fail)assert(status.stop_failed&&native.lease.active&&status.phy_owned);
  else if(!halt_fail)assert(!native.lease.active);
 } else {
  assert(ret&&maps==3&&!unmaps&&status.phase==QCOM_USB_DEBUG_ACTIVE&&polls>=host_ready);
  if(!host_ready)assert(test_ticks>=5000000&&polls>1000);
  assert(qcom_usb_debug_stop()&&!usb_preparing&&!test_daif);
  qcom_usb_debug_get_status(&status);assert(status.phase==QCOM_USB_DEBUG_STOPPED);
  assert(!qcom_usb_debug_init()&&maps==3&&!unmaps&&!native.lease.active);
 }
 /* All refusals leave console CPU queue available; original log sink is not
  * replaced by these calls. Nothing maps/polls again on new log output. */
 count=maps;unsigned before=polls;qcom_usb_debug_putc('f');qcom_usb_debug_get_status(&status);
 assert(maps==count&&polls==before);
 printf("PASS %s: maps=%u unmaps=%u polls=%u injected=%u ticks=%llu IRQ enabled/no guard at allocation, callbacks, long poll and rollback; original log queue survives\n",
  mode,maps,unmaps,polls,injections,(unsigned long long)test_ticks);
}
