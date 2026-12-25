#!/usr/bin/env python3
"""Execute production reset policy, ACK/arm/drain and board shutdown worker with OS/hardware mocks."""
import argparse, hashlib, json, re, shutil, subprocess
from pathlib import Path
from source_helpers import function
ROOT=Path(__file__).resolve().parents[1]
def cut(source,name,result):
    source=re.sub(r'(?m)^(?:static )?(?:int|void|size_t) '+re.escape(name)+r'\(',name+'(',source)
    return result+'\n'+function(source,name)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--device',type=Path,required=True);p.add_argument('--output',type=Path,required=True)
    args=p.parse_args();out=args.output;out.mkdir(parents=True,exist_ok=False)
    native=(ROOT/'kernel/QcomXnuUsbDebug.c').read_text()
    device=(args.device/'package/usb/NezhaUsb.c').read_text()
    log=(args.device/'package/input/NezhaLog.c').read_text()
    pieces=[]
    for name,ret in [('qcom_usb_debug_control_reset_available','int'),('qcom_usb_debug_control_use_restart_owner','int'),
                     ('qcom_usb_debug_control_start','int'),('control_reply_reboot','static size_t'),
                     ('control_reboot_valid_owned','static int'),
                     ('control_handle_frame','static void'),('qcom_usb_debug_control_take_reboot','int'),
                     ('qcom_usb_debug_control_arm_reboot','int'),('qcom_usb_debug_control_consume_reboot','int'),('qcom_usb_debug_control_reboot_failed','void'),
                     ('qcom_usb_debug_wait_drained','int')]: pieces.append(cut(native,name,ret))
    owner=re.search(r'int \(\*nezha_log_usb_reset_owner\(void\)\)\(unsigned int\)\n\{[\s\S]*?\n\}',log)
    assert owner;pieces.append(owner[0])
    direct=cut(log,'nezha_log_usb_direct_reset','int')
    direct=direct.replace(' __attribute__((weak_import))','')
    direct=direct.replace('!&qcom_usb_debug_control_consume_reboot','!test_consumer_present')
    pieces.append(direct)
    for name in ['start_control','reboot_worker','start_reboot_once']:pieces.append(cut(device,name,'static void'))
    (out/'reset-production.inc').write_text('\n'.join(pieces))
    exe=out/'reset-owner'
    subprocess.run([shutil.which('gcc'),'-std=c11','-O1','-g','-Wall','-Wextra','-Werror',
                    '-Wno-unused-function','-Wno-unused-variable','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    '-I'+str(ROOT/'include'),'-I'+str(ROOT),'-I'+str(out),
                    str(ROOT/'tests/test_reset_owner.c'),str(ROOT/'kernel/QcomUsbScreenshot.c'),'-o',str(exe)],check=True)
    cases=['disabled','control-disabled','unknown-owner','changed-before-request','changed-owner','old-session','old-generation','backpressure','drain-fail',
           'pending-arm','create-fail','wrong-cpu','success','registration-late',
           'direct-success','direct-consume-once','direct-no-persist','direct-writable','direct-no-mode','direct-no-control',
           'direct-no-consumer','direct-old-generation','direct-owner-after-arm','direct-queue-after-arm',
           'direct-no-arm','direct-no-request','direct-drain-fail','direct-arm-once']
    checks={case:subprocess.check_output([exe,case],text=True).strip() for case in cases}
    report={'hardware_verified':False,'normal_shutdown_mocked':True,'psci_mocked':True,'weak_symbol_presence_mocked':True,'checks':checks,
            'sources':{str(path):hashlib.sha256(path.read_bytes()).hexdigest() for path in
                       [ROOT/'kernel/QcomXnuUsbDebug.c',args.device/'package/usb/NezhaUsb.c',args.device/'package/input/NezhaLog.c']}}
    (out/'report.json').write_text(json.dumps(report,indent=2)+'\n');print(json.dumps(checks,indent=2))
if __name__=='__main__':main()
