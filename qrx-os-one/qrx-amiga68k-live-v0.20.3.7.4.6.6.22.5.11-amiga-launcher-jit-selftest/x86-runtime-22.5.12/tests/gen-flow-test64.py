#!/usr/bin/env python3
# gen.py SEED N > t.S : straight-line x86-64 test of the forms the JIT translates itself, with the flags
# both dead (the next op overwrites them) and consumed through setcc/cmovcc/jcc/adc/sbb. The checksum of all
# registers and of the scratch memory goes to stdout (8 bytes); compare against the real processor.
import random, sys
r = random.Random(int(sys.argv[1])); N = int(sys.argv[2])
R64 = ['rax','rbx','rcx','rdx','rsi','rdi','r8','r9','r10','r11','r13','r14']
def sub(reg, sz):
    m = {'rax':('al','ax','eax'),'rbx':('bl','bx','ebx'),'rcx':('cl','cx','ecx'),'rdx':('dl','dx','edx'),'rsi':('sil','si','esi'),'rdi':('dil','di','edi')}
    if sz == 64: return reg
    if reg in m: return m[reg][{8:0,16:1,32:2}[sz]]
    return reg + {8:'b',16:'w',32:'d'}[sz]
SUF = {8:'b',16:'w',32:'l',64:'q'}
CC = ['o','no','b','ae','e','ne','be','a','s','ns','l','ge','le','g']
out = []
def E(s): out.append('    ' + s)
def reg(sz=64): return '%' + sub(r.choice(R64), sz)
def mem(): return r.choice(['%d(%%rbp)' % (8 * r.randint(0, 30)), 'scratch+%d(%%rip)' % (8 * r.randint(0, 30)), '%d(%%rbp,%%r15,8)' % (8 * r.randint(0, 6))])
def imm(sz): 
    b = min(sz, 32)
    return r.choice([0, 1, -1, 2, 127, -128, 255, (1 << (b - 1)) - 1, -(1 << (b - 1)), r.randint(-(1 << (b - 1)), (1 << (b - 1)) - 1)])
lab = [0]
def consume():
    k = r.randint(0, 5)
    cc = r.choice(CC)
    if k == 0: E('set%s %s' % (cc, reg(8)))
    elif k == 1: sz = r.choice([32, 64]); E('cmov%s%s %s, %s' % (cc, SUF[sz], r.choice([reg(sz), mem()]), reg(sz)))
    elif k == 2:
        lab[0] += 1; E('j%s 9%d%df' % (cc, 0, 0) if False else 'j%s L%d' % (cc, lab[0])); E('addq $%d, %%r12' % r.randint(1, 1 << 30)); out.append('L%d:' % lab[0])
    elif k == 3: sz = r.choice([32, 64]); E('%s%s %s, %s' % (r.choice(['adc', 'sbb']), SUF[sz], r.choice([reg(sz), mem(), '$%d' % imm(sz)]), reg(sz)))
    elif k == 4: sz = r.choice([32, 64]); E('%s%s %s, %s' % (r.choice(['adc', 'sbb']), SUF[sz], reg(sz), mem()))
    else: E('set%s %s' % (cc, mem()))
def consume_cf():
    k = r.randint(0, 3)
    if k == 0: E('set%s %s' % (r.choice(['b', 'ae']), reg(8)))
    elif k == 1: sz = r.choice([32, 64]); E('cmov%s%s %s, %s' % (r.choice(['b', 'ae']), SUF[sz], reg(sz), reg(sz)))
    elif k == 2: sz = r.choice([32, 64]); E('%s%s %s, %s' % (r.choice(['adc', 'sbb']), SUF[sz], r.choice([reg(sz), '$%d' % imm(sz)]), reg(sz)))
    else: lab[0] += 1; E('j%s L%d' % (r.choice(['b', 'ae']), lab[0])); E('addq $%d, %%r12' % r.randint(1, 1 << 30)); out.append('L%d:' % lab[0])
def consume_zf():
    k = r.randint(0, 2)
    if k == 0: E('set%s %s' % (r.choice(['e', 'ne']), reg(8)))
    elif k == 1: sz = r.choice([32, 64]); E('cmov%s%s %s, %s' % (r.choice(['e', 'ne']), SUF[sz], reg(sz), reg(sz)))
    else: lab[0] += 1; E('j%s L%d' % (r.choice(['e', 'ne']), lab[0])); E('addq $%d, %%r12' % r.randint(1, 1 << 30)); out.append('L%d:' % lab[0])
