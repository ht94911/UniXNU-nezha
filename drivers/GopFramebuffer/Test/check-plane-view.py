#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Execute production offer/wait/cache/completion with mocked IOKit mappings."""
import argparse,hashlib,json,re,subprocess
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]
p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True);a=p.parse_args()
a.output.mkdir(parents=True,exist_ok=False)
source=(ROOT/'NativeGOPPresenter.cpp').read_text()
def method(name):
    match=re.search(r'(?m)^(?:bool|IOReturn|void) NativeGOPPresenter::'+name+r'\([^\n]*\) \{',source);assert match
    end=source.index('\n}',match.start())+2
    return source[match.start():end]
methods='\n'.join(method(n) for n in ('offer','waitSwap','timing','completeSwap','dropKept','abandonSwap'))
swap=re.search(r'struct \{bool offered,delivered;[\s\S]*?\} swap=\{\};',source)[0]
kept=re.search(r'struct Kept \{[^\n]+;',source)[0]
harness=r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "NativeGOPWire.h"
#include "NativeLegacyRequest.h"
using task_t=void *;using IOReturn=int;using wait_result_t=int;
constexpr uint64_t PAGE_MASK=4095;
enum {kIOMapAnywhere=1,kMillisecondScale=1,THREAD_ABORTSAFE=1,THREAD_AWAKENED=0,THREAD_TIMED_OUT=1,THREAD_INTERRUPTED=2,
      kIOReturnSuccess=0,kIOReturnUnsupported=1,kIOReturnTimeout=2,kIOReturnNotReady=3,kIOReturnNoMemory=4,kIOReturnBadArgument=5,kIOReturnAborted=6};
