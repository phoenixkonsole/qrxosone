/* Differential test of the QRX86 host JIT against the interpreter it is built on:
 * random instruction sequences run through both and must end with the same registers,
 * flags, x87 state and memory. Includes the door to reach its internals. */
#undef NDEBUG
#include "../full68k/qrx86_door.c"
#include <assert.h>
#include <signal.h>
#include <sys/ucontext.h>
#include <unistd.h>
#include <time.h>

#ifndef QRX86_HOST_JIT_ACTIVE
int main(void) { puts("skipped: not an AArch64 host"); return 0; }
#else
/* The door's host API and network services are not part of this test. */
const QRXHostApi *qrx_hostapi_find(const char *name) { (void)name; return NULL; }
void qrx_hostapi_context(QRXFullCPU *c, x86cpu *h, uint32_t a) { (void)c; (void)h; (void)a; }
void qrx_hostapi_alloc_result(uint32_t a, uint32_t b) { (void)a; (void)b; }
uint32_t qrx_hostapi_alloc_request;
const QRXHostApi *qrx_d3d_thunks[QW_THUNKS];
void qrx_d3d_new_process(void) {}
uint32_t qrx_d3d_unimpl(x86cpu *c, const uint32_t *a) { (void)c; (void)a; return 0; }
void qrx_hostnet_call(uint32_t op, uint32_t *a, uint8_t *ram) { (void)op; (void)a; (void)ram; }
#ifdef __APPLE__   /* elsewhere qrx86_door.c has these stubs itself */
void qrx_host_midi_short(uint32_t m) { (void)m; }
void qrx_host_midi_sysex(const uint8_t *d, uint32_t n) { (void)d; (void)n; }
void qrx_host_midi_reset(void) {}
void qrx_host_set_pointer(uint32_t i) { (void)i; }
#endif

enum { CODE = 0x400000u, END = 0x401F00u, DATA = 0x500000u, STACK = 0x600000u };
#define DATA_BASE (DATA + 0xFC0u)   /* 64 bytes below a page end: some accesses cross it */

static uint64_t rng = 0x123456789ABCDEFull;
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
static uint32_t pick(uint32_t n) { return rnd() % n; }

static uint8_t code[0x1F00];
static unsigned cp;
static void c8(uint32_t v) { code[cp++] = (uint8_t)v; }
static void c32(uint32_t v) { c8(v); c8(v >> 8); c8(v >> 16); c8(v >> 24); }
/* EBX points at data and ESP at the stack: neither may be written. */
static unsigned r32(void) { static const uint8_t r[6] = { 0, 1, 2, 5, 6, 7 }; return r[pick(6)]; }
static unsigned r8(void) { static const uint8_t r[6] = { 0, 1, 2, 4, 5, 6 }; return r[pick(6)]; }
static unsigned rsz(unsigned sz) { return sz == 8 ? r8() : r32(); }
/* mod/rm: a register, or memory at EBX + small displacement, some with an index. */
static void modrm(unsigned reg, unsigned sz, bool allow_mem) {
    if (allow_mem && pick(2)) {
        unsigned d = pick(100);
        switch (pick(4)) {
        case 0: c8(0x43 | reg << 3); c8(d); break;                      /* [ebx+d8] */
        case 1: c8(0x83 | reg << 3); c32(d); break;                     /* [ebx+d32] */
        case 2: c8(0x44 | reg << 3); c8(0x23 | (pick(4) << 6) | (4u << 3)); c8(d); break; /* no index, any scale */
        default: if (d < 4) { c8(0x03 | reg << 3); } else { c8(0x43 | reg << 3); c8(d); } break;
        }
    } else c8(0xC0 | reg << 3 | rsz(sz));
}
static unsigned osz(void) {
    switch (pick(5)) { case 0: return 8; case 1: c8(0x66); return 16; default: return 32; }
}
static void imm_sz(unsigned sz) { if (sz == 8) c8(rnd()); else if (sz == 16) { c8(rnd()); c8(rnd()); } else c32(pick(4) ? rnd() : pick(8)); }

static void gen_one(void);
static void gen_sse_case(void);
static void gen_flagged(void) {
    /* Something that sets flags, then something that reads them. */
    unsigned sz;
    switch (pick(4)) {
    case 0: sz = osz(); c8((pick(8) << 3) | (sz == 8 ? 0 : 1)); modrm(rsz(sz), sz, true); break;
    case 1: sz = osz(); c8(0x84 | (sz != 8)); modrm(rsz(sz), sz, true); break;
    case 2: c8(0x40 | pick(2) << 3 | r32()); break;
    default: sz = osz(); c8(sz == 8 ? 0x80 : 0x83); modrm(pick(8), sz, true); c8(rnd()); break;
    }
    if (pick(3) == 0) gen_one();
    switch (pick(4)) {
    case 0: {                                                           /* jcc over one instruction */
        unsigned at;
        c8(0x70 | pick(16)); at = cp; c8(0);
        c8(0xB8 | r32()); c32(rnd());
        code[at] = (uint8_t)(cp - at - 1);
        break;
    }
    case 1: c8(0x0F); c8(0x90 | pick(16)); modrm(0, 8, true); break;    /* setcc */
    case 2: c8(0x0F); c8(0x40 | pick(16)); modrm(r32(), 32, true); break;   /* cmov */
    default: {                                                          /* jcc near */
        unsigned at;
        c8(0x0F); c8(0x80 | pick(16)); at = cp; c32(0);
        c8(0x90);
        code[at] = (uint8_t)(cp - at - 4);
        break;
    }
    }
}
/* MMX/SSE/SSE2/SSE3/SSSE3: the JIT leaves them to the interpreter inside its blocks; the
 * registers must come out the same, between integer code that the JIT does translate. */
