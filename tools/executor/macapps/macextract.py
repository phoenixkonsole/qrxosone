#!/usr/bin/env python3
"""Unpack a classic Mac download recursively and list its applications.

   macextract.py ARCHIVE OUTDIR

Every file ends up as OUTDIR/tree/<path> (data fork), <path>.rsrc (raw resource
fork, when non-empty) and <path>.finf (type+creator, 8 bytes).  Nested
StuffIt/BinHex/MacBinary/zip archives, DiskCopy 4.2/NDIF-raw/HFS images and
DMGs (dmg2img) are opened in turn.  OUTDIR/apps.tsv lists APPL files (and
Mach-O executables inside .app bundles): path, type, creator, data, rsrc.
"""
import os, sys, subprocess, struct, shutil

def run(cmd):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")

def appledouble(path):
    """Return (rsrc bytes, finderinfo bytes) from an AppleDouble file."""
    b = open(path, "rb").read()
    if len(b) < 26 or b[:4] not in (b"\x00\x05\x16\x07", b"\x00\x05\x16\x00"):
        return None, None
    n = struct.unpack(">H", b[24:26])[0]
    rs = fi = None
    for i in range(n):
        eid, off, ln = struct.unpack(">III", b[26 + 12 * i:38 + 12 * i])
        if eid == 2: rs = b[off:off + ln]
        if eid == 9: fi = b[off:off + ln]
    return rs, fi

ARCH = (".sit", ".hqx", ".bin", ".sea", ".zip", ".cpt", ".sitx", ".tar", ".gz", ".tgz", ".lha", ".pkg")
IMG = (".img", ".image", ".dsk", ".toast", ".iso", ".smi", ".cdr", ".hfs", ".dmg", ".dc42", ".disk")

def write_file(root, rel, data, rsrc, ftype, creator):
    p = os.path.join(root, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "wb") as f: f.write(data)
    if rsrc: open(p + ".rsrc", "wb").write(rsrc)
    open(p + ".finf", "wb").write((ftype or b"????")[:4].ljust(4) + (creator or b"????")[:4].ljust(4))
    return p

def hfs_image(raw, root, rel, depth):
    import machfs
    v = machfs.Volume()
    try:
        v.read(raw)
    except Exception as e:
        return False
    out = []
    for path, obj in v.iter_paths() if hasattr(v, "iter_paths") else []:
        pass
    def walk(folder, prefix):
        for name, obj in folder.items():
            sname = name.replace("/", ":")
            if isinstance(obj, machfs.Folder):
                walk(obj, prefix + "/" + sname)
            else:
                p = write_file(root, prefix + "/" + sname, obj.data, obj.rsrc, obj.type, obj.creator)
                out.append(p)
    walk(v, rel + ".d")
    for p in out:
        consider(p, root, depth + 1)
    return True

def try_image(path, root, depth):
    b = open(path, "rb").read()
    rel = os.path.relpath(path, root)
    cands = []
    # DiskCopy 4.2: data size at 0x40, private word 0x0100 at 0x52
    if len(b) > 84 and b[0x52:0x54] == b"\x01\x00":
        ds = struct.unpack(">I", b[0x40:0x44])[0]
        cands.append(b[84:84 + ds])
    cands.append(b)
    for c in cands:
        # HFS MDB at 1024 ('BD'), or Apple Partition Map
        if len(c) > 1026 and c[1024:1026] == b"BD":
            if hfs_image(c, root, rel, depth): return True
        if c[:2] == b"ER" and len(c) > 0x400:
            # walk the partition map for Apple_HFS
            blk = struct.unpack(">H", c[2:4])[0] or 512
            n = struct.unpack(">I", c[blk + 4:blk + 8])[0]
            for i in range(1, n + 1):
                e = c[blk * i:blk * (i + 1)]
                if e[:2] != b"PM": continue
                if e[48:57] == b"Apple_HFS":
                    st, cnt = struct.unpack(">II", e[8:16])
                    if hfs_image(c[st * blk:(st + cnt) * blk], root, rel, depth): return True
    if b[-512:-508] == b"koly" or path.lower().endswith(".dmg"):
        out = path + ".raw"
        r = run(["dmg2img", "-i", path, "-o", out])
        if os.path.exists(out) and os.path.getsize(out) > 0:
            raw = open(out, "rb").read()
            os.unlink(out)
            for off in (0,):
                if raw[1024:1026] == b"BD" or raw[1024:1026] in (b"H+", b"HX"):
                    pass
            if raw[1024:1026] in (b"H+", b"HX"):
                return hfsplus(raw, path, root, depth)
            if raw[1024:1026] == b"BD" and hfs_image(raw, root, rel, depth): return True
            if raw[:2] == b"ER":
                open(path + ".apm", "wb").write(raw)
                ok = try_image(path + ".apm", root, depth)
                os.unlink(path + ".apm")
                return ok
    return False

def hfsplus(raw, path, root, depth):
    # 7z reads HFS+ with resource forks as ":rsrc" streams? Use 7z x, data forks only.
    img = path + ".hfsplus"
    open(img, "wb").write(raw)
    d = path + ".d"
    r = run(["7z", "x", "-y", "-o" + d, img])
    os.unlink(img)
    for dp, dn, fn in os.walk(d):
        for f in fn:
            consider(os.path.join(dp, f), root, depth + 1)
    return True

