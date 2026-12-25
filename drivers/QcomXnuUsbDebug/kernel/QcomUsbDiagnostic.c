/* SPDX-License-Identifier: MIT */
#include "QcomUsbDiagnostic.h"
#include "QcomXnuUsbDebug.h"
#include "QcomUsbControl.h"

/* CPU-only bounded job/result ring. Producer and service are the same normal
 * boot worker. Only registration may run concurrently; no deregistration. */
#ifndef QUD_BUILD_ID
#define QUD_BUILD_ID "host-model-unversioned"
#endif
#define JOBS 8u
#define EVENTS 32u
struct job { uint64_t session, ticks; uint32_t id, state, result, length, trunc, gen, provider_version;
 struct qud_diag_request request; char data[QUD_DIAG_BYTES]; };
struct event { uint64_t seq,ticks,experiment; uint32_t kind,a,b; };
static struct job jobs[JOBS];
static struct event events[EVENTS];
static const struct qud_diag_provider *providers[QUD_DIAG_PROVIDERS];
static unsigned quarantined[QUD_DIAG_PROVIDERS], registration_lock, next_job;
static uint64_t event_seq, active_experiment;
static uint32_t category=1, level=1, budget=32, last_phase=~0u,last_error=~0u,last_gen=~0u;
static uint64_t adjusted_ticks, submitted, completed, failed, busy, expired, pending_high;