static void gen_sse_case(void) {
    /* prefix (0, 0x66, 0xF2, 0xF3), opcode, kind: 0 xmm,xmm/m  1 +imm8  2 reg=GPR dest  3 rm=GPR/m32 src
     * 4 rm register only (+imm8)  5 store form  6 flags (comis)  7 rm register only, reg = GPR */
    static const struct { uint8_t pf, op, kind; } t[] = {
        {0,0x58,0},{0xF3,0x58,0},{0x66,0x58,0},{0xF2,0x58,0},{0,0x59,0},{0xF2,0x59,0},{0,0x5C,0},{0x66,0x5C,0},
        {0,0x5D,0},{0xF3,0x5F,0},{0,0x5E,0},{0xF2,0x5E,0},{0,0x51,0},{0x66,0x51,0},{0,0x54,0},{0,0x55,0},{0x66,0x56,0},{0,0x57,0},
        {0,0x14,0},{0x66,0x15,0},{0,0x10,0},{0xF3,0x10,0},{0xF2,0x10,0},{0,0x11,5},{0xF3,0x11,5},{0xF2,0x11,5},
        {0x66,0x6F,0},{0xF3,0x6F,0},{0x66,0x7F,5},{0xF3,0x7F,5},{0,0x6F,0},{0,0x7F,5},
        {0x66,0xFE,0},{0x66,0xFD,0},{0x66,0xFC,0},{0x66,0xFA,0},{0x66,0xF9,0},{0x66,0xF8,0},{0x66,0xDB,0},{0x66,0xEB,0},
        {0x66,0xEF,0},{0x66,0x74,0},{0x66,0x75,0},{0x66,0x76,0},{0x66,0x64,0},{0x66,0xD5,0},{0x66,0xE5,0},{0x66,0xF4,0},
        {0x66,0xF5,0},{0x66,0x60,0},{0x66,0x61,0},{0x66,0x62,0},{0x66,0x6A,0},{0x66,0x63,0},{0x66,0x6B,0},{0x66,0x67,0},
        {0x66,0x6C,0},{0x66,0x6D,0},{0x66,0xD4,0},{0x66,0xDA,0},{0x66,0xE0,0},{0x66,0xF6,0},{0x66,0xEC,0},{0x66,0xD8,0},
        {0,0xFE,0},{0,0xFC,0},{0,0xE5,0},{0,0x60,0},{0,0xEF,0},{0,0x75,0},
        {0x66,0x70,1},{0xF2,0x70,1},{0xF3,0x70,1},{0,0xC6,1},{0x66,0xC6,1},{0,0xC2,1},{0xF2,0xC2,1},
        {0,0x5A,0},{0x66,0x5A,0},{0xF3,0x5A,0},{0xF2,0x5A,0},{0,0x5B,0},{0x66,0x5B,0},{0xF3,0x5B,0},{0xF3,0xE6,0},{0x66,0xE6,0},
        {0xF3,0x2A,3},{0xF2,0x2A,3},{0x66,0x6E,3},{0xF3,0x2C,2},{0xF2,0x2D,2},{0xF3,0x2D,2},{0,0x2E,6},{0x66,0x2F,6},
        {0x66,0x7E,3},{0x66,0xD7,7},{0,0x50,7},{0x66,0xC5,7},{0x66,0xC4,3},
        {0x66,0x71,4},{0x66,0x72,4},{0x66,0x73,4},{0,0x71,4},{0x66,0xD1,0},{0x66,0xE2,0},{0x66,0xF3,0},
        {0xF2,0x7C,0},{0x66,0x7D,0},{0xF2,0xD0,0},{0xF3,0x16,0},{0xF2,0x12,0},
    };
    unsigned k = pick(sizeof t / sizeof t[0]);
    if (pick(6) == 0) {                                                  /* SSSE3 */
        static const uint8_t o38[] = { 0x00, 0x01, 0x02, 0x04, 0x05, 0x08, 0x0B, 0x1C, 0x1D, 0x1E };
        c8(0x66); c8(0x0F); c8(0x38); c8(o38[pick(sizeof o38)]); modrm(pick(8), 32, true); return;
    }
    if (pick(12) == 0) { c8(0x66); c8(0x0F); c8(0x3A); c8(0x0F); modrm(pick(8), 32, true); c8(pick(32)); return; }  /* palignr */
    if (t[k].pf) c8(t[k].pf);
    c8(0x0F); c8(t[k].op);
    switch (t[k].kind) {
    case 0: modrm(pick(8), 32, true); break;
    case 1: modrm(pick(8), 32, true); c8(t[k].op == 0xC2 ? pick(8) : pick(256)); break;
    case 2: modrm(r32(), 32, true); break;                               /* cvt*2si: GPR destination, xmm/m source */
    case 3: modrm(pick(8), 32, true); if (t[k].op == 0xC4) c8(pick(8)); break;
    case 4: c8(0xC0 | ((unsigned[]){ 2, 4, 6, 3, 7 })[pick(t[k].op == 0x73 ? 5 : 3)] << 3 | pick(8));
            if (t[k].op == 0x73 && (code[cp - 1] & 0x38) == (4u << 3)) code[cp - 1] ^= 0x10;   /* no psraq */
            c8(pick(40)); break;
    case 5: modrm(pick(8), 32, true); break;
    case 6: modrm(pick(8), 32, true);
            { unsigned at; c8(0x70 | pick(16)); at = cp; c8(0); c8(0xB8 | r32()); c32(rnd()); code[at] = (uint8_t)(cp - at - 1); }
            break;
    default: c8(0xC0 | r32() << 3 | pick(8)); if (t[k].op == 0xC5) c8(pick(8)); break;
    }
}
static void gen_one(void) {
    unsigned sz;
    if (pick(8) == 0) { gen_sse_case(); return; }
    switch (pick(40)) {
    case 0: case 1: sz = osz(); c8((pick(8) << 3) | (pick(2) << 1) | (sz != 8)); modrm(rsz(sz), sz, true); break;
    case 2: sz = osz(); c8(sz == 8 ? 0x80 : 0x81); modrm(pick(8), sz, true); imm_sz(sz); break;
    case 3: sz = osz(); c8(0x88 | (pick(2) << 1) | (sz != 8)); modrm(rsz(sz), sz, true); break;
    case 4: sz = osz(); c8(0xC6 | (sz != 8)); modrm(0, sz, true); imm_sz(sz); break;
    case 5: c8(0xB8 | r32()); c32(rnd()); break;
    case 6: c8(0xB0 | r8()); c8(rnd()); break;
    case 7: c8(0x0F); c8(0xB6 | (pick(2) << 3) | pick(2)); modrm(r32(), 8, true); break;
    case 8: c8(0x8D); c8(0x44 | r32() << 3); c8(0x03 | (pick(4) << 6) | (r32() << 3)); c8(rnd()); break;      /* lea */
    case 9: sz = osz(); c8(0xF6 | (sz != 8)); { unsigned k = 2 + pick(2); modrm(k, sz, true); } break;       /* not neg */
    case 10: sz = osz(); c8(0xFE | (sz != 8)); modrm(pick(2), sz, true); break;                             /* inc dec */
    case 11: sz = osz(); { static const uint8_t s[5] = { 0, 1, 4, 5, 7 }; unsigned k = s[pick(5)];
             switch (pick(3)) { case 0: c8(0xC0 | (sz != 8)); modrm(k, sz, true); c8(pick(40)); break;
             case 1: c8(0xD0 | (sz != 8)); modrm(k, sz, true); break;
             default: c8(0xD2 | (sz != 8)); modrm(k, sz, true); break; } } break;
    case 12: c8(0x0F); c8(0xAF); modrm(r32(), 32, true); break;
    case 13: c8(pick(2) ? 0x69 : 0x6B); { unsigned at = cp - 1; modrm(r32(), 32, true); if (code[at] == 0x69) c32(rnd()); else c8(rnd()); } break;
    case 14: c8(0x50 | r32()); c8(0x58 | r32()); break;
    case 15: c8(0x68); c32(rnd()); c8(0x58 | r32()); break;
    case 16: c8(pick(2) ? 0x99 : 0x98); break;
    case 17: sz = osz(); c8(0x86 | (sz != 8)); modrm(rsz(sz), sz, true); break;
    case 18: c8(0xE8); c32(0); c8(0x58 | r32()); break;                  /* call next; pop */
    case 19: { unsigned at; c8(0xEB); at = cp; c8(0); c8(0x90); code[at] = (uint8_t)(cp - at - 1); break; }
    case 20: sz = osz(); c8(0xA8 | (sz != 8)); imm_sz(sz); break;
    case 21: { unsigned d = 128u + 8u * pick(8);                         /* x87 on its own cells */
        unsigned f = pick(5);
        unsigned m = pick(2) ? 0xD9u : 0xDDu;
        c8(m); c8(0x83); c32(m == 0xD9 ? d + 64 : d);                    /* fld */
        if (f == 0) { c8(0xD8 | (pick(2) ? 0 : 4)); c8(0x83 | ((unsigned[]){0,1,4,5,6,7}[pick(6)]) << 3); c32(0); code[cp-4] = (uint8_t)(128 + 8 * pick(8)); code[cp-6] = code[cp-6]; if (code[cp-6] == 0xD8) code[cp-4] = (uint8_t)(192 + 8 * pick(8)); }
        else if (f == 1) { c8(0xD8); c8(0xC0 | ((unsigned[]){0,1,4,5,6,7}[pick(6)]) << 3 | 0); }
        else if (f == 2) { c8(0xDC); c8(0xC0 | ((unsigned[]){0,1,4,5,6,7}[pick(6)]) << 3 | 0); }
        else if (f == 3) { c8(m); c8(0xC0); }
        c8(pick(2) ? 0xD9 : 0xDD); { unsigned at = cp - 1; c8(0x9B | 0); c32(0); code[cp - 5] = 0x9B; code[cp - 4] = (uint8_t)(code[at] == 0xD9 ? 192 + 8 * pick(8) : 128 + 8 * pick(8)); }
        break; }
    case 22:
        if (pick(2)) { c8(0xF7); modrm(4 + pick(2), 32, false); break; } /* mul, imul */
        /* A short REP string instruction, with the registers put back for what follows */
        c8(0x60);                                                        /* pusha */
        c8(0x8D); c8(0x73); c8(pick(32));                                /* lea esi,[ebx+d] */
        c8(0x8D); c8(0x7B); c8(32 + pick(32));                           /* lea edi,[ebx+d] */
        c8(0xB9); c32(pick(8));                                          /* mov ecx,n */
        c8(0xF3); c8(pick(2) ? 0xA5 : 0xAB);                             /* rep movsd or stosd */
        c8(0x61);                                                        /* popa */
        break;
    case 23:                                                             /* MUL, IMUL, DIV, IDIV on 32 bits */
        switch (pick(4)) {
        case 0: c8(0x31); c8(0xD2); c8(0xB9); c32(1 + pick(1000)); c8(0xF7); c8(0xF1); break;    /* xor edx,edx; mov ecx,n; div ecx */
        case 1: c8(0x99); c8(0xB9); c32(pick(2) ? 1 + pick(1000) : 0u - (1 + pick(1000)));       /* cdq; mov ecx,+-n; idiv ecx */
                c8(0xF7); c8(0xF9); break;
        case 2: c8(0xF7); modrm(6 + pick(2), 32, true); break;                                   /* any DIV, IDIV: may fault */
        default: c8(0xF7); modrm(4 + pick(2), 32, true); break;                                  /* MUL, IMUL, also memory */
        }
        break;
    case 24:                                                             /* left to the interpreter inside a block */
        switch (pick(10)) {
        case 0: c8(0x0F); c8(0xC8 | r32()); break;                                               /* bswap */
        case 1: c8(0xF8 | pick(2)); break;                                                       /* clc, stc */
        case 2: c8(0xF5); break;                                                                 /* cmc */
        case 3: c8(0x0F); c8(0xBA); modrm(4 + pick(4), 32, true); c8(pick(32)); break;           /* bt bts btr btc, imm */
        case 4: c8(0x0F); c8(0xBC | pick(2)); modrm(r32(), 32, true); break;                     /* bsf, bsr */
        case 5: c8(0x0F); c8(0xA4 | (pick(2) << 3)); modrm(r32(), 32, true); c8(pick(32)); break;   /* shld, shrd */
        case 6: c8(0x0F); c8(0xC1); modrm(r32(), 32, true); break;                               /* xadd */
        case 7: c8(0x0F); c8(0xB1); modrm(r32(), 32, true); break;                               /* cmpxchg */
        case 8: c8(0x9C); c8(0x58 | r32()); break;                                               /* pushfd; pop */
        default: c8(0x0F); c8(0xA3); modrm(r32(), 32, false); break;                             /* bt reg,reg */
        }
        break;
    case 25: case 26: {                                                  /* x87: registers, constants, FILD, FIST */
        unsigned depth = 2, k;
        c8(0xDD); c8(0x83); c32(128 + 8 * pick(8));                      /* fld m64 */
        c8(0xDD); c8(0x83); c32(128 + 8 * pick(8));
        for (unsigned n = 1 + pick(4); n; n--) {
            switch (pick(12)) {
            case 0: c8(0xD9); c8(0xC8 | (1 + pick(depth - 1 > 0 ? depth - 1 : 1))); break;        /* fxch st(i) */
            case 1: c8(0xD9); c8(0xC0 | pick(depth)); depth++; break;                             /* fld st(i) */
            case 2: if (depth > 1) { c8(0xDD); c8(0xD8 | (1 + pick(depth - 1))); depth--; } break; /* fstp st(i) */
            case 3: c8(0xDD); c8(0xD0 | pick(depth)); break;                                      /* fst st(i) */
            case 4: c8(0xD9); c8(0xE0); break;                                                    /* fchs */
            case 5: c8(0xD9); c8(0xE1); break;                                                    /* fabs */
            case 6: c8(0xD9); c8(0xFA); break;                                                    /* fsqrt, also of negatives */
            case 7: c8(0xD9); c8(pick(2) ? 0xE8 : 0xEE); depth++; break;                          /* fld1, fldz */
            case 8: c8(0xDB); c8(0x83); c32(4 * pick(30)); depth++; break;                        /* fild m32 */
            case 9: if (depth > 1) { c8(0xDB); c8(0x9B); c32(4 * pick(30)); depth--; } break;     /* fistp m32 */
            case 10: c8(0xDB); c8(0x93); c32(4 * pick(30)); break;                                /* fist m32 */
            default: c8(0xDE); c8(0xC1 | (pick(2) << 3)); depth--; if (!depth) depth = 1; break;  /* faddp, fmulp */
            }
            if (depth > 6) { c8(0xDD); c8(0xD8); depth--; }
        }
        for (k = 0; k < depth; k++) { c8(0xDD); c8(0x9B); c32(128 + 8 * pick(8)); }            /* fstp m64 */
        break;
    }
    case 27: case 28: {                                                  /* REP MOVS, REP STOS of every size */
        unsigned op = (unsigned[]){ 0xA4, 0xA5, 0xAA, 0xAB }[pick(4)], back = pick(5) == 0;
        c8(0x60);                                                        /* pusha */
        c8(0x8D); c8(0x73); c8(back ? 96 + pick(32) : pick(96));         /* lea esi,[ebx+d]: may overlap */
        c8(0x8D); c8(0x7B); c8(back ? 96 + pick(32) : pick(96));         /* lea edi,[ebx+d] */
        c8(0xB9); c32(pick(8) ? pick(24) : 0);                           /* mov ecx,n (sometimes 0) */
        if (back) c8(0xFD);                                              /* std */
        c8(0xF3); if ((op & 1) && pick(3) == 0) c8(0x66); c8(op);
        if (back) c8(0xFC);                                              /* cld */
        c8(0x61);                                                        /* popa */
        break;
    }
    case 29: case 30: {                                                  /* x87 compares and what reads them */
        unsigned cell = 128 + 8 * pick(8);
        c8(0xDD); c8(0x83); c32(cell);                                   /* fld m64 */
        c8(0xDD); c8(0x83); c32(pick(3) ? 128 + 8 * pick(8) : cell);     /* fld m64: sometimes the same */
        if (pick(6) == 0) { c8(0xD9); c8(0xE0); c8(0xD9); c8(0xFA); }    /* fchs; fsqrt: a NaN */
        switch (pick(7)) {
        case 0: c8(0xD8 | (pick(2) << 2)); c8(0x93); c32(pick(2) ? 128 + 8 * pick(8) : 192 + 8 * pick(8));  /* fcom m32/m64 */
                if (code[cp - 6] == 0xDC) code[cp - 4] = (uint8_t)(128 + 8 * pick(8)); else code[cp - 4] = (uint8_t)(192 + 8 * pick(8));
                break;
        case 1: c8(0xD8); c8(0xD1); break;                                                   /* fcom st1 */
        case 2: c8(0xDD); c8(0xE1); break;                                                   /* fucom st1 */
        case 3: c8(0xDB); c8(pick(2) ? 0xF1 : 0xE9); break;                                  /* fcomi, fucomi st1 */
        case 4: c8(0xDF); c8(pick(2) ? 0xF1 : 0xE9); break;                                  /* fcomip, fucomip st1 */
        case 5: c8(0xDE); c8(0xD9); break;                                                   /* fcompp */
        default: c8(0xDA); c8(0xE9); break;                                                  /* fucompp */
        }
        if (pick(2)) {                                                   /* fnstsw ax; test ah,imm; then a reader */
            c8(0xDF); c8(0xE0);
            if (pick(2)) c8(0x9E);                                       /* sahf */
            else { c8(0xF6); c8(0xC4); c8((uint8_t[]){ 0x01, 0x40, 0x41, 0x05, 0x45 }[pick(5)]); }
        }
        switch (pick(3)) {
        case 0: c8(0x0F); c8(0x90 | pick(16)); c8(0xC0 | r8()); break;   /* setcc */
        case 1: c8(0x0F); c8(0x40 | pick(16)); c8(0xC0 | r32() << 3 | r32()); break;   /* cmov */
        default: { unsigned at; c8(0x70 | pick(16)); at = cp; c8(0); c8(0xB8 | r32()); c32(rnd()); code[at] = (uint8_t)(cp - at - 1); break; }
        }
        c8(0xDB); c8(0xE3);                                              /* fninit: an empty stack again */
        break;
    }
    case 31: case 32: {                                                  /* float to int as MSVC's _ftol does */
        c8(0xD9); c8(0x7B); c8(0x70);                                    /* fnstcw [ebx+70h] */
        c8(0x66); c8(0x8B); c8(0x43); c8(0x70);                          /* mov ax,[ebx+70h] */
        c8(0x80); c8(0xE4); c8(0xF3);                                    /* and ah,0F3h */
        c8(0x80); c8(0xCC); c8(4 * pick(4));                             /* or ah,rounding */
        c8(0x66); c8(0x89); c8(0x43); c8(0x74);                          /* mov [ebx+74h],ax */
        if (pick(2)) c8(0x9B);                                           /* fwait */
        c8(0xD9); c8(0x6B); c8(0x74);                                    /* fldcw [ebx+74h] */
        c8(0xDD); c8(0x83); c32(128 + 8 * pick(8));                      /* fld m64 */
        if (pick(3) == 0) { c8(0xD8); c8(0x8B); c32(128 + 8 * pick(8)); code[cp - 5] = 0x8B; }  /* fmul m32 (approx) */
        if (pick(2)) { c8(0xDB); c8(0x5B); c8(0x78); }                   /* fistp [ebx+78h] */
        else { c8(0xDB); c8(0x53); c8(0x78); c8(0xDD); c8(0xD8); }        /* fist [ebx+78h]; fstp st0 */
        c8(0xD9); c8(0x6B); c8(0x70);                                    /* fldcw [ebx+70h]: back */
        c8(0x8B); c8(0x43 | r32() << 3); c8(0x78);                       /* mov reg,[ebx+78h] */
        break;
    }
    case 33: case 34:                                                    /* SAHF with any AH, then a reader */
        if (pick(2)) { c8(0xB4); c8(rnd()); }                            /* mov ah,imm */
        c8(0x9E);
        switch (pick(3)) {
        case 0: c8(0x0F); c8(0x90 | pick(16)); c8(0xC0 | r8()); break;
        case 1: c8(0x0F); c8(0x40 | pick(16)); c8(0xC0 | r32() << 3 | r32()); break;
        default: { unsigned at; c8(0x70 | pick(16)); at = cp; c8(0); c8(0xB8 | r32()); c32(rnd()); code[at] = (uint8_t)(cp - at - 1); break; }
        }
        break;
    case 35: case 36:                                                    /* NEG (register or memory, any size), then a reader */
        sz = osz();
        if (!pick(4)) { c8(0x31); c8(0xC0 | 0 << 3 | 0); }               /* sometimes neg of zero: xor eax,eax */
        c8(0xF6 | (sz != 8)); modrm(3, sz, true);
        switch (pick(4)) {
        case 0: c8(0x0F); c8(0x90 | pick(16)); c8(0xC0 | r8()); break;
        case 1: c8(0x0F); c8(0x40 | pick(16)); c8(0xC0 | r32() << 3 | r32()); break;
        case 2: c8(pick(2) ? 0x1B : 0x13); c8(0xC0 | r32() << 3 | r32()); break;   /* sbb/adc reg,reg: CF */
        default: { unsigned at; c8(0x70 | pick(16)); at = cp; c8(0); c8(0xB8 | r32()); c32(rnd()); code[at] = (uint8_t)(cp - at - 1); break; }
        }
        break;
    case 37: case 38: {                                                  /* D9 constants, FXAM, FTST, transcendental */
        static const uint8_t ops[] = { 0xE4, 0xE5, 0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5,
                                       0xF6, 0xF7, 0xF8, 0xF9, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF };
        c8(0xDD); c8(0x83); c32(128 + 8 * pick(8));                      /* fld m64 */
        c8(0xDD); c8(0x83); c32(128 + 8 * pick(8));
        for (unsigned k = 1 + pick(3); k; k--) { c8(0xD9); c8(ops[pick(sizeof ops)]); }
        if (pick(2)) { c8(0xDF); c8(0xE0); c8(0x9E); { unsigned at; c8(0x70 | pick(16)); at = cp; c8(0); c8(0xB8 | r32()); c32(rnd()); code[at] = (uint8_t)(cp - at - 1); } }
        c8(0xDD); c8(0x9B); c32(128 + 8 * pick(8));                      /* fstp m64 */
        break;
    }
    default: gen_flagged(); break;
    }
}
static const double fp_vals[8] = { 1.5, -2.25, 1024.0, 0.125, 3.0, -7.0, 65536.0, 0.5 };

