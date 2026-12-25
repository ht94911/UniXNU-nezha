/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "QcomUsbDiagnostic.h"
#include "QcomXnuUsbDebug.h"
#include "QcomUsbControl.h"
static uint64_t tick=100;static unsigned calls;static int slow, reset_ready;
uint64_t qcom_usb_debug_ticks(void){tick+=10;return tick;}
void qcom_usb_debug_get_status(struct qcom_usb_debug_status *s)
{memset(s,0,sizeof(*s));s->phase=3;s->control_enabled=1;s->control_hook_owned=reset_ready;s->counter_frequency=1000000;s->buffer_overflow=123;s->buffer_high_water=4000;s->rx_generation=1;}
static int snap(void *cookie,char *out,size_t cap,size_t *n,unsigned *trunc)
{(void)cookie;(void)cap;calls++;memcpy(out,"{\"peer_map\":0}",14);*n=14;*trunc=0;if(slow)tick+=2000;return 0;}
static const struct qud_diag_provider p={2,1,1u<<QUD_SNAPSHOT,0,0,"wifi_test",0,snap,0};
static struct qud_diag_view run(unsigned id,struct qud_diag_request r)
{struct qud_diag_view v;assert(qcom_usb_diag_enqueue(10,id,&r,1)==0);assert(!qcom_usb_diag_result(10,id,0,&v)&&v.pending);qcom_usb_diag_service();assert(!qcom_usb_diag_result(10,id,0,&v)&&!v.pending);return v;}
int main(void)
{
 struct qud_diag_request r={QUD_CAPS,1,0,0,0,0};struct qud_diag_view v=run(1,r);
 assert(v.total<2048&&strstr(v.data,"SXNU1-diag2")&&calls==0);
 assert(strstr(v.data,"\"remote_reset\":false"));
 reset_ready=1;v=run(100,r);assert(strstr(v.data,"\"remote_reset\":true"));
 reset_ready=0;v=run(101,r);assert(strstr(v.data,"\"remote_reset\":false"));
 r.op=QUD_SNAPSHOT;v=run(2,r);assert(!v.result&&strstr(v.data,"\"buffer_overflow\":123"));
 r.provider=99;v=run(3,r);assert(v.result==QUD_UNSUPPORTED);
 assert(qcom_usb_diag_register(&p));assert(!qcom_usb_diag_register(&p));
 r.provider=2;assert(!qcom_usb_diag_enqueue(10,4,&r,1));assert(calls==0);
 qcom_usb_diag_service();assert(calls==1);assert(!qcom_usb_diag_result(10,4,0,&v)&&v.total==14);
 assert(qcom_usb_diag_result(11,4,0,&v)==QUD_EXPIRED);assert(qcom_usb_diag_result(10,4,15,&v)==QUD_INVALID);
 r.provider=1;r.op=QUD_CONFIG;r.arg0=4;v=run(5,r);assert(v.result==QUD_INVALID);
 r.arg0=2;r.arg1=1000;r.cursor=1;r.experiment=77;v=run(6,r);assert(!v.result);
 r.op=QUD_BEGIN;v=run(7,r);assert(!v.result);v=run(8,r);assert(v.result==QUD_BUSY);
 r.op=QUD_END;r.experiment=78;v=run(9,r);assert(v.result==QUD_INVALID);r.experiment=77;v=run(10,r);assert(!v.result);
 r.op=QUD_HISTORY;r.cursor=0;for(unsigned i=0;i<40;i++)qcom_usb_diag_service();v=run(11,r);assert(!v.result&&strstr(v.data,"overwritten"));
 r.op=QUD_SNAPSHOT;r.provider=2;r.arg0=r.arg1=0;slow=1;v=run(12,r);assert(v.result==QUD_TIMEOUT);slow=0;v=run(13,r);assert(v.result==QUD_FAILED&&calls==2);
 /* Strict real C parser: fixed 32-byte payload, CRC and all truncations. */
 char text[128];const char *prefix="SXNU1 000000000000000a 0000000e DIAG 0000000100000001000000000000000000000000000000000000000000000000";
 int n=snprintf(text,sizeof(text),"%s %08x",prefix,sxnu_control_crc32(prefix,strlen(prefix)));struct sxnu_control_frame f;
 assert(n<128&&sxnu_control_parse(text,(size_t)n,&f)&&f.verb==SXNU_CONTROL_VERB_DIAG&&f.args[3]==1);
 for(int i=0;i<n;i++){assert(!sxnu_control_parse(text,(size_t)i,&f));}
 text[60]='g';assert(!sxnu_control_parse(text,(size_t)n,&f));
 puts("PASS diagnostics: real USB counters, deferred provider, bounded history/config, experiment state, unsupported/busy/ranges/session/truncation/CRC and slow-provider quarantine");
}
