/*
 * qrxarmcore host test: loads an ARM ELF image (guest.c + rt.c + asmtest.S linked at 0x10000), calls
 * its functions through arm_run and compares the results with the same guest.c compiled for the host.
 *
 *   test_armcore image.elf
 */
#include "../../qrxarmcore.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "guest.c"          /* the host reference */

#define STOP      0xFFFF0000u
#define STACK_LO  0x07F00000u
#define STACK_TOP 0x08000000u

static armcpu cpu;
static uint8_t *img;
static long imglen;
static int failures, checks;

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

static int load_elf(const char *path)
{
    FILE *f = fopen(path, "rb");
    uint32_t phoff, i, phnum, phentsize;
    if (!f) { perror(path); return 0; }
    fseek(f, 0, SEEK_END);
    imglen = ftell(f);
    fseek(f, 0, SEEK_SET);
    img = (uint8_t *)malloc((size_t)imglen);
    if (!img || fread(img, 1, (size_t)imglen, f) != (size_t)imglen) { fclose(f); return 0; }
    fclose(f);
    if (imglen < 52 || memcmp(img, "\177ELF\1\1", 6) || le16(img + 18) != 40) { fprintf(stderr, "%s: not an ARM ELF32 LE\n", path); return 0; }
    phoff = le32(img + 28); phentsize = le16(img + 42); phnum = le16(img + 44);
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = img + phoff + i * phentsize;
        uint32_t off = le32(ph + 4), va = le32(ph + 8), fsz = le32(ph + 16), msz = le32(ph + 20);
        if (le32(ph) != 1 || !msz) continue;                       /* PT_LOAD */
        if (!arm_map(&cpu, va, msz) || !arm_write_mem(&cpu, va, img + off, fsz)) return 0;
    }
    return 1;
}

static uint32_t sym(const char *name)
{
    uint32_t shoff = le32(img + 32), shentsize = le16(img + 46), shnum = le16(img + 48), i, k;
    for (i = 0; i < shnum; i++) {
        const uint8_t *sh = img + shoff + i * shentsize, *strsh;
        uint32_t off, size, stroff;
        if (le32(sh + 4) != 2) continue;                           /* SHT_SYMTAB */
        off = le32(sh + 16); size = le32(sh + 20);
        strsh = img + shoff + le32(sh + 24) * shentsize;
        stroff = le32(strsh + 16);
        for (k = 0; k < size; k += 16)
            if (!strcmp((const char *)img + stroff + le32(img + off + k), name)) return le32(img + off + k + 4);
    }
    fprintf(stderr, "symbol %s not found\n", name);
    exit(2);
}

static int svc_hook(armcpu *c, uint32_t imm)
{
    if (imm != 0x42) return 0;
    c->r[0] = c->r[0] * 3 + 1;
    return 1;
}

/* call a guest function; the caller has set r0-r3 / s / d arguments in cpu */
static int gcall_rc(const char *fn)
{
    cpu.r[13] = STACK_TOP;
    cpu.r[14] = STOP;
    cpu.r[15] = sym(fn);
    cpu.q = 0;
    cpu.fpscr = 0;
    return arm_run(&cpu, STOP);
}

static int gcall(const char *fn)
{
    int rc = gcall_rc(fn);
    if (rc != ARM_OK) {
        char buf[256];
        arm_describe_fault(&cpu, buf, sizeof buf);
        printf("FAIL %s: %s\n", fn, buf);
        failures++;
        return 0;
    }
    return 1;
}

