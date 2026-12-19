#!/usr/bin/env python3
"""Small NFSv3 server over TCP for testing AmiNFSv3 (portmap 111, mountd 20048, nfsd 2049).
Exports one directory (the argument, default ./export) as /export; NFSD_LOG=file logs the calls.
RFC 1813 / RFC 1057, record-marked TCP. Ports 111 and 2049 need root. No authentication."""
import os, socket, socketserver, stat, struct, sys, threading, time

EXPORT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else 'export')
EXPNAME = '/export'
MOUNTPORT = 20048
LOG = open(os.environ.get('NFSD_LOG', '/dev/null'), 'a', buffering=1)
VERF = struct.pack('>Q', int(time.time()))

handles, paths = {}, {}
lock = threading.Lock()
serial = [0]          # handles are never reused (a removed path's number stays taken)


def fh_of(path):
    path = os.path.normpath(path)
    with lock:
        if path not in paths:
            serial[0] += 1
            h = struct.pack('>QQ', 0x51525846, serial[0])
            paths[path] = h
            handles[h] = path
        return paths[path]


class P:
    def __init__(s): s.b = bytearray()
    def u32(s, v): s.b += struct.pack('>I', v & 0xffffffff); return s
    def u64(s, v): s.b += struct.pack('>Q', v & 0xffffffffffffffff); return s
    def opaque(s, d): s.u32(len(d)); s.b += d; s.b += b'\0' * (-len(d) % 4); return s
    def string(s, t): return s.opaque(t.encode('utf-8', 'surrogateescape'))


class U:
    def __init__(s, d, o=0): s.d, s.o = d, o
    def u32(s):
        v, = struct.unpack_from('>I', s.d, s.o); s.o += 4; return v
    def u64(s):
        v, = struct.unpack_from('>Q', s.d, s.o); s.o += 8; return v
    def opaque(s):
        n = s.u32(); v = bytes(s.d[s.o:s.o + n]); s.o += n + (-n % 4); return v
    def string(s): return s.opaque().decode('utf-8', 'surrogateescape')


def fattr(p, path):
    st = os.lstat(path)
    t = 2 if stat.S_ISDIR(st.st_mode) else (5 if stat.S_ISLNK(st.st_mode) else 1)
    p.u32(t).u32(stat.S_IMODE(st.st_mode)).u32(st.st_nlink).u32(st.st_uid).u32(st.st_gid)
    p.u64(st.st_size).u64(st.st_blocks * 512).u32(0).u32(0).u64(1).u64(st.st_ino)
    for tm in (st.st_atime, st.st_mtime, st.st_ctime):
        p.u32(int(tm)).u32(int((tm % 1) * 1e9))


def post_attr(p, path):
    if path and os.path.lexists(path):
        p.u32(1); fattr(p, path)
    else:
        p.u32(0)


def wcc(p, path):
    p.u32(0); post_attr(p, path)


def errno_nfs(e):
    return {2: 2, 13: 13, 17: 17, 20: 20, 21: 21, 28: 28, 30: 30, 36: 63, 39: 66}.get(e.errno, 5)


def sattr(u, path):
    mode = u.u32() and u.u32()
    uid = u.u32() and u.u32()
    gid = u.u32() and u.u32()
    size = u.u64() if u.u32() else None
    at = u.u32()
    atv = (u.u32(), u.u32()) if at == 2 else None
    mt = u.u32()
    mtv = (u.u32(), u.u32()) if mt == 2 else None
    return mode, size, at, atv, mt, mtv


def apply_sattr(path, a):
    mode, size, at, atv, mt, mtv = a
    if mode:
        os.chmod(path, mode)
    if size is not None:
        os.truncate(path, size)
    if mt:
        st = os.stat(path)
        m = mtv[0] + mtv[1] / 1e9 if mtv else time.time()
        a_ = atv[0] + atv[1] / 1e9 if atv else (time.time() if at == 1 else st.st_atime)
        os.utime(path, (a_, m))


