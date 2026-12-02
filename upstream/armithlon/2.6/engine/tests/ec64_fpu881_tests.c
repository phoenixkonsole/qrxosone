/* The 68881/68882 of the 68100EC64's 32-bit mode (c.fpu68881, QRXOS3): AmigaOS 3.x programs in 68881
 * encoding run by the reference interpreter, their results against the host's doubles. Covers the
 * extended (.X) and packed (.P) formats, FMOVEM.X, FMOVECR, the transcendental operations, FMOD,
 * FSCALE, FGETEXP/FGETMAN, FSINCOS, FDBcc and FSAVE/FRESTORE; and that the 32-bit mode without the
 * flag still has no FPU. */
#include "qrx68100ec64.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define W(...) (const uint16_t[]){ __VA_ARGS__ }, sizeof((const uint16_t[]){ __VA_ARGS__ }) / 2
#define Q64(v) (uint16_t)((uint64_t)(v) >> 48), (uint16_t)((uint64_t)(v) >> 32), (uint16_t)((uint64_t)(v) >> 16), (uint16_t)(v)
#define RAM_SIZE (UINT64_C(16) << 20)
#define CODE UINT64_C(0x10000)
#define DATA UINT64_C(0x20000)
static uint8_t *ram;
static qec64_cpu c;
static unsigned failures, checks;
#define CHECK(x, ...) do { checks++; if (!(x)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); failures++; } } while (0)
#define NEAR(a, b) (fabs((a) - (b)) <= 1e-12 * (fabs(b) > 1 ? fabs(b) : 1))
static void put16(uint64_t a, uint16_t v) { ram[a] = (uint8_t)(v >> 8); ram[a + 1] = (uint8_t)v; }
static uint32_t get32(uint64_t a) { return (uint32_t)ram[a] << 24 | (uint32_t)ram[a + 1] << 16 | (uint32_t)ram[a + 2] << 8 | ram[a + 3]; }
static void put32(uint64_t a, uint32_t v) { put16(a, (uint16_t)(v >> 16)); put16(a + 2, (uint16_t)v); }
static uint64_t bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static enum qec64_status run(const uint16_t *w, size_t n)
{
    for (size_t i = 0; i < n; i++) put16(CODE + i * 2, w[i]);
    put16(CODE + n * 2, 0x4AFC);    /* ILLEGAL: the core stops */
    c.pc = CODE;
    return qec64_run(&c, 100000);
}
static void fresh(int fpu)
{
    qec64_init(&c, ram, RAM_SIZE, 0);
    c.m64 = false;
    c.fpu68881 = fpu;
    c.a[7] = UINT64_C(0x30000);
    c.a[0] = DATA;
}
#define FMOVE_D_IMM(n) 0xF23C, (uint16_t)(0x5400 | (n) << 7)          /* FMOVE.D #imm,FPn */
#define FOP_REG(src, dst, opm) 0xF200, (uint16_t)((src) << 10 | (dst) << 7 | (opm))
#define FPCC(x) ((c.fpsr >> 24) & 15)

