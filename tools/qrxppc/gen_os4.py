#!/usr/bin/env python3
"""Generates qrx_os4_gen.h, the AmigaOS 4 interface tables QRXOS4 dispatches by.

  gen_os4.py SDK_INCLUDE_INTERFACES LIBC_A OUT.h [AROS_SOURCE]

SDK_INCLUDE_INTERFACES is Include/interfaces of the AmigaOS 4.1 SDK (Hyperion): one XML file per
library, its interfaces and their methods in table order. For a method that has a classic
counterpart the XML names its 68k slot and argument registers, which is how QRXOS4 forwards an
interface call to the 68k-ABI HLE functions of QRXMorphOS.

LIBC_A is the SDK's newlib libc.a: each C function is a stub "li r12,OFFSET; b __NewlibCall",
OFFSET being the function's byte offset in newlib.library's interface. The table maps OFFSET to
the function name.

Where the SDK's XML gives no 68k slot (dos.xml has none), AROS_SOURCE's library .conf files give
the classic vector and registers by function name: AROS keeps the AmigaOS library vectors.

The output is derived from the SDK, so it is generated at build time and not kept in the
repository.
"""
import re, struct, sys, xml.etree.ElementTree as ET
from pathlib import Path

REGS = {f'd{i}': i for i in range(8)} | {f'a{i}': 8 + i for i in range(8)}


AROS_CONF = {
    'exec.library': 'rom/exec/exec.conf', 'dos.library': 'rom/dos/dos.conf',
    'intuition.library': 'rom/intuition/intuition.conf', 'graphics.library': 'rom/graphics/graphics.conf',
    'utility.library': 'rom/utility/utility.conf', 'locale.library': 'workbench/libs/locale/locale.conf',
    'timer.device': 'rom/timer/timer.conf', 'cybergraphics.library': 'workbench/libs/cgfx/cybergraphics.conf',
    'gadtools.library': 'workbench/libs/gadtools/gadtools.conf', 'icon.library': 'workbench/libs/icon/icon.conf',
    'keymap.library': 'rom/keymap/keymap.conf', 'layers.library': 'rom/hyperlayers/layers.conf',
    'asl.library': 'workbench/libs/asl/asl.conf', 'diskfont.library': 'workbench/libs/diskfont/diskfont.conf',
    'workbench.library': 'workbench/libs/workbench/workbench.conf',
    'iffparse.library': 'workbench/libs/iffparse/iffparse.conf',
    'commodities.library': 'workbench/libs/commodities/commodities.conf',
}


def aros_vectors(aros, openname):
    """{name: (lvo, [regs])} from an AROS library .conf: each function line is one vector from 1 on."""
    if not aros or openname not in AROS_CONF:
        return {}
    path = Path(aros) / AROS_CONF[openname]
    if not path.exists():
        return {}
    t = path.read_text(errors='replace')
    if '##begin functionlist' not in t:
        return {}
    body = t[t.index('##begin functionlist'):t.index('##end functionlist')].splitlines()[1:]
    # exec and dos list their Open/Close/Expunge/Null vectors; other libraries leave these
    # four out, so their list starts at vector 5 (-30)
    first = next((l.strip() for l in body if l.strip() and not l.strip().startswith(('#', '.version'))), '')
    fm = re.match(r'.*?(\w+)\s*\(', first)
    res, slot = {}, 1 if fm and fm.group(1).lower() in ('open', 'openlib') else 5
    if openname.endswith('.device') and slot == 5:
        slot = 7          # a device's BeginIO (-30) and AbortIO (-36) come first
    for line in body:
        line = line.strip()
        if not line:
            slot += 1     # genmodule: an empty line is an unused vector
            continue
        if line.startswith('#'):
            continue
        if line.startswith('.skip'):
            slot += int(line.split()[1])
            continue
        if line.startswith('.'):
            continue
        m = re.match(r'.*?(\w+)\s*\((.*)\)\s*\(([^)]*)\)\s*$', line)
        if m:
            regs = [REGS.get(r.strip().lower(), 0xFF) for r in m.group(3).split(',') if r.strip()]
            res.setdefault(m.group(1), (-6 * slot, regs))
        slot += 1
    return res


def interfaces(xmldir, aros=None):
    out = []
    for f in sorted(Path(xmldir).glob('*.xml')):
        try:
            root = ET.parse(f).getroot()
        except ET.ParseError:
            continue
        if root.tag != 'library':
            continue
        lib = root.get('name')
        openname = root.get('openname') or ''
        bias = int(root.get('m68kbias') or 30)
        classic = aros_vectors(aros, openname)
        for itf in root.findall('interface'):
            byname = {}
            for m in itf.findall('method'):
                args = m.findall('arg')
                regs = [REGS.get((a.get('m68kreg') or '').lower(), 0xFF) for a in args]
                slot = m.get('m68kslot')
                varargs = m.find('vararg') is not None
                lvo = -(bias + 6 * int(slot)) if slot is not None else 0
                # AmigaOS 4.1 renamed some classic functions (dos' Examine is OBSOLETEExamine)
                cname = m.get('name')
                if cname not in classic and cname.startswith('OBSOLETE') and cname[8:] in classic:
                    cname = cname[8:]
                if not lvo and itf.get('name') == 'main' and cname in classic:
                    lvo, cregs = classic[cname]
                    if len(cregs) == len(args):
                        regs = cregs
                    else:
                        lvo = 0          # another signature than the classic function
                byname[m.get('name')] = (m.get('name'), lvo, len(args), regs[:12], varargs)
            # The slot order is the C header's: the XML leaves out private slots the header
            # keeps as placeholders (exec's Private1...), which moves every method after them.
            order = header_order(Path(xmldir).parent / 'include_h' / 'interfaces' / (f.stem + '.h'),
                                 itf.get('struct'))
            if order:
                methods = [byname.get(n.replace('_UNIMPLEMENTED', ''), (n, 0, 0, [], False)) for n in order]
            else:
                methods = [byname[m.get('name')] for m in itf.findall('method')]
            out.append((lib, itf.get('name'), openname, bias, methods))
    return out