static void setup(x86cpu *c) {
    x86_map(c, CODE, 0x2000, 1);
    x86_map(c, DATA, 0x2000, 1);
    x86_map(c, STACK, 0x1000, 1);
}
static void reset(x86cpu *c, uint32_t seed) {
    static const uint32_t regs[8] = { 0x12345678, 0xFFFFFFFF, 0x80000000, DATA_BASE, STACK + 0x800, 0x7F, 0xFF00, 0xAAAA5555 };
    uint8_t d[0x2000];
    uint64_t s = seed * 0x9E3779B97F4A7C15ull + 1;
    for (unsigned i = 0; i < sizeof d; i++) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; d[i] = (uint8_t)(s >> 24); }
    /* x87 cells: doubles at +128, floats at +192 */
    for (unsigned i = 0; i < 8; i++) {
        float f = (float)fp_vals[i];
        memcpy(d + 0xFC0 + 128 + i * 8, &fp_vals[i], 8);
        memcpy(d + 0xFC0 + 192 + i * 8, &f, 4);
    }
    x86_write_mem(c, DATA, d, sizeof d);
    memset(d, 0, 0x1000);
    x86_write_mem(c, STACK, d, 0x1000);
    x86_write_mem(c, CODE, code, sizeof code);
    x86_write_mem(c, END, "\xCC", 1);
    memcpy(c->r, regs, sizeof regs);
    c->r[X86_ECX] ^= seed * 977u;
    c->eip = CODE;
    x86_set_flags(c, 0x202 | (seed & 1) | ((seed & 2) << 5));
    c->top = 0; c->ftw = 0xFFFF; c->fsw = 0; c->fcw = 0x37F;
    memset(c->st, 0, sizeof c->st);
    /* SIMD registers: floats, doubles and integers of all kinds */
    for (unsigned i = 0; i < 8; i++) for (unsigned j = 0; j < 4; j++) {
        static const uint32_t pool[8] = { 0x3F800000u, 0xC0490FDBu, 0x7FC00000u, 0x00000000u, 0x80000000u, 0x40590000u, 0xFFFFFFFFu, 0x7F800000u };
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        c->xmm[i][j] = (s & 3) ? pool[(s >> 8) & 7] : (uint32_t)(s >> 20);
        if (j < 2) c->mmx[i][j] = (uint32_t)(s >> 28);
    }
    c->mxcsr = 0x1F80u | ((seed % 5 == 0) ? (seed / 5 % 4) << 13 : 0);
    c->simd_live = 0;
    c->fault = 0; c->stop = 0;
    c->left = c->lbase = 1000000; c->budget = 0;
}
static bool same_mem(x86cpu *a, x86cpu *b, uint32_t at, uint32_t n) {
    static uint8_t x[0x2000], y[0x2000];
    x86_read_mem(a, at, x, n);
    x86_read_mem(b, at, y, n);
    return !memcmp(x, y, n);
}
static void show(uint32_t seed, x86cpu *a, x86cpu *b) {
    printf("seed %u: fault %d/%d eip %08x/%08x\n", seed, a->fault, b->fault, a->eip, b->eip);
    for (int i = 0; i < 8; i++) printf(" r%d %08x %08x%s\n", i, a->r[i], b->r[i], a->r[i] != b->r[i] ? " <" : "");
    printf(" flags %03x %03x\n", x86_get_flags(a) & 0x8D5, x86_get_flags(b) & 0x8D5);
    printf(" top %u %u ftw %04x %04x fsw %04x %04x\n", a->top, b->top, a->ftw, b->ftw, a->fsw, b->fsw);
    for (int i = 0; i < 8; i++) if (memcmp(&a->st[i], &b->st[i], 8)) printf(" st[%d] %.17g %.17g <\n", i, a->st[i], b->st[i]);
    for (int i = 0; i < 8; i++) if (memcmp(a->xmm[i], b->xmm[i], 16)) printf(" xmm%d %08x%08x%08x%08x %08x%08x%08x%08x <\n", i,
        a->xmm[i][3], a->xmm[i][2], a->xmm[i][1], a->xmm[i][0], b->xmm[i][3], b->xmm[i][2], b->xmm[i][1], b->xmm[i][0]);
    for (int i = 0; i < 8; i++) if (memcmp(a->mmx[i], b->mmx[i], 8)) printf(" mm%d differs\n", i);
    if (a->mxcsr != b->mxcsr) printf(" mxcsr %08x %08x\n", a->mxcsr, b->mxcsr);
    if (!same_mem(a, b, DATA, 0x2000)) printf(" DATA differs\n");
    if (!same_mem(a, b, STACK, 0x1000)) printf(" STACK differs\n");
    printf(" code:");
    for (unsigned i = 0; i < cp; i++) printf(" %02x", code[i]);
    printf("\n");
}

