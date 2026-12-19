#!/usr/bin/env python3
"""Tests qrxcode-server's HTTP API from outside (the build host).

usage: api-test.py PORT TOKEN guest            the server runs in the QRX OS One 64 guest with
                                               Work:proj (run-guest-server.sh made it)
       api-test.py PORT TOKEN host DIR         the server runs on the host with DIR as its folder

Waits for the server (the guest needs a while to boot), checks every call the qrx-host extension
makes, and prints "API PASS" or "API FAIL: ...". Times are printed per call: on the emulated
68100EC64 they show where the time goes.
"""
import http.client
import json
import os
import sys
import time
import urllib.parse

PORT, TOKEN, MODE = int(sys.argv[1]), sys.argv[2], sys.argv[3]
if MODE == 'guest':
    ROOT = '/Work/proj'
else:
    ROOT = os.path.abspath(sys.argv[4])
    os.makedirs(ROOT + '/src', exist_ok=True)
    open(ROOT + '/src/main.c', 'w').write('int main(void)\n{\n    return hello_world(42);\n}\n')
    open(ROOT + '/README.txt', 'w').write('Hallo QRX\nzweite Zeile mit hello_world\n')
    open(ROOT + '/müll.txt', 'w', encoding='utf-8').write('grüße\n')
failures = []
UML = 'm\u00fcll.txt'


def conn():
    return http.client.HTTPConnection('127.0.0.1', PORT, timeout=120)


def req(method, path, params=None, body=None, headers=None, api=True):
    url = (f'/api/{TOKEN}/{path}' if api else path)
    if params:
        url += '?' + urllib.parse.urlencode(params, doseq=True)
    h = {'Host': f'127.0.0.1:{PORT}'}
    h.update(headers or {})
    t0 = time.time()
    c = conn()
    c.request(method, url, body=body, headers=h)
    r = c.getresponse()
    data = r.read()
    c.close()
    print(f'{method} {path:14} {r.status} {len(data):6} bytes {1000 * (time.time() - t0):8.1f} ms', flush=True)
    return r, data


def check(cond, what):
    if not cond:
        failures.append(what)
        print('  FAIL:', what, flush=True)


# wait for the server
deadline = time.time() + float(os.environ.get('QRX_WAIT', '850'))
while True:
    try:
        r, d = req('GET', 'info')
        if r.status == 200:
            break
    except OSError:
        pass
    if time.time() > deadline:
        print('API FAIL: server never answered')
        sys.exit(1)
    time.sleep(1)
info = json.loads(d)
print('info:', info, flush=True)

r, d = req('GET', 'stat', {'p': ROOT + '/src/main.c'})
st = json.loads(d)
check(r.status == 200 and st['type'] == 1 and st['size'] == 47, f'stat main.c: {st}')
r, d = req('GET', 'stat', {'p': ROOT})
check(json.loads(d).get('type') == 2, 'stat folder is a directory')
r, d = req('GET', 'stat', {'p': ROOT + '/nope'})
check(r.status == 404 and json.loads(d)['code'] == 'FileNotFound', 'stat of a missing file: FileNotFound')

if MODE == 'guest':
    r, d = req('PUT', 'write', {'p': ROOT + '/' + UML}, body='gr\u00fc\u00dfe\n'.encode('latin-1'))
    check(r.status == 204, 'write the file with the umlaut')
r, d = req('GET', 'ls', {'p': ROOT})
names = sorted(e[0] for e in json.loads(d))
check(names == sorted(['README.txt', 'müll.txt', 'src']), f'ls: {names}')
if MODE == 'guest':
    r, d = req('GET', 'ls', {'p': '/'})
    vols = [e[0] for e in json.loads(d)]
    check('Work' in vols and 'SYS' in vols, f'volumes and assigns: {vols}')

r, d = req('GET', 'read', {'p': ROOT + '/müll.txt'})
check(r.status == 200 and d == ('grüße\n'.encode('latin-1') if MODE == 'guest' else 'grüße\n'.encode()),
      f'read the file with the umlaut: {d!r}')

content = b'line 1\nhello_world again\n' * 1000
r, d = req('PUT', 'write', {'p': ROOT + '/new.txt', 'c': 1, 'o': 1}, body=content)
check(r.status == 204, 'write new.txt')
r, d = req('GET', 'read', {'p': ROOT + '/new.txt'})
check(d == content, 'read back new.txt')
r, d = req('PUT', 'write', {'p': ROOT + '/new.txt', 'c': 1, 'o': 0}, body=b'x')
check(r.status == 409, 'write without overwrite: FileExists')

r, d = req('POST', 'mkdir', {'p': ROOT + '/dir'})
check(r.status == 204, 'mkdir')
r, d = req('POST', 'cp', {'a': ROOT + '/src', 'b': ROOT + '/dir/src2'})
check(r.status == 204, 'copy a folder')
r, d = req('POST', 'mv', {'a': ROOT + '/dir/src2', 'b': ROOT + '/dir/src3'})
check(r.status == 204, 'rename')
r, d = req('GET', 'stat', {'p': ROOT + '/dir/src3/main.c'})
check(r.status == 200, 'the copied file after the rename')

