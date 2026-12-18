/* QRXOS3's IEEE math library vectors as 68881 code (qrx_os3_math.c), run on the 68100EC64's 32-bit
 * mode with the 68881 and checked against the host's math: every routine of mathieeedoubbas,
 * -doubtrans, -singbas and -singtrans that QRXOS3 replaces. Built and run by test_os3.sh. */
#include "qrx_os3_math.h"
#include "qrx68100ec64.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAM (UINT64_C(1) << 20)
static uint8_t *ram;
static qec64_cpu c;
static unsigned fails, checks;

static void put16(uint32_t a, uint16_t v) { ram[a] = (uint8_t)(v >> 8); ram[a + 1] = (uint8_t)v; }
static uint64_t dbits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static double bitsd(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bitsf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

/* run one routine with D0-D3 set; returns D0 (and D1 in *d1) */
static uint32_t call(const struct mfast *f, int dbl, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3, uint32_t *r1, uint8_t *ccr)
{
    uint16_t w[64];
    unsigned n = qrx_os3_mf_emit(w, f, dbl), i;
    for (i = 0; i < n; i++) put16(0x1000 + 2 * i, w[i]);
    put16(0x3000, 0x4AFC);                         /* the return address: ILLEGAL stops the core */
    qec64_init(&c, ram, RAM, 0);
    c.m64 = false;
    c.fpu68881 = true;
    c.a[7] = 0x8000 - 4;
    ram[0x7FFC] = 0; ram[0x7FFD] = 0; ram[0x7FFE] = 0x30; ram[0x7FFF] = 0;
    c.d[0] = d0; c.d[1] = d1; c.d[2] = d2; c.d[3] = d3;
    c.fp[0] = 123.25;                              /* FP0 must survive */
    c.pc = 0x1000;
    qec64_run(&c, 100000);
    checks++;
    if (c.fault_pc != 0x3000 || c.fp[0] != 123.25 || c.a[7] != 0x8000) {
        printf("FAIL lvo %d (%s): pc %llx sp %llx fp0 %g\n", f->lvo, dbl ? "double" : "single",
               (unsigned long long)c.fault_pc, (unsigned long long)c.a[7], c.fp[0]);
        fails++;
    }
    if (r1) *r1 = (uint32_t)c.d[1];
    if (ccr) *ccr = c.ccr;
    return (uint32_t)c.d[0];
}
static const struct mfast *find(const struct mfast *t, unsigned n, int lvo)
{
    unsigned i;
    for (i = 0; i < n; i++) if (t[i].lvo == lvo) return &t[i];
    return NULL;
}
#define NEAR(a, b) (fabs((a) - (b)) <= 1e-9 * (fabs(b) > 1 ? fabs(b) : 1))
static void dcheck(const struct mfast *t, unsigned nt, int lvo, double a, double b, double want, const char *what)
{
    uint64_t A = dbits(a), B = dbits(b);
    uint32_t r1, r0 = call(find(t, nt, lvo), 1, (uint32_t)(A >> 32), (uint32_t)A, (uint32_t)(B >> 32), (uint32_t)B, &r1, NULL);
    double got = bitsd((uint64_t)r0 << 32 | r1);
    if (!NEAR(got, want)) { printf("FAIL %s: %.17g want %.17g\n", what, got, want); fails++; }
}
static void scheck(const struct mfast *t, unsigned nt, int lvo, float a, float b, float want, const char *what)
{
    float got = bitsf(call(find(t, nt, lvo), 0, fbits(a), fbits(b), 0, 0, NULL, NULL));
    if (fabsf(got - want) > 1e-5f * (fabsf(want) > 1 ? fabsf(want) : 1)) { printf("FAIL %s: %g want %g\n", what, got, want); fails++; }
}

int main(void)
{
    const struct mfast *db = qrx_os3_mf_dbas, *dt = qrx_os3_mf_dtrans, *sb = qrx_os3_mf_sbas, *st = qrx_os3_mf_strans;
    unsigned ndb = qrx_os3_mf_counts[0], ndt = qrx_os3_mf_counts[1], nsb = qrx_os3_mf_counts[2], nst = qrx_os3_mf_counts[3];
    uint32_t r;
    uint8_t ccr;
    uint64_t A;
    ram = calloc(1, RAM);
    if (!ram) return 2;

    dcheck(db, ndb, -54, -2.5, 0, 2.5, "IEEEDPAbs");
    dcheck(db, ndb, -60, 2.5, 0, -2.5, "IEEEDPNeg");
    dcheck(db, ndb, -66, 1.5, 2.25, 3.75, "IEEEDPAdd");
    dcheck(db, ndb, -72, 1.5, 2.25, -0.75, "IEEEDPSub");
    dcheck(db, ndb, -78, 1.5, -2.0, -3.0, "IEEEDPMul");
    dcheck(db, ndb, -84, 1.0, 4.0, 0.25, "IEEEDPDiv");
    dcheck(db, ndb, -90, -2.5, 0, -3.0, "IEEEDPFloor(-2.5)");
    dcheck(db, ndb, -90, 2.7, 0, 2.0, "IEEEDPFloor(2.7)");
    dcheck(db, ndb, -96, 2.1, 0, 3.0, "IEEEDPCeil(2.1)");
    dcheck(db, ndb, -96, -2.7, 0, -2.0, "IEEEDPCeil(-2.7)");
    A = dbits(-7.9);
    r = call(find(db, ndb, -30), 1, (uint32_t)(A >> 32), (uint32_t)A, 0, 0, NULL, NULL);
    checks++; if ((int32_t)r != -7) { printf("FAIL IEEEDPFix(-7.9): %d\n", (int32_t)r); fails++; }
    {
        uint32_t r1, r0 = call(find(db, ndb, -36), 1, (uint32_t)-42, 0, 0, 0, &r1, NULL);
        checks++; if (bitsd((uint64_t)r0 << 32 | r1) != -42.0) { printf("FAIL IEEEDPFlt\n"); fails++; }
    }
    {   /* Cmp: 1 / 0 / -1 and the condition codes */
        static const double p[3][2] = { { 3, 2 }, { 2, 2 }, { 1, 2 } };
        static const int want[3] = { 1, 0, -1 };
        int i;
        for (i = 0; i < 3; i++) {
            uint64_t a = dbits(p[i][0]), b = dbits(p[i][1]);
            r = call(find(db, ndb, -42), 1, (uint32_t)(a >> 32), (uint32_t)a, (uint32_t)(b >> 32), (uint32_t)b, NULL, &ccr);
            checks++;
            if ((int32_t)r != want[i] || !!(ccr & 4) != (want[i] == 0) || !!(ccr & 8) != (want[i] < 0)) {
                printf("FAIL IEEEDPCmp(%g, %g): %d ccr %02x\n", p[i][0], p[i][1], (int32_t)r, ccr); fails++;
            }
        }
        A = dbits(-0.5);
        r = call(find(db, ndb, -48), 1, (uint32_t)(A >> 32), (uint32_t)A, 0, 0, NULL, NULL);
        checks++; if ((int32_t)r != -1) { printf("FAIL IEEEDPTst(-0.5): %d\n", (int32_t)r); fails++; }
    }
    dcheck(dt, ndt, -36, 0.5, 0, sin(0.5), "IEEEDPSin");
    dcheck(dt, ndt, -42, 0.5, 0, cos(0.5), "IEEEDPCos");
    dcheck(dt, ndt, -48, 0.5, 0, tan(0.5), "IEEEDPTan");
    dcheck(dt, ndt, -30, 0.5, 0, atan(0.5), "IEEEDPAtan");
    dcheck(dt, ndt, -78, 1.5, 0, exp(1.5), "IEEEDPExp");
    dcheck(dt, ndt, -84, 1.5, 0, log(1.5), "IEEEDPLog");
    dcheck(dt, ndt, -96, 2.0, 0, sqrt(2.0), "IEEEDPSqrt");
    dcheck(dt, ndt, -126, 1000.0, 0, 3.0, "IEEEDPLog10");
    dcheck(dt, ndt, -114, 0.5, 0, asin(0.5), "IEEEDPAsin");
    {
        uint32_t r1, r0 = call(find(dt, ndt, -108), 1, fbits(1.5f), 0, 0, 0, &r1, NULL);
        checks++; if (bitsd((uint64_t)r0 << 32 | r1) != 1.5) { printf("FAIL IEEEDPFieee\n"); fails++; }
        A = dbits(-0.25);
        r0 = call(find(dt, ndt, -102), 1, (uint32_t)(A >> 32), (uint32_t)A, 0, 0, NULL, NULL);
        checks++; if (bitsf(r0) != -0.25f) { printf("FAIL IEEEDPTieee\n"); fails++; }
    }
    scheck(sb, nsb, -66, 1.5f, 2.25f, 3.75f, "IEEESPAdd");
    scheck(sb, nsb, -84, 1.0f, 4.0f, 0.25f, "IEEESPDiv");
    scheck(sb, nsb, -90, -2.5f, 0, -3.0f, "IEEESPFloor");
    scheck(sb, nsb, -96, 2.1f, 0, 3.0f, "IEEESPCeil");
    scheck(st, nst, -36, 0.5f, 0, sinf(0.5f), "IEEESPSin");
    scheck(st, nst, -96, 2.0f, 0, sqrtf(2.0f), "IEEESPSqrt");
    r = call(find(sb, nsb, -42), 0, fbits(1.0f), fbits(2.0f), 0, 0, NULL, NULL);
    checks++; if ((int32_t)r != -1) { printf("FAIL IEEESPCmp(1, 2): %d\n", (int32_t)r); fails++; }
    r = call(find(sb, nsb, -30), 0, fbits(9.99f), 0, 0, 0, NULL, NULL);
    checks++; if ((int32_t)r != 9) { printf("FAIL IEEESPFix: %d\n", (int32_t)r); fails++; }

    printf("mathfast: %u checks, %u failures\n", checks, fails);
    free(ram);
    return fails != 0;
}
