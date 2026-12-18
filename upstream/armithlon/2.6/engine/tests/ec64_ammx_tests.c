/* The Apollo 68080's AMMX in the 68100EC64's 32-bit mode (c.ac68080, QRXOS3: Vampire programs).
 * The examples of the 68080 Programmer's Reference Manual (AC68080PRM, the AMMX pages), encoded by
 * hand from its tables, run by the reference interpreter: LOAD (registers, memory, #imm.W), STORE,
 * STOREM/STOREILM/STOREC, PADD/PSUB (and saturated), PMUL88/H/L, PMULA, PAVGB, PCMPccB/W, BSEL,
 * C2P, MINTERM, TRANSHI/LO, BFLY, PACK3216, UNPACK1632, PACKUSWB, LSLQ/LSRQ, VPERM, (Bn) addressing;
 * MOVE16; that the 32-bit integer instructions keep the upper halves of D0-D7; and that without the flag
 * line $FE00 stays unimplemented. */
#include "qrx68100ec64.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define W(...) (const uint16_t[]){ __VA_ARGS__ }, sizeof((const uint16_t[]){ __VA_ARGS__ }) / 2
#define RAM_SIZE (UINT64_C(16) << 20)
#define CODE UINT64_C(0x10000)
#define DATA UINT64_C(0x20000)
static uint8_t *ram;
static qec64_cpu c;
static unsigned failures, checks;
#define CHECK(x, ...) do { checks++; if (!(x)) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); failures++; } } while (0)
static void put16(uint64_t a, uint16_t v) { ram[a] = (uint8_t)(v >> 8); ram[a + 1] = (uint8_t)v; }
static uint64_t get64(uint64_t a) { uint64_t v = 0; for (int i = 0; i < 8; i++) v = v << 8 | ram[a + i]; return v; }
static void put64(uint64_t a, uint64_t v) { for (int i = 7; i >= 0; i--) { ram[a + i] = (uint8_t)v; v >>= 8; } }
static enum qec64_status run(const uint16_t *w, size_t n)
{
    for (size_t i = 0; i < n; i++) put16(CODE + i * 2, w[i]);
    put16(CODE + n * 2, 0x4AFC);
    c.pc = CODE;
    return qec64_run(&c, 100000);
}
static void fresh(int ammx)
{
    qec64_init(&c, ram, RAM_SIZE, 0);
    c.m64 = false;
    c.ac68080 = ammx;
    c.a[7] = UINT64_C(0x30000);
    c.a[0] = DATA;
    c.a[2] = DATA + 0x100;
}
/* vector register n: 0-7 D0-D7, 8-31 E0-E23 */
static uint64_t V(unsigned n) { return n < 8 ? (uint64_t)c.dhi[n] << 32 | (uint32_t)c.d[n] : c.e[n - 8]; }
static void SETV(unsigned n, uint64_t v) { if (n < 8) { c.d[n] = (uint32_t)v; c.dhi[n] = (uint32_t)(v >> 32); } else c.e[n - 8] = v; }
#define D(n) (n)
#define E(n) ((n) + 8)
/* <vea> = register a, b, d, opcode */
#define OPR(a, b, d, id) (uint16_t)(0xFE00 | ((a) >> 4) << 8 | ((b) >> 4) << 7 | ((d) >> 4) << 6 | (((a) >> 3) & 1) << 3 | ((a) & 7)), \
                         (uint16_t)(((b) & 15) << 12 | ((d) & 15) << 8 | (id))
/* <vea> = mode/reg (A bit given), b, d, opcode */
#define OPM(A, mode, reg, b, d, id) (uint16_t)(0xFE00 | (A) << 8 | ((b) >> 4) << 7 | ((d) >> 4) << 6 | (mode) << 3 | (reg)), \
                                   (uint16_t)(((b) & 15) << 12 | ((d) & 15) << 8 | (id))
#define VCHECK(n, want, what) CHECK(V(n) == (uint64_t)(want), "%s: %016" PRIx64 " want %016" PRIx64, what, V(n), (uint64_t)(want))

