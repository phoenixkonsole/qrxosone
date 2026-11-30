#!/usr/bin/env python3
"""QRX OS One - differential test generator for qrx64core (x86-64 integer ISA).

Like gen-diff-test.py, for long mode: every case loads the 15 general registers
(not RSP), RFLAGS and a scratch quadword, runs one instruction and stores
registers, flags and memory.  The record goes to stdout through SYSCALL write;
the same static binary runs natively and in qrx-x64; compare-diff64.py diffs
them, masking only the flags the SDM documents as undefined.

usage: gen-diff-test64.py OUT.S OUT.meta [seed] [cases-per-template]
"""
import random
import sys

CF, PF, AF, ZF, SF, OF = 0x1, 0x4, 0x10, 0x40, 0x80, 0x800
ALL = CF | PF | AF | ZF | SF | OF
R64 = ['rax', 'rcx', 'rdx', 'rbx', 'rbp', 'rsi', 'rdi', 'r8', 'r9', 'r10', 'r11', 'r12', 'r13', 'r14', 'r15']
R32 = ['eax', 'ecx', 'edx', 'ebx', 'ebp', 'esi', 'edi', 'r8d', 'r9d', 'r10d', 'r11d', 'r12d', 'r13d', 'r14d', 'r15d']
R16 = ['ax', 'cx', 'dx', 'bx', 'bp', 'si', 'di', 'r8w', 'r9w', 'r10w', 'r11w', 'r12w', 'r13w', 'r14w', 'r15w']
R8 = ['al', 'cl', 'dl', 'bl', 'bpl', 'sil', 'dil', 'r8b', 'r9b', 'r10b', 'r11b', 'r12b', 'r13b', 'r14b', 'r15b']
R8H = ['al', 'cl', 'dl', 'bl', 'ah', 'ch', 'dh', 'bh']     # no REX: the high bytes
SUF = {8: 'b', 16: 'w', 32: 'l', 64: 'q'}
REGS = {8: R8, 16: R16, 32: R32, 64: R64}
REC = 8 * 15 + 8 + 8


def interesting(rng, bits=64):
    m = (1 << bits) - 1
    pool = [0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF,
            0x100000000, 0x7FFFFFFFFFFFFFFF, 0x8000000000000000, 0xFFFFFFFFFFFFFFFF, 0x123456789ABCDEF0,
            0xDEADBEEFCAFEBABE, 0x5555555555555555, 0xAAAAAAAAAAAAAAAA]
    if rng.random() < 0.4:
        return rng.choice(pool) & m
    return rng.getrandbits(bits)


