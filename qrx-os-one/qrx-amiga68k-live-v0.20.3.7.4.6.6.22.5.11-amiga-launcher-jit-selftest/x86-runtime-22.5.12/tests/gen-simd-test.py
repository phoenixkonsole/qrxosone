#!/usr/bin/env python3
"""QRX OS One - differential test generator for the qrx86core SIMD unit
(MMX, SSE, SSE2, SSE3, SSSE3).

Like gen-diff-test.py: one freestanding i386 program that runs natively and in
qrx-i386.  Every case loads XMM0-7, MM0-7, the general registers, EFLAGS, MXCSR
and 32 bytes of memory from its own input block, runs one instruction and writes
all of them back to its record; compare-simd.py diffs the records.  RCPPS/RSQRTPS
are approximations by definition and are compared with the documented relative
error (1.5 * 2^-12); MXCSR exception flags are not compared (not accumulated).

usage: gen-simd-test.py OUT.S OUT.meta [seed] [cases-per-template]
"""
import random
import struct
import sys

R32 = ['eax', 'ecx', 'edx', 'ebx', 'ebp', 'esi', 'edi']
X = [f'xmm{i}' for i in range(8)]
M = [f'mm{i}' for i in range(8)]
REC = 264        # 128 xmm + 64 mm + 28 gpr + 4 eflags + 32 mem + 4 mxcsr + 4 pad
APPROX = 1       # meta flag: float lanes approximate (rcp/rsqrt)
NOFLAGS = 2      # meta flag: EFLAGS not compared (instruction leaves them alone)

F_SPECIAL = [0x00000000, 0x80000000, 0x3F800000, 0xBF800000, 0x3FC00000, 0x3DCCCCCD, 0x7F7FFFFF,
             0x00800000, 0x00000001, 0x807FFFFF, 0x7F800000, 0xFF800000, 0x7FC00000, 0xFFC00000,
             0x7FA00001, 0x4F000000, 0xCF000000, 0x4EFFFFFF, 0x3F000000, 0x40400000, 0xC0200000,
             0x3EFFFFFF, 0x3F3FFFFF, 0x4B000001, 0x5F000000]
D_SPECIAL = [0, 1 << 63, 0x3FF0000000000000, 0xBFF0000000000000, 0x3FF8000000000000, 0x3FB999999999999A,
             0x7FEFFFFFFFFFFFFF, 0x0010000000000000, 1, 0x7FF0000000000000, 0xFFF0000000000000,
             0x7FF8000000000000, 0xFFF8000000000000, 0x7FF4000000000001, 0x41E0000000000000,
             0xC1E0000000000000, 0x41DFFFFFFFC00000, 0x3FE0000000000000, 0x4004000000000000,
             0xC1E0000000200000, 0x3FDFFFFFFFFFFFFF, 0x4330000000000001, 0x43E0000000000000]
I_SPECIAL = [0, 1, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF,
             0x01020304, 0x80808080, 0x7F7F7F7F, 0x00FF00FF, 0xFF00FF00, 0x12345678]