int main(void)
{
    ram = calloc(1, RAM_SIZE);
    if (!ram) return 2;

    /* no flag: the 32-bit mode has no FPU (as before) */
    fresh(0);
    CHECK(run(W(FMOVE_D_IMM(0), Q64(bits(1.0)))) != QEC64_STOPPED && c.fault_pc == CODE, "32-bit mode without the flag runs no F-line");

    /* .X: 1.5 as extended is 3FFF 0000 C000000000000000 */
    fresh(1);
    run(W(FMOVE_D_IMM(0), Q64(bits(-1.5)), 0xF210, 0x6800));            /* FMOVE.X FP0,(A0) */
    CHECK(get32(DATA) == 0xBFFF0000u && get32(DATA + 4) == 0xC0000000u && get32(DATA + 8) == 0, ".X store: %08x %08x %08x",
          get32(DATA), get32(DATA + 4), get32(DATA + 8));
    put32(DATA, 0x40000000u); put32(DATA + 4, 0xC90FDAA2u); put32(DATA + 8, 0x2168C235u);   /* pi */
    run(W(0xF210, 0x4880));                                              /* FMOVE.X (A0),FP1 */
    CHECK(NEAR(c.fp[1], M_PI), ".X load pi: %.17g", c.fp[1]);
    run(W(0xF23C, 0x4900, 0x3FFF, 0x0000, 0x8000, 0x0000, 0x0000, 0x0000));   /* FMOVE.X #1.0,FP2 */
    CHECK(c.fp[2] == 1.0, ".X immediate: %g", c.fp[2]);

    /* .P: 1.25E+1 = 12.5 */
    put32(DATA, 0x00010001u); put32(DATA + 4, 0x25000000u); put32(DATA + 8, 0);
    run(W(0xF210, 0x4D80));                                              /* FMOVE.P (A0),FP3 */
    CHECK(c.fp[3] == 12.5, ".P load: %g", c.fp[3]);
    run(W(0xF210, 0x6D91));                                              /* FMOVE.P FP3,(A0){#17}: k = 17 */
    CHECK(get32(DATA) == 0x00010001u && get32(DATA + 4) == 0x25000000u, ".P store: %08x %08x", get32(DATA), get32(DATA + 4));

    /* FMOVEM.X FP2-FP3,-(A7) and back: 24 bytes, extended */
    fresh(1);
    run(W(FMOVE_D_IMM(2), Q64(bits(2.75)), FMOVE_D_IMM(3), Q64(bits(-0.125)),
          0xF227, 0xE00C,                                                /* FMOVEM.X FP2/FP3,-(A7) */
          FMOVE_D_IMM(2), Q64(bits(0.0)), FMOVE_D_IMM(3), Q64(bits(0.0)),
          0xF21F, 0xD030));                                              /* FMOVEM.X (A7)+,FP2/FP3 */
    CHECK(c.fp[2] == 2.75 && c.fp[3] == -0.125 && c.a[7] == 0x30000, "FMOVEM.X: %g %g sp %" PRIx64, c.fp[2], c.fp[3], c.a[7]);

    /* FMOVECR: pi, ln 2, 1e8 */
    fresh(1);
    run(W(0xF200, 0x5C00, 0xF200, 0x5CB0, 0xF200, 0x5D36));
    CHECK(c.fp[0] == M_PI && c.fp[1] == M_LN2 && c.fp[2] == 1e8, "FMOVECR: %g %g %g", c.fp[0], c.fp[1], c.fp[2]);

    /* transcendental */
    fresh(1);
    run(W(FMOVE_D_IMM(0), Q64(bits(0.5)),
          FOP_REG(0, 1, 0x0E), FOP_REG(0, 2, 0x1D), FOP_REG(0, 3, 0x0F), FOP_REG(0, 4, 0x10),
          FOP_REG(0, 5, 0x14), FOP_REG(0, 6, 0x0A), FOP_REG(0, 7, 0x16)));
    CHECK(NEAR(c.fp[1], sin(0.5)) && NEAR(c.fp[2], cos(0.5)) && NEAR(c.fp[3], tan(0.5)) && NEAR(c.fp[4], exp(0.5)) &&
          NEAR(c.fp[5], log(0.5)) && NEAR(c.fp[6], atan(0.5)) && NEAR(c.fp[7], -1.0),
          "sin cos tan etox logn atan log2: %g %g %g %g %g %g %g", c.fp[1], c.fp[2], c.fp[3], c.fp[4], c.fp[5], c.fp[6], c.fp[7]);
    fresh(1);
    run(W(FMOVE_D_IMM(0), Q64(bits(0.3)), FOP_REG(0, 1, 0x31),           /* FSINCOS FP0,FP1:FP1 (the sine wins) */
          FMOVE_D_IMM(2), Q64(bits(7.5)), FMOVE_D_IMM(3), Q64(bits(2.0)), FOP_REG(3, 2, 0x21),   /* FMOD: 1.5 */
          FMOVE_D_IMM(4), Q64(bits(3.0)), FOP_REG(3, 4, 0x26),           /* FSCALE: 3 * 2^2 = 12 */
          FMOVE_D_IMM(5), Q64(bits(12.0)), FOP_REG(5, 6, 0x1E), FOP_REG(5, 7, 0x1F)));   /* FGETEXP 3, FGETMAN 1.5 */
    CHECK(NEAR(c.fp[1], sin(0.3)), "FSINCOS sine: %g", c.fp[1]);
    CHECK(c.fp[2] == 1.5 && c.fp[4] == 12 && c.fp[6] == 3 && c.fp[7] == 1.5, "fmod fscale getexp getman: %g %g %g %g",
          c.fp[2], c.fp[4], c.fp[6], c.fp[7]);
    CHECK(((c.fpsr >> 16) & 0x7F) == 3, "FMOD quotient byte: %x", (c.fpsr >> 16) & 0xFF);

    /* FCMP and FBcc, FDBcc counts a loop */
    fresh(1); c.d[0] = 4;
    run(W(FMOVE_D_IMM(0), Q64(bits(0.0)), FMOVE_D_IMM(1), Q64(bits(1.0)),
          FOP_REG(1, 0, 0x22),                                           /* loop: FADD FP1,FP0 */
          0xF248, 0x0000, 0xFFF8));                                      /* FDBF D0,loop */
    CHECK(c.fp[0] == 5.0, "FDBF loop: %g", c.fp[0]);
    fresh(1);
    run(W(FMOVE_D_IMM(0), Q64(bits(2.0)), FMOVE_D_IMM(1), Q64(bits(3.0)), FOP_REG(1, 0, 0x38),   /* FCMP FP1,FP0 */
          0xF294, 0x0004,                                                /* FBLT +4 */
          0x7001,                                                        /* MOVEQ #1,D0 (skipped) */
          0x7202));                                                      /* MOVEQ #2,D1 */
    CHECK(c.d[0] == 0 && c.d[1] == 2, "FCMP/FBLT: d0 %" PRIx64 " d1 %" PRIx64, c.d[0], c.d[1]);

    /* FSAVE writes a null frame, FRESTORE of it resets */
    fresh(1);
    run(W(FMOVE_D_IMM(0), Q64(bits(1.0)), 0xF327, 0xF35F));              /* FSAVE -(A7); FRESTORE (A7)+ */
    CHECK(c.fp[0] != c.fp[0] && c.a[7] == 0x30000, "FSAVE/FRESTORE null frame: %g sp %" PRIx64, c.fp[0], c.a[7]);

    printf("%u checks, %u failed\n", checks, failures);
    free(ram);
    return failures != 0;
}
