#!/usr/bin/env python3
# gen-simd-test64.py SEED N: an x86-64 program of N random SSE moves, bitwise ops, integer SIMD ops, shifts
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
FP = len(sys.argv) > 3 and sys.argv[3] == "fp"      # SEED N fp: with SSE floating point
def ft(): return "[rip + ftab + %d]" % (16 * R.randrange(48))
def dt(): return "[rip + dtab + %d]" % (16 * R.randrange(32))
def fpop():
    k = R.randrange(100)
    if k < 12: E("%s %s, xmmword ptr %s" % (R.choice(["movaps", "movups"]), x(), R.choice([ft, dt])()))     # numbers into the registers
    elif k < 30:
        o = R.choice("add mul sub div min max sqrt".split()); t = R.choice(["ps", "pd"])
        E("%s%s %s, %s" % (o, t, x(), R.choice([x, x, al, lambda: "xmmword ptr " + (ft() if t == "ps" else dt())])()))
    elif k < 50:
        o = R.choice("add mul sub div min max sqrt".split()); t = R.choice(["ss", "sd"]); sz = "dword" if t == "ss" else "qword"
        E("%s%s %s, %s" % (o, t, x(), R.choice([x, x, lambda: un(sz), lambda: sz + " ptr " + (ft() if t == "ss" else dt())])()))
    elif k < 58:
        t = R.choice(["ps", "pd", "ss", "sd"]); sz = {"ps": "xmmword", "pd": "xmmword", "ss": "dword", "sd": "qword"}[t]
        E("cmp%s %s, %s, %d" % (t, x(), R.choice([x, lambda: sz + " ptr " + (ft() if t[0] == "p" and t == "ps" or t == "ss" else dt())])(), R.randrange(8)))
    elif k < 68:
        t = R.choice(["ss", "sd"]); sz = "dword" if t == "ss" else "qword"
        E("%scomi%s %s, %s" % (R.choice(["u", ""]), t, x(), R.choice([x, x, lambda: sz + " ptr " + (ft() if t == "ss" else dt())])()))
        j = R.randrange(4); cc = R.choice("a ae b be e ne p np".split())
        if j == 0: E("set%s al" % cc); E("add r14, rax"); E("rol r14, 3")
        elif j == 1: E("cmov%s r14, r15" % cc); E("add r15, 77")
        elif j == 2: E("j%s 1f" % cc); E("xor r14, 0x3333"); E("1:"); E("rol r14, 5")
        else: E("j%s 1f" % cc); E("add r15, 5"); E("1:"); E("set%s cl" % R.choice("a ae b be e ne p np".split())); E("add r14, rcx")
    elif k < 74:
        j = R.randrange(4); t = R.choice(["ss", "sd"])
        E("cvtsi2%s %s, %s" % (t, x(), ["eax", "rax", "dword ptr [rbx + %d]" % (8 * R.randrange(900)), "qword ptr [rbx + %d]" % (8 * R.randrange(900))][j]))
    elif k < 82:
        t = R.choice(["ss", "sd"]); sz = "dword" if t == "ss" else "qword"
        E("cvt%s%s2si %s, %s" % (R.choice(["t", "t", ""]), t, R.choice(["eax", "rax"]), R.choice([x, x, lambda: sz + " ptr " + (ft() if t == "ss" else dt())])()))
        E("add r14, rax"); E("rol r14, 9")
    elif k < 90:
        j = R.randrange(8)
        if j == 0: E("cvtss2sd %s, %s" % (x(), R.choice([x, lambda: "dword ptr " + ft()])()))
        elif j == 1: E("cvtsd2ss %s, %s" % (x(), R.choice([x, lambda: "qword ptr " + dt()])()))
        elif j == 2: E("cvtps2pd %s, %s" % (x(), R.choice([x, lambda: "qword ptr " + ft()])()))
        elif j == 3: E("cvtdq2ps %s, %s" % (x(), R.choice([x, al])()))
        elif j == 4: E("%s %s, %s" % (R.choice(["cvtps2dq", "cvttps2dq"]), x(), R.choice([x, lambda: "xmmword ptr " + ft()])()))
        elif j == 5: E("cvtdq2pd %s, %s" % (x(), R.choice([x, lambda: "qword ptr [rbx + %d]" % (8 * R.randrange(900))])()))
        elif j == 6: E("cvtpd2ps %s, %s" % (x(), R.choice([x, lambda: "xmmword ptr " + dt()])()))
        else: E("%s %s, %s" % (R.choice(["cvtpd2dq", "cvttpd2dq"]), x(), R.choice([x, lambda: "xmmword ptr " + dt()])()))
    elif k < 95:
        j = R.randrange(4)
        if j == 0: E("%s %s, %s" % (R.choice("unpcklps unpckhps unpcklpd unpckhpd".split()), x(), R.choice([x, al])()))
        elif j == 1: E("%s eax, %s" % (R.choice(["movmskps", "movmskpd"]), x())); E("add r14, rax"); E("rol r14, 11")
        elif j == 2: E("shufpd %s, %s, %d" % (x(), R.choice([x, al])(), R.randrange(4)))
        else: E("imul rax, rax, 0x2545F491"); E("add rax, r14")
    elif k < 96: E("ldmxcsr dword ptr [rip + mx + %d]" % (4 * R.choice([0, 0, 0, 0, 0, 0, 0, 1, 2, 3])))
    else: E("%s %s, xmmword ptr %s" % (R.choice(["movaps", "movups"]), x(), R.choice([ft, dt])()))