def nfs(proc, u):
    p = P()
    def path_of(h):
        return handles.get(h)
    if proc == 0:
        return p
    fh = u.opaque()
    path = path_of(fh)
    if path is None:
        return p.u32(70).u32(0)                    # STALE
    try:
        if proc == 1:                              # GETATTR
            p.u32(0); fattr(p, path)
        elif proc == 2:                            # SETATTR
            a = sattr(u, path)
            LOG.write('SETATTR %s %r\n' % (path, a))
            apply_sattr(path, a)
            p.u32(0); wcc(p, path)
        elif proc == 3:                            # LOOKUP
            name = u.string()
            LOG.write('LOOKUP %r in %s\n' % (name, path))
            child = os.path.normpath(os.path.join(path, name)) if name not in ('.',) else path
            if not child.startswith(EXPORT):
                child = EXPORT
            if not os.path.lexists(child):
                p.u32(2); post_attr(p, path)
            else:
                p.u32(0).opaque(fh_of(child)); post_attr(p, child); post_attr(p, path)
        elif proc == 4:                            # ACCESS
            want = u.u32()
            p.u32(0); post_attr(p, path); p.u32(want)
        elif proc == 6:                            # READ
            off, cnt = u.u64(), u.u32()
            with open(path, 'rb') as f:
                f.seek(off); d = f.read(cnt)
            eof = off + len(d) >= os.path.getsize(path)
            p.u32(0); post_attr(p, path); p.u32(len(d)).u32(1 if eof else 0).opaque(d)
        elif proc == 7:                            # WRITE
            off, cnt, stable = u.u64(), u.u32(), u.u32()
            d = u.opaque()
            LOG.write('WRITE %s off %d len %d\n' % (path, off, len(d)))
            with open(path, 'r+b') as f:
                f.seek(off); f.write(d)
            p.u32(0); wcc(p, path); p.u32(len(d)).u32(2); p.b += VERF
        elif proc in (8, 9):                       # CREATE, MKDIR
            name = u.string()
            LOG.write('CREATE/MKDIR %r in %s\n' % (name, path))
            child = os.path.join(path, name)
            if proc == 8:
                how = u.u32()
                a = sattr(u, path) if how < 2 else None
                if how == 2:
                    u.o += 8
                if how == 1 and os.path.lexists(child):
                    raise OSError(17, 'exists')
                with open(child, 'wb'):
                    pass
            else:
                a = sattr(u, path)
                os.mkdir(child)
            p.u32(0).u32(1).opaque(fh_of(child)); post_attr(p, child); wcc(p, path)
        elif proc in (12, 13):                     # REMOVE, RMDIR
            name = u.string()
            child = os.path.join(path, name)
            (os.unlink if proc == 12 else os.rmdir)(child)
            with lock:
                h = paths.pop(os.path.normpath(child), None)
                if h:
                    handles.pop(h, None)
            p.u32(0); wcc(p, path)
        elif proc == 14:                           # RENAME
            name = u.string(); tfh = u.opaque(); tname = u.string()
            tpath = path_of(tfh)
            src, dst = os.path.join(path, name), os.path.join(tpath, tname)
            os.rename(src, dst)
            with lock:
                h = paths.pop(os.path.normpath(src), None)
                if h:
                    handles[h] = os.path.normpath(dst); paths[os.path.normpath(dst)] = h
            p.u32(0); wcc(p, path); wcc(p, tpath)
        elif proc in (16, 17):                     # READDIR, READDIRPLUS
            cookie = u.u64(); u.o += 8; u.u32()
            maxc = u.u32() if proc == 17 else 1 << 30
            names = ['.', '..'] + sorted(os.listdir(path))
            p.u32(0); post_attr(p, path); p.b += VERF
            i = cookie
            while i < len(names) and len(p.b) < maxc - 600:
                n = names[i]
                full = path if n == '.' else (os.path.dirname(path) if n == '..' and path != EXPORT else (path if n == '..' else os.path.join(path, n)))
                p.u32(1).u64(os.lstat(full).st_ino).string(n).u64(i + 1)
                if proc == 17:
                    post_attr(p, full); p.u32(1).opaque(fh_of(full))
                i += 1
            p.u32(0).u32(1 if i >= len(names) else 0)
        elif proc == 18:                           # FSSTAT
            s = os.statvfs(path)
            p.u32(0); post_attr(p, path)
            p.u64(s.f_blocks * s.f_frsize).u64(s.f_bfree * s.f_frsize).u64(s.f_bavail * s.f_frsize)
            p.u64(s.f_files).u64(s.f_ffree).u64(s.f_favail).u32(0)
        elif proc == 19:                           # FSINFO
            p.u32(0); post_attr(p, path)
            p.u32(65536).u32(65536).u32(4096).u32(65536).u32(65536).u32(4096).u32(4096)
            p.u64(1 << 62).u32(0).u32(1).u32(0x1b)
        elif proc == 20:                           # PATHCONF
            p.u32(0); post_attr(p, path); p.u32(1024).u32(255).u32(1).u32(1).u32(0).u32(1)
        elif proc == 21:                           # COMMIT
            p.u32(0); wcc(p, path); p.b += VERF
        else:
            return None
    except OSError as e:
        p = P().u32(errno_nfs(e));
        if proc in (1,):
            pass
        elif proc in (2, 7, 8, 9, 12, 13, 21):
            wcc(p, path)
        elif proc == 14:
            wcc(p, path); wcc(p, path)
        else:
            post_attr(p, path)
    return p


