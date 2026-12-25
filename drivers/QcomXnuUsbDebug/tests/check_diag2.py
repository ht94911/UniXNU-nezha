#!/usr/bin/env python3
"""Affected-source checks only: diagnostic/control/DWC3 and actual C -> Python wire."""
import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True)
    p.add_argument('--stream-fixture',type=Path,help='actual domain model observation, fixed uint32 public struct')
    args=p.parse_args();out=args.output;out.mkdir(parents=True,exist_ok=False)
    flags=[shutil.which('gcc'),'-std=c11','-g','-O1','-Wall','-Wextra','-Werror',
           '-fsanitize=address,undefined','-fno-sanitize-recover=all',
           '-I'+str(ROOT),'-I'+str(ROOT/'include'),'-I'+str(ROOT/'kernel'),'-I'+str(out)]
    report={'hardware_verified':False,'checks':{}}
    for name,units in {
        'diagnostic':['tests/test_diagnostic.c','kernel/QcomUsbDiagnostic.c'],
        'control':['tests/test_usb_control.c'],
        'dwc3':['tests/test_dwc3.c','usb/Dwc3.c'],
    }.items():
        exe=out/name
        subprocess.run(flags+[str(ROOT/u) for u in units]+['-o',str(exe)],check=True)
        report['checks'][name]=subprocess.check_output([exe],text=True)
    native=(ROOT/'kernel/QcomXnuUsbDebug.c').read_text()
    begin=native.index('static size_t control_reply_reboot(');end=native.index('/* One staged command.',begin)
    (out/'control-handler.inc').write_text(native[begin:end])
    units=[ROOT/'tests/test_usb_screenshot_control.c',ROOT/'kernel/QcomUsbScreenshot.c',ROOT/'kernel/QcomUsbDiagnostic.c']
    exe=out/'native-control'
    subprocess.run(flags+list(map(str,units))+['-o',str(exe)],check=True)
    report['checks']['native-screenshot-control']=subprocess.check_output([exe],text=True)
    # Real handler + parser + provider service produces every response;
    # no Python emulation of device diagnostics in this wire test.
    source=(ROOT/'tests/test_usb_screenshot_control.c').read_text().replace('int main(void)','int original_main(void)')
    if args.stream_fixture:
        data=args.stream_fixture.read_bytes()
        source=('#include <string.h>\nstatic const unsigned char stream_fixture[]={'+','.join(str(x) for x in data)+'};\n'+source)
        source=source.replace('s->rx_generation=1;',
            's->rx_generation=1; _Static_assert(sizeof(s->stream)==sizeof(stream_fixture),"public stream struct size"); memcpy(&s->stream,stream_fixture,sizeof(s->stream));')
    source=source.replace('struct sxnu_control_state state;', 'struct sxnu_control_state state; struct sxnu_control_parser parser;')
    stage=native[native.index('/* One staged command.'):native.index('int qcom_usb_debug_control_start(void)')]
    source+='''
static unsigned control_enabled=1, usb_preparing;
static struct { struct qcom_usb_debug_status status; } native;
static int usb_log_buffer;
static size_t soc_usb_buffer_pending(void *unused){(void)unused;return 1;}
static void control_rotate_session_owned(void){sxnu_control_state_reset(&usb_control_context.state,8,2);}
''' + stage
    source+='''
int main(void) {
 char line[128];struct sxnu_control_frame f;struct qcom_usb_debug_status s={0};
 sxnu_control_state_reset(&usb_control_context.state,7,1);
 while(fgets(line,sizeof(line),stdin)) {
  size_t n=strlen(line);if(n&&line[n-1]=='\\n')n--;
  uint32_t before=usb_control_context.state.last_seq;
  if(sxnu_control_parse(line,n,&f)) {
   control_service((const uint8_t *)line,n+1,1,&s);
   assert(usb_control_context.state.last_seq==before); /* parser did not execute */
   native.status.poll_calls=last_control_poll+1;
   qcom_usb_debug_control_work(); assert(usb_control_context.state.last_seq==before); /* log fairness turn */
   native.status.poll_calls=last_control_poll+4;
   qcom_usb_debug_control_work();
  }
  qcom_usb_diag_service();fflush(stdout);
 }
 return 0;
}
'''
    path=out/'wire.c';path.write_text(source)
    # Relative include in the original test is made absolute in this copy.
    path.write_text(path.read_text().replace('../include/QcomXnuUsbDebug.h',str(ROOT/'include/QcomXnuUsbDebug.h')))
    exe=out/'wire'
    subprocess.run(flags+[str(path),str(ROOT/'kernel/QcomUsbScreenshot.c'),str(ROOT/'kernel/QcomUsbDiagnostic.c'),'-o',str(exe)],check=True)
    sys.path.insert(0,str(ROOT/'scripts'));import xnu_usb_control as protocol
    process=subprocess.Popen([exe],stdin=subprocess.PIPE,stdout=subprocess.PIPE)
    seq=0
    def call(op,provider=1,a=0,b=0,exp=0,cursor=0):
        nonlocal seq
        seq+=1;wire=protocol.encode_request('DIAG',7,seq,struct.pack('>IIIIQQ',op,provider,a,b,exp,cursor))
        process.stdin.write(wire);process.stdin.flush()
        reply=protocol.validate_reply(protocol.parse_reply(process.stdout.readline()))
        assert reply.seq==seq and reply.session==7
        return reply
    captures=[]
    requests=[(1,1,0,0,0,0),(2,1,0,0,0,0),(2,99,0,0,0,0),(4,1,2,8,123,1),(5,1,0,0,123,0),(6,1,0,0,123,0),(3,1,0,0,0,0)]
    if args.stream_fixture:requests.append((2,1,1,0,0,0))
    for op,provider,a,b,exp,cursor in requests:
        reply=call(op,provider,a,b,exp,cursor);job=int(reply.fields['id']);data=bytearray();metadata=None
        while True:
            reply=call(0,a=job,b=len(data));f=reply.fields
            assert f['state']=='done' and int(f['offset'])==len(data)
            metadata={k:v for k,v in f.items() if k not in ('data','offset')}
            data.extend(b'' if f['data']=='-' else bytes.fromhex(f['data']))
            if len(data)==int(f['total']):break
        captures.append(dict(op=op,provider=provider,metadata=metadata,payload=json.loads(data) if data else None))
    assert captures[0]['payload']['protocol']=='SXNU1-diag2'
    assert captures[1]['payload']['rx_generation']==1 and captures[1]['metadata']['pv']=='2'
    assert captures[2]['metadata']['result']=='1' and captures[2]['payload'] is None
    assert captures[3]['payload']['budget_remaining']==8
    assert captures[4]['payload']['experiment']==123 and captures[5]['payload']['experiment']==0
    if args.stream_fixture:
        payload=captures[-1]['payload']
        assert payload['reason']==3 and payload['matches']==1 and payload['complete']==1
        assert payload['rules'][0]['index']==2 and payload['rules'][0]['mask']==3
        assert payload['rules'][0]['low']==0x40 and payload['rules'][0]['high']==0x43
        report['checks']['domain-observation-to-SXNU-provider']='PASS real rejected masked route -> structured kernel result -> fragmented CRC frames -> Python JSON'
    process.stdin.close();assert process.wait(timeout=3)==0
    (out/'wire-results.json').write_text(json.dumps(captures,indent=2))
    report['checks']['actual-C-to-python-diag-wire']='PASS capability/USB/unsupported/config/experiment/history with CRC and paginated identity'
    (out/'report.json').write_text(json.dumps(report,indent=2))
    print(json.dumps({k:'PASS' for k in report['checks']}))


if __name__=='__main__':main()