static void event_add(unsigned kind,unsigned a,unsigned b,uint64_t exp)
{ uint64_t n=++event_seq; events[(n-1)%EVENTS]=(struct event){n,qcom_usb_debug_ticks(),exp,kind,a,b}; }
int qcom_usb_diag_register(const struct qud_diag_provider *p)
{
 unsigned expected=0, slot=QUD_DIAG_PROVIDERS;
 if(!p||p->id<2||!p->version||!p->name||!p->snapshot||
    !__atomic_compare_exchange_n(&registration_lock,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) return 0;
 for(unsigned i=0;i<QUD_DIAG_PROVIDERS;i++) {
  const struct qud_diag_provider *v=__atomic_load_n(&providers[i],__ATOMIC_ACQUIRE);
  if(v&&v->id==p->id) { __atomic_store_n(&registration_lock,0,__ATOMIC_RELEASE); return 0; }
  if(!v&&slot==QUD_DIAG_PROVIDERS) slot=i;
 }
 if(slot<QUD_DIAG_PROVIDERS) __atomic_store_n(&providers[slot],p,__ATOMIC_RELEASE);
 __atomic_store_n(&registration_lock,0,__ATOMIC_RELEASE); return slot<QUD_DIAG_PROVIDERS;
}
int qcom_usb_diag_enqueue(uint64_t session,uint32_t id,const struct qud_diag_request *r,uint32_t generation)
{
 if(!session||!id||!r||r->op<QUD_CAPS||r->op>QUD_CANCEL) return QUD_INVALID;
 struct job *j=&jobs[id%JOBS];
 if(j->state==1) {busy++;return QUD_BUSY;}
 if(j->session==session&&j->id==id) return QUD_INVALID; /* no replay */
 *j=(struct job){0}; j->session=session;j->id=id;j->request=*r;j->gen=generation;j->state=1;submitted++;
 unsigned pending=0;for(unsigned k=0;k<JOBS;k++)if(jobs[k].state==1)pending++;
 if(pending>pending_high)pending_high=pending;
 return QUD_OK;
}
int qcom_usb_diag_result(uint64_t session,uint32_t id,uint32_t offset,struct qud_diag_view *v)
{
 struct job *j=&jobs[id%JOBS];
 if(!v||j->session!=session||j->id!=id||!j->state) {expired++;return QUD_EXPIRED;}
 if(offset>j->length) return QUD_INVALID;
 *v=(struct qud_diag_view){j->ticks,j->request.experiment,j->id,j->length,j->result,j->trunc,j->gen,j->state==1,j->request.provider,j->provider_version,j->data+offset};
 return QUD_OK;
}
static void number(struct sxnu_control_writer *w,const char *key,uint64_t n)
{ sxnu_control_writer_text(w,key);sxnu_control_writer_decimal(w,n); }
static void usb_snapshot(struct sxnu_control_writer *w,const struct qcom_usb_debug_status *s)
{
 sxnu_control_writer_text(w,"{\"kernel\":\"nezha-usb-cdc-004\",\"protocol\":\"SXNU1-diag2\"");
#define N(field) number(w,",\"" #field "\":",s->field)
 N(phase);N(error);N(diag_checkpoint);N(init_context_refused);N(qcom_result);N(restore_result);N(dma_mode);N(dma_lease_active);
 N(phy_owned);N(stop_failed);N(last_trace);N(traces);N(poll_calls);N(last_poll_events);N(io_failed);
 N(counter_frequency);N(dropped);N(domain_result);N(domain_stage);N(domain_bank);N(domain_slot);
 N(domain_last_address);N(domain_last_expected);N(domain_last_readback);
 N(buffer_capacity);N(buffer_pending);N(buffer_high_water);N(buffer_accepted);N(buffer_overflow);
 N(buffer_contended);N(buffer_replayed);N(transport_pending);N(rx_overflow);N(control_replies);
 N(rx_bytes);N(tx_queued_total);N(tx_completed);N(tx_high_water);N(rx_high_water);N(configured);N(dtr);N(control_failures);
 N(rx_pending);N(rx_generation);N(control_enabled);N(control_rejected);
#undef N
 number(w,",\"diag_submitted\":",submitted);number(w,",\"diag_completed\":",completed);
 number(w,",\"diag_failed\":",failed);number(w,",\"diag_busy\":",busy);
 number(w,",\"diag_expired\":",expired);number(w,",\"diag_pending_high\":",pending_high);
 number(w,",\"category\":",category);number(w,",\"level\":",level);number(w,",\"budget_remaining\":",budget);
 number(w,",\"adjusted_ticks\":",adjusted_ticks);number(w,",\"experiment\":",active_experiment);
 number(w,",\"history_overwritten\":",event_seq>EVENTS?event_seq-EVENTS:0);
 sxnu_control_writer_text(w,"}");
}
static void stream_snapshot(struct sxnu_control_writer *w,const struct qud_stream_report *e)
{
 sxnu_control_writer_text(w,"{\"version\":1");
 number(w,",\"reason\":",e->reason);number(w,",\"sid\":",e->sid);number(w,",\"matches\":",e->matches);
 number(w,",\"truncated\":",e->truncated);number(w,",\"complete\":",e->complete);
 number(w,",\"id0\":",e->id0);number(w,",\"id1\":",e->id1);number(w,",\"id2\":",e->id2);
 number(w,",\"cr0\":",e->cr0);number(w,",\"cr2\":",e->cr2);number(w,",\"halted\":",e->halted);
 number(w,",\"gctl\":",e->gctl);number(w,",\"dctl\":",e->dctl);number(w,",\"dsts\":",e->dsts);
 number(w,",\"scanned\":",e->scanned);number(w,",\"retained\":",e->retained);
 number(w,",\"route_touched\":",e->route_touched);number(w,",\"selected_cb\":",e->selected_cb);
 number(w,",\"owner_policy\":",e->owner_policy);number(w,",\"handed_off\":",e->handed_off);
 sxnu_control_writer_text(w,",\"rules\":[");
 for(unsigned i=0;i<e->recorded&&i<QUD_STREAM_RECORDS;i++) {
  const struct qud_stream_rule *r=&e->rules[i];if(i)sxnu_control_writer_char(w,',');
  sxnu_control_writer_text(w,"{\"index\":");sxnu_control_writer_decimal(w,r->index);
#define R(field) number(w,",\"" #field "\":",r->field)
  R(smr);R(s2cr);R(valid);R(sid);R(mask);R(low);R(high);R(type);R(cb);R(cb_refs);R(nested_refs);R(cbar);R(sctlr);R(fsr);R(bank_read);
#undef R
  sxnu_control_writer_char(w,'}');
 }
 sxnu_control_writer_text(w,"]}");
}
void qcom_usb_diag_service(void)
{
 struct qcom_usb_debug_status status={0}; qcom_usb_debug_get_status(&status);
 if(status.phase!=last_phase||status.error!=last_error||status.rx_generation!=last_gen) {
  event_add(1,status.phase,status.error,active_experiment);
  if(last_gen!=status.rx_generation) event_add(2,last_gen,status.rx_generation,active_experiment);
  last_phase=status.phase;last_error=status.error;last_gen=status.rx_generation;
 }
 /* Optional software sampling only; no extra MMIO or driver logging. */
 if((category&1)&&level>=2&&budget) { budget--;event_add(3,status.poll_calls,(unsigned)status.buffer_pending,active_experiment); }
 for(unsigned turn=0;turn<JOBS;turn++) {
  unsigned i=(next_job+turn)%JOBS; if(jobs[i].state!=1)continue;
  next_job=(i+1)%JOBS;
  struct job *j=&jobs[i];struct qud_diag_request *r=&j->request;
  struct sxnu_control_writer w; sxnu_control_writer_init(&w,j->data,sizeof(j->data));
  j->ticks=qcom_usb_debug_ticks();j->result=QUD_OK;
  if(j->gen!=status.rx_generation) { j->result=QUD_EXPIRED;j->length=0;j->state=2;expired++;completed++;failed++;break; }
  j->provider_version=r->provider==1?2:0;
  if(r->op==QUD_CAPS) {
   sxnu_control_writer_text(&w,"{\"v\":2,\"kernel\":\"nezha-usb-cdc-004\",\"protocol\":\"SXNU1-diag2\",\"module_build\":\"" QUD_BUILD_ID "\",\"remote_reset\":");
   sxnu_control_writer_text(&w,(status.control_enabled && status.control_hook_owned)?"true":"false");
   sxnu_control_writer_text(&w,",\"features\":[\"kernel_console\",\"msgbuf\",\"status\",\"screenshot\",\"diag2\",\"history\",\"diag_config\",\"experiment_markers\"],\"providers\":[{\"id\":1,\"name\":\"usb\",\"version\":2,\"operations\":254}");
   for(unsigned k=0;k<QUD_DIAG_PROVIDERS;k++) {
    const struct qud_diag_provider *p=__atomic_load_n(&providers[k],__ATOMIC_ACQUIRE);if(!p)continue;
    sxnu_control_writer_text(&w,",{\"name\":\"");
    /* Provider names are compiled constants, bounded alphanumeric only. */
    for(unsigned c=0;c<24&&p->name[c];c++) { char x=p->name[c]; if((x>='a'&&x<='z')||(x>='0'&&x<='9')||x=='_')sxnu_control_writer_char(&w,x); }
    sxnu_control_writer_text(&w,"\"");number(&w,",\"id\":",p->id);number(&w,",\"version\":",p->version);
    number(&w,",\"operations\":",p->operations);number(&w,",\"quarantined\":",quarantined[k]);sxnu_control_writer_text(&w,"}");
   }
   sxnu_control_writer_text(&w,"],\"unsupported\":[\"wifi_unless_registered\",\"shell\",\"mmio\",\"hotpatch\",\"user_oslog\"]}");
  } else if(r->provider==1) {
   switch(r->op) {
   case QUD_SNAPSHOT:
    if(r->arg0==0)usb_snapshot(&w,&status);
    else if(r->arg0==1)stream_snapshot(&w,&status.stream);
    else j->result=QUD_INVALID;
    break;
   case QUD_HISTORY: {
    sxnu_control_writer_text(&w,"{\"events\":[");unsigned count=0;
    uint64_t first=event_seq>EVENTS?event_seq-EVENTS+1:1;
    /* Return at most 12 events/page, explicit next cursor and overwritten. */
    uint64_t next=r->cursor>=first?r->cursor:first;
    for(;next<=event_seq&&count<12;next++,count++) {
     struct event e=events[(next-1)%EVENTS];if(count)sxnu_control_writer_char(&w,',');
     sxnu_control_writer_text(&w,"{\"seq\":");sxnu_control_writer_decimal(&w,e.seq);
     number(&w,",\"ticks\":",e.ticks);number(&w,",\"exp\":",e.experiment);number(&w,",\"kind\":",e.kind);
     number(&w,",\"a\":",e.a);number(&w,",\"b\":",e.b);sxnu_control_writer_char(&w,'}');
    }
    sxnu_control_writer_text(&w,"]");number(&w,",\"next\":",next);number(&w,",\"latest\":",event_seq);
    number(&w,",\"overwritten\":",first-1);sxnu_control_writer_char(&w,'}');break;
   }
   case QUD_CONFIG:
    if(r->arg0>3||r->arg1>1000||r->cursor>1) {j->result=QUD_INVALID;break;}
    level=r->arg0;budget=r->arg1;category=(unsigned)r->cursor;adjusted_ticks=j->ticks;
    event_add(4,level,budget,r->experiment);usb_snapshot(&w,&status);break;
   case QUD_BEGIN:
    if(!r->experiment)j->result=QUD_INVALID;
    else if(active_experiment)j->result=QUD_BUSY;
    else { active_experiment=r->experiment;event_add(5,r->arg0,r->arg1,r->experiment);usb_snapshot(&w,&status); }break;
   case QUD_END:
    if(!r->experiment||active_experiment!=r->experiment)j->result=QUD_INVALID;
    else {event_add(6,r->arg0,r->arg1,r->experiment);active_experiment=0;usb_snapshot(&w,&status);}break;
   case QUD_EXPERIMENT_STATUS:usb_snapshot(&w,&status);break;
   default:j->result=QUD_UNSUPPORTED;break;
   }
  } else {
   j->result=QUD_UNSUPPORTED;
   for(unsigned k=0;k<QUD_DIAG_PROVIDERS;k++) {
    const struct qud_diag_provider *p=__atomic_load_n(&providers[k],__ATOMIC_ACQUIRE);
    if(!p||p->id!=r->provider)continue;
    j->provider_version=p->version;
    if(quarantined[k]) {j->result=QUD_FAILED;break;}
    if(!(p->operations&(1u<<r->op)))break;
    if(r->arg0>p->max_arg0||r->arg1>p->max_arg1) {j->result=QUD_INVALID;break;}
    size_t bytes=0;unsigned trunc=0;uint64_t start=qcom_usb_debug_ticks();
    if(r->op==QUD_SNAPSHOT) j->result=p->snapshot(p->cookie,j->data,sizeof(j->data),&bytes,&trunc);
    else if(p->submit)j->result=p->submit(p->cookie,r,j->data,sizeof(j->data),&bytes,&trunc);
    if(bytes>sizeof(j->data)||j->result>QUD_EXPIRED) {bytes=0;j->result=QUD_FAILED;quarantined[k]=1;}
    if(status.counter_frequency&&qcom_usb_debug_ticks()-start>status.counter_frequency/1000) {
     j->result=QUD_TIMEOUT;quarantined[k]=1; /* watchdog/report, cannot preempt a callback */
    }
    w.used=bytes;j->trunc=trunc;break;
   }
  }
  if(w.failed) {j->trunc=1;j->result=QUD_FAILED;w.used=0;}
  j->length=(uint32_t)w.used;j->state=2;completed++;if(j->result)failed++;
  event_add(7,r->op,j->result,r->experiment);
  break;
 }
}