static x86cpu ref;
static QRXFullCPU fake;
static uint8_t fake_ram[0x10000];
static uintptr_t fake_page[QRX_WPAGE_ENTRIES ? 16 : 16];

static void map_tables(void) {
    for (uint32_t a = CODE; a < CODE + 0x2000; a += 0x1000) xj_table_page(a >> 12, pg(&host, a));
    for (uint32_t a = DATA; a < DATA + 0x2000; a += 0x1000) xj_table_page(a >> 12, pg(&host, a));
    xj_table_page(STACK >> 12, pg(&host, STACK));
}
static int run_case(uint32_t seed) {
    reset(&ref, seed);
    (void)x86_run(&ref, END);
    xj_kill_page(CODE >> 12);
    xj_kill_page((CODE >> 12) + 1);
    xj.page_kills[CODE >> 12] = 0;
    xj.page_kills[(CODE >> 12) + 1] = 0;
    reset(&host, seed);
    (void)xj_run(&host, END);
    bool ok = ref.fault == host.fault && ref.eip == host.eip && !memcmp(ref.r, host.r, sizeof ref.r) &&
              (x86_get_flags(&ref) & X86_ARITH) == (x86_get_flags(&host) & X86_ARITH) &&
              ref.top == host.top && ref.ftw == host.ftw && !memcmp(ref.st, host.st, sizeof ref.st) &&
              !memcmp(ref.xmm, host.xmm, sizeof ref.xmm) && !memcmp(ref.mmx, host.mmx, sizeof ref.mmx) && ref.mxcsr == host.mxcsr &&
              same_mem(&ref, &host, DATA, 0x2000) && same_mem(&ref, &host, STACK, 0x1000);
    if (!ok) { show(seed, &ref, &host); return 1; }
    return 0;
}

