#!/usr/bin/env python3
"""Maps code addresses from a QRX OS One 64 guest log to functions of an unstripped program.
AROS loads every allocated ELF section of a program as a segment of its own (in section order);
SegRun (tools/libreoffice/tests/segrun.c) prints them as "segment N: data ADDR size S". With the
section table and symbol table of the program (llvm-readelf -S -W / -s -W), each address becomes
section + offset + symbol.
  symbolize.py GUEST.log SECTIONS.txt SYMBOLS.txt [ADDR ...]   (default: the "bt N: 0x..." lines,
  and SegRun's fault report: "pc ... = text+0x..." and "stack+...: text+0x..." offsets into .text)"""
import re, sys, bisect
log, secf, symf = sys.argv[1:4]
segs = []
for l in open(log, errors='replace'):
    m = re.match(r'segment (\d+): data 0x([0-9a-f]+) size 0x([0-9a-f]+)', l)
    if m: segs.append((int(m.group(2), 16), int(m.group(3), 16) & 0xffffffff, int(m.group(1))))
alloc = []   # section indices of SHF_ALLOC sections, in order
names = {}
for l in open(secf):
    m = re.match(r'\s*\[\s*(\d+)\]\s+(\S*)\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+(\S*)', l)
    if m and 'A' in m.group(8):
        alloc.append(int(m.group(1))); names[int(m.group(1))] = m.group(2)
bysec = {}
for l in open(symf):
    p = l.split()
    if len(p) >= 8 and p[3] in ('FUNC', 'NOTYPE', 'OBJECT') and p[6].isdigit():
        bysec.setdefault(int(p[6]), []).append((int(p[1], 16), p[7]))
for v in bysec.values(): v.sort()
addrs = [int(a, 16) for a in sys.argv[4:]] or [int(m.group(1), 16) for m in
         (re.search(r'bt \d+: 0x([0-9a-f]+)', l) for l in open(log, errors='replace')) if m]
starts = sorted(segs)
# SegRun's report gives offsets into the first segment (.text) directly
text_sec = alloc[0] if alloc else None
for l in open(log, errors='replace'):
    m = re.search(r'text\+0x([0-9a-f]+)', l)
    if m and text_sec is not None and not sys.argv[4:]:
        off = int(m.group(1), 16); syms = bysec.get(text_sec, [])
        j = bisect.bisect_right([x[0] for x in syms], off) - 1
        print(f"{l.strip()[:40]:40}  .text +{off:#x}  {syms[j][1] if j >= 0 else '?'}")
for a in addrs:
    i = bisect.bisect_right([s[0] for s in starts], a) - 1
    if i < 0 or a >= starts[i][0] + starts[i][1] + 16:
        print(hex(a), '?'); continue
    data, size, k = starts[i]
    sec = alloc[k]; off = a - data
    syms = bysec.get(sec, [])
    j = bisect.bisect_right([s[0] for s in syms], off) - 1
    sym = syms[j][1] if j >= 0 else '?'
    print(f"{a:#x}  seg {k} {names[sec][:40]} +{off:#x}  {sym}")
