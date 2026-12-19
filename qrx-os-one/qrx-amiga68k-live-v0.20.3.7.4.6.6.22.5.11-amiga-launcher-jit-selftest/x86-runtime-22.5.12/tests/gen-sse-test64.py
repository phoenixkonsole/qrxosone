#!/usr/bin/env python3
# gen-sse-test64.py SEED N: an x86-64 program of N random SSE moves, bitwise ops, integer SIMD ops, shifts
# and shuffles over xmm0-15 and a 2-page buffer (aligned, unaligned and page-crossing operands). It writes
# 8 bytes: a hash of the buffer, the registers and the values moved into general registers.
import random, sys
seed, n = int(sys.argv[1]), int(sys.argv[2])
R = random.Random(seed)
P2 = "movaps movdqa movapd pxor pand pandn por xorps andps andnps orps xorpd andpd orpd andnpd paddb paddw paddd paddq psubb psubw psubd psubq " \
     "pcmpeqb pcmpeqw pcmpeqd pcmpgtb pcmpgtw pcmpgtd pmullw pminub pmaxub pminsw pmaxsw paddusb paddusw psubusb psubusw " \
     "paddsb paddsw psubsb psubsw pavgb pavgw punpcklbw punpcklwd punpckldq punpcklqdq punpckhbw punpckhwd punpckhdq punpckhqdq " \
     "pmuludq packsswb packuswb packssdw pshufb".split()
x = lambda: "xmm%d" % R.randrange(16)
def al():   # an aligned 16-byte operand
    k = R.randrange(4)
    if k == 0: return "xmmword ptr [rbx + %d]" % (16 * R.randrange(500))
    if k == 1: return "xmmword ptr [rbx + rsi*8 + %d]" % (16 * R.randrange(400))
    if k == 2: return "xmmword ptr [rip + buf + %d]" % (16 * R.randrange(500))
    return "xmmword ptr [r12 + rdi + %d]" % (16 * R.randrange(100))
def un(sz): # any address, some crossing the page
    o = R.choice([R.randrange(8000), 4096 - R.randrange(1, 16), R.randrange(8000)])
    return "%s ptr [rbx + %d]" % (sz, o)
out = []
E = out.append
for i in range(n):
    k = R.randrange(100)
    if k < 38: E("%s %s, %s" % (R.choice(P2), x(), x() if R.randrange(3) else al()))
    elif k < 44: E("pshufd %s, %s, %d" % (x(), x() if R.randrange(2) else al(), R.randrange(256)))
    elif k < 48: E("shufps %s, %s, %d" % (x(), x() if R.randrange(2) else al(), R.randrange(256)))
    elif k < 52: E("palignr %s, %s, %d" % (x(), x() if R.randrange(2) else al(), R.choice([0, 1, 5, 8, 15, 16, 17, 23, 31, 32, 40, R.randrange(34)])))
    elif k < 60: E("%s %s, %d" % (R.choice("psrlw psrld psrlq psraw psrad psllw pslld psllq".split()), x(), R.choice([0, 1, 3, 7, 8, 15, 16, 17, 31, 32, 33, 63, 64, 70, R.randrange(66)])))
    elif k < 63: E("%s %s, %d" % (R.choice(["psrldq", "pslldq"]), x(), R.choice([0, 1, 4, 8, 15, 16, 20, R.randrange(18)])))
    elif k < 68: E("%s %s, %s" % (R.choice(["movdqu", "movups", "movupd"]), x(), un("xmmword")))
    elif k < 73: E("%s %s, %s" % (R.choice(["movdqu", "movups", "movupd"]), un("xmmword"), x()))
    elif k < 76: E("%s %s, %s" % (R.choice(["movaps", "movdqa", "movntps", "movntdq", "movapd"]), al(), x()))
    elif k < 79:
        m = R.choice(["movss", "movsd"]); j = R.randrange(3)
        E("%s %s, %s" % (m, x(), x()) if j == 0 else "%s %s, %s" % (m, x(), un("dword" if m == "movss" else "qword")) if j == 1 else
          "%s %s, %s" % (m, un("dword" if m == "movss" else "qword"), x()))
    elif k < 82:
        j = R.randrange(3)
        E("movq %s, %s" % (x(), x()) if j == 0 else "movq %s, %s" % (x(), un("qword")) if j == 1 else "movq %s, %s" % (un("qword"), x()))
    elif k < 85:
        j = R.randrange(4)
        E("movd %s, eax" % x() if j == 0 else "movq %s, rax" % x() if j == 1 else "movd %s, %s" % (x(), un("dword")) if j == 2 else "movd %s, %s" % (un("dword"), x()))
        if j < 2: E("imul rax, rax, 0x2545F491"); E("add rax, r14")
    elif k < 89:
        j = R.randrange(4)
        E(["movd eax, %s", "movq rax, %s", "pmovmskb eax, %s", "movd r9d, %s"][j] % x())
        if j == 3: E("mov rax, r9")
        E("add r14, rax"); E("rol r14, 7")
    elif k < 93:
        j = R.randrange(4); m = R.choice(["movlps", "movhps", "movlpd", "movhpd"])
        E("%s %s, %s" % (m, x(), un("qword")) if j < 2 else "%s %s, %s" % (m, un("qword"), x()))
    elif k < 95: E("%s %s, %s" % (R.choice(["movhlps", "movlhps"]), x(), x()))
    elif k < 97: E("pxor %s, %s" % ((x(),) * 2) if R.randrange(2) else "xorps %s, %s" % ((x(),) * 2))
    else:
        E("cmp r14, rax"); E("jb 1f"); E("xor r14, 0x55"); E("1:")
print(""".intel_syntax noprefix
.bss
.balign 4096
buf: .space 8192
xs:  .space 256
res: .space 8
.text
.globl _start
_start:
    lea rbx, [rip + buf]
    lea r12, [rbx + 4096]
    mov rax, %d
    xor ecx, ecx
    mov r8, 6364136223846793005
    mov r9, 1442695040888963407
0:  imul rax, r8
    add rax, r9
    mov rdx, rax
    shr rdx, 29
    xor rdx, rax
    mov [rbx + rcx*8], rdx
    inc ecx
    cmp ecx, 1024
    jb 0b
""" % (seed * 2654435761 + 12345))
for i in range(16): print("    movdqu xmm%d, [rbx + %d]" % (i, 100 + 37 * i))
print("    mov r14, rax\n    mov r13d, 3\n    mov esi, 6\n    mov edi, 32\n2:")
for l in out: print("    " + l if not l.endswith(":") else l)
print("    dec r13d\n    jnz 2b")
for i in range(16): print("    movdqu [rip + xs + %d], xmm%d" % (16 * i, i))
print("""    mov rax, r14
    lea rsi, [rip + buf]
    mov ecx, 1056
    mov rdx, 0x100000001b3
3:  xor rax, [rsi]
    imul rax, rdx
    rol rax, 13
    add rsi, 8
    dec ecx
    jnz 3b
    mov [rip + res], rax
    mov eax, 1
    mov edi, 1
    lea rsi, [rip + res]
    mov edx, 8
    syscall
    mov eax, 60
    xor edi, edi
    syscall""")
