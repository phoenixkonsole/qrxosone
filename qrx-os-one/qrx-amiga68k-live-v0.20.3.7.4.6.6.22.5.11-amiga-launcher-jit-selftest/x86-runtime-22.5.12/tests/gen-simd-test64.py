#!/usr/bin/env python3
"""QRX OS One - SIMD differential test for the x86-64 core (qrx-x64).

The templates of gen-simd-test.py with XMM0-15, RIP-relative memory operands, full
64-bit general registers (upper halves must come out right) and the REX.W forms
(movq r64<->xmm/mm, cvtsi2ss/sd r64, cvt(t)ss2si/sd2si r64, movnti m64).
usage: gen-simd-test64.py OUT.S OUT.meta [seed] [cases-per-template]"""
import importlib.util
import os
import re
import struct
import sys

spec = importlib.util.spec_from_file_location('gst', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'gen-simd-test.py'))
g = importlib.util.module_from_spec(spec)
spec.loader.exec_module(g)
g.X = [f'xmm{i}' for i in range(16)]
R64 = ['rax', 'rcx', 'rdx', 'rbx', 'rbp', 'rsi', 'rdi']
Q64 = R64 + ['r8', 'r9', 'r10', 'r11']
REC = 256 + 64 + 56 + 8 + 32 + 8


class Gen64(g.Gen):
    def rexw(self):
        r = self.r
        for _ in range(self.n):
            q = lambda: '%' + r.choice(R64)
            self.add(f'movq {q()}, {self.xr()}', 'i', g.NOFLAGS)
            self.add(f'movq {self.xr()}, {q()}', 'i', g.NOFLAGS)
            self.add(f'movq {q()}, {self.mr()}', 'i', g.NOFLAGS)
            self.add(f'movq {self.mr()}, {q()}', 'i', g.NOFLAGS)
            for op in ['cvtsi2ssq', 'cvtsi2sdq']:
                self.add(f'{op} {q()}, {self.xr()}', 'i', g.NOFLAGS)
                self.add(f'{op} scratch, {self.xr()}', 'i', g.NOFLAGS)
            for op, kind in (('cvtss2si', 'f'), ('cvttss2si', 'f'), ('cvtsd2si', 'd'), ('cvttsd2si', 'd')):
                self.add(f'{op} {self.xr()}, {q()}', kind, g.NOFLAGS)
                self.add(f'{op}q scratch, {q()}', kind, g.NOFLAGS)
            self.add(f'movnti {q()}, scratch', 'i', g.NOFLAGS)
            self.add(f'pextrw $3, {self.xr()}, %r9d', 'i', g.NOFLAGS)

    def emit(self, path_s, path_meta):
        r = self.r
        o = ['    .text\n    .globl _start\n_start:\n']
        data = []
        for i, (insn, fl, xmm, mm, mem, regs, ef, mx) in enumerate(self.cases):
            insn = re.sub(r'\bscratch\b(?!\()', 'scratch(%rip)', insn)
            inp = f'in{i}'
            x16 = xmm + [self.vec('i') for _ in range(8)]
            data.append(f'{inp}:\n' + ''.join(f'    .byte {",".join(str(b) for b in v)}\n' for v in x16 + mm + [mem]) + f'    .long {mx:#x}\n')
            o.append(f'    movups {inp}+320(%rip), %xmm0\n    movups %xmm0, scratch(%rip)\n    movups {inp}+336(%rip), %xmm0\n    movups %xmm0, scratch+16(%rip)\n')
            for k in range(16):
                o.append(f'    movups {inp}+{k * 16}(%rip), %xmm{k}\n')
            for k in range(8):
                o.append(f'    movq {inp}+{256 + k * 8}(%rip), %mm{k}\n')
            o.append(f'    ldmxcsr {inp}+352(%rip)\n')
            for x in Q64:
                if x == 'rdi' and 'maskmov' in insn:
                    o.append('    leaq scratch(%rip), %rdi\n')
                else:
                    v = r.getrandbits(64) if r.random() < 0.5 else r.choice(g.I_SPECIAL) | (r.getrandbits(1) << 63)
                    o.append(f'    movabsq ${v:#x}, %{x}\n')
            o.append(f'    pushq ${ef | 0x202:#x}\n    popfq\n')
            o.append(f'    {insn}\n')
            base = i * REC
            o.append('    pushfq\n')
            for k, x in enumerate(R64):
                o.append(f'    movq %{x}, rec+{base + 320 + k * 8}(%rip)\n')
            o.append(f'    popq %rax\n    movq %rax, rec+{base + 376}(%rip)\n')
            for k in range(16):
                o.append(f'    movups %xmm{k}, rec+{base + k * 16}(%rip)\n')
            for k in range(8):
                o.append(f'    movq %mm{k}, rec+{base + 256 + k * 8}(%rip)\n')
            o.append(f'    movups scratch(%rip), %xmm0\n    movups %xmm0, rec+{base + 384}(%rip)\n    movups scratch+16(%rip), %xmm0\n    movups %xmm0, rec+{base + 400}(%rip)\n')
            o.append(f'    stmxcsr rec+{base + 416}(%rip)\n')
        n = len(self.cases)
        o.append(f'''    emms
    movl $1, %eax
    movl $1, %edi
    leaq rec(%rip), %rsi
    movl ${n * REC}, %edx
    syscall
    movl $60, %eax
    xorl %edi, %edi
    syscall
    .data
    .align 16
''')
        o.extend(data)
        o.append(f'    .bss\n    .align 16\nscratch: .space 32\nrec: .space {n * REC}\n')
        open(path_s, 'w').write(''.join(o))
        with open(path_meta, 'w') as m:
            for insn, fl, *_ in self.cases:
                m.write(f'{fl}\t{insn}\n')


def main():
    seed = int(sys.argv[3]) if len(sys.argv) > 3 else 64
    n = int(sys.argv[4]) if len(sys.argv) > 4 else 3
    x = Gen64(seed, n)
    for t in (x.floats, x.moves, x.converts, x.integers, x.rexw):
        t()
    x.emit(sys.argv[1], sys.argv[2])
    print(f'generated {len(x.cases)} x86-64 SIMD cases (seed {seed})')


if __name__ == '__main__':
    sys.exit(main())
