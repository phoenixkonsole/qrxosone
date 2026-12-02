#!/usr/bin/env python3
"""Runs SpiderMonkey's jit-tests in QRX OS One 64: many tests per boot of the emulator, each its own js
shell run, then compares each result with what the test's |jit-test| line expects.

  jittests-guest.py run  --bundle DIR --tests basic/a.js,... | --dir basic [--from N --count N]
                         [--flags "--no-ion --baseline-eager"] [--seconds S] --log LOG
  jittests-guest.py check LOG

The tests are expected in <bundle>/System64/JS/jt (lib/, modules/, tests/ of js/src/jit-test). An
assertion failure or crash ends the run of that test (QRX_ABORT_EXIT, qrxposix.c) instead of waiting on
the console. The engine is /opt/qrx-os-one/armx86/build/qrx_ec64_run, the kernel and modules those of
the bundle, as runjit-guest.sh uses them."""
import time, argparse, os, re, subprocess, sys

ap = argparse.ArgumentParser()
ap.add_argument('mode', choices=['run', 'check'])
ap.add_argument('log', nargs='?')
ap.add_argument('--bundle', default='/opt/qrx-os-one/bundle')
ap.add_argument('--dir')
ap.add_argument('--tests')
ap.add_argument('--from', dest='first', type=int, default=0)
ap.add_argument('--count', type=int, default=100)
ap.add_argument('--flags', default='--no-ion --baseline-eager')
ap.add_argument('--binary', default='jsjit')
ap.add_argument('--seconds', type=int, default=1800)
ap.add_argument('--cores', default='2')
ap.add_argument('--test-seconds', type=int, default=240)
a = ap.parse_args()

JT = os.path.join(a.bundle, 'System64/JS/jt')


def header(path):
    """The |jit-test| options of a test: flags, expected error, exit status, skip."""
    opts = {'flags': [], 'error': None, 'exitstatus': None, 'skip': False}
    with open(path, errors='replace') as f:
        first = f.readline()
    m = re.search(r'\|jit-test\|(.*)', first)
    if not m:
        return opts
    for part in m.group(1).split(';'):
        part = part.strip()
        if not part:
            continue
        name, _, value = part.partition(':')
        name, value = name.strip(), value.strip()
        if name == 'error':
            opts['error'] = value
        elif name == 'exitstatus':
            opts['exitstatus'] = int(value)
        elif name.startswith('--'):
            opts['flags'].append(part)
        elif name in ('slow', 'allow-oom', 'allow-unhandlable-oom', 'allow-overrecursed', 'crash',
                      'skip-if', 'skip-variant-if', 'module', 'test-also', 'test-join', 'tz-pacific',
                      'debug', 'valgrind', 'need-for-each', 'include'):
            if name in ('slow', 'crash', 'module', 'include', 'tz-pacific', 'skip-if'):
                opts['skip'] = True   # not handled here (skip-if needs the shell's getBuildConfiguration)
    return opts