class Gen:
    def __init__(self, seed, n):
        self.r = random.Random(seed)
        self.n = n
        self.cases = []

    def f32(self):
        r = self.r
        k = r.random()
        if k < 0.3:
            return r.choice(F_SPECIAL)
        if k < 0.8:
            return struct.unpack('<I', struct.pack('<f', r.uniform(-1e4, 1e4) * (10 ** r.randint(-6, 6))))[0]
        return r.getrandbits(32)

    def f64(self):
        r = self.r
        k = r.random()
        if k < 0.3:
            return r.choice(D_SPECIAL)
        if k < 0.8:
            return struct.unpack('<Q', struct.pack('<d', r.uniform(-1e6, 1e6) * (10 ** r.randint(-12, 12))))[0]
        return r.getrandbits(64)

    def i32(self):
        r = self.r
        return r.choice(I_SPECIAL) if r.random() < 0.35 else r.getrandbits(32)

    def vec(self, kind):
        """16 bytes of the kind of data the instruction works on"""
        if kind == 'f':
            return b''.join(struct.pack('<I', self.f32()) for _ in range(4))
        if kind == 'd':
            return b''.join(struct.pack('<Q', self.f64()) for _ in range(2))
        if kind == 'ci':      # integers for conversions to float
            return b''.join(struct.pack('<I', self.r.choice([0, 1, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, 0x01000001, 0x00FFFFFF,
                                                            self.r.getrandbits(32), self.r.getrandbits(24)])) for _ in range(4))
        return b''.join(struct.pack('<I', self.i32()) for _ in range(4))

    def add(self, insn, kind='i', flags=0, rc=None, setup=None):
        r = self.r
        xmm = [self.vec(kind) for _ in range(8)]
        mm = [self.vec(kind)[:8] for _ in range(8)]
        mem = self.vec(kind) + self.vec(kind)
        if insn.startswith('ldmxcsr'):     # reserved MXCSR bits would raise #GP
            mem = struct.pack('<I', (r.getrandbits(16) & 0x7FBF) | 0x1F80) + mem[4:]
        regs = {x: (r.choice(I_SPECIAL) if r.random() < 0.3 else r.getrandbits(32)) for x in R32}
        if setup:
            setup(regs)
        ef = r.getrandbits(1) | r.getrandbits(1) << 2 | r.getrandbits(1) << 4 | r.getrandbits(1) << 6 | r.getrandbits(1) << 7 | r.getrandbits(1) << 11
        if rc is None:
            rc = r.choice([0, 0, 0, 1, 2, 3])
        self.cases.append((insn, flags, xmm, mm, mem, regs, ef, 0x1F80 | (rc << 13)))

    def xr(self):
        return '%' + self.r.choice(X)

    def mr(self):
        return '%' + self.r.choice(M)

    # ------------------------------------------------------------------ templates
    def floats(self):
        for _ in range(self.n):
            for op in ['add', 'sub', 'mul', 'div', 'min', 'max', 'sqrt']:
                for sfx, kind in (('ps', 'f'), ('ss', 'f'), ('pd', 'd'), ('sd', 'd')):
                    self.add(f'{op}{sfx} {self.xr()}, {self.xr()}', kind, NOFLAGS)
                    self.add(f'{op}{sfx} scratch, {self.xr()}', kind, NOFLAGS)
            for op in ['and', 'andn', 'or', 'xor']:
                for sfx in ('ps', 'pd'):
                    self.add(f'{op}{sfx} {self.xr()}, {self.xr()}', 'i', NOFLAGS)
                    self.add(f'{op}{sfx} scratch, {self.xr()}', 'i', NOFLAGS)
            for op in ['rcpps', 'rcpss', 'rsqrtps', 'rsqrtss']:
                self.add(f'{op} {self.xr()}, {self.xr()}', 'f', NOFLAGS | APPROX)
            for sfx, kind in (('ps', 'f'), ('ss', 'f'), ('pd', 'd'), ('sd', 'd')):
                for k in range(8):
                    self.add(f'cmp{sfx} ${k}, {self.xr()}, {self.xr()}', kind, NOFLAGS)
                self.add(f'cmp{sfx} ${self.r.randint(0, 7)}, scratch, {self.xr()}', kind, NOFLAGS)
            for op, kind in (('comiss', 'f'), ('ucomiss', 'f'), ('comisd', 'd'), ('ucomisd', 'd')):
                self.add(f'{op} {self.xr()}, {self.xr()}', kind)
                self.add(f'{op} scratch, {self.xr()}', kind)
            for op in ['addsubps', 'haddps', 'hsubps']:
                self.add(f'{op} {self.xr()}, {self.xr()}', 'f', NOFLAGS)
            for op in ['addsubpd', 'haddpd', 'hsubpd']:
                self.add(f'{op} {self.xr()}, {self.xr()}', 'd', NOFLAGS)
                self.add(f'{op} scratch, {self.xr()}', 'd', NOFLAGS)

    def moves(self):
        for _ in range(self.n):
            for op in ['movups', 'movaps', 'movupd', 'movapd', 'movdqa', 'movdqu', 'movss', 'movsd', 'movq']:
                self.add(f'{op} {self.xr()}, {self.xr()}', 'i', NOFLAGS)
                self.add(f'{op} scratch, {self.xr()}', 'i', NOFLAGS)
                self.add(f'{op} {self.xr()}, scratch', 'i', NOFLAGS)
            for op in ['movlps', 'movhps', 'movlpd', 'movhpd']:
                self.add(f'{op} scratch, {self.xr()}', 'i', NOFLAGS)
                self.add(f'{op} {self.xr()}, scratch', 'i', NOFLAGS)
            for op in ['movhlps', 'movlhps', 'unpcklps', 'unpckhps', 'unpcklpd', 'unpckhpd', 'movsldup', 'movshdup', 'movddup']:
                self.add(f'{op} {self.xr()}, {self.xr()}', 'i', NOFLAGS)
            for op in ['unpcklps', 'unpckhpd', 'movsldup', 'movddup', 'lddqu']:
                self.add(f'{op} scratch, {self.xr()}', 'i', NOFLAGS)
            self.add(f'shufps ${self.r.randint(0, 255)}, {self.xr()}, {self.xr()}', 'i', NOFLAGS)
            self.add(f'shufpd ${self.r.randint(0, 3)}, scratch, {self.xr()}', 'i', NOFLAGS)
            self.add(f'movmskps {self.xr()}, %{self.r.choice(R32)}', 'i', NOFLAGS)
            self.add(f'movmskpd {self.xr()}, %{self.r.choice(R32)}', 'i', NOFLAGS)
            self.add(f'pmovmskb {self.xr()}, %{self.r.choice(R32)}', 'i', NOFLAGS)
            self.add(f'pmovmskb {self.mr()}, %{self.r.choice(R32)}', 'i', NOFLAGS)
            self.add(f'movd %{self.r.choice(R32)}, {self.xr()}', 'i', NOFLAGS)
            self.add(f'movd {self.xr()}, %{self.r.choice(R32)}', 'i', NOFLAGS)
            self.add(f'movd scratch, {self.mr()}', 'i', NOFLAGS)
            self.add(f'movd {self.mr()}, scratch', 'i', NOFLAGS)
            self.add(f'movq {self.mr()}, {self.mr()}', 'i', NOFLAGS)
            self.add(f'movq scratch, {self.mr()}', 'i', NOFLAGS)
            self.add(f'movq {self.mr()}, scratch', 'i', NOFLAGS)
            self.add(f'movq2dq {self.mr()}, {self.xr()}', 'i', NOFLAGS)
            self.add(f'movdq2q {self.xr()}, {self.mr()}', 'i', NOFLAGS)
            self.add(f'movntps {self.xr()}, scratch', 'i', NOFLAGS)
            self.add(f'movntdq {self.xr()}, scratch', 'i', NOFLAGS)
            self.add(f'movntq {self.mr()}, scratch', 'i', NOFLAGS)
            self.add(f'movnti %{self.r.choice(R32)}, scratch', 'i', NOFLAGS)
            self.add(f'pinsrw ${self.r.randint(0, 7)}, %{self.r.choice(R32)}, {self.xr()}', 'i', NOFLAGS)
            self.add(f'pinsrw ${self.r.randint(0, 7)}, scratch, {self.xr()}', 'i', NOFLAGS)
            self.add(f'pinsrw ${self.r.randint(0, 3)}, %{self.r.choice(R32)}, {self.mr()}', 'i', NOFLAGS)
            self.add(f'pextrw ${self.r.randint(0, 7)}, {self.xr()}, %{self.r.choice(R32)}', 'i', NOFLAGS)
            self.add(f'pextrw ${self.r.randint(0, 3)}, {self.mr()}, %{self.r.choice(R32)}', 'i', NOFLAGS)
            for op in ['pshufd', 'pshuflw', 'pshufhw']:
                self.add(f'{op} ${self.r.randint(0, 255)}, {self.xr()}, {self.xr()}', 'i', NOFLAGS)
                self.add(f'{op} ${self.r.randint(0, 255)}, scratch, {self.xr()}', 'i', NOFLAGS)
            self.add(f'pshufw ${self.r.randint(0, 255)}, {self.mr()}, {self.mr()}', 'i', NOFLAGS)

            def edi(regs):
                regs['edi'] = 0  # replaced by the scratch address in emit()
            self.add(f'maskmovdqu {self.xr()}, {self.xr()}', 'i', NOFLAGS, setup=edi)
            self.add(f'maskmovq {self.mr()}, {self.mr()}', 'i', NOFLAGS, setup=edi)
            self.add('ldmxcsr scratch', 'i', NOFLAGS)
            self.add('stmxcsr scratch', 'i', NOFLAGS)

    def converts(self):
        for _ in range(self.n):
            for op in ['cvtsi2ss', 'cvtsi2sd']:
                self.add(f'{op} %{self.r.choice(R32)}, {self.xr()}', 'i', NOFLAGS)
                self.add(f'{op}l scratch, {self.xr()}', 'ci', NOFLAGS)
            for op, kind in (('cvtss2si', 'f'), ('cvttss2si', 'f'), ('cvtsd2si', 'd'), ('cvttsd2si', 'd')):
                self.add(f'{op} {self.xr()}, %{self.r.choice(R32)}', kind, NOFLAGS)
                self.add(f'{op} scratch, %{self.r.choice(R32)}', kind, NOFLAGS)
            for op, kind in (('cvtps2pd', 'f'), ('cvtss2sd', 'f'), ('cvtpd2ps', 'd'), ('cvtsd2ss', 'd'),
                             ('cvtdq2ps', 'ci'), ('cvtps2dq', 'f'), ('cvttps2dq', 'f'), ('cvtdq2pd', 'ci'),
                             ('cvtpd2dq', 'd'), ('cvttpd2dq', 'd')):
                self.add(f'{op} {self.xr()}, {self.xr()}', kind, NOFLAGS)
                self.add(f'{op} scratch, {self.xr()}', kind, NOFLAGS)
            for op, kind in (('cvtps2pi', 'f'), ('cvttps2pi', 'f'), ('cvtpd2pi', 'd'), ('cvttpd2pi', 'd')):
                self.add(f'{op} {self.xr()}, {self.mr()}', kind, NOFLAGS)
            for op in ['cvtpi2ps', 'cvtpi2pd']:
                self.add(f'{op} {self.mr()}, {self.xr()}', 'ci', NOFLAGS)
                self.add(f'{op} scratch, {self.xr()}', 'ci', NOFLAGS)

    def integers(self):
        ops = ['paddb', 'paddw', 'paddd', 'paddq', 'psubb', 'psubw', 'psubd', 'psubq', 'paddsb', 'paddsw', 'paddusb',
               'paddusw', 'psubsb', 'psubsw', 'psubusb', 'psubusw', 'pmullw', 'pmulhw', 'pmulhuw', 'pmuludq', 'pmaddwd',
               'psadbw', 'pavgb', 'pavgw', 'pminub', 'pmaxub', 'pminsw', 'pmaxsw', 'pand', 'pandn', 'por', 'pxor',
               'pcmpeqb', 'pcmpeqw', 'pcmpeqd', 'pcmpgtb', 'pcmpgtw', 'pcmpgtd', 'punpcklbw', 'punpcklwd', 'punpckldq',
               'punpckhbw', 'punpckhwd', 'punpckhdq', 'packsswb', 'packssdw', 'packuswb',
               'psrlw', 'psrld', 'psrlq', 'psraw', 'psrad', 'psllw', 'pslld', 'psllq',
               'pshufb', 'phaddw', 'phaddd', 'phaddsw', 'phsubw', 'phsubd', 'phsubsw', 'pmaddubsw', 'psignb', 'psignw',
               'psignd', 'pmulhrsw', 'pabsb', 'pabsw', 'pabsd']
        shifts = {'psrlw', 'psrld', 'psrlq', 'psraw', 'psrad', 'psllw', 'pslld', 'psllq'}
        for _ in range(self.n):
            for op in ops + ['punpcklqdq', 'punpckhqdq']:
                self.add(f'{op} {self.xr()}, {self.xr()}', 'i', NOFLAGS)
                self.add(f'{op} scratch, {self.xr()}', 'i', NOFLAGS)
                if op not in ('punpcklqdq', 'punpckhqdq'):
                    self.add(f'{op} {self.mr()}, {self.mr()}', 'i', NOFLAGS)
                    self.add(f'{op} scratch, {self.mr()}', 'i', NOFLAGS)
            for op in shifts:
                k = self.r.choice([0, 1, 3, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 200])
                self.add(f'{op} ${k}, {self.xr()}', 'i', NOFLAGS)
                self.add(f'{op} ${k}, {self.mr()}', 'i', NOFLAGS)
            # small counts from a register: the native count is the whole 64-bit lane
            for op in shifts:
                self.add(f'{op} {self.xr()}, {self.xr()}', 'i', NOFLAGS)
            for op in ['psrldq', 'pslldq']:
                self.add(f'{op} ${self.r.choice([0, 1, 4, 7, 8, 15, 16, 20])}, {self.xr()}', 'i', NOFLAGS)
            self.add(f'palignr ${self.r.randint(0, 32)}, {self.xr()}, {self.xr()}', 'i', NOFLAGS)
            self.add(f'palignr ${self.r.randint(0, 32)}, scratch, {self.xr()}', 'i', NOFLAGS)
            self.add(f'palignr ${self.r.randint(0, 16)}, {self.mr()}, {self.mr()}', 'i', NOFLAGS)

    # ------------------------------------------------------------------ output
    def emit(self, path_s, path_meta):
        o = ['    .text\n    .globl _start\n_start:\n']
        data = []
        for i, (insn, fl, xmm, mm, mem, regs, ef, mx) in enumerate(self.cases):
            inp = f'in{i}'
            data.append(f'{inp}:\n' + ''.join(f'    .byte {",".join(str(b) for b in v)}\n' for v in xmm + mm + [mem]) +
                        f'    .long {mx:#x}\n')
            o.append(f'    movups {inp}+192, %xmm0\n    movups %xmm0, scratch\n    movups {inp}+208, %xmm0\n    movups %xmm0, scratch+16\n')
            for k in range(8):
                o.append(f'    movups {inp}+{k * 16}, %xmm{k}\n')
            for k in range(8):
                o.append(f'    movq {inp}+{128 + k * 8}, %mm{k}\n')
            o.append(f'    ldmxcsr {inp}+224\n')
            for x in R32:
                v = regs[x]
                if x == 'edi' and 'maskmov' in insn:
                    o.append('    movl $scratch, %edi\n')
                else:
                    o.append(f'    movl ${v:#x}, %{x}\n')
            o.append(f'    pushl ${ef | 0x202:#x}\n    popfl\n')
            o.append(f'    {insn}\n')
            base = i * REC
            o.append('    pushfl\n')
            for k, x in enumerate(R32):
                o.append(f'    movl %{x}, rec+{base + 192 + k * 4}\n')
            o.append(f'    popl %eax\n    movl %eax, rec+{base + 220}\n')
            for k in range(8):
                o.append(f'    movups %xmm{k}, rec+{base + k * 16}\n')
            for k in range(8):
                o.append(f'    movq %mm{k}, rec+{base + 128 + k * 8}\n')
            o.append(f'    movups scratch, %xmm0\n    movups %xmm0, rec+{base + 224}\n    movups scratch+16, %xmm0\n    movups %xmm0, rec+{base + 240}\n')
            o.append(f'    stmxcsr rec+{base + 256}\n')
        n = len(self.cases)
        o.append(f'''    emms
    movl $4, %eax
    movl $1, %ebx
    movl $rec, %ecx
    movl ${n * REC}, %edx
    int $0x80
    movl $1, %eax
    xorl %ebx, %ebx
    int $0x80
    .data
    .align 16
''')
        o.extend(data)
        o.append(f'''    .bss
    .align 16
scratch: .space 32
rec: .space {n * REC}
''')
        open(path_s, 'w').write(''.join(o))
        with open(path_meta, 'w') as m:
            for insn, fl, *_ in self.cases:
                m.write(f'{fl}\t{insn}\n')


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    seed = int(sys.argv[3]) if len(sys.argv) > 3 else 22513
    n = int(sys.argv[4]) if len(sys.argv) > 4 else 4
    g = Gen(seed, n)
    for t in (g.floats, g.moves, g.converts, g.integers):
        t()
    g.emit(sys.argv[1], sys.argv[2])
    print(f'generated {len(g.cases)} SIMD cases (seed {seed})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
