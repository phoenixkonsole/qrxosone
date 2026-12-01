#!/usr/bin/env python3
"""Talks to pawhub-server (in the QRX OS One 64 guest or on the host) like PawHub's UI does and
checks the answers against git itself on an identical copy of the repository.
   guest-client.py PORT TOKEN HOST_COPY_OF_REPO GUEST_PATH_OF_REPO"""
import json, subprocess, sys, time, urllib.request, urllib.parse

port, token, host_repo, guest_repo = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
base = f'http://127.0.0.1:{port}/api/{token}/'


def wait_up():
    for _ in range(1200):
        try:
            urllib.request.urlopen(base + 'ping', timeout=5).read()
            return True
        except Exception:
            time.sleep(1)
    return False


def git_remote(args, stdin=b'', env=()):
    parts = ['GP1', guest_repo, str(len(args)), *args, str(len(env)), *env]
    body = ('\0'.join(parts) + '\0').encode() + stdin
    t0 = time.time()
    data = urllib.request.urlopen(urllib.request.Request(base + 'git', data=body, method='POST'), timeout=600).read()
    ms = (time.time() - t0) * 1000
    out, err, code, o = b'', b'', None, 0
    while o + 5 <= len(data):
        n = int.from_bytes(data[o + 1:o + 5], 'big')
        k, d = chr(data[o]), data[o + 5:o + 5 + n]
        o += 5 + n
        if k == '1': out += d
        elif k == '2': err += d
        elif k == 'x': code = int(d)
    return code, out, err, ms


ENV = ['GIT_AUTHOR_NAME=Paw Tester', 'GIT_AUTHOR_EMAIL=paw@example.com', 'GIT_COMMITTER_NAME=Paw Tester',
       'GIT_COMMITTER_EMAIL=paw@example.com', 'GIT_AUTHOR_DATE=1767225600 +0100', 'GIT_COMMITTER_DATE=1767225600 +0100']


def git_local(args, stdin=b''):
    env = dict(x.split('=', 1) for x in ENV)
    env.update(HOME='/nonexistent', GIT_CONFIG_NOSYSTEM='1', LANG='C')
    p = subprocess.run(['git'] + args, cwd=host_repo, input=stdin, capture_output=True, env=env)
    return p.returncode, p.stdout


LOG = '--format=%H%x00%h%x00%s%x00%b%x00%an <%ae> %ad%x00%cn <%ce> %cd%x00%P%x00%(trailers:unfold,only)%x00%D'
CASES = [
    (['--version'], None, False),
    (['rev-parse', '--is-bare-repository', '--show-cdup', '--git-dir'], None, False),
    (['--no-optional-locks', 'status', '--untracked-files=all', '--branch', '--porcelain=2', '-z'], None, False),
    (['for-each-ref', '--format=%00%(refname)%00%(refname:short)%00%(upstream:short)%00%(objectname)%00%(symref)%00', 'refs/heads', 'refs/remotes'], None, False),
    (['log', '--date=raw', '--max-count=100', '-z', LOG, '--no-show-signature', '--no-color', '--'], None, False),
    (['log', 'HEAD', '-C', '-M', '-m', '-1', '--no-show-signature', '--first-parent', '--raw', '--format=format:', '--numstat', '-z', '--'], None, False),
    (['diff', '--no-ext-diff', '--patch-with-raw', '-z', '--no-color', 'HEAD', '--', ':(literal)src/main.c'], None, False),
    (['show-ref', '--tags', '-d'], None, False),
    (['branch', '--', 'from-guest'], None, True),
    (['update-index', '--add', '--remove', '--replace', '-z', '--stdin'], b'src/main.c\0new.txt', True),
    (['commit', '-F', '-'], b'Committed in QRX OS One 64\n', True),
    (['--no-optional-locks', 'status', '--untracked-files=all', '--branch', '--porcelain=2', '-z'], None, False),
    (['log', '--date=raw', '--max-count=100', '-z', LOG, '--no-show-signature', '--no-color', '--'], None, False),
    (['checkout', '--progress', 'from-guest', '--'], None, True),
    (['rev-list', '--left-right', '--count', '--end-of-options', 'main...from-guest', '--'], None, False),
]

if not wait_up():
    print('API FAIL: the server did not answer'); sys.exit(1)
fails = 0
for args, stdin, mutates in CASES:
    code, out, err, ms = git_remote(args, stdin or b'', ENV)
    if args == ['--version']:
        ok = code == 0 and out.startswith(b'git version')
        exp = b'git version ...'
    else:
        ecode, exp = git_local(args, stdin or b'')
        if args[0] == 'commit':                     # git prints a diffstat after the summary line
            out, exp = out.split(b'\n')[0], exp.split(b'\n')[0]
        if args[0] == 'checkout':
            out, exp = b'', b''
        ok = code == ecode and out == exp
    print(f"{'ok  ' if ok else 'FAIL'} {ms:8.0f} ms  git {' '.join(args)[:90]}")
    if not ok:
        fails += 1
        print('   guest:', code, out[:400], err[:300])
        print('   git:  ', exp[:400])
# in parallel: 8 connections at once (one server thread each, on 2+ cores) on the same repository:
# the repository cache's lock and condition, the static mutexes of the server and of libpthread
import concurrent.futures
PAR = [['--no-optional-locks', 'status', '--untracked-files=all', '--branch', '--porcelain=2', '-z'],
       ['log', '--date=raw', '--max-count=100', '-z', LOG, '--no-show-signature', '--no-color', '--'],
       ['for-each-ref', '--format=%00%(refname)%00%(objectname)%00', 'refs/heads'],
       ['rev-list', '--left-right', '--count', '--end-of-options', 'main...from-guest', '--']]
expect = {tuple(a): git_local(a)[1] for a in PAR}
t0 = time.time()
with concurrent.futures.ThreadPoolExecutor(8) as ex:
    jobs = [ex.submit(git_remote, PAR[i % len(PAR)], b'', ENV) for i in range(32)]
    res = [(PAR[i % len(PAR)], j.result()) for i, j in enumerate(jobs)]
bad = sum(1 for a, r in res if r[0] != 0 or r[1] != expect[tuple(a)])
print(f"{'ok  ' if not bad else 'FAIL'} {(time.time() - t0) * 1000:8.0f} ms  32 calls on 8 connections at once ({bad} wrong)")
fails += 1 if bad else 0
print('API PASS' if not fails else f'API FAIL ({fails})')
try:
    urllib.request.urlopen(base + 'ping', timeout=5).read()
except Exception:
    pass