static void args(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { cpu.r[0] = a; cpu.r[1] = b; cpu.r[2] = c; cpu.r[3] = d; }
static void setd(unsigned i, double v) { memcpy(&cpu.d[i], &v, 8); }
static void sets(unsigned i, float v)
{
    uint32_t b;
    memcpy(&b, &v, 4);
    if (i & 1) cpu.d[i >> 1] = (cpu.d[i >> 1] & 0xFFFFFFFFull) | (uint64_t)b << 32;
    else cpu.d[i >> 1] = (cpu.d[i >> 1] & ~0xFFFFFFFFull) | b;
}
static double getd0(void) { double v; memcpy(&v, &cpu.d[0], 8); return v; }
static float gets0(void) { uint32_t b = (uint32_t)cpu.d[0]; float v; memcpy(&v, &b, 4); return v; }
static uint64_t r01(void) { return (uint64_t)cpu.r[1] << 32 | cpu.r[0]; }

static void eq32(const char *what, unsigned long long arg, uint32_t got, uint32_t exp)
{
    checks++;
    if (got != exp) { printf("FAIL %s(0x%llx): got 0x%08x, expected 0x%08x\n", what, arg, got, exp); failures++; }
}
static void eq64(const char *what, unsigned long long arg, uint64_t got, uint64_t exp)
{
    checks++;
    if (got != exp) { printf("FAIL %s(0x%llx): got 0x%016llx, expected 0x%016llx\n", what, arg, (unsigned long long)got, (unsigned long long)exp); failures++; }
}
static void eqd(const char *what, double arg, double got, double exp)
{
    checks++;
    if (memcmp(&got, &exp, 8) && !(isnan(got) && isnan(exp))) { printf("FAIL %s(%.17g): got %.17g, expected %.17g\n", what, arg, got, exp); failures++; }
}
static void eqf(const char *what, double arg, float got, float exp)
{
    checks++;
    if (memcmp(&got, &exp, 4) && !(isnan(got) && isnan(exp))) { printf("FAIL %s(%.9g): got %.9g, expected %.9g\n", what, arg, got, exp); failures++; }
}

static const uint32_t U[] = { 0, 1, 2, 3, 7, 31, 32, 0x7F, 0x80, 0xFF, 0x1234, 0x7FFF, 0x8000, 0xFFFF, 0x12345678, 0x7FFFFFFF,
                              0x80000000u, 0x80000001u, 0xDEADBEEFu, 0xFFFFFFFEu, 0xFFFFFFFFu, 0x00FF00FFu, 0xA5A5A5A5u, 0x0F0F1234u };
#define NU (sizeof U / sizeof U[0])
static const double DV[] = { 0.0, -0.0, 1.0, -1.0, 0.5, 2.5, 3.5, -2.5, 1e10, -1e-10, 123456.789, -98765.4321, 3.141592653589793,
                             1e300, 1e-300, 4.9e-324, 2147483647.0, -2147483648.0, 4294967295.0, 0.1, 7.0, -7.75 };
#define ND (sizeof DV / sizeof DV[0])

int main(int argc, char **argv)
{
    unsigned i, j, k;
    arm_init(&cpu);
    cpu.svc_hook = svc_hook;
    if (argc < 2 || !load_elf(argv[1])) { fprintf(stderr, "usage: test_armcore image.elf\n"); return 2; }
    if (!arm_map(&cpu, STACK_LO, STACK_TOP - STACK_LO)) return 2;

    /* the hand-written self checks */
    cpu.tpidruro = 0x12345678;
    args(0, 0, 0, 0);
    if (gcall("asm_selftest")) eq32("asm_selftest (check number)", 0, cpu.r[0], 0);

    /* integers */
    for (i = 0; i < NU; i++)
        for (j = 0; j < NU; j += 3) {
            uint32_t a = U[i], b = U[j], c = U[(i * 7 + j) % NU];
            uint64_t A = (uint64_t)a << 32 | c, B = (uint64_t)U[(j + 5) % NU] << 32 | b;
            args(a, b, c, 0); if (gcall("t_arith")) eq32("t_arith", a, cpu.r[0], t_arith(a, b, c));
            args((uint32_t)A, (uint32_t)(A >> 32), (uint32_t)B, (uint32_t)(B >> 32));
            if (gcall("t_add64")) eq64("t_add64", A, r01(), t_add64(A, B));
            args((uint32_t)A, (uint32_t)(A >> 32), b, 0); if (gcall("t_shift64")) eq64("t_shift64", A, r01(), t_shift64(A, b));
            args(a, b, c, U[(i + j) % NU]); if (gcall("t_mul64")) eq64("t_mul64", a, r01(), t_mul64(a, b, c, U[(i + j) % NU]));
            if (b && !(a == 0x80000000u && b == 0xFFFFFFFFu)) {
                args(a, b, 0, 0); if (gcall("t_sdiv")) eq32("t_sdiv", a, cpu.r[0], (uint32_t)t_sdiv((int32_t)a, (int32_t)b));
                args(a, b, 0, 0); if (gcall("t_udiv")) eq32("t_udiv", a, cpu.r[0], t_udiv(a, b));
            }
            if (B) {
                args((uint32_t)A, (uint32_t)(A >> 32), (uint32_t)B, (uint32_t)(B >> 32));
                if (gcall("t_div64")) eq64("t_div64", A, r01(), t_div64(A, B));
                if (!(A == 0x8000000000000000ull && B == ~0ull)) {
                    args((uint32_t)A, (uint32_t)(A >> 32), (uint32_t)B, (uint32_t)(B >> 32));
                    if (gcall("t_sdiv64")) eq64("t_sdiv64", A, r01(), (uint64_t)t_sdiv64((int64_t)A, (int64_t)B));
                }
            }
            args(a, b, 0, 0); if (gcall("t_bitfield")) eq32("t_bitfield", a, cpu.r[0], t_bitfield(a, b));
            args(a, b, c, 0); if (gcall("t_media1")) eq32("t_media1", a, cpu.r[0], t_media1(a, b));
            args(a, b, c, 0); if (gcall("t_media2")) eq32("t_media2", a, cpu.r[0], t_media2(a, b, c));
            args(a, b, c, 0); if (gcall("t_media3")) eq32("t_media3", a, cpu.r[0], t_media3(a, b));
        }
    for (i = 0; i < 12; i++) {
        args(i, 0, 0, 0); if (gcall("t_bytes")) eq32("t_bytes", i, cpu.r[0], (uint32_t)t_bytes(i));
        args(i * 0x9E3779B9u, 0, 0, 0); if (gcall("t_struct")) eq32("t_struct", i, cpu.r[0], t_struct(i * 0x9E3779B9u));
        args(i, 0, 0, 0); if (gcall("t_fib")) eq32("t_fib", i, cpu.r[0], t_fib(i));
        args(i * 0x51ED27u, 0, 0, 0); if (gcall("t_varargs")) eq32("t_varargs", i, cpu.r[0], t_varargs((int32_t)(i * 0x51ED27u)));
        args(i * 12345u + 7, 0, 0, 0); if (gcall("t_strings")) eq32("t_strings", i, cpu.r[0], t_strings(i * 12345u + 7));
        args(i * 3, 0, 0, 0); if (gcall("t_atomic")) eq32("t_atomic", i, cpu.r[0], t_atomic(i * 3));
        args(i * 1000003u, 0, 0, 0); if (gcall("t_svc")) eq32("t_svc", i, cpu.r[0], t_svc(i * 1000003u));
    }
    args(20, 0, 0, 0); if (gcall("t_fib")) eq32("t_fib", 20, cpu.r[0], t_fib(20));
    args(2, 3, 0, 0); if (gcall("t_ack")) eq32("t_ack", 2, cpu.r[0], t_ack(2, 3));
    for (i = 0; i < 20; i++) { args(i - 3, 0, 0, 0); if (gcall("t_switch")) eq32("t_switch", i - 3, cpu.r[0], (uint32_t)t_switch((int32_t)i - 3)); }
    for (i = 0; i < 14; i++) { args(i, i * 0x9E3779B9u, 0, 0); if (gcall("t_switch2")) eq32("t_switch2", i, cpu.r[0], t_switch2(i, i * 0x9E3779B9u)); }
    args(18, 0, 0, 0); if (gcall("t_switch_sum")) eq32("t_switch_sum", 18, cpu.r[0], (uint32_t)t_switch_sum(18));

    /* floating point */
    for (i = 0; i < ND; i++) {
        double a = DV[i];
        for (j = 0; j < ND; j++) {
            double b = DV[j];
            setd(0, a); setd(1, b); if (gcall("t_dops")) eqd("t_dops", a, getd0(), t_dops(a, b));
            setd(0, a); setd(1, b); if (gcall("t_fcmp")) eq32("t_fcmp", i * 100 + j, cpu.r[0], t_fcmp(a, b));
            sets(0, (float)a); sets(1, (float)b); if (gcall("t_fops")) eqf("t_fops", a, gets0(), t_fops((float)a, (float)b));
            sets(0, (float)a); setd(1, b); args(j * 7 - 20, 0, 0, 0);
            if (gcall("t_fmix") && fabs(b * a) < 1e8) eqd("t_fmix", a, getd0(), t_fmix((float)a, b, (int32_t)(j * 7 - 20)));
        }
        setd(0, a); args(9, 0, 0, 0); if (gcall("t_poly")) eqd("t_poly", a, getd0(), t_poly(a, 9));
        setd(0, a); if (gcall("t_consts")) eqd("t_consts", a, getd0(), t_consts(a));
        setd(0, a); if (gcall("t_fregs")) eqd("t_fregs", a, getd0(), t_fregs(a));
        setd(0, a); if (gcall("t_d2f")) eqf("t_d2f", a, gets0(), t_d2f(a));
        sets(0, (float)a); if (gcall("t_f2d")) eqd("t_f2d", a, getd0(), t_f2d((float)a));
        if (a > -2147483648.0 && a < 2147483648.0) {
            setd(0, a); if (gcall("t_d2i")) eq32("t_d2i", (unsigned long long)(long long)a, cpu.r[0], (uint32_t)t_d2i(a));
            if ((float)a < 2147483648.0f) { sets(0, (float)a); if (gcall("t_f2i")) eq32("t_f2i", (unsigned long long)(long long)a, cpu.r[0], (uint32_t)t_f2i((float)a)); }
        }
        if (a >= 0 && a < 4294967296.0) {
            setd(0, a); if (gcall("t_d2u")) eq32("t_d2u", (unsigned long long)a, cpu.r[0], t_d2u(a));
            if ((float)a < 4294967296.0f) { sets(0, (float)a); if (gcall("t_f2u")) eq32("t_f2u", (unsigned long long)a, cpu.r[0], t_f2u((float)a)); }
        }
        if (fabs(a) < 1e6) {
            sets(0, (float)a); setd(1, a * 3.3); if (gcall("t_vfpasm")) eq32("t_vfpasm", (unsigned long long)(long long)a, cpu.r[0], t_vfpasm((float)a, a * 3.3));
        }
    }
    for (i = 0; i < NU; i++) {
        uint32_t a = U[i];
        args(a, 0, 0, 0); if (gcall("t_i2d")) eqd("t_i2d", a, getd0(), t_i2d((int32_t)a));
        args(a, 0, 0, 0); if (gcall("t_u2d")) eqd("t_u2d", a, getd0(), t_u2d(a));
        args(a, 0, 0, 0); if (gcall("t_i2f")) eqf("t_i2f", a, gets0(), t_i2f((int32_t)a));
        args(a, 0, 0, 0); if (gcall("t_u2f")) eqf("t_u2f", a, gets0(), t_u2f(a));
    }
    for (i = 0; i < 16; i++) { args(i, 0, 0, 0); if (gcall("t_farray")) eqd("t_farray", i, getd0(), t_farray((int32_t)i)); }

    /* fault reporting: Thumb, BKPT, undefined, memory, stop */
    {
        char buf[256];
        int rc;
        args(5, 0, 0, 0);
        rc = gcall_rc("t_thumb");
        arm_describe_fault(&cpu, buf, sizeof buf);
        checks++;
        if (rc != ARM_UNDEF || !cpu.fault_thumb || !strstr(buf, "Thumb state not supported")) { printf("FAIL t_thumb: rc %d: %s\n", rc, buf); failures++; }
        else printf("ok   t_thumb: %s\n", buf);
        rc = gcall_rc("t_bkpt");
        arm_describe_fault(&cpu, buf, sizeof buf);
        checks++;
        if (rc != ARM_BRK || cpu.brk_imm != 0x1234) { printf("FAIL t_bkpt: rc %d: %s\n", rc, buf); failures++; }
        else printf("ok   t_bkpt: %s\n", buf);
        /* hand-placed words at a scratch page */
        arm_map(&cpu, 0x00F00000u, 4096);
        {
            static const uint32_t prog[] = {
                0xE3A00001u,   /* mov r0, #1 */
                0xEC510B10u,   /* vmov r0, r1, d0 : fine */
                0xEE100F10u,   /* mrc p15, 0, r0, c0, c0, 0 (MIDR): not user-visible -> UNDEF */
            };
            uint8_t b[12];
            for (k = 0; k < 3; k++) { b[4 * k] = (uint8_t)prog[k]; b[4 * k + 1] = (uint8_t)(prog[k] >> 8); b[4 * k + 2] = (uint8_t)(prog[k] >> 16); b[4 * k + 3] = (uint8_t)(prog[k] >> 24); }
            arm_write_mem(&cpu, 0x00F00000u, b, 12);
            cpu.r[15] = 0x00F00000u;
            rc = arm_run(&cpu, STOP);
            arm_describe_fault(&cpu, buf, sizeof buf);
            checks++;
            if (rc != ARM_UNDEF || cpu.fault_insn != 0xEE100F10u || cpu.fault_pc != 0x00F00008u) { printf("FAIL undef: rc %d: %s\n", rc, buf); failures++; }
            else printf("ok   undef: %s\n", buf);
            b[0] = 0x00; b[1] = 0x00; b[2] = 0x90; b[3] = 0xE5;          /* ldr r0, [r0] */
            arm_write_mem(&cpu, 0x00F00000u, b, 4);
            cpu.r[0] = 0x00500000u; cpu.r[15] = 0x00F00000u;
            rc = arm_run(&cpu, STOP);
            arm_describe_fault(&cpu, buf, sizeof buf);
            checks++;
            if (rc != ARM_FAULT || cpu.fault_addr != 0x00500000u || cpu.fault_pc != 0x00F00000u) { printf("FAIL memfault: rc %d: %s\n", rc, buf); failures++; }
            else printf("ok   memfault: %s\n", buf);
        }
    }

    printf("%d checks, %d failure(s)\n", checks, failures);
    arm_free(&cpu);
    free(img);
    return failures != 0;
}
