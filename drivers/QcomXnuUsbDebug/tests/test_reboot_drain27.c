/* SPDX-License-Identifier: MIT
 * Production bodies are extracted from QcomXnuUsbDebug and Nezha27UsbControl.
 * USB completion, OS calls and the final PSCI are models, never device I/O. */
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
typedef int processor_t; typedef int thread_t; typedef int wait_result_t;
static unsigned control_started,control_enabled,control_hook_owned,control_reboot_requested;
static unsigned control_reboot_taken,control_reboot_armed,control_rejected,control_failures;
static uint32_t control_reboot_seq,control_reboot_generation;
static uint64_t control_reboot_session;
static int (*control_restart_owner)(unsigned int);
int (*PE_halt_restart)(unsigned int);
static struct {struct qcom_usb_debug_status status;void *core;unsigned core_initialized;} native;
static struct {struct sxnu_control_state state;struct sxnu_control_parser parser;uint64_t seed;} usb_control_context;
static uint8_t log_data[65536], received[4u*1024u*1024u];
static struct soc_usb_buffer usb_log_buffer={.data=log_data,.capacity=sizeof(log_data)};
static size_t received_bytes;
static unsigned wire_pending,generation=1,ready=1,guard,guard_busy,guard_forever,buffer_busy;
static unsigned drain_failure,poll_failure,continuous,inject_during,inject_after,polls,wrong_cpu;
static unsigned mode,prepared,reboot_state,nezha27_usb_snapshot_registered,nezha27_usb_reset_owner_ready;
static unsigned nezha27_usb_reset_phase,native_data_persist_state;
static uint64_t native_data_persist_writes;
static unsigned boot_gate=2,ctl_gate=1,persist,create_failure,spawn_calls,reset_calls,shutdown_calls;
static int master_cpu,boot_cpu_id;
static uint64_t ticks;
static jmp_buf reset_exit;
static char last_reply[SXNU_CONTROL_REPLY_BYTES],notice_text[256];
static int foreign_owner(unsigned type){(void)type;return -1;}
static void __attribute__((noreturn)) psci_reset(void){assert(!guard);reset_calls++;longjmp(reset_exit,1);}
static int qcom_usb_control_halt_restart(unsigned type){(void)type;assert(!"module SMC disabled");return -1;}
static int cpu_number(void){return wrong_cpu?1:0;}
static uint64_t counter(void){ticks+=1000;return ticks;}
uint64_t qcom_usb_debug_ticks(void){return counter();}
static unsigned public_phase(void){return native.status.phase;}
static int acquire(uint64_t *flags){
 *flags=0;if(guard_forever||wrong_cpu)return 0;
 if(guard_busy){guard_busy--;return 0;} assert(!guard);guard=1;return 1;
}
static void release(uint64_t flags){(void)flags;assert(guard);guard=0;}
static void delay_us(void *cookie,unsigned us){
 (void)cookie;assert(!guard);ticks+=us;
 if(buffer_busy){buffer_busy=0;usb_log_buffer.busy=0;}
}
static unsigned dwc3_rx_generation(void *core){(void)core;return generation;}
static int dwc3_ready(void *core){(void)core;return ready;}
static unsigned dwc3_queued(void *core){(void)core;return wire_pending;}
static size_t dwc3_queue(void *core,const void *p,size_t n){
 (void)core;assert(guard);wire_pending+=(unsigned)n;
 assert(n<sizeof(notice_text));memcpy(notice_text,p,n);notice_text[n]=0;return n;
}
static size_t sink(void *cookie,const void *p,size_t n){
 (void)cookie;assert(guard);assert(received_bytes+n<=sizeof(received));
 memcpy(received+received_bytes,p,n);received_bytes+=n;wire_pending+=(unsigned)n;return n;
}
static int poll_owned(void){
 assert(guard);polls++;
 if(poll_failure)return 0;
 if(!drain_failure){soc_usb_buffer_drain(&usb_log_buffer,sink,0,2048);wire_pending=0;}
 if(continuous){uint8_t bytes[2048];memset(bytes,'L',sizeof(bytes));(void)soc_usb_buffer_write(&usb_log_buffer,bytes,sizeof(bytes));}
 if(polls==3){
  if(inject_during==1)generation++;
  if(inject_during==2)PE_halt_restart=foreign_owner;
  if(inject_during==3)usb_control_context.state.session++;
  if(inject_during==4)control_reboot_requested=0;
 }
 return 1;
}
static void buffer_status_owned(void){native.status.buffer_pending=soc_usb_buffer_pending(&usb_log_buffer);native.status.transport_pending=wire_pending;}
static size_t control_reply_queue(const char *p,size_t n){assert(n<sizeof(last_reply));memcpy(last_reply,p,n);last_reply[n]=0;wire_pending+=(unsigned)n;return n;}
static size_t control_reply_hello(char *p,size_t n,const struct sxnu_control_frame *f){(void)p;(void)n;(void)f;return 0;}
static size_t control_reply_ping(char *p,size_t n,const struct sxnu_control_frame *f,const struct qcom_usb_debug_status *s){(void)s;return control_reply_hello(p,n,f);}
static size_t control_reply_status(char *p,size_t n,const struct sxnu_control_frame *f,const struct qcom_usb_debug_status *s){return control_reply_ping(p,n,f,s);}
int qcom_usb_diag_enqueue(uint64_t a,uint32_t b,const struct qud_diag_request *c,uint32_t d){(void)a;(void)b;(void)c;(void)d;return 0;}
int qcom_usb_diag_result(uint64_t a,uint32_t b,uint32_t c,struct qud_diag_view *d){(void)a;(void)b;(void)c;(void)d;return QUD_UNSUPPORTED;}
static int PE_parse_boot_argn(const char *key,void *out,int bytes){
 assert(bytes==4);
 if(!strcmp(key,"qcom-usb-ctl")){*(unsigned *)out=ctl_gate;return 1;}
 if(!strcmp(key,"nezha-usb-reboot")){*(unsigned *)out=boot_gate;return 1;}
 assert(!strcmp(key,"sheng-data-persist"));
 if(control_reboot_armed==1){
  if(inject_after==1)PE_halt_restart=foreign_owner;
  if(inject_after==2)wire_pending=1;
  if(inject_after==3)assert(soc_usb_buffer_write(&usb_log_buffer,"late console",12)==0);
  if(inject_after==4)generation++;
 }
 *(unsigned *)out=persist;return 1;
}
static int cpu_to_processor(int cpu){assert(!cpu);return 1;}
static int current_thread(void){return 1;}
static void thread_set_thread_name(int t,const char *n){(void)t;(void)n;}
static void thread_bind(int cpu){(void)cpu;}
static void thread_block(int continuation){(void)continuation;}
static void thread_deallocate(thread_t t){(void)t;}
static void thread_terminate_self(void){}
static int kernel_thread_start(void (*fn)(void *,wait_result_t),void *arg,thread_t *t){spawn_calls++;if(create_failure)return -77;*t=1;fn(arg,0);return 0;}
static int reboot_kernel(int options,char *message){assert(!guard&&!options&&!message);shutdown_calls++;return -99;}
static int capture_snapshot(void *cookie,uint8_t *rgb,size_t capacity,uint32_t *w,uint32_t *h){(void)cookie;(void)rgb;(void)capacity;(void)w;(void)h;return 0;}
#include "reboot27-production.inc"
static void request(uint64_t session){struct sxnu_control_frame f={.session=session,.seq=1,.verb=SXNU_CONTROL_VERB_REBOOT};control_handle_frame(&f,&native.status,generation);}
static void assert_resumed(void){assert(!soc_usb_buffer_is_quiesced(&usb_log_buffer));assert(soc_usb_buffer_write(&usb_log_buffer,"resumed",7)==7);}
int main(int argc,char **argv){
 assert(argc==2);const char *test=argv[1];
 native.status.phase=QCOM_USB_DEBUG_ACTIVE;native.status.counter_frequency=1000000;native.core=(void *)1;native.core_initialized=1;
 if(!strcmp(test,"no-control"))ctl_gate=0;
 if(!strcmp(test,"no-mode"))boot_gate=0;
 if(!strcmp(test,"persistent-data"))persist=2;
 if(!strcmp(test,"RAM-writes"))native_data_persist_writes=1;
 if(!strcmp(test,"normal-shutdown-return"))boot_gate=1;
 nezha27_usb_control_prepare();assert(qcom_usb_debug_control_start());
 if(!strcmp(test,"no-control")||!strcmp(test,"no-mode")||!strcmp(test,"persistent-data")||!strcmp(test,"RAM-writes")){
  assert(!qcom_usb_debug_control_reset_available());request(usb_control_context.state.session);assert(!control_reboot_requested);assert_resumed();goto done;
 }
 assert(qcom_usb_debug_control_reset_available());
 if(!strcmp(test,"failed-without-request")){
  assert(soc_usb_buffer_quiesce(&usb_log_buffer));qcom_usb_debug_control_reboot_failed(-6);assert_resumed();goto done;
 }
 if(!strcmp(test,"nonreboot-continuous")||!strcmp(test,"generic-drain")){
  continuous=!strcmp(test,"nonreboot-continuous");
  assert(qcom_usb_debug_wait_drained(2000)==!continuous);assert_resumed();goto done;
 }
 if(!strcmp(test,"old-session")){request(usb_control_context.state.session^1);assert(!control_reboot_requested);assert_resumed();goto done;}
 request(usb_control_context.state.session);assert(control_reboot_requested&&strstr(last_reply,"state=queued"));
 /* Bytes accepted before the cutoff must arrive intact and in FIFO order. */
 uint8_t original[6144];for(size_t i=0;i<sizeof(original);i++)original[i]=(uint8_t)(i*17u);
 assert(soc_usb_buffer_write(&usb_log_buffer,original,sizeof(original))==sizeof(original));
 if(!strcmp(test,"not-armed")){assert(restart_owner(1)==-10);assert(!reset_calls);goto done;}
 if(!strcmp(test,"not-drained")){assert(qcom_usb_debug_control_take_reboot());assert(!qcom_usb_debug_control_arm_reboot());goto done;}
 continuous=!strcmp(test,"continuous-log")||!strcmp(test,"guard-busy")||!strcmp(test,"buffer-busy");
 if(!strcmp(test,"guard-busy"))guard_busy=3;
 if(!strcmp(test,"buffer-busy")){buffer_busy=1;usb_log_buffer.busy=1;}
 if(!strcmp(test,"guard-timeout"))guard_forever=1;
 if(!strcmp(test,"drain-fail"))drain_failure=1;
 if(!strcmp(test,"poll-fail"))poll_failure=1;
 if(!strcmp(test,"old-generation"))generation++;
 if(!strcmp(test,"owner-changed"))PE_halt_restart=foreign_owner;
 if(!strcmp(test,"disconnect"))ready=0;
 if(!strcmp(test,"cancel"))control_reboot_requested=0;
 if(!strcmp(test,"generation-during-drain"))inject_during=1;
 if(!strcmp(test,"owner-during-drain"))inject_during=2;
 if(!strcmp(test,"session-during-drain"))inject_during=3;
 if(!strcmp(test,"cancel-during-drain"))inject_during=4;
 if(!strcmp(test,"create-fail"))create_failure=1;
 if(!strcmp(test,"wrong-cpu"))wrong_cpu=1;
 if(!strcmp(test,"owner-after-arm"))inject_after=1;
 if(!strcmp(test,"queue-after-arm"))inject_after=2;
 if(!strcmp(test,"log-after-arm"))inject_after=3;
 if(!strcmp(test,"generation-after-arm"))inject_after=4;
 if(!setjmp(reset_exit)){nezha27_usb_control_service();}else{
  assert(!strcmp(test,"success")||continuous||!strcmp(test,"log-after-arm")||!strcmp(test,"consume-once"));
  assert(reset_calls==1&&spawn_calls==1&&!shutdown_calls&&control_reboot_armed==2);
  assert(received_bytes==sizeof(original)&&!memcmp(received,original,sizeof(original)));
  assert(strstr(notice_text,"QCOM USB REBOOT CUTOFF accepted=6144 omitted_total_at_notice="));
  assert(soc_usb_buffer_is_quiesced(&usb_log_buffer));
  uint64_t omitted=usb_log_buffer.quiesced_bytes;
  assert(soc_usb_buffer_try_record(&usb_log_buffer,"retained",8)==0);
  assert(usb_log_buffer.quiesced_bytes==omitted); /* Retryable data is not loss. */
  assert(!qcom_usb_debug_control_consume_reboot()&&!qcom_usb_debug_control_arm_reboot());
  assert(restart_owner(1)==-10&&reset_calls==1);
  if(continuous)assert(omitted>0&&ticks<2000000);
  qcom_usb_debug_control_reboot_failed(-99);assert_resumed();
  assert(soc_usb_buffer_try_record(&usb_log_buffer,"retained",8)==8);goto done;
 }
 assert(strcmp(test,"success")&&!continuous&&strcmp(test,"log-after-arm")&&strcmp(test,"consume-once"));
 assert(!reset_calls&&!control_reboot_armed);assert_resumed();
 if(strcmp(test,"cancel"))assert(strstr(last_reply,"ERR state=reboot result=")||!strcmp(test,"cancel-during-drain"));
 if(!strcmp(test,"normal-shutdown-return"))assert(shutdown_calls==1);
 if(!strcmp(test,"drain-fail")||!strcmp(test,"guard-timeout"))assert(ticks>=2000000&&ticks<2020000);
done:
 assert(!guard);printf("PASS %s: reset=%u shutdown=%u threads=%u omitted=%llu; hardware mocked\n",test,reset_calls,shutdown_calls,spawn_calls,(unsigned long long)usb_log_buffer.quiesced_bytes);return 0;
}
