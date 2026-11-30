#!/usr/bin/env python3
"""Compare records of gen-simd-test64.py. usage: compare-simd64.py META NATIVE.bin EMU.bin"""
import importlib.util
import os
import struct
import sys
spec = importlib.util.spec_from_file_location('cs', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'compare-simd.py'))
cs = importlib.util.module_from_spec(spec); spec.loader.exec_module(cs)
REC = 424
GPR = ['rax', 'rcx', 'rdx', 'rbx', 'rbp', 'rsi', 'rdi']


def main():
    meta = [l.rstrip('\n').split('\t', 1) for l in open(sys.argv[1])]
    nat, emu = open(sys.argv[2], 'rb').read(), open(sys.argv[3], 'rb').read()
    if len(nat) != len(meta) * REC or len(emu) != len(nat):
        print(f'record sizes: native {len(nat)} emu {len(emu)} expected {len(meta) * REC}'); return 2
    bad = 0
    for i, (fl, insn) in enumerate(meta):
        fl = int(fl); a = nat[i * REC:(i + 1) * REC]; b = emu[i * REC:(i + 1) * REC]; d = []
        for k in range(16):
            x, y = struct.unpack_from('<4I', a, k * 16), struct.unpack_from('<4I', b, k * 16)
            if not (all(cs.close(p, q) for p, q in zip(x, y)) if fl & 1 else x == y):
                d.append(f'xmm{k}: native={x[3]:08x}{x[2]:08x}{x[1]:08x}{x[0]:08x} emu={y[3]:08x}{y[2]:08x}{y[1]:08x}{y[0]:08x}')
        if a[256:320] != b[256:320]: d.append('mm differ')
        for k, n in enumerate(GPR):
            x, y = struct.unpack_from('<Q', a, 320 + k * 8)[0], struct.unpack_from('<Q', b, 320 + k * 8)[0]
            if x != y: d.append(f'{n}: native={x:016x} emu={y:016x}')
        if (struct.unpack_from('<Q', a, 376)[0] ^ struct.unpack_from('<Q', b, 376)[0]) & 0x8D5: d.append('rflags differ')
        if a[384:416] != b[384:416]: d.append(f'mem: native={a[384:416].hex()} emu={b[384:416].hex()}')
        if (struct.unpack_from('<I', a, 416)[0] ^ struct.unpack_from('<I', b, 416)[0]) & ~0x3F: d.append('mxcsr differs')
        if d:
            bad += 1
            if bad <= 30: print(f'DIFF case {i}: {insn}: ' + '; '.join(d))
    print(f'{len(meta) - bad}/{len(meta)} x86-64 SIMD cases identical (MXCSR exception flags masked)')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