class Gen:
    def __init__(self, seed, n):
        self.rng = random.Random(seed)
        self.n = n
        self.cases = []

    def add(self, insn, undef=0, setup=None):
        r = self.rng
        regs = {x: interesting(r) for x in R64}
        if setup:
            setup(regs)
        flags = r.getrandbits(1) * CF | r.getrandbits(1) * PF | r.getrandbits(1) * AF | \
            r.getrandbits(1) * ZF | r.getrandbits(1) * SF | r.getrandbits(1) * OF
        mem = regs.pop('mem') if 'mem' in regs else interesting(r)
        self.cases.append((insn, undef, regs, flags, mem))

    def alu(self):
        r = self.rng
        for op in ['add', 'or', 'adc', 'sbb', 'and', 'sub', 'xor', 'cmp', 'test']:
            for sz in (8, 16, 32, 64):
                rs = REGS[sz]
                und = AF if op in ('or', 'and', 'xor', 'test') else 0
                for _ in range(self.n):
                    a, b = r.choice(rs), r.choice(rs)
                    self.add(f'{op}{SUF[sz]} %{a}, %{b}', und)
                    imm = interesting(r, 8 if sz == 8 else 16 if sz == 16 else 32)
                    if sz == 64:
                        imm = r.randint(-2**31, 2**31 - 1)
                    self.add(f'{op}{SUF[sz]} ${imm}, %{b}', und)
                    self.add(f'{op}{SUF[sz]} %{a}, scratch(%rip)', und)
                    self.add(f'{op}{SUF[sz]} scratch(%rip), %{a}', und)
                    if sz != 8:
                        self.add(f'{op}{SUF[sz]} ${r.randint(-128, 127)}, %{r.choice(rs)}', und)
                        self.add(f'{op}{SUF[sz]} ${r.randint(-128, 127)}, scratch(%rip)', und)
                if sz == 8:
                    for _ in range(self.n):
                        self.add(f'{op}b %{r.choice(R8H)}, %{r.choice(R8H)}', und)

    def unary(self):
        r = self.rng
        for op in ['inc', 'dec', 'neg', 'not']:
            for sz in (8, 16, 32, 64):
                for _ in range(self.n):
                    self.add(f'{op}{SUF[sz]} %{r.choice(REGS[sz])}')
                    self.add(f'{op}{SUF[sz]} scratch(%rip)')

    def shifts(self):
        r = self.rng
        for op in ['rol', 'ror', 'rcl', 'rcr', 'shl', 'shr', 'sar']:
            for sz in (8, 16, 32, 64):
                lim = 63 if sz == 64 else 31
                for _ in range(self.n):
                    cnt = r.choice([0, 1, 1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, r.randint(0, 255)])
                    m = cnt & lim
                    und = 0
                    if m > 1:
                        und |= OF
                    if op in ('shl', 'shr', 'sar') and m:
                        und |= AF
                    if op in ('shl', 'shr') and m > sz:
                        und |= CF | OF
                    if op in ('rcl', 'rcr') and sz < 32 and m > 1:
                        und |= OF
                    reg = r.choice(REGS[sz])
                    self.add(f'{op}{SUF[sz]} ${cnt}, %{reg}', und)
                    if reg not in ('cl', 'cx', 'ecx', 'rcx'):
                        def st(regs, c=cnt):
                            regs['rcx'] = (regs['rcx'] & ~0xFF) | c
                        self.add(f'{op}{SUF[sz]} %cl, %{reg}', und, st)
                    self.add(f'{op}{SUF[sz]} $1, scratch(%rip)', 0 if op not in ('shl', 'shr', 'sar') else AF)

    def double_shift(self):
        r = self.rng
        for op in ['shld', 'shrd']:
            for sz in (16, 32, 64):
                for _ in range(self.n):
                    cnt = r.randint(0, 63 if sz == 64 else 31)
                    if sz == 16:
                        cnt = r.randint(0, 16)
                    und = AF | (OF if cnt != 1 else 0)
                    a, b = r.choice(REGS[sz]), r.choice(REGS[sz])
                    self.add(f'{op}{SUF[sz]} ${cnt}, %{a}, %{b}', und if cnt else 0)
                    self.add(f'{op}{SUF[sz]} ${cnt}, %{a}, scratch(%rip)', und if cnt else 0)

    def muldiv(self):
        r = self.rng
        for sz in (8, 16, 32, 64):
            rs = [x for x in REGS[sz] if x not in ('al', 'ax', 'eax', 'rax', 'dl', 'dx', 'edx', 'rdx')]
            for _ in range(self.n):
                src = r.choice(rs)
                self.add(f'mul{SUF[sz]} %{src}', SF | ZF | AF | PF)
                self.add(f'imul{SUF[sz]} %{src}', SF | ZF | AF | PF)
                self.add(f'mul{SUF[sz]} scratch(%rip)', SF | ZF | AF | PF)
        for sz in (16, 32, 64):
            for _ in range(self.n):
                a, b = r.choice(REGS[sz]), r.choice(REGS[sz])
                self.add(f'imul{SUF[sz]} %{a}, %{b}', SF | ZF | AF | PF)
                self.add(f'imul{SUF[sz]} ${r.randint(-30000, 30000)}, %{a}, %{b}', SF | ZF | AF | PF)
                self.add(f'imul{SUF[sz]} ${r.randint(-128, 127)}, scratch(%rip), %{b}', SF | ZF | AF | PF)
        for sz in (8, 16, 32, 64):
            mask = (1 << sz) - 1
            for _ in range(self.n):
                for signed in (False, True):
                    d = r.randint(1, mask)
                    if signed and r.random() < 0.5:
                        d = (-r.randint(1, mask >> 1)) & mask
                    dv = d if not signed or d < (1 << (sz - 1)) else d - (1 << sz)
                    q = r.randint(0, (mask >> 1) if signed else mask)
                    if signed and r.random() < 0.5:
                        q = -q
                    rem = r.randint(0, abs(dv) - 1)
                    n = q * dv + (rem if q >= 0 else -rem)
                    if signed:
                        qq = int(n / dv) if abs(n) < 2**52 else (abs(n) // abs(dv)) * (1 if (n >= 0) == (dv >= 0) else -1)
                        if not (-(1 << (sz - 1)) <= qq < (1 << (sz - 1))):
                            continue
                    elif n < 0 or n // dv > mask:
                        continue
                    nn = n & ((1 << (2 * sz)) - 1)

                    def st(regs, nn=nn, d=d, sz=sz):
                        if sz == 8:
                            regs['rax'] = (regs['rax'] & ~0xFFFF) | nn
                            regs['rbx'] = (regs['rbx'] & ~0xFF) | d
                        elif sz == 16:
                            regs['rax'] = (regs['rax'] & ~0xFFFF) | (nn & 0xFFFF)
                            regs['rdx'] = (regs['rdx'] & ~0xFFFF) | (nn >> 16)
                            regs['rbx'] = (regs['rbx'] & ~0xFFFF) | d
                        elif sz == 32:
                            regs['rax'] = nn & 0xFFFFFFFF
                            regs['rdx'] = nn >> 32
                            regs['rbx'] = d
                        else:
                            regs['rax'] = nn & mask
                            regs['rdx'] = nn >> 64
                            regs['rbx'] = d
                    src = {8: 'bl', 16: 'bx', 32: 'ebx', 64: 'rbx'}[sz]
                    self.add(f'{"idiv" if signed else "div"}{SUF[sz]} %{src}', ALL, st)

    def bits(self):
        r = self.rng
        for op in ['bt', 'bts', 'btr', 'btc']:
            for sz in (16, 32, 64):
                for _ in range(self.n):
                    a, b = r.choice(REGS[sz]), r.choice(REGS[sz])
                    self.add(f'{op}{SUF[sz]} %{a}, %{b}', OF | SF | AF | PF | ZF)
                    self.add(f'{op}{SUF[sz]} ${r.randint(0, 255)}, %{b}', OF | SF | AF | PF | ZF)
                    self.add(f'{op}{SUF[sz]} ${r.randint(0, sz - 1)}, scratch(%rip)', OF | SF | AF | PF | ZF)

                    def st(regs):
                        regs['rcx'] = self.rng.randint(0, 63)
                    self.add(f'{op}q %rcx, scratch(%rip)', OF | SF | AF | PF | ZF, st)
        for op in ['bsf', 'bsr']:
            for sz in (16, 32, 64):
                for _ in range(self.n):
                    a, b = r.choice(REGS[sz]), r.choice(REGS[sz])

                    def st(regs, a=a, sz=sz):
                        full = R64[REGS[sz].index(a)]
                        if regs[full] & ((1 << sz) - 1) == 0:
                            regs[full] |= 1 << self.rng.randint(0, sz - 1)
                    self.add(f'{op}{SUF[sz]} %{a}, %{b}', CF | OF | SF | AF | PF, st)

    def misc(self):
        r = self.rng
        conds = ['o', 'no', 'b', 'ae', 'e', 'ne', 'be', 'a', 's', 'ns', 'p', 'np', 'l', 'ge', 'le', 'g']
        for cc in conds:
            for _ in range(self.n):
                self.add(f'set{cc} %{r.choice(R8)}')
                self.add(f'cmov{cc}q %{r.choice(R64)}, %{r.choice(R64)}')
                self.add(f'cmov{cc}l %{r.choice(R32)}, %{r.choice(R32)}')
                self.add(f'cmov{cc}w scratch(%rip), %{r.choice(R16)}')
        for _ in range(self.n):
            self.add(f'bswap %{r.choice(R64)}')
            self.add(f'bswap %{r.choice(R32)}')
            for sz in (8, 16, 32, 64):
                a, b = r.choice(REGS[sz]), r.choice(REGS[sz])
                self.add(f'xadd{SUF[sz]} %{a}, %{b}')
                self.add(f'xadd{SUF[sz]} %{a}, scratch(%rip)')
                self.add(f'cmpxchg{SUF[sz]} %{a}, %{b}')
                self.add(f'cmpxchg{SUF[sz]} %{a}, scratch(%rip)')
                self.add(f'xchg{SUF[sz]} %{a}, %{b}')
            self.add(f'movsbq %{r.choice(R8)}, %{r.choice(R64)}')
            self.add(f'movswq %{r.choice(R16)}, %{r.choice(R64)}')
            self.add(f'movslq %{r.choice(R32)}, %{r.choice(R64)}')
            self.add(f'movslq scratch(%rip), %{r.choice(R64)}')
            self.add(f'movzbl %{r.choice(R8)}, %{r.choice(R32)}')
            self.add(f'movzwq scratch(%rip), %{r.choice(R64)}')
            self.add(f'movl %{r.choice(R32)}, %{r.choice(R32)}')
            self.add(f'movw %{r.choice(R16)}, %{r.choice(R16)}')
            self.add(f'movb %{r.choice(R8)}, %{r.choice(R8)}')
            self.add(f'movabsq ${interesting(r)}, %{r.choice(R64)}')
            self.add(f'movq ${r.randint(-2**31, 2**31 - 1)}, %{r.choice(R64)}')
            self.add(f'movl ${r.getrandbits(32)}, %{r.choice(R32)}')
            self.add(f'movq ${r.randint(-2**31, 2**31 - 1)}, scratch(%rip)')
            for x in ['cbtw', 'cwtl', 'cltq', 'cltd', 'cqto', 'cwtd', 'sahf', 'lahf', 'cmc', 'clc', 'stc']:
                self.add(x)
            self.add(f'leaq {r.randint(-5000, 5000)}(%{r.choice(R64)},%{r.choice(R64)},{r.choice([1, 2, 4, 8])}), %{r.choice(R64)}')
            self.add(f'leal {r.randint(-5000, 5000)}(%{r.choice(R64)},%{r.choice(R64)},{r.choice([1, 2, 4, 8])}), %{r.choice(R32)}')
            self.add(f'leaq scratch(%rip), %{r.choice(R64)}')
            self.add(f'leal (%e{r.choice(["ax", "bx", "cx", "si"])},%e{r.choice(["dx", "di"])},2), %{r.choice(R32)}')
            self.add(f'leaw 3(%{r.choice(R64)}), %{r.choice(R16)}')
            self.add('pushq %rax\n    popq %rbx')
            self.add(f'pushq ${r.randint(-2**31, 2**31 - 1)}\n    popq %{r.choice(R64)}')
            self.add('pushq scratch(%rip)\n    popq %r12')
            self.add(f'pushq %{r.choice(R64)}\n    popq scratch(%rip)')
            self.add('pushw %ax\n    popw %r9w')
            self.add('pushfq\n    popq %r10', 0)
            self.add(f'notq %{r.choice(R64)}')

    def emit(self, path_s, path_meta):
        out = ['    .text\n    .globl _start\n_start:\n']
        for i, (insn, und, regs, flags, mem) in enumerate(self.cases):
            out.append(f'    movabsq ${mem:#x}, %rax\n    movq %rax, scratch(%rip)\n')
            for x in R64:
                out.append(f'    movabsq ${regs[x]:#x}, %{x}\n')
            out.append(f'    pushq ${flags | 0x202:#x}\n    popfq\n')
            out.append(f'    {insn}\n')
            out.append('    pushfq\n')
            base = i * REC
            for k, x in enumerate(R64):
                out.append(f'    movq %{x}, rec+{base + k * 8}(%rip)\n')
            out.append(f'    popq %rax\n    movq %rax, rec+{base + 120}(%rip)\n')
            out.append(f'    movq scratch(%rip), %rax\n    movq %rax, rec+{base + 128}(%rip)\n')
        n = len(self.cases)
        out.append(f'''    movl $1, %eax
    movl $1, %edi
    leaq rec(%rip), %rsi
    movl ${n * REC}, %edx
    syscall
    movl $60, %eax
    xorl %edi, %edi
    syscall
    .bss
    .align 16
scratch: .space 16
rec: .space {n * REC}
''')
        open(path_s, 'w').write(''.join(out))
        with open(path_meta, 'w') as m:
            for insn, und, *_ in self.cases:
                m.write(f'{und:#x}\t{insn.replace(chr(10), ";")}\n')


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    seed = int(sys.argv[3]) if len(sys.argv) > 3 else 64
    n = int(sys.argv[4]) if len(sys.argv) > 4 else 4
    g = Gen(seed, n)
    for t in (g.alu, g.unary, g.shifts, g.double_shift, g.muldiv, g.bits, g.misc):
        t()
    g.emit(sys.argv[1], sys.argv[2])
    print(f'generated {len(g.cases)} x86-64 cases (seed {seed})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
