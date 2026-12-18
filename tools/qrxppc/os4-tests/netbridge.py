#!/usr/bin/env python3
"""Guest network bridge for a sandbox whose only way out is an HTTPS CONNECT proxy.
127.0.0.1:443 -> reads the TLS ClientHello's SNI, CONNECT sni:443 through the proxy, splices.
127.0.0.1:80  -> reads the HTTP request's Host, sends it over TLS to host:443 through the proxy.
The guest resolves unknown names to 127.0.0.1 (QRX_MOS_RESOLVE=127.0.0.1)."""
import os, socket, ssl, struct, sys, threading

PROXY = ('127.0.0.1', int(os.environ.get('HTTPS_PROXY', 'http://127.0.0.1:45585').rsplit(':', 1)[1].strip('/')))
CA = '/root/.ccr/ca-bundle.crt'

def log(*a):
    print(*a, file=sys.stderr, flush=True)

def recv_exact(s, n):
    b = b''
    while len(b) < n:
        c = s.recv(n - len(b))
        if not c:
            raise EOFError
        b += c
    return b

def sni_of(hello):
    try:
        p = 5 + 4 + 2 + 32
        p += 1 + hello[p]
        p += 2 + struct.unpack('>H', hello[p:p+2])[0]
        p += 1 + hello[p]
        end = p + 2 + struct.unpack('>H', hello[p:p+2])[0]
        p += 2
        while p + 4 <= end:
            t, l = struct.unpack('>HH', hello[p:p+4])
            if t == 0:
                return hello[p+9:p+9+struct.unpack('>H', hello[p+7:p+9])[0]].decode()
            p += 4 + l
    except Exception:
        pass
    return None

def tunnel(host, port):
    u = socket.create_connection(PROXY, timeout=30)
    u.sendall(b'CONNECT %s:%d HTTP/1.1\r\nHost: %s:%d\r\n\r\n' % (host.encode(), port, host.encode(), port))
    r = b''
    while b'\r\n\r\n' not in r:
        c = u.recv(4096)
        if not c:
            raise EOFError('proxy closed')
        r += c
    status = r.split(b'\r\n', 1)[0]
    if b' 200' not in status:
        raise OSError('proxy: %s' % status.decode(errors='replace'))
    u.settimeout(None)
    return u

def pump(a, b):
    try:
        while True:
            d = a.recv(65536)
            if not d:
                break
            b.sendall(d)
    except Exception:
        pass
    for s in (a, b):
        try:
            s.shutdown(socket.SHUT_RDWR)
        except Exception:
            pass

def splice(c, u):
    t = threading.Thread(target=pump, args=(u, c), daemon=True)
    t.start()
    pump(c, u)
    t.join()
    c.close(); u.close()

def serve_tls(c):
    head = recv_exact(c, 5)
    body = recv_exact(c, struct.unpack('>H', head[3:5])[0])
    host = sni_of(head + body)
    log('443', host)
    if not host:
        c.close(); return
    u = tunnel(host, 443)
    u.sendall(head + body)
    splice(c, u)

def serve_http(c):
    r = b''
    while b'\r\n\r\n' not in r:
        d = c.recv(4096)
        if not d:
            c.close(); return
        r += d
    host = None
    for line in r.split(b'\r\n')[1:]:
        if line.lower().startswith(b'host:'):
            host = line[5:].strip().decode().split(':')[0]
    log('80 ', host, r.split(b'\r\n', 1)[0].decode(errors='replace'))
    if not host:
        c.close(); return
    ctx = ssl.create_default_context(cafile=CA)
    u = ctx.wrap_socket(tunnel(host, 443), server_hostname=host)
    u.sendall(r)
    splice(c, u)

def listen(port, fn):
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('127.0.0.1', port))
    s.listen(32)
    while True:
        c, _ = s.accept()
        def run(c=c):
            try:
                fn(c)
            except Exception as e:
                log(port, 'error', e)
                c.close()
        threading.Thread(target=run, daemon=True).start()

threading.Thread(target=listen, args=(80, serve_http), daemon=True).start()
listen(443, serve_tls)
