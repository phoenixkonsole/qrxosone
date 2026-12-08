#!/usr/bin/env python3
"""Inventory of the imports of Mac OS X PowerPC programs (the QRXDarwin work list).

    macho_imports.py [--symbols] [--json OUT] DIR-OR-FILE...

Walks the given paths, finds PowerPC Mach-O files (thin or the ppc slice of a universal binary) and
CFM/PEF files (Carbon programs in the classic format), and prints per file which dylibs/frameworks it
loads and how many symbols it takes from each (two-level namespace: the library ordinal in n_desc).
With --json, all files' imports go to OUT for the summary across programs.
"""
import json, os, struct, sys

CPU_PPC = 18


def ppc_slice(data):
    magic = data[:4]
    if magic == b"\xfe\xed\xfa\xce":
        return 0, len(data)
    if magic == b"\xca\xfe\xba\xbe":
        n = struct.unpack(">I", data[4:8])[0]
        if n > 30:                       # Java class files share the magic
            return None
        for i in range(n):
            cpu, sub, off, size, align = struct.unpack(">iiIII", data[8 + 20 * i:28 + 20 * i])
            if cpu == CPU_PPC:
                return off, size
    return None


def cstr(b, off):
    end = b.find(b"\0", off)
    return b[off:end if end >= 0 else len(b)].decode("latin-1")


def parse(data):
    """-> dict(kind, dylibs[], imports{lib: [names]}, filetype) or None"""
    s = ppc_slice(data)
    if s is None:
        if data[:8] == b"Joy!peff":
            return {"kind": "pef"}
        return None
    off, size = s
    m = data[off:off + size]
    if len(m) < 28 or m[:4] != b"\xfe\xed\xfa\xce":
        return None
    _, cpu, sub, ftype, ncmds, sizeofcmds, flags = struct.unpack(">IiiIIII", m[:28])
    if cpu != CPU_PPC:
        return None
    dylibs, symtab, p = [], None, 28
    for _ in range(ncmds):
        cmd, csize = struct.unpack(">II", m[p:p + 8])
        if cmd in (0xC, 0x18 | 0x80000000, 0x18, 0x1F | 0x80000000):   # LOAD_DYLIB, WEAK, REEXPORT
            name_off = struct.unpack(">I", m[p + 8:p + 12])[0]
            dylibs.append(cstr(m, p + name_off))
        elif cmd == 0x2:                                                 # LC_SYMTAB
            symtab = struct.unpack(">IIII", m[p + 8:p + 24])
        p += csize
        if csize == 0:
            break
    imports = {}
    if symtab:
        symoff, nsyms, stroff, strsize = symtab
        twolevel = flags & 0x80
        for i in range(nsyms):
            e = m[symoff + 12 * i:symoff + 12 * i + 12]
            if len(e) < 12:
                break
            strx, ntype, sect, desc, value = struct.unpack(">IBBhI", e)
            if ntype & 0xE0:            # stabs
                continue
            if (ntype & 0x0E) in (0, 0xC) and (ntype & 1):   # N_UNDF or N_PBUD (prebound), N_EXT
                ordinal = (desc >> 8) & 0xFF if twolevel else 0
                lib = dylibs[ordinal - 1] if 0 < ordinal <= len(dylibs) else ("(flat)" if not twolevel else "(ordinal %d)" % ordinal)
                imports.setdefault(lib, []).append(cstr(m, stroff + strx))
    return {"kind": "macho", "filetype": ftype, "dylibs": dylibs, "imports": imports}


def short(lib):
    base = lib.rsplit("/", 1)[-1]
    if ".framework/" in lib:
        base = lib.split(".framework/")[0].rsplit("/", 1)[-1]
    return base


def main():
    args = sys.argv[1:]
    show_syms = "--symbols" in args
    out = None
    if "--json" in args:
        i = args.index("--json"); out = args[i + 1]; del args[i:i + 2]
    args = [a for a in args if a != "--symbols"]
    files = []
    for a in args:
        if os.path.isfile(a):
            files.append(a)
        for root, _, names in os.walk(a):
            for n in names:
                files.append(os.path.join(root, n))
    result = {}
    for f in files:
        try:
            if os.path.islink(f) or os.path.getsize(f) < 4096:
                continue
            with open(f, "rb") as fh:
                head = fh.read(8)
                if head[:4] not in (b"\xfe\xed\xfa\xce", b"\xca\xfe\xba\xbe") and head != b"Joy!peff":
                    continue
                data = head + fh.read()
        except OSError:
            continue
        r = parse(data)
        if not r:
            continue
        result[f] = r
        if r["kind"] == "pef":
            print("PEF (CFM)  %s" % f)
            continue
        total = sum(len(v) for v in r["imports"].values())
        print("Mach-O %-7s %5d imports  %s" % ({2: "exec", 6: "dylib", 8: "bundle"}.get(r["filetype"], str(r["filetype"])), total, f))
        for lib, names in sorted(r["imports"].items(), key=lambda kv: -len(kv[1])):
            print("    %5d  %s" % (len(names), short(lib)))
            if show_syms:
                for n in sorted(names):
                    print("           %s" % n)
    if out:
        with open(out, "w") as fh:
            json.dump(result, fh)


if __name__ == "__main__":
    main()
