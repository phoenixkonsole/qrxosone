#!/usr/bin/env python3
"""Compare native and emulated records of gen-simd-test.py.
usage: compare-simd.py META NATIVE.bin EMU.bin"""
import struct
import sys

REC = 264
ARITH = 0x8D5
GPR = ['eax', 'ecx', 'edx', 'ebx', 'ebp', 'esi', 'edi']


def close(a, b):
    """RCPPS/RSQRTPS lanes: same class, relative error <= 1.5 * 2^-12 (x2 for both sides)"""
    fa, fb = struct.unpack('<f', struct.pack('<I', a))[0], struct.unpack('<f', struct.pack('<I', b))[0]
    if a == b:
        return True
    if fa != fa or fb != fb or fa in (float('inf'), float('-inf')) or fb in (float('inf'), float('-inf')):
        return False
    return abs(fa - fb) <= abs(fa) * 3.0 * 2 ** -12


def main():
    meta = [l.rstrip('\n').split('\t', 1) for l in open(sys.argv[1])]
    nat = open(sys.argv[2], 'rb').read()
    emu = open(sys.argv[3], 'rb').read()
    if len(nat) != len(meta) * REC:
        print(f'native record has {len(nat)} bytes, expected {len(meta) * REC}')
        return 2
    if len(emu) != len(nat):
        print(f'FAIL: emulated record has {len(emu)} bytes, native {len(nat)}')
        return 1
    bad = 0
    for i, (fl, insn) in enumerate(meta):
        fl = int(fl)
        a = nat[i * REC:(i + 1) * REC]
        b = emu[i * REC:(i + 1) * REC]
        diffs = []
        for k in range(8):
            x, y = struct.unpack_from('<4I', a, k * 16), struct.unpack_from('<4I', b, k * 16)
            if fl & 1:
                same = all(close(p, q) for p, q in zip(x, y))
            else:
                same = x == y
            if not same:
                diffs.append(f'xmm{k}: native={x[3]:08x}{x[2]:08x}{x[1]:08x}{x[0]:08x} emu={y[3]:08x}{y[2]:08x}{y[1]:08x}{y[0]:08x}')
        for k in range(8):
            x, y = struct.unpack_from('<Q', a, 128 + k * 8)[0], struct.unpack_from('<Q', b, 128 + k * 8)[0]
            if x != y:
                diffs.append(f'mm{k}: native={x:016x} emu={y:016x}')
        for k, n in enumerate(GPR):
            x, y = struct.unpack_from('<I', a, 192 + k * 4)[0], struct.unpack_from('<I', b, 192 + k * 4)[0]
            if x != y:
                diffs.append(f'{n}: native={x:08x} emu={y:08x}')
        x, y = struct.unpack_from('<I', a, 220)[0] & ARITH, struct.unpack_from('<I', b, 220)[0] & ARITH
        if x != y:
            diffs.append(f'eflags: native={x:03x} emu={y:03x}')
        if a[224:256] != b[224:256]:
            diffs.append(f'mem: native={a[224:256].hex()} emu={b[224:256].hex()}')
        x, y = struct.unpack_from('<I', a, 256)[0] & ~0x3F, struct.unpack_from('<I', b, 256)[0] & ~0x3F
        if x != y:
            diffs.append(f'mxcsr: native={x:08x} emu={y:08x}')
        if diffs:
            bad += 1
            if bad <= 40:
                print(f'DIFF case {i}: {insn}: ' + '; '.join(diffs))
    print(f'{len(meta) - bad}/{len(meta)} SIMD cases identical (MXCSR exception flags masked)')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
