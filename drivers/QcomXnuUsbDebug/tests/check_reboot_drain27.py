#!/usr/bin/env python3
"""Run actual USB request/drain/arm/consume plus the selected iOS27 board worker.

Only OS scheduling, USB hardware, framebuffer capture and the final PSCI are
mocked. A mutant retaining continuous log admission must fail the success case.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
from source_helpers import function

ROOT = Path(__file__).resolve().parents[1]


def cut(source, name, result):
    source = re.sub(r'(?m)^(?:static )?(?:int|void|size_t|uint64_t|char \*)\s*' + re.escape(name) + r'\(', name+'(', source)
    source = re.sub(r'(?m)^('+re.escape(name)+r'\([^\n]*\))\s*\{', r'\1\n{', source)
    return result+'\n'+function(source, name)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--device', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    args = p.parse_args()
    out = args.output
    out.mkdir(parents=True, exist_ok=False)
    native_path = ROOT/'kernel/QcomXnuUsbDebug.c'
    board_path = args.device/'package/Nezha27UsbControl.c'
    native, board = native_path.read_text(), board_path.read_text()
    names = [('qcom_usb_debug_control_reset_available','int'),
        ('qcom_usb_debug_control_use_restart_owner','int'), ('control_mix','static uint64_t'),
        ('control_rotate_session_owned','static void'), ('qcom_usb_debug_control_start','int'),
        ('append_text','static char *'), ('append_decimal','static char *'),
        ('control_reply_reboot','static size_t'), ('control_handle_frame','static void'),
        ('qcom_usb_debug_control_take_reboot','int'), ('control_reboot_valid_owned','static int'),
        ('qcom_usb_debug_control_arm_reboot','int'), ('qcom_usb_debug_control_consume_reboot','int'),
        ('qcom_usb_debug_control_reboot_failed','void'), ('qcom_usb_debug_wait_drained','int')]
    pieces = [cut(native, n, r) for n, r in names]
    pieces += [cut(board, n, r) for n, r in [('ram_only','static int'),
        ('restart_owner','static int'), ('nezha27_usb_control_prepare','void'),
        ('reboot_worker','static void'), ('nezha27_usb_control_service','void')]]
    code = '\n'.join(pieces)
    include = out/'reboot27-production.inc'
    include.write_text(code)
    fixture = ROOT/'tests/test_reboot_drain27.c'
    compiler = shutil.which('gcc')
    assert compiler
    flags = [compiler, '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-function', '-Wno-unused-variable', '-fsanitize=address,undefined',
        '-fno-sanitize-recover=all', '-I'+str(ROOT/'include'), '-I'+str(ROOT), '-I'+str(out)]
    exe = out/'reboot27'
    subprocess.run(flags+[str(fixture), str(ROOT/'kernel/QcomUsbScreenshot.c'), '-o', str(exe)], check=True)
    cases = ['success','continuous-log','guard-busy','buffer-busy','drain-fail','guard-timeout',
        'old-session','old-generation','owner-changed','disconnect','cancel','poll-fail',
        'generation-during-drain','owner-during-drain','session-during-drain','cancel-during-drain',
        'create-fail','wrong-cpu','no-control','no-mode','persistent-data','RAM-writes',
        'owner-after-arm','queue-after-arm','log-after-arm','generation-after-arm',
        'consume-once','not-armed','not-drained','failed-without-request','normal-shutdown-return',
        'nonreboot-continuous','generic-drain']
    checks = {case: subprocess.check_output([exe,case], text=True).strip() for case in cases}
    needle = 'else if (!reboot || soc_usb_buffer_is_quiesced(&usb_log_buffer) ||\n                     soc_usb_buffer_quiesce(&usb_log_buffer))'
    assert code.count(needle) == 1
    include.write_text(code.replace(needle, 'else if (1 /* regression: admit new logs throughout drain */)'))
    mutant = out/'reboot27-no-cutoff'
    subprocess.run(flags+[str(fixture),str(ROOT/'kernel/QcomUsbScreenshot.c'),'-o',str(mutant)], check=True)
    failure = subprocess.run([mutant,'continuous-log'], capture_output=True, text=True)
    assert failure.returncode and 'Assertion' in failure.stderr and '!continuous' in failure.stderr
    (out/'no-cutoff-rejected.txt').write_text(failure.stdout+failure.stderr)
    include.write_text(code)
    report = {'hardware_verified': False, 'consumer': str(board_path),
        'PSCI_and_USB_hardware_mocked': True, 'production_bodies_executed': [n for n,_ in names]+
        ['ram_only','restart_owner','nezha27_usb_control_prepare','reboot_worker','nezha27_usb_control_service'],
        'checks': checks, 'continuous_logging_regression_rejected': True,
        'sources': {str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in
            (native_path, ROOT/'kernel/QcomUsbBuffer.h', board_path, fixture)}}
    (out/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({'checks':len(checks),'continuous_logging_regression_rejected':True,'report':str(out/'report.json')}))


if __name__ == '__main__':
    main()