/* Code that patches the instruction it reaches next must see the new bytes. */
static void test_self_modifying(void) {
    cp = 0;
    c8(0xC7); c8(0x05); c32(CODE + 16); c32(0x11223344);    /* mov [imm of next mov], value */
    while (cp < 15) c8(0x90);
    c8(0xB8); c32(0x55555555);                              /* at CODE+15: mov eax,imm; imm at +16 */
    c8(0xE9); c32(END - (CODE + cp + 4));
    memset(code + cp, 0xCC, 8);
    reset(&host, 1);
    xj_kill_page(CODE >> 12);
    xj.page_kills[CODE >> 12] = 0;
    (void)xj_run(&host, END);
    assert(!host.fault);
    assert(host.r[X86_EAX] == 0x11223344);
    /* A write from the 68k side would come through xj_ram_written; this one came
     * through the interpreter's write path. The page must be translatable again. */
    reset(&host, 1);
    (void)xj_run(&host, END);
    assert(host.r[X86_EAX] == 0x11223344);
    puts("self-modifying code seen");
}
/* A loop stays inside linked blocks: the budget must still end it. */
static void test_budget(void) {
    cp = 0;
    c8(0x40);                                               /* inc eax */
    c8(0xEB); c8(0xFD);                                     /* jmp back */
    reset(&host, 1);
    xj_kill_page(CODE >> 12);
    xj.page_kills[CODE >> 12] = 0;
    host.left = host.lbase = 50000;
    (void)xj_run(&host, END);
    assert(host.fault == X86_FAULT_BUDGET);
    assert(host.left == 0);
    puts("budget ends a linked loop");
}
/* Calls to API thunks the host serves (SetLastError, GetLastError) from a loop: the translated
 * thunk blocks against the interpreter, and the loop must not go back to the dispatcher per call. */