int main(void)
{
    ram = calloc(1, RAM_SIZE);
    if (!ram) return 2;

    fresh(0);
    CHECK(run(W(OPR(D(0), 0, D(1), 0x01))) != QEC64_STOPPED && c.fault_pc == CODE, "without the flag line $FE00 is unimplemented");

    /* LOAD */
    fresh(1);
    run(W(OPM(1, 7, 4, 0, D(1), 0x01), 0x1234));                        /* load.w #$1234,d1 */
    VCHECK(D(1), 0x1234123412341234, "load.w #imm");
    put64(DATA, 0x0123456789ABCDEF);
    run(W(OPM(0, 3, 0, 0, E(5), 0x01)));                                 /* load (a0)+,e5 */
    VCHECK(E(5), 0x0123456789ABCDEF, "load (a0)+");
    CHECK(c.a[0] == DATA + 8, "load (a0)+ steps 8");
    run(W(OPM(0, 7, 4, 0, E(20), 0x01), 0x1122, 0x3344, 0x5566, 0x7788)); /* load #imm.q,e20 */
    VCHECK(E(20), 0x1122334455667788, "load #imm.q to e20");
    run(W(OPR(E(20), 0, E(23), 0x01)));
    VCHECK(E(23), 0x1122334455667788, "load e20,e23");
    /* the upper half of a D register survives the 32-bit integer instructions */
    run(W(OPR(E(20), 0, D(3), 0x01), 0x7605));                          /* load e20,d3; moveq #5,d3 */
    CHECK(c.d[3] == 5 && c.dhi[3] == 0x11223344, "moveq keeps the upper half: %08x %08x", c.dhi[3], (unsigned)c.d[3]);

    /* STORE, STOREM, STOREILM, STOREC */
    fresh(1);
    SETV(D(0), 0x1122334455667788);
    run(W(OPM(0, 2, 2, D(0), 0, 0x04)));                                 /* store d0,(a2) */
    CHECK(get64(DATA + 0x100) == 0x1122334455667788, "store");
    put64(DATA + 0x100, 0);
    SETV(E(10), 0x1122334455667788); SETV(E(11), 0x7C);
    run(W(OPM(0, 2, 2, E(10), E(11), 0x05)));                            /* storem e10,e11,(a2) */
    CHECK(get64(DATA + 0x100) == 0x0022334455660000, "storem: %016" PRIx64, get64(DATA + 0x100));
    put64(DATA + 0x100, 0);
    SETV(D(1), 0x0101000101000001);
    run(W(OPM(0, 2, 2, D(0), D(1), 0x25)));                              /* storeilm d0,d1,(a2) */
    CHECK(get64(DATA + 0x100) == 0x0000330000667700, "storeilm: %016" PRIx64, get64(DATA + 0x100));
    put64(DATA + 0x100, 0);
    SETV(D(1), 3);
    run(W(OPM(0, 2, 2, D(0), D(1), 0x24)));                              /* storec d0,d1,(a2) */
    CHECK(get64(DATA + 0x100) == 0x1122330000000000, "storec: %016" PRIx64, get64(DATA + 0x100));

    /* PADD / PSUB */
    fresh(1);
    SETV(D(0), 0x0123456789ABCDEF); SETV(D(1), 0xFC12FF02FF050012);
    run(W(OPR(D(0), D(1), D(2), 0x10))); VCHECK(D(2), 0xFD35446988B0CD01, "paddb");
    run(W(OPR(D(0), D(1), D(2), 0x14))); VCHECK(D(2), 0xFD35FF69FFB0CDFF, "paddusb");
    run(W(OPR(D(0), D(1), D(2), 0x15))); VCHECK(D(2), 0xFD35FFFFFFFFCE01, "paddusw");
    SETV(D(0), 0x0123456789AB0412); SETV(D(1), 0x04120102FF050123);
    run(W(OPR(D(0), D(1), D(2), 0x12))); VCHECK(D(2), 0x03EFBC9B765AFD11, "psubb");
    run(W(OPR(D(0), D(1), D(2), 0x16))); VCHECK(D(2), 0x0300000076000011, "psubusb");
    run(W(OPR(D(0), D(1), D(2), 0x17))); VCHECK(D(2), 0x02EF0000755A0000, "psubusw");

    /* PMUL */
    SETV(D(0), 0x000200200200FFFF); SETV(D(1), 0x1234123412341234);
    run(W(OPR(D(0), D(1), D(2), 0x1a))); VCHECK(D(2), 0x000000020024FFFF, "pmulh");
    run(W(OPR(D(0), D(1), D(2), 0x1b))); VCHECK(D(2), 0x246846806800EDCC, "pmull");
    run(W(OPR(D(0), D(1), D(2), 0x18))); VCHECK(D(2), 0x002402462468FFED, "pmul88");
    /* PMULA: sprite $40106 2dc over background $ff80b0 */
    SETV(D(0), 0x401062DC401062DC); SETV(D(1), 0x00FF80B000FF80B0);
    run(W(OPR(D(0), D(1), D(2), 0x19))); VCHECK(D(2), 0x004F82FF004F82FF, "pmula");
    /* PAVGB */
    SETV(D(0), 0x0123456740506070); SETV(D(1), 0x005365E8416282A3);
    run(W(OPR(D(0), D(1), D(2), 0x0c))); VCHECK(D(2), 0x013B55A84159718A, "pavgb");

    /* PCMPGTB and BSEL */
    SETV(D(0), 0x01050304FF0070FF); SETV(D(1), 0x050103FF04708002);
    run(W(OPR(D(0), D(1), D(2), 0x2e))); VCHECK(D(2), 0xFF000000FFFF00FF, "pcmpgtb");
    SETV(E(0), 0x5555555555555555);
    run(W(OPR(D(1), D(2), E(0), 0x29))); VCHECK(E(0), 0x0555555504705502, "bsel after pcmpgtb");
    SETV(D(0), 0x0123456789ABCDEF); SETV(D(1), 0x000FFFC000CFFFF0); SETV(D(2), 0x5555555555555555);
    run(W(OPR(D(0), D(1), D(2), 0x29))); VCHECK(D(2), 0x55534555559BCDE5, "bsel");
    SETV(D(0), 0x0001FFFF80000001); SETV(D(1), 0x0001000180000002);
    run(W(OPR(D(0), D(1), D(2), 0x21))); VCHECK(D(2), 0xFFFF0000FFFF0000, "pcmpeqw");
    run(W(OPR(D(0), D(1), D(2), 0x2d))); VCHECK(D(2), 0xFFFFFFFFFFFFFFFF, "pcmpgew");
    run(W(OPR(D(0), D(1), D(2), 0x23))); VCHECK(D(2), 0x000000000000FFFF, "pcmphiw");

    /* C2P */
    SETV(D(0), 0xFE00000000000007);
    run(W(OPR(D(0), 0, D(1), 0x28))); VCHECK(D(1), 0x8080808080818101, "c2p");

    /* MINTERM d0-d3,d6 with $E2 */
    SETV(D(0), 0x0123456789ABCDEF); SETV(D(1), 0x000FFFC000CFFFF0); SETV(D(2), 0x5555555555555555); SETV(D(3), 0xE2);
    run(W(0xFE00, 0x062A)); VCHECK(D(6), 0x55534555559BCDE5, "minterm");

    /* TRANSLO d0-d3,d6:d7 and TRANSHI */
    SETV(D(0), 0xAAAAAAAA00112233); SETV(D(1), 0xBBBBBBBB44556677); SETV(D(2), 0xCCCCCCCC8899AABB); SETV(D(3), 0xDDDDDDDDCCDDEEFF);
    run(W(0xFE00, 0x0603)); VCHECK(D(6), 0x001144558899CCDD, "translo d6"); VCHECK(D(7), 0x22336677AABBEEFF, "translo d7");
    run(W(0xFE00, 0x0802)); VCHECK(E(0), 0xAAAABBBBCCCCDDDD, "transhi e0");

    /* BFLYB (a0),e1,e6:e7 */
    fresh(1);
    put64(DATA, 0x0404040314040588); SETV(E(1), 0x00FF7F3374556677);
    run(W(OPM(0, 2, 0, E(1), 0, 0x1c) | ((E(6) / 2) & 7) << 9));
    VCHECK(E(6), 0x0403833688596BFF, "bflyb sum"); VCHECK(E(7), 0xFCFB7B30605161EF, "bflyb difference");

    /* PACK3216 d0,d1,e2; UNPACK1632 d0,d2:d3; PACKUSWB d0,d1,(a2) */
    SETV(D(0), 0x00FF00000000FF00); SETV(D(1), 0x00FF00FF000000FF);
    run(W(OPM(0, 1, 2, D(0), D(1), 0x07)));                             /* pack3216 d0,d1,e2 */
    VCHECK(E(2), 0xF80007E0F81F001F, "pack3216");
    SETV(D(0), 0xF80007E0F81F001F);
    run(W(OPR(D(0), 0, 0, 0x1E) | 1 << 9));                            /* unpack1632 d0,d2:d3 */
    VCHECK(D(2), 0x00FF00000000FF00, "unpack1632 d2"); VCHECK(D(3), 0x00FF00FF000000FF, "unpack1632 d3");
    SETV(D(0), 0xF80007E000FE0012); SETV(D(1), 0x0001000200034567);
    run(W(OPM(0, 2, 2, D(0), D(1), 0x06)));
    CHECK(get64(DATA + 0x100) == 0x00FFFE12010203FF, "packuswb: %016" PRIx64, get64(DATA + 0x100));

    /* LSLQ / LSRQ */
    SETV(D(0), 12); SETV(D(1), 0x0123456789ABCDEF);
    run(W(OPR(D(0), D(1), D(2), 0x38))); VCHECK(D(2), 0x3456789ABCDEF000, "lslq");
    run(W(OPR(D(0), D(1), D(2), 0x39))); VCHECK(D(2), 0x0000123456789ABC, "lsrq");

    /* VPERM #$3210AB78,d0,e1,e6 */
    SETV(D(0), 0x0011223344556677); SETV(E(1), 0x8899AABBCCDDEEFF);
    run(W(0xFE3F, (uint16_t)((E(1) & 15) << 12 | (E(6) & 15) << 8 | 0), 0x3210, 0xAB78));
    VCHECK(E(6), 0x33221100AABB7788, "vperm");

    /* PAND / POR / PEOR / PANDN, (Bn)+ addressing */
    fresh(1);
    c.b[3] = DATA;
    put64(DATA, 0xF0F0F0F0F0F0F0F0); put64(DATA + 8, 0xFF00FF00FF00FF00);
    SETV(D(1), 0x0FF00FF00FF00FF0);
    run(W(OPM(1, 3, 3, D(1), D(2), 0x08), OPM(1, 3, 3, D(1), D(3), 0x0b)));   /* pand (b3)+,d1,d2; pandn (b3)+,d1,d3 */
    VCHECK(D(2), 0x00F000F000F000F0, "pand (b3)+"); VCHECK(D(3), 0x00F000F000F000F0, "pandn (b3)+");
    CHECK(c.b[3] == DATA + 16, "(b3)+ steps 8 each");
    SETV(D(0), 0xFF00FF00FF00FF00);
    run(W(OPR(D(0), D(1), D(4), 0x09), OPR(D(0), D(1), D(5), 0x0a)));
    VCHECK(D(4), 0xFFF0FFF0FFF0FFF0, "por"); VCHECK(D(5), 0xF0F0F0F0F0F0F0F0, "peor");
    /* PMINUB / PMAXSW */
    SETV(D(0), 0x01FF7F8000010203); SETV(D(1), 0x0280007F01000304);
    run(W(OPR(D(0), D(1), D(2), 0x32))); VCHECK(D(2), 0x0180007F00000203, "pminub");
    run(W(OPR(D(0), D(1), D(2), 0x35))); VCHECK(D(2), 0x02807F8001000304, "pmaxsw");

    /* MOVE16 (A0)+,(A1)+ and MOVE16 (A0),abs.L: the 68040's line copy, 16-byte aligned */
    fresh(1);
    put64(DATA, 0x0011223344556677); put64(DATA + 8, 0x8899AABBCCDDEEFF);
    c.a[1] = DATA + 0x40;
    run(W(0xF620, 0x9000));
    CHECK(get64(DATA + 0x40) == 0x0011223344556677 && get64(DATA + 0x48) == 0x8899AABBCCDDEEFF &&
          c.a[0] == DATA + 16 && c.a[1] == DATA + 0x50, "move16 (a0)+,(a1)+");
    c.a[0] = DATA + 4;                                                   /* the low 4 bits do not count */
    run(W(0xF610, 0x0002, 0x0080));
    CHECK(get64(DATA + 0x80) == 0x0011223344556677 && c.a[0] == DATA + 4, "move16 (a0),abs.l");

    /* CPUSHA BC and CINVL IC,(A0) are no-ops with the 68080 */
    fresh(1);
    CHECK(run(W(0xF4F8, 0xF488, 0x7001)) == QEC64_STOPPED || c.d[0] == 1, "cpusha/cinvl");
    CHECK(c.d[0] == 1, "after cpusha: %u", (unsigned)c.d[0]);

    printf("%u checks, %u failures\n", checks, failures);
    free(ram);
    return failures != 0;
}