def bitops():
    # bt family, bsf/bsr, xchg, cmpxchg, xadd, bswap, movnti and the lock forms. After bt only CF is defined,
    # after bsf/bsr only ZF: nothing else of the flags is read before the next producer.
    k = r.randint(0, 9); sz = r.choice([32, 64]); lock = 'lock ' if r.random() < .5 else ''
    if k <= 1:
        op = r.choice(['bt', 'bts', 'btr', 'btc']); f = r.randint(0, 3)
        if f == 0: E('%s%s $%d, %s' % (op, SUF[sz], r.randint(0, sz - 1), reg(sz)))
        elif f == 1: E('%s%s%s $%d, %s' % (lock if op != 'bt' else '', op, SUF[sz], r.randint(0, sz - 1), mem()))
        elif f == 2: E('%s%s %s, %s' % (op, SUF[sz], reg(sz), reg(sz)))
        else:
            E('mov%s $%d, %%%s' % (SUF[sz], r.randint(-700, 700), sub('rcx', sz)))
            E('%s%s%s %%%s, scratch+512(%%rip)' % (lock if op != 'bt' else '', op, SUF[sz], sub('rcx', sz)))
        consume_cf() if r.random() < .7 else kill()
    elif k == 2:
        op = r.choice(['bsf', 'bsr']); src = r.choice([reg(sz), mem()])
        if r.random() < .1: src = reg(sz); E('xorl %s, %s' % (src if sz == 32 else src.replace('%r', '%e') if src[2] not in '189' else src + 'd', src if sz == 32 else src.replace('%r', '%e') if src[2] not in '189' else src + 'd'))
        E('%s%s %s, %s' % (op, SUF[sz], src, reg(sz)))
        if r.random() < .7: consume_zf()
        kill()                                   # CF and the rest are undefined after bsf/bsr: nothing may keep them
    elif k == 3:
        s2 = r.choice([8, 16, 32, 64]); f = r.randint(0, 2)
        if f == 0: E('xchg%s %s, %s' % (SUF[s2], reg(s2), reg(s2)))
        elif f == 1: E('%sxchg%s %s, %s' % (lock, SUF[s2], reg(s2), mem()))
        else: E('xchg%s %%%s, %s' % (SUF[sz], sub('rax', sz), reg(sz)))
    elif k <= 5:
        s2 = r.choice([8, 16, 32, 32, 64, 64])
        if r.random() < .75:
            m = mem()
            if r.random() < .5: E('mov%s %s, %%%s' % (SUF[s2], m, sub('rax', s2)))
            E('%scmpxchg%s %s, %s' % (lock, SUF[s2], reg(s2), m))
        else: E('cmpxchg%s %s, %s' % (SUF[s2], reg(s2), reg(s2)))
        consume() if r.random() < .7 else kill()
    elif k == 6:
        s2 = r.choice([8, 16, 32, 32, 64, 64])
        if r.random() < .6: E('%sxadd%s %s, %s' % (lock, SUF[s2], reg(s2), mem()))
        else: E('xadd%s %s, %s' % (SUF[s2], reg(s2), reg(s2)))
        consume() if r.random() < .7 else kill()
    elif k == 7:
        s2 = r.choice([8, 16, 32, 64]); op = r.choice(['add', 'sub', 'and', 'or', 'xor', 'adc', 'sbb', 'inc', 'dec', 'neg', 'not'])
        if op in ('inc', 'dec', 'neg', 'not'): E('lock %s%s %s' % (op, SUF[s2], mem()))
        else: E('lock %s%s %s, %s' % (op, SUF[s2], r.choice([reg(s2), '$%d' % imm(s2)]), mem()))
        if op != 'not': consume() if r.random() < .7 else kill()
    elif k == 8: E('bswap%s %s' % (SUF[sz], reg(sz)))
    else:
        if r.random() < .5: E('movnti%s %s, %s' % (SUF[sz], reg(sz), mem()))
        else:
            src = reg(sz); E('or%s $%d, %s' % (SUF[sz], 1 << r.randint(0, 30), src)); E('rep bsf%s %s, %s' % (SUF[sz], src, reg(sz))); kill()
