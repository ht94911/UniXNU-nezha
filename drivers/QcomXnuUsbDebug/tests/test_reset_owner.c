/* SPDX-License-Identifier: MIT
 * Policy/control/worker bodies are extracted verbatim from production sources.
 * Only OS, PE owner and CDC hardware operations below are models. */
#include <assert.h>
#include <stdint.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "include/QcomXnuUsbDebug.h"
#include "include/QcomUsbDiagnostic.h"
#include "kernel/QcomUsbControl.h"
#include "kernel/QcomUsbScreenshot.h"
#include "kernel/QcomUsbBuffer.h"
#define QUD_PSCI_SMC_RESET 0
#define QUD_EXISTING_PE_RESET_OWNER 1
#define KERN_SUCCESS 0
#define THREAD_NULL 0
#define PROCESSOR_NULL 0
#define THREAD_CONTINUE_NULL 0
typedef int processor_t;typedef int thread_t;typedef int wait_result_t;typedef int kern_return_t;
static unsigned control_started,control_enabled,control_hook_owned,control_reboot_requested;
static unsigned control_reboot_taken,control_reboot_armed,control_rejected,control_failures;
static uint32_t control_reboot_seq,control_reboot_generation;
static uint64_t control_reboot_session;
static int (*control_restart_owner)(unsigned int);
int (*PE_halt_restart)(unsigned int);
static struct {struct qcom_usb_debug_status status;void *core;unsigned core_initialized;} native;
static struct {struct sxnu_control_state state;uint64_t seed;} usb_control_context;
static uint8_t log_data[4096];static struct soc_usb_buffer usb_log_buffer={.data=log_data,.capacity=sizeof(log_data)};
static unsigned wire_pending,blocked,drain_failure,generation=1,allow_acquire=1,boot_gate=1,ctl_gate=1;
static int persist=1,persist_present=1,test_consumer_present=1;
static unsigned reboot_mode,direct_calls,after_arm_injection,nz_reason;
static jmp_buf direct_reset_exit;
#define R_RESTART 3
static unsigned create_failure,wrong_cpu,reboot_calls,spawn_calls,guard;
static unsigned reboot_state;static int master_cpu;static uint64_t ticks;
static char last_reply[SXNU_CONTROL_REPLY_BYTES];
static int nz_halt_restart(unsigned type){(void)type;assert(!"model must not invoke physical reset");return -1;}
static int foreign_owner(unsigned type){(void)type;return -1;}
static void __attribute__((noreturn)) nz_psci_reset(void){assert(!guard);direct_calls++;longjmp(direct_reset_exit,1);}
static int qcom_usb_control_halt_restart(unsigned type){(void)type;assert(!"SMC disabled");return -1;}
static uint64_t counter(void){ticks+=1000;return ticks;}
uint64_t qcom_usb_debug_ticks(void){return counter();}
static unsigned public_phase(void){return native.status.phase;}
static int acquire(uint64_t *flags){*flags=0;if(!allow_acquire)return 0;assert(!guard);guard=1;return 1;}
static void release(uint64_t flags){(void)flags;assert(guard);guard=0;}
static void delay_us(void *cookie,unsigned us){(void)cookie;ticks+=us;}
static void control_rotate_session_owned(void){sxnu_control_state_reset(&usb_control_context.state,7,generation);}
static unsigned dwc3_rx_generation(void *core){(void)core;return generation;}
static int dwc3_ready(void *core){(void)core;return 1;}
static unsigned dwc3_queued(void *core){(void)core;return wire_pending;}
static size_t dwc3_queue(void *core,const void *p,size_t n){(void)core;(void)p;assert(guard);wire_pending+=(unsigned)n;return n;}
static char *append_text(char *p,const char *s){while(*s)*p++=*s++;return p;}
static char *append_decimal(char *p,uint64_t n){char s[32];snprintf(s,sizeof(s),"%llu",(unsigned long long)n);return append_text(p,s);}
static int poll_owned(void){assert(guard);if(!drain_failure)wire_pending=0;return 1;}
static void buffer_status_owned(void){native.status.buffer_pending=soc_usb_buffer_pending(&usb_log_buffer);native.status.transport_pending=wire_pending;}
static size_t control_reply_queue(const char *p,size_t n){if(blocked)return 0;assert(n<sizeof(last_reply));memcpy(last_reply,p,n);last_reply[n]=0;wire_pending+=(unsigned)n;return n;}
static size_t control_reply_hello(char *p,size_t n,const struct sxnu_control_frame *f){(void)p;(void)n;(void)f;return 0;}
static size_t control_reply_ping(char *p,size_t n,const struct sxnu_control_frame *f,const struct qcom_usb_debug_status *s){(void)s;return control_reply_hello(p,n,f);}
static size_t control_reply_status(char *p,size_t n,const struct sxnu_control_frame *f,const struct qcom_usb_debug_status *s){return control_reply_ping(p,n,f,s);}
int qcom_usb_diag_enqueue(uint64_t a,uint32_t b,const struct qud_diag_request *c,uint32_t d){(void)a;(void)b;(void)c;(void)d;return 0;}
int qcom_usb_diag_result(uint64_t a,uint32_t b,uint32_t c,struct qud_diag_view *d){(void)a;(void)b;(void)c;(void)d;return QUD_UNSUPPORTED;}
static int PE_parse_boot_argn(const char *key,void *out,int bytes){
 assert(bytes==4);
 if(!strcmp(key,"qcom-usb-ctl")){*(int *)out=ctl_gate;return 1;}
 if(!strcmp(key,"nezha-usb-reboot")){*(int *)out=boot_gate;return 1;}
 assert(!strcmp(key,"sheng-data-persist"));
 if(control_reboot_armed==1){
  if(after_arm_injection==1)generation++;
  if(after_arm_injection==2)PE_halt_restart=foreign_owner;
  if(after_arm_injection==3)wire_pending=1;
 }
 *(int *)out=persist;return persist_present;
}
static int cpu_to_processor(int cpu){assert(!cpu);return 1;}
static int current_thread(void){return 1;}
static void thread_set_thread_name(int t,const char *n){(void)t;(void)n;}
static void thread_bind(int cpu){(void)cpu;}
static void thread_block(int continuation){(void)continuation;}
static int cpu_number(void){return wrong_cpu?1:0;}
static void thread_deallocate(thread_t t){(void)t;}
static void thread_terminate_self(void){}
static int kernel_thread_start(void (*fn)(void *,wait_result_t),void *arg,thread_t *t){spawn_calls++;if(create_failure)return -77;*t=1;fn(arg,0);return 0;}
static int reboot_kernel(int options,char *message){assert(!guard&&!options&&!message);reboot_calls++;return -99;}
#define kprintf(...) ((void)0)
#include "reset-production.inc"
static void request(uint64_t session){struct sxnu_control_frame f={.session=session,.seq=1,.verb=SXNU_CONTROL_VERB_REBOOT};control_handle_frame(&f,&native.status,generation);}
int main(int argc,char **argv){
 assert(argc==2);const char *mode=argv[1];native.status.phase=QCOM_USB_DEBUG_ACTIVE;native.status.counter_frequency=1000000;native.core=(void *)1;native.core_initialized=1;PE_halt_restart=nz_halt_restart;
 if(!strncmp(mode,"direct-",7))boot_gate=2;
 if(!strcmp(mode,"direct-no-persist"))persist_present=0;
 if(!strcmp(mode,"direct-writable"))persist=2;
 if(!strcmp(mode,"direct-no-mode"))boot_gate=3;
 if(!strcmp(mode,"direct-no-control"))ctl_gate=0;
 if(!strcmp(mode,"direct-no-consumer"))test_consumer_present=0;
 if(!strcmp(mode,"direct-old-generation"))after_arm_injection=1;
 if(!strcmp(mode,"direct-owner-after-arm"))after_arm_injection=2;
 if(!strcmp(mode,"direct-queue-after-arm"))after_arm_injection=3;
 if(!strcmp(mode,"direct-drain-fail"))drain_failure=1;
 if(!strcmp(mode,"disabled"))boot_gate=0;
 if(!strcmp(mode,"control-disabled"))ctl_gate=0;
 if(!strcmp(mode,"unknown-owner"))PE_halt_restart=foreign_owner;
 assert(!qcom_usb_debug_control_use_restart_owner(foreign_owner)||PE_halt_restart==foreign_owner);
 /* Do not use unqualified arbitrary API caller as board policy. Reset the test registration. */
 control_restart_owner=0;
 start_control();assert(PE_halt_restart==(!strcmp(mode,"unknown-owner")?foreign_owner:nz_halt_restart));
 if(!strcmp(mode,"direct-no-persist")||!strcmp(mode,"direct-writable")||!strcmp(mode,"direct-no-mode")||!strcmp(mode,"direct-no-control")){
  assert(!qcom_usb_debug_control_reset_available());assert(nezha_log_usb_direct_reset()<0);assert(!direct_calls&&!reboot_calls);goto done;
 }
 if(!strcmp(mode,"direct-no-request")){assert(nezha_log_usb_direct_reset()==-10&&!direct_calls);goto done;}
 if(!strcmp(mode,"control-disabled")){assert(!qcom_usb_debug_control_reset_available()&&!control_enabled);start_reboot_once();assert(!spawn_calls);goto done;}
 if(!strcmp(mode,"changed-before-request")){PE_halt_restart=foreign_owner;assert(!qcom_usb_debug_control_reset_available());request(7);assert(!control_reboot_requested&&strstr(last_reply,"nohook"));start_reboot_once();assert(!spawn_calls);goto done;}
 if(!strcmp(mode,"registration-late")){assert(!qcom_usb_debug_control_use_restart_owner(nz_halt_restart));goto done;}
 if(!strcmp(mode,"disabled")||!strcmp(mode,"unknown-owner")){
  assert(!qcom_usb_debug_control_reset_available());request(7);assert(!control_reboot_requested&&strstr(last_reply,"nohook"));start_reboot_once();assert(!spawn_calls);goto done;
 }
 assert(qcom_usb_debug_control_reset_available());
 if(!strcmp(mode,"old-session")){request(8);assert(!control_reboot_requested);start_reboot_once();assert(!spawn_calls);goto done;}
 if(!strcmp(mode,"backpressure")){blocked=1;request(7);assert(!control_reboot_requested&&usb_control_context.state.last_seq==0);blocked=0;}
 request(7);assert(control_reboot_requested&&strstr(last_reply,"state=queued"));
 if(!strcmp(mode,"direct-no-arm")){assert(nezha_log_usb_direct_reset()==-10&&!direct_calls);goto done;}
 if(!strcmp(mode,"direct-arm-once")){assert(qcom_usb_debug_control_take_reboot());assert(qcom_usb_debug_wait_drained(2000));assert(qcom_usb_debug_control_arm_reboot());assert(!qcom_usb_debug_control_arm_reboot());assert(qcom_usb_debug_control_consume_reboot());assert(!qcom_usb_debug_control_arm_reboot()&&!qcom_usb_debug_control_consume_reboot());goto done;}
 if(!strcmp(mode,"changed-owner")){PE_halt_restart=foreign_owner;assert(!qcom_usb_debug_control_reset_available());}
 if(!strcmp(mode,"old-generation")){generation=2;control_rotate_session_owned();}
 if(!strcmp(mode,"pending-arm")){assert(qcom_usb_debug_control_take_reboot());assert(!qcom_usb_debug_control_arm_reboot());goto done;}
 if(!strcmp(mode,"drain-fail"))drain_failure=1;
 if(!strcmp(mode,"create-fail"))create_failure=1;
 if(!strcmp(mode,"wrong-cpu"))wrong_cpu=1;
 if(!setjmp(direct_reset_exit)){start_reboot_once();}else{
  assert(!strcmp(mode,"direct-success")||!strcmp(mode,"direct-consume-once"));
  assert(direct_calls==1&&!reboot_calls&&spawn_calls==1&&control_reboot_armed==2);
  assert(PE_halt_restart==nz_halt_restart&&nz_reason==R_RESTART);
  assert(!qcom_usb_debug_control_consume_reboot()&&!qcom_usb_debug_control_arm_reboot());
  assert(nezha_log_usb_direct_reset()==-10&&direct_calls==1);goto done;
 }
 assert(strcmp(mode,"direct-success")&&strcmp(mode,"direct-consume-once"));
 assert(spawn_calls==1);assert(!control_reboot_requested&&!control_reboot_armed&&!direct_calls);
 if(!strcmp(mode,"success")||!strcmp(mode,"backpressure"))assert(reboot_calls==1);else assert(!reboot_calls);
 assert(PE_halt_restart==((!strcmp(mode,"changed-owner")||!strcmp(mode,"direct-owner-after-arm"))?foreign_owner:nz_halt_restart));
done:
 assert(!guard);printf("PASS %s: normal_shutdown_calls=%u, direct_reset_calls=%u, separate_threads=%u, PE owner preserved\n",mode,reboot_calls,direct_calls,spawn_calls);return 0;
}
