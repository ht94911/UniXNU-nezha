#!/usr/bin/env python3
"""Affected real domain tests and the actual diagnostic C->Python output."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True)
    args=p.parse_args();out=args.output;out.mkdir(parents=True,exist_ok=False)
    flags=['gcc','-std=c11','-D_POSIX_C_SOURCE=200809L','-O1','-g','-Wall','-Wextra','-Werror',
           '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(ROOT),
           '-DQUD_SOC_HEADER="'+str(ROOT/'soc/Sm8850.h')+'"']
    report=dict(hardware_verified=False,checks={},source_sha256={})
    for name,source in [('strict-domain','test_domain.c'),('exact-handoff','test_stream_handoff.c')]:
        exe=out/name
        subprocess.run(flags+[str(ROOT/'tests'/source),str(ROOT/'soc/QcomUsbDmaDomain.c'),'-o',str(exe)],check=True)
        env=dict(os.environ)
        if name=='exact-handoff':env['QUD_STREAM_FIXTURE']=str(out/'domain-stream.bin')
        result=subprocess.check_output([exe],text=True,env=env)
        report['checks'][name]=result.strip();(out/(name+'.txt')).write_text(result)
    subprocess.run([sys.executable,ROOT/'tests/check_diag2.py','--output',out/'diagnostic-wire',
                    '--stream-fixture',out/'domain-stream.bin'],check=True)
    report['checks'].update(json.loads((out/'diagnostic-wire/report.json').read_text())['checks'])
    for name in ('soc/QcomUsbDmaDomain.c','soc/QcomUsbDmaDomain.h','include/QcomUsbStream.h',
                 'kernel/QcomUsbDiagnostic.c','tests/test_stream_handoff.c'):
        report['source_sha256'][name]=hashlib.sha256((ROOT/name).read_bytes()).hexdigest()
    (out/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(report['checks']['exact-handoff'])


if __name__=='__main__':main()