def kill(): E('addq %s, %%r12' % reg()); E('rolq $7, %r12') if r.random() < .3 else None
def one():
    k = r.randint(0, 16)
    sz = r.choice([8, 16, 32, 64])
    if k >= 14:
        bitops()
        if r.random() < .15: E('movl $%d, %%r15d' % r.randint(0, 7))
        return
    if k <= 3:   # ALU all sizes, all forms
        op = r.choice(['add', 'sub', 'and', 'or', 'xor', 'cmp', 'test'])
        f = r.randint(0, 3)
        if f == 0: E('%s%s %s, %s' % (op, SUF[sz], reg(sz), reg(sz)))
        elif f == 1: E('%s%s %s, %s' % (op, SUF[sz], reg(sz), mem()))
        elif f == 2 and op != 'test': E('%s%s %s, %s' % (op, SUF[sz], mem(), reg(sz)))
        else: E('%s%s $%d, %s' % (op, SUF[sz], imm(sz), r.choice([reg(sz), mem()])))
        consume() if r.random() < .7 else kill()
    elif k == 4:
        E('%s%s %s' % (r.choice(['inc', 'dec', 'neg']), SUF[sz], r.choice([reg(sz), mem()])))
        consume() if r.random() < .7 else kill()
    elif k == 5:  # shifts/rotates by imm and CL, flags dead after
        sz = r.choice([32, 64])
        op = r.choice(['shl', 'shr', 'sar', 'rol', 'ror'])
        if r.random() < .5: E('%s%s $%d, %s' % (op, SUF[sz], r.randint(0, 70), r.choice([reg(sz), mem()])))
        else: E('%s%s %%cl, %s' % (op, SUF[sz], r.choice([reg(sz), mem()])))
        kill()
    elif k == 6:  # mul / imul one operand, flags dead
        sz = r.choice([32, 64])
        E('%s%s %s' % (r.choice(['mul', 'imul']), SUF[sz], r.choice([reg(sz), mem()])))
        kill()
    elif k == 7:  # div / idiv, safe operands
        sz = r.choice([32, 64]); d = r.choice(['rbx', 'rsi', 'r9', 'r13'])
        E('orq $1, %%%s' % d)
        if r.random() < .5:
            E('xorl %edx, %edx'); E('div%s %%%s' % (SUF[sz], sub(d, sz)))
        else:
            E('btrq $63, %rax') if sz == 64 else E('btrl $31, %eax')   # no INT_MIN / -1
            E('cqto' if sz == 64 else 'cltd'); E('idiv%s %%%s' % (SUF[sz], sub(d, sz)))
        kill()
    elif k == 8:
        sz = r.choice([32, 64]); f = r.randint(0, 2)
        if f == 0: E('imul%s %s, %s' % (SUF[sz], r.choice([reg(sz), mem()]), reg(sz)))
        else: E('imul%s $%d, %s, %s' % (SUF[sz], r.choice([imm(8), imm(32)]), r.choice([reg(sz), mem()]), reg(sz)))
        kill()
    elif k == 9:  # 8/16-bit moves, movzx/movsx
        f = r.randint(0, 5); s8 = r.choice([8, 16])
        if f == 0: E('mov%s %s, %s' % (SUF[s8], reg(s8), mem()))
        elif f == 1: E('mov%s %s, %s' % (SUF[s8], mem(), reg(s8)))
        elif f == 2: E('mov%s $%d, %s' % (SUF[s8], imm(s8), r.choice([reg(s8), mem()])))
        elif f == 3: E('movz%sl %s, %s' % (SUF[s8], r.choice([reg(s8), mem()]), reg(32)))
        elif f == 4: E('movs%sq %s, %s' % (SUF[s8], r.choice([reg(s8), mem()]), reg(64)))
        else: E('mov%s %s, %s' % (SUF[s8], reg(s8), reg(s8)))
    elif k == 10:
        E(r.choice(['cltq', 'cqto', 'cltd', 'cwtl']))
    elif k == 11:
        sz = r.choice([32, 64]); E('mov%s %s, %s' % (SUF[sz], r.choice([reg(sz), mem()]), reg(sz)))
    elif k == 12:
        E('leaq %d(%%%s,%%%s,%d), %s' % (r.randint(-999, 999), r.choice(R64), r.choice(R64), r.choice([1, 2, 4, 8]), reg()))
    else:
        sz = r.choice([32, 64]); E('mov%s %s, %s' % (SUF[sz], reg(sz), mem()))
    # keep the index register small and the frame pointer intact
    if r.random() < .15: E('movl $%d, %%r15d' % r.randint(0, 7))
print('    .globl _start\n    .data\n    .align 16\nscratch: .fill 2048,1,0x5a\nframe: .fill 2048,1,0xa5\nout: .quad 0\n    .text\n_start:')
print('    leaq frame(%rip), %rbp\n    xorl %r12d, %r12d')
for i, g in enumerate(R64): print('    movabsq $%d, %%%s' % (r.getrandbits(64), g))
print('    movl $3, %r15d')
for i in range(N):
    one()
    if i % 37 == 36:
        for g in R64: E('addq %%%s, %%r12' % g); E('rolq $5, %r12')
print('\n'.join(out))
for g in R64: print('    addq %%%s, %%r12\n    rolq $5, %%r12' % g)
print('    leaq scratch(%rip), %rsi\n    movl $512, %ecx\n1:  addq (%rsi), %r12\n    rolq $3, %r12\n    addq $8, %rsi\n    decl %ecx\n    jnz 1b')
print('    movq %r12, out(%rip)\n    movl $1, %eax\n    movl $1, %edi\n    leaq out(%rip), %rsi\n    movl $8, %edx\n    syscall\n    movl $60, %eax\n    xorl %edi, %edi\n    syscall')