static uint32_t t_setlasterror(x86cpu *c, const uint32_t *a) { x86_wr32(c, c->sbase[X86_FS] + 0x34u, a[0]); return 0; }
static uint32_t t_getlasterror(x86cpu *c, const uint32_t *a) { (void)a; return x86_rd32(c, c->sbase[X86_FS] + 0x34u); }
static const QRXHostApi t_api[2] = { { "SetLastError", 1, t_setlasterror }, { "GetLastError", 0, t_getlasterror } };
static void test_api_thunks(void) {
    static const uint32_t HLE = 0x7F000000u;
    x86cpu *cs[2] = { &ref, &host };
    cp = 0;
    c8(0xB9); c32(50);                                      /* mov ecx,50 */
    c8(0x31); c8(0xD2);                                     /* xor edx,edx */
    unsigned loop = cp;
    c8(0x51);                                               /* push ecx */
    c8(0xB8); c32(HLE);                                     /* mov eax,SetLastError */
    c8(0xFF); c8(0xD0);                                     /* call eax */
    c8(0xB8); c32(HLE + 1);                                 /* mov eax,GetLastError */
    c8(0xFF); c8(0xD0);                                     /* call eax */
    c8(0x01); c8(0xC2);                                     /* add edx,eax */
    c8(0x49);                                               /* dec ecx */
    c8(0x75); c8((uint8_t)(loop - (cp + 1)));               /* jnz loop */
    c8(0xE9); c32(END - (CODE + cp + 4));
    cur_proc->api_bound[0] = &t_api[0];
    cur_proc->api_bound[1] = &t_api[1];
    xj_kill_page(CODE >> 12);
    xj.page_kills[CODE >> 12] = 0;
    for (int k = 0; k < 2; k++) {
        reset(cs[k], 1);
        cs[k]->hle_base = HLE; cs[k]->hle_count = 16; cs[k]->hle_hook = door_hle_hook;
        cs[k]->sbase[X86_FS] = DATA + 0x100;                /* the TEB: last error at +0x34 */
    }
    (void)x86_run(&ref, END);
    uint64_t before = xj.hle_steps, enters = xj.enters;
    (void)xj_run(&host, END);
    assert(!ref.fault && !host.fault);
    assert(!memcmp(ref.r, host.r, sizeof ref.r) && host.eip == ref.eip);
    assert(same_mem(&ref, &host, DATA, 0x2000) && same_mem(&ref, &host, STACK, 0x1000));
    assert(host.r[X86_EDX] == 50u * 51u / 2u);
    assert(xj.hle_steps - before == 100);                   /* every call ran, through the thunk blocks */
    assert(xj.enters - enters < 10);                        /* not one dispatcher round per call */
    for (int k = 0; k < 2; k++) { cs[k]->hle_count = 0; cs[k]->hle_hook = NULL; cs[k]->sbase[X86_FS] = 0; }
    cur_proc->api_bound[0] = cur_proc->api_bound[1] = NULL;
    puts("API thunks run in translated code");
}
/* A crash in generated code: say where, and what the generated code around it is. */
static void on_crash(int sig, siginfo_t *si, void *uc) {
    ucontext_t *u = uc;
#ifdef __APPLE__
    uint32_t *pc = (uint32_t *)u->uc_mcontext->__ss.__pc;
#else
    uint32_t *pc = (uint32_t *)u->uc_mcontext.pc;
#endif
    fprintf(stderr, "signal %d at pc=%p addr=%p arena=%p..%p\n", sig, (void *)pc, si->si_addr, (void *)xj.arena, (void *)xj.next);
    if ((pc >= xj.arena && pc < xj.next)) {
        fprintf(stderr, "offset %ld words; runtime ends at %ld\n", (long)(pc - xj.arena), (long)(xj.arena_blocks - xj.arena));
        for (int i = -8; i <= 4; i++) fprintf(stderr, "%s%08x\n", i ? "  " : "> ", pc[i]);
    }
    fprintf(stderr, "x86 code:");
    for (unsigned i = 0; i < cp && i < 200; i++) fprintf(stderr, " %02x", code[i]);
    fprintf(stderr, "\n");
    _exit(3);
}
/* REP string instructions run in portions: a block must not go on until they are done. */
static void test_rep_large(void) {
    enum { BIG = 0x800000u, BYTES = 0x400000u };
    x86_map(&host, BIG, BYTES, 1);
    x86_map(&ref, BIG, BYTES, 1);
    for (uint32_t a = BIG; a < BIG + BYTES; a += 0x1000) xj_table_page(a >> 12, pg(&host, a));
    cp = 0;
    memset(code, 0x90, sizeof code);
    c8(0xB9); c32(BYTES / 4);                               /* mov ecx,count */
    c8(0xBF); c32(BIG);                                     /* mov edi,start */
    c8(0xB8); c32(0x12345678);                              /* mov eax,value */
    c8(0xF3); c8(0xAB);                                     /* rep stosd */
    c8(0x89); c8(0xCA);                                     /* mov edx,ecx: must see 0 */
    c8(0xB9); c32(BYTES / 4);                               /* and the same for rep movsd */
    c8(0xBE); c32(BIG);
    c8(0xBF); c32(BIG + BYTES / 2);
    c8(0xD1); c8(0xE9);                                     /* shr ecx,1 */
    c8(0xF3); c8(0xA5);                                     /* rep movsd */
    c8(0x89); c8(0xCD);                                     /* mov ebp,ecx */
    c8(0xE9); c32(END - (CODE + cp + 4));
    xj_kill_page(CODE >> 12);
    xj.page_kills[CODE >> 12] = 0;
    reset(&host, 1);
    host.left = host.lbase = 0x7FFFFFFF;
    (void)xj_run(&host, END);
    assert(!host.fault);
    assert(host.r[X86_EDX] == 0);
    assert(host.r[X86_EBP] == 0);
    assert(x86_rd32(&host, BIG + BYTES - 4) == 0x12345678);
    assert(host.r[X86_EDI] == BIG + BYTES);
    puts("large REP string instructions complete");
}
/* An SSE2 loop as memcpy/blit code has it: unaligned 16-byte loads and stores (some across
 * pages: the interpreter stub), integer and float lanes. JIT and interpreter must agree; the
 * time of both is printed. */
