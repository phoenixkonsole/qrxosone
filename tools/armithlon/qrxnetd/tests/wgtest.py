#!/usr/bin/env python3
"""End-to-end test of qrxnetd's WireGuard mode on one machine: wgpeer (wireguard-go in user space)
is the server, qrxnetd the client, and this script talks SOCKS5 to qrxnetd's Unix socket as the
engine does. Usage: wgtest.py WGPEER QRXNETD"""
import os, socket, struct, subprocess, sys, tempfile, time, hashlib

wgpeer, qrxnetd = sys.argv[1], sys.argv[2]
d = tempfile.mkdtemp()
port = 51820 + os.getpid() % 1000
peer = subprocess.Popen([wgpeer, d, str(port)], stderr=subprocess.PIPE, text=True)
line = peer.stderr.readline()
assert 'READY' in line, line
cfg = os.path.join(d, 'net.cfg')
open(cfg, 'w').write(f"""mode = wireguard
private_key = {open(os.path.join(d, 'client.key')).read()}
address = 10.0.0.2
dns = 10.0.0.1
peer_public_key = {open(os.path.join(d, 'server.pub')).read()}
endpoint = 127.0.0.1:{port}
keepalive = 25
""")
sock = os.path.join(d, 'qrxnetd.sock')
t0 = time.time()
net = subprocess.Popen([qrxnetd, cfg, sock], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
ready = net.stdout.readline().strip()
print(f'qrxnetd: {ready!r} after {time.time() - t0:.2f} s')
assert ready == 'READY', net.stderr.read()

def socks(cmd, host, port):
    s = socket.socket(socket.AF_UNIX)
    s.connect(sock)
    s.sendall(b'\x05\x01\x00')
    assert s.recv(2) == b'\x05\x00'
    if isinstance(host, bytes):
        a = b'\x01' + host
    else:
        a = b'\x03' + bytes([len(host)]) + host.encode()
    s.sendall(bytes([5, cmd, 0]) + a + struct.pack('>H', port))
    r = b''
    while len(r) < 10:
        r += s.recv(10 - len(r))
    return s, r[1], socket.inet_ntoa(r[4:8])

def http(host, path='/'):
    s, code, _ = socks(1, host, 80)
    if code != 0:
        return code, b''
    s.sendall(f'GET {path} HTTP/1.0\r\nHost: x\r\n\r\n'.encode())
    data = b''
    while True:
        b = s.recv(65536)
        if not b:
            break
        data += b
    s.close()
    return code, data.split(b'\r\n\r\n', 1)[1]

ok = True
def check(name, cond, info=''):
    global ok
    ok &= bool(cond)
    print(('PASS ' if cond else 'FAIL ') + name + (f' ({info})' if info else ''))

code, body = http(socket.inet_aton('10.0.0.1'))
check('CONNECT to an IP in the tunnel', code == 0 and b'you are 10.0.0.2' in body, body.strip().decode())
code, body = http('test.qrx')
check('CONNECT to a name (DNS inside the tunnel)', code == 0 and b'hello' in body)
s, code, addr = socks(0xF0, 'test.qrx', 0); s.close()
check('RESOLVE through the tunnel DNS', code == 0 and addr == '10.0.0.1', addr)
t0 = time.time()
s, code, addr = socks(0xF0, 'nowhere.invalid', 0); s.close()
dt = time.time() - t0
check('RESOLVE of an unknown name fails at once (NXDOMAIN)', code != 0 and dt < 1, f'code {code}, {dt:.2f} s')
s, code, _ = socks(1, socket.inet_aton('10.0.0.1'), 81); s.close()
check('CONNECT to a closed port fails', code != 0, f'code {code}')
s, code, _ = socks(1, socket.inet_aton('192.0.2.1'), 80); s.close()
check('CONNECT outside the tunnel network fails', code != 0, f'code {code}')
t0 = time.time()
code, body = http('big.qrx', '/big')
want = bytes(i * 7 % 251 for i in range(1 << 20))
dt = time.time() - t0
check('1 MiB through the tunnel, intact', body == want, f'{len(body)} bytes, {len(body) / dt / 1e6:.1f} MB/s')
import concurrent.futures
with concurrent.futures.ThreadPoolExecutor(8) as ex:
    res = list(ex.map(lambda i: http(socket.inet_aton('10.0.0.1')), range(16)))
check('16 connections at once', all(c == 0 and b'hello' in b for c, b in res))
s, code, _ = socks(3, socket.inet_aton('10.0.0.1'), 53); s.close()
check('UDP ASSOCIATE is refused', code == 7, f'code {code}')

net.terminate(); peer.terminate()
print('all passed' if ok else 'FAILED')
sys.exit(0 if ok else 1)
