#!/usr/bin/env python3
"""Actual native initialization with modeled allocating XNU mapping contract.

Only AArch64 CPU instructions and OS declarations are substituted; lifecycle,
locks, init/poll/rollback/public entrances are production source. Target build
and disassembly separately check that actual instructions were retained.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

ROOT=Path(__file__).resolve().parents[1]


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True)
    args=p.parse_args();out=args.output;out.mkdir(parents=True,exist_ok=False)
    source=(ROOT/'kernel/QcomXnuUsbDebug.c').read_text()
    code=source
    code=re.sub(r'#include <(?:machine/machine_routines.h|vm/memory_types.h|kern/cpu_number.h|pexpert/pexpert.h)>', '',code)
    for rel in ('../usb/Dwc3.h','../soc/QcomUsbQualify.h','../soc/QcomUsbDmaDomain.h'):
        code=code.replace('"'+rel+'"','"'+str((ROOT/'kernel'/rel).resolve())+'"')
    code=code.replace('"QcomUsbScreenshot.h"','"'+str(ROOT/'kernel/QcomUsbScreenshot.h')+'"')
    # No lock/init code is replaced. Translate DAIF operations so the fake OS
    # can assert exactly which guards/IRQ state surround every map/unmap.
    asm=re.compile(r'__asm__\s+volatile\((?:[^;]|\n)*?\);')
    replaced=[]
    def translate(match):
        text=match.group();replaced.append(text)
        if 'mrs %0, daif' in text:
            target=re.search(r'"=r"\(([^)]+)\)',text).group(1)
            return '{ '+target+'=test_daif; test_daif|=0xc0; }'
        if 'msr daif, %0' in text:
            value=re.search(r'"r"\(([^)]+)\)',text).group(1)
            return 'test_daif='+value+';'
        if 'cntvct_el0' in text:return 'value=test_counter();'
        if 'cntfrq_el0' in text:return 'frequency=1000000;'
        if 'ctr_el0' in text:return 'ctr=4u<<16;'
        if 'cntpct_el0' in text:
            target=re.search(r'"=r"\(([^)]+)\)',text).group(1);return target+'=test_counter();'
        if 'msr daifset' in text:return 'test_daif|=0x3c0;'
        if 'yield' in text:return 'test_yield();'
        if any(t in text for t in ('dsb','dc cvac','dc ivac','smc','wfe')):return '(void)0;'
        raise AssertionError('unknown instruction substitution '+text)
    code=asm.sub(translate,code);assert '__asm__' not in code
    pre='''
typedef uintptr_t vm_offset_t;
int cpu_number(void);extern int master_cpu;
int ml_get_interrupts_enabled(void);int ml_at_interrupt_context(void);
#define VM_WIMG_IO 0x73u
uintptr_t ml_io_map(uintptr_t,size_t);
uintptr_t ml_io_map_unmappable(uintptr_t,size_t,unsigned int);
void ml_io_unmap(uintptr_t,size_t);
uintptr_t ml_static_vtop(uintptr_t);
int PE_parse_boot_argn(const char *,void *,int);
'''
    (out/'native-host.inc').write_text(pre+code)
    exe=out/'init-context'
    flags=[shutil.which('gcc'),'-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-pthread',
           '-fsanitize=address,undefined','-fno-sanitize-recover=all',
           '-I'+str(ROOT/'include'),'-I'+str(ROOT/'kernel'),'-I'+str(out),
           '-DQUD_SOC_HEADER="'+str(ROOT/'soc/Sm8850.h')+'"']
    subprocess.run(flags+['-DQUD_XNU_IO_MAP_UNMAPPABLE=0']+[str(ROOT/'tests/test_init_context.c'),str(ROOT/'kernel/QcomUsbScreenshot.c'),'-o',str(exe)],check=True)
    checks={}
    for mode in ('success','context','concurrent','map1','map2','map3','qualify','halt','domain','core','start','poll','failed-cleanup','no-host','disabled'):
        checks[mode]=subprocess.check_output([exe,mode],text=True).strip()
    removable=out/'init-context-removable'
    subprocess.run(flags+['-DQUD_XNU_IO_MAP_UNMAPPABLE=1']+
        [str(ROOT/'tests/test_init_context.c'),str(ROOT/'kernel/QcomUsbScreenshot.c'),'-o',str(removable)],check=True)
    for mode in tuple(checks):
        checks['removable-'+mode]=subprocess.check_output([removable,mode],text=True).strip()
    # Prove the regression check actually rejects the fault: put the first
    # real map back inside an IRQ-masked state guard in a generated mutant.
    needle='    native.gcc_va = native_io_map((vm_offset_t)QUSB_GCC_BASE, GCC_BYTES);'
    assert code.count(needle)==1
    mutant=code.replace(needle,'    uint64_t regression_flags; (void)state_acquire(&regression_flags);\n'+needle+'\n    state_release(regression_flags);')
    (out/'native-host.inc').write_text(pre+mutant)
    bad=out/'init-context-regression'
    subprocess.run(flags+['-DQUD_XNU_IO_MAP_UNMAPPABLE=0']+[str(ROOT/'tests/test_init_context.c'),str(ROOT/'kernel/QcomUsbScreenshot.c'),'-o',str(bad)],check=True)
    failure=subprocess.run([bad,'success'],capture_output=True,text=True)
    assert failure.returncode and 'normal_contract' in failure.stderr
    (out/'regression-rejected.txt').write_text(failure.stderr)
    (out/'native-host.inc').write_text(pre+code)
    checks['negative-masked-map']='PASS: generated regression aborts in the allocating-map context contract'
    report=dict(hardware_verified=False,source_sha256=hashlib.sha256(source.encode()).hexdigest(),
                cpu_instruction_substitutions=len(replaced),checks=checks)
    (out/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(checks,indent=2))


if __name__=='__main__':main()