def mountd(proc, u):
    p = P()
    if proc == 0:
        return p
    if proc == 1:
        d = u.string()
        LOG.write('MNT %s\n' % d)
        if d.rstrip('/') != EXPNAME:
            return p.u32(2)
        return p.u32(0).opaque(fh_of(EXPORT)).u32(1).u32(1)
    if proc == 3:
        return p
    if proc == 5:                                  # EXPORT (NG-nfs-handler asks first)
        return p.u32(1).string(EXPNAME).u32(0).u32(0)
    return None


def pmap(proc, u):
    p = P()
    if proc == 0:
        return p
    if proc == 3:
        prog, vers, prot, port = u.u32(), u.u32(), u.u32(), u.u32()
        return p.u32({100005: MOUNTPORT, 100003: 2049}.get(prog, 0))
    return None


PROGS = {100000: pmap, 100005: mountd, 100003: nfs}


class H(socketserver.BaseRequestHandler):
    def recvn(self, n):
        b = b''
        while len(b) < n:
            c = self.request.recv(n - len(b))
            if not c:
                raise EOFError
            b += c
        return b

    def handle(self):
        LOG.write('connect %s -> %d\n' % (self.client_address, self.server.server_address[1]))
        try:
            while True:
                rec = b''
                while True:
                    hdr, = struct.unpack('>I', self.recvn(4))
                    rec += self.recvn(hdr & 0x7fffffff)
                    if hdr & 0x80000000:
                        break
                u = U(rec)
                xid, mtype, rv, prog, vers, proc = [u.u32() for _ in range(6)]
                u.u32(); u.opaque(); u.u32(); u.opaque()
                fn = PROGS.get(prog)
                res = fn(proc, u) if fn else None
                LOG.write('%d.%d proc %d -> %s\n' % (prog, vers, proc, 'ok' if res is not None else 'unavail'))
                r = P().u32(xid).u32(1).u32(0).u32(0).u32(0)
                if res is None:
                    r.u32(3 if fn else 1)
                else:
                    r.u32(0); r.b += res.b
                self.request.sendall(struct.pack('>I', 0x80000000 | len(r.b)) + bytes(r.b))
        except (EOFError, ConnectionError):
            pass
        except Exception as e:
            import traceback
            traceback.print_exc(file=LOG)


class S(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


if __name__ == '__main__':
    os.makedirs(EXPORT, exist_ok=True)
    for port in (111, MOUNTPORT, 2049):
        s = S(('127.0.0.1', port), H)   # (no authentication: local only)
        threading.Thread(target=s.serve_forever, daemon=True).start()
    LOG.write('serving %s\n' % EXPORT)
    while True:
        time.sleep(3600)