static uint32_t native_gop_failures;static uint64_t native_gop_gpu_offers,native_gop_gpu_completions,native_gop_gpu_failures,native_gop_gpu_abandoned;
static uint64_t native_gop_wait_stats[7],native_gop_wait_ring[64][3];static uint32_t native_gop_wait_ring_count,native_gop_wait_reasons[4];
static unsigned locks,maps,liveMaps,completed,taskRefs;static int mappingFault;
struct IOLock{};static IOLock gateObject;
static void IOLockLock(IOLock *){assert(!locks);locks++;}
static void IOLockUnlock(IOLock *){assert(locks==1);locks--;}
static void IOLockWakeup(IOLock *,void *,bool){}
static int IOLockSleepDeadline(IOLock *,void *,uint64_t,int){return THREAD_TIMED_OUT;}
static void clock_interval_to_deadline(uint32_t n,int,uint64_t *out){*out=n*1000000ull;}
static uint64_t mach_absolute_time(){return 1000000;}
static void absolutetime_to_nanoseconds(uint64_t n,uint64_t *out){*out=n;}
static int proc_selfpid(){return 63;}
static void task_reference(task_t){taskRefs++;}
static void task_deallocate(task_t){assert(taskRefs);taskRefs--;}
static void native_legacy_gpu_complete(void *,int){completed++;}
static unsigned timingCalls;
static void timingSample(NGPTimingReply *reply){assert(locks==1);timingCalls++;reply->status=NGP_TIMING_OK;reply->flags=7;}
static void (*native_gop_display_timing)(NGPTimingReply *)=nullptr;
struct IOMemoryMap {
    unsigned refs=1;uint64_t address,length;
    IOMemoryMap(uint64_t a,uint64_t n):address(a),length(n){liveMaps++;}
    void retain(){refs++;} void release(){assert(refs);if(!--refs){liveMaps--;delete this;}}
    uint64_t getLength(){return length;}uint64_t getVirtualAddress(){return address;}
};
struct IOMemoryDescriptor {
    unsigned refs=1;uint64_t length=32768,lastOffset=0,lastBytes=0;
    void retain(){refs++;}void release(){assert(refs>1);refs--;}
    uint64_t getLength(){return length;}
    IOMemoryMap *createMappingInTask(task_t,uint64_t,int,uint64_t off,uint64_t n){
        assert(!locks && off<=length && n<=length-off);maps++;lastOffset=off;lastBytes=n;
        if(mappingFault==1)return nullptr;
        return new IOMemoryMap(0x100000+off+(mappingFault==2?1:0),n-(mappingFault==3?4096:0));
    }
};
#define OSSafeReleaseNULL(p) do {if(p){(p)->release();(p)=nullptr;}}while(0)
class NativeGOPPresenter {
public:
    bool gpuMode=true,gpuClient=true,online=true;IOLock *gate=&gateObject;
    SWAP_DECL
    uint64_t swapSequence=0;
    KEPT_DECL
    static constexpr unsigned kKept=6;Kept kept[kKept]={};uint32_t keptId=0;uint64_t keptUse=0;
    bool offer(void *,IOMemoryDescriptor *,uint64_t,uint32_t,uint32_t,uint32_t,uint64_t,uint64_t,uint64_t,uint32_t);
    IOReturn timing(const NGPTimingRequest &,NGPTimingReply *);
    IOReturn waitSwap(task_t,uint64_t,NGPSwap *);IOReturn completeSwap(uint64_t,int);void dropKept();void abandonSwap();
};
METHODS
int main(){
    IOMemoryDescriptor memory;NativeGOPPresenter p;task_t task=(void *)1;void *display=(void *)2;NGPSwap q{};
    assert(native_legacy_plane_bounds(64,32,4,64,32,256,4096,4096,8192,12288));
    assert(!native_legacy_plane_bounds(64,32,4,64,32,80,4096,4096,8192,12288));
    assert(!native_legacy_plane_bounds(64,32,4,64,32,256,4096,4096,8192,12287));
    assert(!native_legacy_plane_bounds(64,32,4,64,32,256,4096,4352,8192,16384));
    assert(!native_legacy_plane_bounds(64,32,8,64,32,256,0,0,8192,8192));
    assert(!native_legacy_plane_bounds(64,32,4,64,32,256,UINT64_MAX-1,UINT64_MAX-1,8192,UINT64_MAX));
    assert(!native_legacy_plane_bounds(64,32,4,63,32,256,0,0,8192,8192));
    alignas(8) uint8_t data[12288],pixels[8192];memset(data,0xcc,sizeof(data));
    for(unsigned i=0;i<8192;i++)data[4096+i]=uint8_t(i*17);
    assert(native_legacy_copy_pixels(pixels,sizeof(pixels),256,data+4096,8192,256,64,32));
    assert(!memcmp(pixels,data+4096,8192));for(unsigned i=0;i<4096;i++)assert(data[i]==0xcc);
    auto offer=[&](uint64_t offset,uint64_t bytes){return p.offer(display,&memory,256,64,32,NGP_BGRX8888,offset,bytes,0xabcdef1234567890ull,417);};
    assert(!offer(1,8192)&&!offer(32768,8192)&&!offer(4096,UINT64_MAX));
    assert(offer(4096,8192));assert(!offer(4096,8192));assert(p.waitSwap(task,100,&q)==0);
    assert(q.address==0x101000&&q.bytes==8192&&maps==1&&memory.lastOffset==4096&&memory.lastBytes==8192);
    uint32_t first=q.reserved;assert(first);assert(p.completeSwap(q.sequence+1,0)==kIOReturnBadArgument);
    NGPTimingReply observed{};NGPTimingRequest timing{q.sequence,NGP_TIMING_BEFORE_COPY,0};
    const unsigned finished=completed;
    assert(p.timing(timing,&observed)==0 && observed.status==NGP_TIMING_UNAVAILABLE && !timingCalls);
    native_gop_display_timing=timingSample;
    assert(p.timing(timing,&observed)==0 && observed.status==NGP_TIMING_OK && timingCalls==1);
    assert(observed.sequence==q.sequence && observed.phase==NGP_TIMING_BEFORE_COPY && observed.surface_handle==417);
    assert(observed.source_cookie==0xabcdef1234567890ull && observed.mapping==first && completed==finished);
    timing.phase=NGP_TIMING_AFTER_COPY;
    assert(p.timing(timing,&observed)==0 && observed.phase==NGP_TIMING_AFTER_COPY && timingCalls==2 && completed==finished);
    timing.sequence++;assert(p.timing(timing,&observed)==kIOReturnNotReady && timingCalls==2);timing.sequence--;
    timing.phase=3;assert(p.timing(timing,&observed)==kIOReturnBadArgument && timingCalls==2);
    timing.phase=NGP_TIMING_BEFORE_COPY;timing.reserved=1;
    assert(p.timing(timing,&observed)==kIOReturnBadArgument && timingCalls==2);timing.reserved=0;
    assert(p.completeSwap(q.sequence,0)==0);
    assert(p.timing(timing,&observed)==kIOReturnNotReady && timingCalls==2);
    assert(offer(4096,8192)&&p.waitSwap(task,100,&q)==0&&q.reserved==first&&maps==1);
    assert(p.completeSwap(q.sequence,0)==0);
    assert(offer(8192,8192)&&p.waitSwap(task,100,&q)==0&&q.reserved!=first&&maps==2);
    uint32_t second=q.reserved;assert(p.completeSwap(q.sequence,0)==0);
    assert(offer(8192,8193)&&p.waitSwap(task,100,&q)==0&&q.bytes==12288&&q.reserved!=second&&maps==3);
    assert(p.completeSwap(q.sequence,0)==0);p.dropKept();assert(!liveMaps&&!taskRefs&&memory.refs==1);
    for(mappingFault=1;mappingFault<=3;mappingFault++){
        assert(offer(4096,8192));assert(p.waitSwap(task,100,&q)==kIOReturnNoMemory);p.abandonSwap();p.gpuClient=true;
        assert(!liveMaps&&!taskRefs&&memory.refs==1);
    }
    mappingFault=0;assert(p.waitSwap(task,0,&q)==kIOReturnTimeout);
    assert(!locks);puts("PASS: actual offer/wait/cache map offset+length; stable IDs, range refusal, failed-map cleanup and CPU plane copy");
}
'''.replace('SWAP_DECL',swap).replace('KEPT_DECL',kept).replace('METHODS',methods)
(a.output/'plane-view.cpp').write_text(harness)
exe=a.output/'plane-view'
subprocess.run(['g++','-std=c++17','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-variable',
    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(ROOT),str(a.output/'plane-view.cpp'),'-o',str(exe)],check=True)
result=subprocess.check_output([exe],text=True).strip()
(a.output/'report.json').write_text(json.dumps({'passed':True,'hardware_verified':False,'actual_methods_extracted':True,
    'result':result,'source_sha256':{str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in
    (ROOT/'NativeGOPPresenter.cpp',ROOT/'NativeLegacyRequest.h',ROOT/'NativeGOPWire.h',ROOT/'NativeGOPTiming.h')}},indent=2)+'\n')
print(result)
