#!/usr/bin/env python3
"""Exercise the real versioned patch manager on independent source fixtures.

This checks lifecycle, exact consumer source identity and atomic refusal. It
does not compile XNU, validate arm64e code generation, open USB, or boot a device.
"""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
PROFILE = 'darwin25-xnu12377-unixnu'


def run(argv, cwd=None):
    return subprocess.check_output([str(a) for a in argv], cwd=cwd, stderr=subprocess.STDOUT)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--xnu', type=Path, required=True,
                        help='exact XNU12377 checkout after the pinned UniXNU/sheng consumer chain')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    source, out = args.xnu.resolve(), args.output.resolve()
    if ROOT == out or ROOT in out.parents or not any(p in ('tmp', '.cache') for p in out.parts):
        parser.error('new output must be outside module source under tmp/ or .cache/')
    if out.exists():
        parser.error('refuse to overwrite evidence')
    spec = importlib.util.spec_from_file_location('qud_patches', ROOT / 'scripts/xnu_patches.py')
    manager = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(manager)
    config, patches = manager.patch_set(PROFILE)
    manager.operate(source, PROFILE, 'check')
    before = {name: (source / name).read_bytes() for name in config['translation_units']}
    source_diff = run(['git', '-C', source, 'diff', '--binary'])
    module_state = run(['git', '-C', ROOT, 'diff', '--binary'])
    out.mkdir(parents=True)
    fixture = out / 'source'
    run(['git', 'clone', '--quiet', '--shared', '--no-checkout', source, fixture])
    run(['git', 'checkout', '--quiet', '--detach', config['xnu_revision']], fixture)
    for name, data in before.items():
        target = fixture / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    checks = {}

    def snapshot():
        return {name: (fixture / name).read_bytes() for name in before}

    def refuses(label, action):
        saved = snapshot()
        try:
            manager.operate(fixture, PROFILE, action)
        except ValueError as exc:
            checks[label] = str(exc)
        else:
            raise RuntimeError(label + ' unexpectedly accepted')
        if snapshot() != saved:
            raise RuntimeError(label + ' modified source on refusal')

    refuses('reverse-unapplied', 'reverse')
    checks['check-clean'] = manager.operate(fixture, PROFILE, 'check')['state_before']
    manager.operate(fixture, PROFILE, 'apply')
    checks['status-applied'] = manager.operate(fixture, PROFILE, 'status')['state_before']
    refuses('double-apply', 'apply')
    patched = snapshot()
    # An unrelated comment preserves every patch context. Source identity must
    # still reject it, both before forward application and before reversal.
    name = 'pexpert/arm/pe_kprintf.c'
    (fixture / name).write_bytes(patched[name] + b'\n/* mismatched consumer */\n')
    refuses('changed-applied-source', 'reverse')
    (fixture / name).write_bytes(patched[name])
    manager.operate(fixture, PROFILE, 'reverse')
    if snapshot() != before:
        raise RuntimeError('roundtrip did not restore all source bytes')
    checks['roundtrip-source-hashes'] = 'all nine units identical'
    (fixture / name).write_bytes(before[name] + b'\n/* mismatched consumer */\n')
    refuses('changed-ready-source', 'apply')
    (fixture / name).write_bytes(before[name])
    (fixture / name).write_bytes(before[name].replace(
        b'static void serial_putc_crlf(char c);', b'/* conflicting anchor */'))
    refuses('conflicting-apply-atomic', 'apply')
    (fixture / name).write_bytes(before[name])
    unrelated = out / 'unrelated'
    unrelated.mkdir()
    run(['git', 'init', '-q'], unrelated)
    run(['git', '-c', 'user.name=QUD check', '-c', 'user.email=qud@example.invalid',
         '-c', 'commit.gpgsign=false', 'commit', '--allow-empty', '-qm', 'wrong revision'], unrelated)
    try:
        manager.operate(unrelated, PROFILE, 'check')
    except ValueError as exc:
        checks['unsupported-revision'] = str(exc)
    else:
        raise RuntimeError('wrong XNU revision unexpectedly accepted')
    # Legacy Darwin22 patches and pin remain unchanged by the new profile.
    manifest = json.loads((ROOT / 'patches' / PROFILE / 'consumer.json').read_text())
    legacy, legacy_series = manager.patch_set('darwin22')
    if legacy['xnu_revision'] != '1b191cb58250d0705d8a51287127505aa4bc0789':
        raise RuntimeError('legacy revision changed')
    if {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in legacy_series} != manifest['original_darwin22_patch_sha256']:
        raise RuntimeError('legacy patches changed')
    checks['darwin22-pin-and-patches'] = 'unchanged'
    if before != {name: (source / name).read_bytes() for name in before} or source_diff != run(['git', '-C', source, 'diff', '--binary']):
        raise RuntimeError('input consumer tree changed during check')
    if module_state != run(['git', '-C', ROOT, 'diff', '--binary']):
        raise RuntimeError('module source changed during check')
    checks['input-source-preserved'] = 'exact match'
    report = {
        'profile': PROFILE, 'source_revision': config['xnu_revision'], 'checks': checks,
        'patch_sha256': {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in patches},
        'kernel_compiled': False, 'arm64e_codegen_qualified': False, 'hardware_verified': False,
    }
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(str(len(checks)) + ' real patch lifecycle/identity checks passed; no kernel compilation or hardware claim')


if __name__ == '__main__':
    main()