def header_order(path, struct):
    """Member names of struct <struct> in the SDK's C header, in order (None if not found)."""
    if not struct or not path.exists():
        return None
    t = path.read_text(errors='replace')
    m = re.search(r'struct\s+' + re.escape(struct) + r'\s*\{', t)
    if not m:
        return None
    body = t[m.end():t.index('};', m.end())]
    body = re.sub(r'/\*.*?\*/', '', body, flags=re.S)
    names = []
    for item in body.split(';'):
        item = item.strip()
        if not item or item.startswith('struct InterfaceData') or item.startswith('#'):
            continue
        item = '\n'.join(l for l in item.splitlines() if not l.strip().startswith('#'))
        fm = re.search(r'\(\s*\*\s*(\w+)\s*\)', item) or re.search(r'(\w+)\s*(?:\[\w*\])?\s*$', item)
        if fm:
            names.append(fm.group(1))
    return names


def newlib_offsets(libc_a):
    """(offset, name) from the stubs in libc.a: the first instruction is li r12,OFFSET."""
    data = Path(libc_a).read_bytes()
    assert data[:8] == b'!<arch>\n'
    i = 8
    names = None
    res = {}
    while i + 60 <= len(data):
        hdr = data[i:i + 60]
        name = hdr[:16].decode('latin1').strip()
        size = int(hdr[48:58].decode().strip())
        body = data[i + 60:i + 60 + size]
        i += 60 + size + (size & 1)
        if name == '//':
            names = body
            continue
        if name.startswith('/') and name[1:].isdigit() and names is not None:
            off = int(name[1:])
            name = names[off:names.index(b'/\n', off)].decode()
        if not name.startswith('stub_') or body[:4] != b'\x7fELF':
            continue
        # ELF32 BE: find .text and .symtab
        shoff, = struct.unpack('>I', body[32:36])
        shentsize, shnum, shstrndx = struct.unpack('>HHH', body[46:52])
        secs = [struct.unpack('>IIIIIIIIII', body[shoff + k * shentsize:shoff + k * shentsize + 40])
                for k in range(shnum)]
        shstr = secs[shstrndx]
        def secname(s):
            o = shstr[4] + s[0]
            return body[o:body.index(b'\0', o)].decode()
        text = next((s for s in secs if secname(s) == '.text'), None)
        symtab = next((s for s in secs if s[1] == 2), None)
        if not text or not symtab:
            continue
        insn, = struct.unpack('>I', body[text[4]:text[4] + 4])
        if insn >> 16 != 0x3980:          # li r12,imm
            continue
        offset = insn & 0xFFFF
        strtab = secs[symtab[6]]
        for k in range(symtab[5] // 16):
            st_name, st_value, st_size, st_info, st_other, st_shndx = struct.unpack(
                '>IIIBBH', body[symtab[4] + k * 16:symtab[4] + k * 16 + 16])
            if st_info >> 4 == 1 and st_info & 15 == 2 and st_value == 0:   # global function at 0
                o = strtab[4] + st_name
                res.setdefault(offset, body[o:body.index(b'\0', o)].decode())
    return sorted(res.items())


def main():
    xmldir, libc_a, out = sys.argv[1:4]
    itfs = interfaces(xmldir, sys.argv[4] if len(sys.argv) > 4 else None)
    nl = newlib_offsets(libc_a)
    w = []
    w.append('/* Generated by gen_os4.py from the AmigaOS 4.1 SDK: do not edit, do not commit. */')
    w.append('#ifndef QRX_OS4_GEN_H\n#define QRX_OS4_GEN_H\n#include "qrx_os4.h"\n')
    for n, (lib, iname, openname, bias, methods) in enumerate(itfs):
        w.append(f'static const qrx_os4_method_t qrx_os4_m{n}[] = {{')
        for name, lvo, nargs, regs, va in methods:
            regs = regs + [0xFF] * (12 - len(regs))
            w.append(f'    {{ "{name}", {lvo}, {nargs}, {int(va)}, {{ {", ".join(str(r) for r in regs)} }} }},')
        w.append('};')
    w.append('static const qrx_os4_ifacedef_t qrx_os4_ifacedefs[] = {')
    for n, (lib, iname, openname, bias, methods) in enumerate(itfs):
        w.append(f'    {{ "{lib}", "{iname}", "{openname}", {bias}, {len(methods)}, qrx_os4_m{n} }},')
    w.append('};')
    w.append(f'#define QRX_OS4_NIFACEDEFS {len(itfs)}u')
    w.append('static const qrx_os4_newlibfn_t qrx_os4_newlib_names[] = {')
    for off, name in nl:
        w.append(f'    {{ {off}, "{name}" }},')
    w.append('};')
    w.append(f'#define QRX_OS4_NNEWLIB {len(nl)}u')
    w.append('#endif')
    Path(out).write_text('\n'.join(w) + '\n')
    print(f'{len(itfs)} interfaces, {sum(len(i[4]) for i in itfs)} methods, {len(nl)} newlib functions -> {out}')


if __name__ == '__main__':
    main()