r, d = req('GET', 'ls', {'p': ROOT})
print('ls before grep:', json.loads(d), flush=True)
r, d = req('GET', 'grep', {'p': ROOT, 'q': 'hello_world', 'max': 100000})
lines = [json.loads(x) for x in d.decode().splitlines()]
files = sorted(x['f'] for x in lines if 'f' in x)
done = [x for x in lines if x.get('done')]
check(files == sorted(['README.txt', 'src/main.c', 'new.txt', 'dir/src3/main.c']), f'grep files: {files}')
nmatch = sum(len(x['l']) for x in lines if 'f' in x)
check(nmatch == 1003, f'grep line count {nmatch}')
m = [x for x in lines if x.get('f') == 'src/main.c'][0]['l'][0]
check(m[0] == 2 and m[3] == [[11, 22]], f'grep position {m}')
print('grep:', done, flush=True)

r, d = req('GET', 'grep', {'p': ROOT, 'q': r'ret[a-z]+n\s+\w+\(', 're': 1, 'x': ['dir/**']})
lines = [json.loads(x) for x in d.decode().splitlines()]
check([x['f'] for x in lines if 'f' in x] == ['src/main.c'], f'regex grep with exclude: {lines}')
r, d = req('GET', 'grep', {'p': ROOT, 'q': 'HELLO_WORLD', 'w': 1, 'i': ['**/*.c']})
lines = [json.loads(x) for x in d.decode().splitlines()]
check(sorted(x['f'] for x in lines if 'f' in x) == ['dir/src3/main.c', 'src/main.c'], f'case-insensitive word grep in *.c: {lines}')
r, d = req('GET', 'grep', {'p': ROOT, 'q': 'a(b', 're': 1})
check(b'error' in d, 'a bad regex is reported')

r, d = req('GET', 'find', {'p': ROOT, 'q': 'smc'})
found = [json.loads(x) for x in d.decode().splitlines()]
check('src/main.c' in found and 'dir/src3/main.c' in found, f'find: {found}')

r, d = req('POST', 'rm', {'p': ROOT + '/dir', 'r': 1})
check(r.status == 204, 'delete a folder recursively')
r, d = req('POST', 'rm', {'p': ROOT + '/new.txt'})
check(r.status == 204, 'delete a file')

# watching: a change made outside the server is seen by the poll
r, d = req('POST', 'watch', {'p': ROOT, 'r': 1})
check(json.loads(d)['id'] > 0, 'watch')
r, d = req('GET', 'events', {'s': 0, 't': 0})
seq = json.loads(d)['s']
r, d = req('PUT', 'write', {'p': ROOT + '/w.txt'}, body=b'w')
r, d = req('GET', 'events', {'s': seq, 't': 5000})
ev = json.loads(d)['e']
check([2, ROOT + '/w.txt'] in ev, f'event for a write: {ev}')
req('POST', 'rm', {'p': ROOT + '/w.txt'})

# the page: token as parameter, then as cookie
r, d = req('GET', '/', {'tkn': TOKEN}, api=False)
cookie = r.getheader('Set-Cookie', '')
check(r.status == 302 and cookie.startswith(f'qrxtkn={TOKEN}'), 'token becomes a cookie')
r, d = req('GET', '/', api=False, headers={'Cookie': cookie.split(';')[0]})
check(r.status == 200 and b'/Work/proj' in d if MODE == 'guest' else r.status == 200, f'page with the folder: {d[:300]!r}')
r, d = req('GET', '/t/' + TOKEN, api=False)
check(r.status == 302 and r.getheader('Set-Cookie', '').startswith(f'qrxtkn={TOKEN}') and r.getheader('Location') == '/',
      'start address /t/<token> sets the cookie')
r, d = req('GET', '/t/wrong', api=False)
check(r.status == 403, 'start address with a wrong token')
r, d = req('GET', '/', api=False)
check(r.status == 403, 'page without the token')
r, d = req('GET', 'info', headers={'Host': f'evil.example:{PORT}'})
check(r.status == 403, 'other Host header refused')
r, d = req('GET', '/api/wrong/info', api=False)
check(r.status == 403, 'wrong token refused')

# a shell
r, d = req('POST', 'term/open', {'cwd': ROOT, 'cols': 80, 'rows': 24})
t = json.loads(d)
print('terminal:', t, flush=True)
req('POST', 'term/write', {'id': t['id']}, body=b'Echo QRXSHELL-OK\n' if MODE == 'guest' else b'echo QRXSHELL-OK\n')
out = b''
for _ in range(20):
    r, d = req('GET', 'term/read', {'id': t['id'], 't': 5000})
    out += d
    if b'QRXSHELL-OK' in out.replace(b'Echo QRXSHELL-OK', b'').replace(b'echo QRXSHELL-OK', b''):
        break
print('shell output:', out[-300:], flush=True)
check(b'QRXSHELL-OK' in out.replace(b'Echo QRXSHELL-OK', b'').replace(b'echo QRXSHELL-OK', b''), 'shell runs a command')
req('POST', 'term/close', {'id': t['id']})

print('API PASS' if not failures else 'API FAIL: ' + '; '.join(failures), flush=True)
sys.exit(1 if failures else 0)