def run():
    if a.tests:
        tests = a.tests.split(',')
    else:
        d = os.path.join(JT, 'tests', a.dir)
        tests = sorted(os.path.join(a.dir, t) for t in os.listdir(d) if t.endswith('.js'))
        tests = tests[a.first:a.first + a.count]
    skipped = 0
    todo = []
    for t in tests:
        h = header(os.path.join(JT, 'tests', t))
        if h['skip']:
            skipped += 1
            print(f'SKIP {t}')
            continue
        scriptdir = '/SYS/JS/jt/tests/' + os.path.dirname(t) + '/'
        cmd = (f'SYS:JS/{a.binary} {a.flags} {" ".join(h["flags"])} '
               f'-e "const platform=\'aros\'" -e "const libdir=\'/SYS/JS/jt/lib/\'" '
               f'-e "const scriptdir=\'{scriptdir}\'" -f SYS:JS/jt/lib/prologue.js '
               f'--module-load-path=/SYS/JS/jt/modules -f SYS:JS/jt/tests/{t}')
        todo.append((t, cmd))
    K = os.path.join(a.bundle, 'ARMithlon.app/Contents/Resources/qrx64')
    mods = [os.path.join(K, m.strip()) for m in open(os.path.join(K, 'modules.txt')) if m.strip()]
    deadline = time.time() + a.seconds
    open(a.log, 'w').close()
    boots = 0
    # One boot runs the tests left. A test that hangs (an endless loop, or a program that cannot end:
    # after an abort AROS's pthread library waits for the other threads forever) stops that boot
    # after --test-seconds; the next boot goes on with the test after it.
    while todo and time.time() < deadline and boots < 50:
        boots += 1
        lines = ['SetClock LOAD', 'Assign >NIL: T: SYS:T', 'Stack 4000000', 'Set QRX_BACKTRACE 1',
                 'Set QRX_ABORT_EXIT 1']
        for t, cmd in todo:
            lines += [f'Echo "QJT begin {t}"', cmd, 'Echo "QJT end $RC"']
        lines.append('Echo "QJT done"')
        open(os.path.join(a.bundle, 'System64/S/Startup-Sequence'), 'w').write('\n'.join(lines) + '\n')
        secs = int(max(60, deadline - time.time()))
        cmd = ['/opt/qrx-os-one/armx86/build/qrx_ec64_run', '--cores', a.cores, '--ram', '2048',
               '--hostfs', os.path.join(a.bundle, 'System64'), '--cmdline', 'econsole-startup',
               '--seconds', str(secs), os.path.join(K, 'core.elf')] + mods
        start = os.path.getsize(a.log)
        with open(a.log, 'a') as out:
            p = subprocess.Popen(['timeout', str(secs + 60)] + cmd, stdout=out, stderr=subprocess.STDOUT)
        last_change, last_len, current, hung = time.time(), -1, None, None
        while p.poll() is None:
            time.sleep(5)
            with open(a.log, errors='replace') as f:
                f.seek(start)
                text = f.read()
            if 'QJT done' in text:
                break
            if len(text) != last_len:
                last_len, last_change = len(text), time.time()
            begins = list(re.finditer(r'QJT begin (\S+)', text))
            current = begins[-1].group(1) if begins and 'QJT end' not in text[begins[-1].end():] else None
            quiet = time.time() - last_change
            if current and (quiet > a.test_seconds or ('QRXBT end' in text.split('QJT begin ' + current)[-1] and quiet > 30)):
                hung = current
                break
            if not begins and quiet > a.test_seconds:
                hung = '(boot)'
                break
        if p.poll() is None:
            time.sleep(2)
            p.terminate()
            p.wait()
        with open(a.log, errors='replace') as f:
            f.seek(start)
            text = f.read()
        done = set(re.findall(r'QJT begin (\S+)\n', text))
        if 'QJT done' in text:
            todo = []
            break
        if hung and hung != '(boot)':
            with open(a.log, 'a') as out:
                out.write(f'\nQJT stopped {hung}\n')
            idx = [t for t, _ in todo].index(hung)
            todo = todo[idx + 1:]
        else:
            todo = [(t, c) for t, c in todo if t not in done]
    print(f'{len(tests) - skipped} run, {skipped} skipped, {boots} boots; log {a.log}')
    check(a.log)


def check(log):
    text = open(log, errors='replace').read()
    res = {'pass': [], 'fail': [], 'timeout': []}
    for m in re.finditer(r'QJT begin (\S+)\n(.*?)(?:QJT end (\d+)|(?=QJT begin)|\Z)', text, re.S):
        t, out, rc = m.group(1), m.group(2), m.group(3)
        h = header(os.path.join(JT, 'tests', t))
        if rc is None:
            res['timeout'].append((t, out[-300:]))
            continue
        rc = int(rc)
        if h['error']:
            ok = h['error'] in out and rc != 0
        elif h['exitstatus'] is not None:
            ok = rc == h['exitstatus']
        else:
            ok = rc == 0
        res['pass' if ok else 'fail'].append((t, out.strip()[-400:]))
    for t, o in res['fail']:
        print(f'FAIL {t}\n    ' + o.replace('\n', '\n    '))
    for t, o in res['timeout']:
        print(f'UNFINISHED {t}\n    ' + o.replace('\n', '\n    '))
    print(f"pass {len(res['pass'])}, fail {len(res['fail'])}, unfinished {len(res['timeout'])}")


if a.mode == 'run':
    run()
else:
    check(a.log)