for i in range(n):
    k = R.randrange(100)
    if FP and R.randrange(100) < 60: fpop(); continue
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
FV = ["1.5", "-2.25", "0.0", "-0.0", "3.0", "0.1", "-7.0", "1e30", "-1e30", "1e-30", "123456.7", "-0.5", "2147483648.0", "-2147483649.0",
      "2147483520.0", "16777217.0", "0.5", "1.0", "2.5", "3.5", "-1.5", "9.2233720368547758e18", "-9.3e18", "4.0", "1e-40", "65536.0"]
FX = [0x7F800000, 0xFF800000, 0x7FC00000, 0xFFC00000, 0x7F800001, 0xFFA00000, 0x7FC12345, 0x00000001, 0x80000001, 0x007FFFFF, 0x00800000, 0x7F7FFFFF, 0x4EFFFFFF, 0x5F000000]
DX = [0x7FF0000000000000, 0xFFF0000000000000, 0x7FF8000000000000, 0xFFF8000000000000, 0x7FF0000000000001, 0xFFF4000000000000, 0x7FF8000012345678,
      1, 0x8000000000000001, 0x000FFFFFFFFFFFFF, 0x0010000000000000, 0x7FEFFFFFFFFFFFFF, 0x41DFFFFFFFC00000, 0x41E0000000000000, 0x43E0000000000000, 0x47EFFFFFE0000000, 0x36A0000000000000]
def fv(): return ".long 0x%08x" % R.choice(FX) if R.randrange(4) == 0 else ".float " + R.choice(FV + ["%r" % (R.uniform(-1000, 1000))])
def dv(): return ".quad 0x%016x" % R.choice(DX) if R.randrange(4) == 0 else ".double " + R.choice(FV + ["%r" % (R.uniform(-1000, 1000)), "%r" % (R.uniform(-3e9, 3e9))])
FTAB = "\n".join(fv() for i in range(48 * 4)); DTAB = "\n".join(dv() for i in range(32 * 2))
print(""".intel_syntax noprefix
.data
.balign 16
mx: .long 0x1f80, 0x3f80, 0x5f80, 0x7f80
.balign 16
ftab:
FTAB
dtab:
DTAB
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
""".replace("FTAB", FTAB).replace("DTAB", DTAB) % (seed * 2654435761 + 12345))
for i in range(16): print("    movdqu xmm%d, [rbx + %d]" % (i, 100 + 37 * i))
print("    mov r15, 0x1234567")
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