static double now_s(void);
static void test_sse_loop(void) {
    enum { BIG = 0x800000u, BYTES = 0x100000u, N = 0x7FF0u / 1 };
    x86_map(&host, BIG, BYTES, 1);
    x86_map(&ref, BIG, BYTES, 1);
    for (uint32_t a = BIG; a < BIG + BYTES; a += 0x1000) xj_table_page(a >> 12, pg(&host, a));
    cp = 0;
    memset(code, 0x90, sizeof code);
    c8(0xBE); c32(BIG + 4);                                  /* mov esi,BIG+4: unaligned */
    c8(0xBF); c32(BIG + BYTES / 2 + 8);                      /* mov edi */
    c8(0xB9); c32(N);                                        /* mov ecx,N */
    unsigned loop = cp;
    c8(0xF3); c8(0x0F); c8(0x6F); c8(0x06);                  /* movdqu xmm0,[esi] */
    c8(0x66); c8(0x0F); c8(0xFE); c8(0xC2);                  /* paddd xmm0,xmm2 */
    c8(0x66); c8(0x0F); c8(0xEF); c8(0xC3);                  /* pxor xmm0,xmm3 */
    c8(0x66); c8(0x0F); c8(0xDC); c8(0xE0);                  /* paddusb xmm4,xmm0 */
    c8(0x66); c8(0x0F); c8(0x60); c8(0xC8);                  /* punpcklbw xmm1,xmm0 */
    c8(0xF3); c8(0x0F); c8(0x7F); c8(0x07);                  /* movdqu [edi],xmm0 */
    c8(0x0F); c8(0x59); c8(0xEE);                            /* mulps xmm5,xmm6 */
    c8(0x0F); c8(0x58); c8(0xEF);                            /* addps xmm5,xmm7 */
    c8(0xF2); c8(0x0F); c8(0x59); c8(0xF7);                  /* mulsd xmm6,xmm7 */
    c8(0x83); c8(0xC6); c8(0x10);                            /* add esi,16 */
    c8(0x83); c8(0xC7); c8(0x10);                            /* add edi,16 */
    c8(0x49);                                                /* dec ecx */
    c8(0x0F); c8(0x85); c32(loop - (cp + 4));                /* jnz loop */
    c8(0xE9); c32(END - (CODE + cp + 4));
    double t[2];
    for (int k = 0; k < 2; k++) {
        x86cpu *c = k ? &host : &ref;
        static const float f[3][4] = { { 1.5f, -2.0f, 0.25f, 3.0f }, { 1.0001f, 0.9999f, 1.0f, 1.00001f }, { 0.5f, -0.25f, 1e-3f, 2.0f } };
        reset(c, 7);
        memcpy(c->xmm[5], f[0], 16); memcpy(c->xmm[6], f[1], 16); memcpy(c->xmm[7], f[2], 16);
        c->left = c->lbase = 0x7FFFFFFF;
        if (k) { xj_kill_page(CODE >> 12); xj.page_kills[CODE >> 12] = 0; }
        for (uint32_t a = 0; a < BYTES / 2; a += 4) { x86_wr32(c, BIG + a, a * 2654435761u); x86_wr32(c, BIG + BYTES / 2 + a, 0); }
        double t0 = now_s();
        (void)(k ? xj_run(c, END) : x86_run(c, END));
        t[k] = now_s() - t0;
        assert(!c->fault);
    }
    assert(!memcmp(ref.xmm, host.xmm, sizeof ref.xmm));
    assert(!memcmp(ref.r, host.r, sizeof ref.r));
    for (uint32_t a = BIG + BYTES / 2; a < BIG + BYTES; a += 4)
        if (x86_rd32(&ref, a) != x86_rd32(&host, a)) { fprintf(stderr, "SSE2 loop: memory at %08x: %08x %08x\n", a, x86_rd32(&ref, a), x86_rd32(&host, a)); assert(0); }
    printf("SSE2 loop (%u iterations): interpreter %.1f ms, JIT %.1f ms, %.1fx\n", (unsigned)N, t[0] * 1e3, t[1] * 1e3, t[0] / t[1]);
}
/* qrx86_jit_tests bench: REP STOSD, REP MOVSD and REP MOVSB over 4 MiB through the JIT, in MB/s
 * (for the Pi: what a game's frame buffer copies and clears cost). */
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + t.tv_nsec * 1e-9; }
static void bench_rep(void) {
    enum { BIG = 0x800000u, BYTES = 0x400000u, ROUNDS = 8 };
    static const struct { const char *name; uint8_t op; unsigned esz; } k[3] = {
        { "REP STOSD", 0xAB, 4 }, { "REP MOVSD", 0xA5, 4 }, { "REP MOVSB", 0xA4, 1 } };
    x86_map(&host, BIG, BYTES, 1);
    for (uint32_t a = BIG; a < BIG + BYTES; a += 0x1000) xj_table_page(a >> 12, pg(&host, a));
    for (int i = 0; i < 3; i++) {
        unsigned half = k[i].op == 0xAB ? BYTES : BYTES / 2;
        cp = 0;
        memset(code, 0x90, sizeof code);
        c8(0xB9); c32(half / k[i].esz);                     /* mov ecx,count */
        c8(0xBE); c32(BIG);                                 /* mov esi,BIG */
        c8(0xBF); c32(k[i].op == 0xAB ? BIG : BIG + BYTES / 2);   /* mov edi */
        c8(0xF3); c8(k[i].op);
        c8(0xE9); c32(END - (CODE + cp + 4));
        double t0 = now_s();
        for (int r = 0; r < ROUNDS; r++) {
            xj_kill_page(CODE >> 12);
            xj.page_kills[CODE >> 12] = 0;
            reset(&host, 1);
            host.left = host.lbase = 0x7FFFFFFF;
            (void)xj_run(&host, END);
            assert(!host.fault);
        }
        double dt = now_s() - t0;
        printf("%s: %.0f MB/s\n", k[i].name, (double)half * ROUNDS / dt / 1e6);
    }
}
int main(int argc, char **argv) {
    struct sigaction sa = {0};
    sa.sa_sigaction = on_crash; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGILL, &sa, NULL); sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
    bool bench = argc > 1 && !strcmp(argv[1], "bench");
    unsigned cases = bench ? 0u : argc > 1 ? (unsigned)atoi(argv[1]) : 200000u;
    unsigned failed = 0;
    x86_init(&host);
    x86_init(&ref);
    setup(&host);
    setup(&ref);
    fake.wpage = fake_page; fake.rpage = fake_page;
    fake.ram_owned = fake_ram;
    fake.vm.ram.size = sizeof fake_ram;
    assert(xj_init(&fake));
    map_tables();
    for (unsigned i = 0; i < cases && failed < 5; i++) {
        cp = 0;
        memset(code, 0x90, sizeof code);
        for (unsigned n = 1 + pick(30); n; n--) gen_one();
        c8(0xE9); c32(END - (CODE + cp + 4));
        failed += (unsigned)run_case(i + 1);
    }
    if (bench) { bench_rep(); xj_report(); return 0; }
    test_self_modifying();
    test_budget();
    test_api_thunks();
    test_rep_large();
    test_sse_loop();
    xj_report();
    printf("%u cases, %u differ\n", cases, failed);
    return failed != 0;
}
#endif