def macbinary(path, head):
    """Split a MacBinary I/II/III file unar did not take: data, .rsrc, .finf next to it."""
    if len(head) < 128 or head[0] != 0 or not 1 <= head[1] <= 63 or head[74] != 0 or head[82] != 0:
        return None
    dl, rl = struct.unpack(">II", head[83:91])
    size = os.path.getsize(path)
    need = 128 + (dl + 127) // 128 * 128 + rl
    if need > size + 128 or need < size - 256:
        return None
    b = open(path, "rb").read()
    name = head[2:2 + head[1]].decode("mac_roman").replace("/", ":")
    out = os.path.join(os.path.dirname(path), os.path.basename(path) + ".mb")
    os.makedirs(out, exist_ok=True)
    p = os.path.join(out, name)
    open(p, "wb").write(b[128:128 + dl])
    r0 = 128 + (dl + 127) // 128 * 128
    if rl:
        open(p + ".rsrc", "wb").write(b[r0:r0 + rl])
    open(p + ".finf", "wb").write(head[65:73])
    return p

def consider(path, root, depth):
    if depth > 6 or not os.path.isfile(path): return
    low = path.lower()
    if low.endswith((".rsrc", ".finf")): return
    head = open(path, "rb").read(512)
    if head[:16] == b"StuffIt (c)1997-":
        d = path + ".d"
        run(["unar", "-q", "-k", "visible", "-f", "-o", d, path])
        if os.path.isdir(d) and any(os.scandir(d)):
            for dp, dn, fn in os.walk(d):
                for f in fn:
                    if f.endswith(".rsrc") and not os.path.exists(os.path.join(dp, f[:-5])):
                        open(os.path.join(dp, f[:-5]), "wb").close()
            for dp, dn, fn in os.walk(d):
                for f in sorted(fn):
                    consider(os.path.join(dp, f), root, depth + 1)
            return
    if not os.path.exists(path + ".finf") and low.endswith((".bin", ".macbin")):
        mb = macbinary(path, head)
        if mb:
            consider(mb, root, depth + 1)
            return
    is_arch = low.endswith(ARCH) or head[:4] in (b"SIT!", b"StuF", b"PK\x03\x04") or b"(This file must be converted with BinHex" in head
    rsrc = path + ".rsrc"
    if os.path.exists(rsrc) and open(rsrc, "rb").read(4) in (b"\x00\x05\x16\x07",):
        rs, fi = appledouble(rsrc)
        if rs: open(rsrc, "wb").write(rs)
        else: os.unlink(rsrc)
        if fi: open(path + ".finf", "wb").write(fi[:8])
    finf = open(path + ".finf", "rb").read(8) if os.path.exists(path + ".finf") else b""
    if finf[:4] in (b"SITD", b"SIT!", b"SIT5") or (finf[:4] == b"APPL" and finf[4:8] in (b"aust", b"SITx")):
        is_arch = True
    if is_arch:
        d = path + ".d"
        r = run(["unar", "-q", "-k", "visible", "-f", "-o", d, path])
        if os.path.isdir(d) and any(os.scandir(d)):
            for dp, dn, fn in os.walk(d):
                for f in fn:
                    if f.endswith(".rsrc") and not os.path.exists(os.path.join(dp, f[:-5])):
                        open(os.path.join(dp, f[:-5]), "wb").close()
            for dp, dn, fn in os.walk(d):
                for f in sorted(fn):
                    consider(os.path.join(dp, f), root, depth + 1)
            return
    if low.endswith(IMG) or finf[:4] in (b"dImg", b"rohd") or head[0x52 - 0:0] == b"":
        if low.endswith(IMG) or finf[:4] in (b"dImg", b"rohd"):
            if try_image(path, root, depth): return
    if os.path.getsize(path) > 1100 and not os.path.exists(path + ".finf"):
        with open(path, "rb") as f:
            f.seek(1024); sig = f.read(2)
        if sig in (b"BD",) and try_image(path, root, depth): return

def main():
    src, out = sys.argv[1], sys.argv[2]
    tree = os.path.join(out, "tree")
    os.makedirs(tree, exist_ok=True)
    dst = os.path.join(tree, os.path.basename(src))
    shutil.copyfile(src, dst)
    consider(dst, tree, 0)
    rows = []
    for dp, dn, fn in os.walk(tree):
        for f in fn:
            p = os.path.join(dp, f)
            if f.endswith((".rsrc", ".finf")): continue
            finf = open(p + ".finf", "rb").read(8) if os.path.exists(p + ".finf") else b""
            rs = os.path.getsize(p + ".rsrc") if os.path.exists(p + ".rsrc") else 0
            head = open(p, "rb").read(4)
            if finf[:4] in (b"APPL", b"APPC", b"APPD") or head in (b"\xfe\xed\xfa\xce", b"\xca\xfe\xba\xbe") and "/MacOS/" in p:
                rows.append((p, finf[:4].decode("mac_roman"), finf[4:8].decode("mac_roman"), os.path.getsize(p), rs))
    with open(os.path.join(out, "apps.tsv"), "w") as f:
        for r in rows:
            f.write("\t".join(str(x) for x in r) + "\n")
            print("\t".join(str(x) for x in r))

if __name__ == "__main__":
    main()
