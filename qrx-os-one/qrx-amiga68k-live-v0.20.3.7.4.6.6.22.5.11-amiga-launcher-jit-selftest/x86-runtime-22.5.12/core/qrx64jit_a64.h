/* QRX OS One - qrx64jit_a64.h: x86-64 guest code translated to AArch64 (the Raspberry Pi 4, the Mac).
 *
 * Included by qrx64core.c on AArch64 hosts. It translates the blocks the block cache has already decoded
 * (blk/blkop: a straight run of instructions ending at a branch) into AArch64 code, once a block has run
 * JIT_HOT times; blk_step then enters the translation instead of walking the ops. Everything the
 * translation does not do itself goes through the interpreter's own helpers, so the core stays the
 * reference: an op it has no code for (SIMD, x87, 8/16-bit forms, ADC/SBB, rotates, string ops...) is
 * run by fc_exec from inside the translated block, memory goes through the core's TLB inline and through
 * the m_r and m_w accessors on a miss (which fault exactly as the interpreter does), conditions it cannot map to the
 * host's NZCV are asked of cond().
 *
 * Registers: x19 holds the x64cpu, x20-x28 the block's most used guest registers (loaded at entry, the
 * written ones stored at every exit and before every helper that can fault or read them); the rest of
 * the guest registers stay in c->r and pass through scratch registers.
 *
 * Flags stay the core's lazy flags (lf_op, lf_sz, lf_res, lf_a, lf_b, lf_cf): a translated ALU op stores
 * them only where they can still be read (a backward liveness pass over the block; the end of a block
 * counts as a reader), and a conditional branch right after its compare uses the host's flags (SUBS,
 * ADDS, ANDS set NZCV the way the x86 op sets its flags, with the carry inverted for subtraction).
 *
 * Budget and faults as in blk_step: the block's ops are charged before it runs, c->blk_run points at it,
 * and every helper call first sets c->cur_eip/c->eip to the instruction's, so a fault reports the right
 * rip and blk_refund gives back the instructions after it.
 *
 * QRX_X64_JIT=0 turns it off (the threaded block interpreter then runs every block), QRX_X64_JIT_HOT=n
 * translates a block after n runs (16). */
#include <sys/mman.h>

#define JIT_HOT 256u                   /* runs of a block before it is translated */
#define JIT_ARENA (64u << 20)
#define JIT_GREGS 9                    /* x20..x28 */
#define JIT_TRACE_OPS 128              /* ops of one translation: a block and the blocks it runs on into */
#define JIT_TRACE_SEGS 8

static uint32_t *jit_arena, *jit_end, *jit_ptr;
static void (*jit_enter)(x64cpu *c, const void *code);
static uint32_t *jit_base;             /* the first word after the fixed entry/exit/dispatch code */
static const uint32_t *jit_slow;       /* the shared miss path of the memory accesses (see emit_slow) */
static const uint32_t *jit_exit;       /* restores the host registers and returns from jit_enter */
static int g_jit_on = -1;
static uint32_t jit_hot = JIT_HOT;     /* QRX_X64_JIT_HOT=n (tests: 1 translates every block at once) */
static uint64_t jit_blocks, jit_runs, jit_resets, jit_fail, jit_links, jit_traces, jit_loops;
static int jit_fp_rc;                  /* this translation may hold SSE arithmetic that rounds: nothing in it loads MXCSR */
static int jit_x0f_now;                /* this cpu takes the 486+ integer 0F ops */
static int jit_simd = 1, jit_simd_now; /* QRX_X64_JIT_SIMD=0: SSE through the interpreter; _now: and this cpu takes them */
static int jit_trace_segs = 1;         /* QRX_X64_JIT_TRACE=n: blocks a translation follows (1: none) */
static uint32_t jit_arena_gen;         /* g_blk_gen the arena's code was translated under */
static uint32_t *jit_link_site;        /* the last linkable exit taken, and its target: one arena for all threads */
static uint64_t jit_link_rip;
/* returns and indirect jumps look their target up here: rip -> chain entry, by the block cache's hash */
#define JIT_IBT_N 65536u
typedef struct { uint64_t rip; const uint32_t *entry; } jit_ibt_e;
static jit_ibt_e *jit_ibt;
static uint64_t jit_ibt_mem;           /* the address space the table is for */
static const uint32_t *jit_disp;       /* x0 = target rip (in c->eip too): jump to its translation, else return */
static void jit_ibt_clear(void) { if (jit_ibt) memset(jit_ibt, 0, JIT_IBT_N * sizeof *jit_ibt); }
#define JIT_PRO 6                      /* instructions of a block's chain entry before e->code */
static void jit_w(int on)              /* the Mac's MAP_JIT: a thread either writes or runs the arena */
{
#if defined(__APPLE__)
    pthread_jit_write_protect_np(!on);
#else
    (void)on;
#endif
}

/* ---------------------------------------------------------------- emitter */
typedef struct { uint32_t *p, *end; int fail; } jw;
static void E(jw *w, uint32_t ins) { if (w->p < w->end) *w->p++ = ins; else w->fail = 1; }
enum { XZR = 31, RC = 19, T0 = 0, T1 = 1, T2 = 2, T3 = 3, T8 = 8, IP0 = 16, IP1 = 17 };
#define SF(s) ((s) == 64 ? 0x80000000u : 0u)
static void a_movz(jw *w, int rd, unsigned imm16, int hw, int x) { E(w, (x ? 0xD2800000u : 0x52800000u) | (uint32_t)hw << 21 | (uint32_t)imm16 << 5 | (uint32_t)rd); }
static void a_movk(jw *w, int rd, unsigned imm16, int hw, int x) { E(w, (x ? 0xF2800000u : 0x72800000u) | (uint32_t)hw << 21 | (uint32_t)imm16 << 5 | (uint32_t)rd); }
static void a_movn(jw *w, int rd, unsigned imm16, int hw, int x) { E(w, (x ? 0x92800000u : 0x12800000u) | (uint32_t)hw << 21 | (uint32_t)imm16 << 5 | (uint32_t)rd); }
static void a_mov_imm(jw *w, int rd, uint64_t v)
{
    int i, first = 1, ones = 0, zeros = 0;
    for (i = 0; i < 4; i++) { unsigned h = (unsigned)(v >> (16 * i)) & 0xFFFFu; ones += h == 0xFFFFu; zeros += h == 0; }
    if (ones > zeros) {
        for (i = 0; i < 4; i++) {
            unsigned h = (unsigned)(v >> (16 * i)) & 0xFFFFu;
            if (h == 0xFFFFu) continue;
            if (first) { a_movn(w, rd, ~h & 0xFFFFu, i, 1); first = 0; } else a_movk(w, rd, h, i, 1);
        }
        if (first) a_movn(w, rd, 0, 0, 1);
        return;
    }
    for (i = 0; i < 4; i++) {
        unsigned h = (unsigned)(v >> (16 * i)) & 0xFFFFu;
        if (!h) continue;
        if (first) { a_movz(w, rd, h, i, 1); first = 0; } else a_movk(w, rd, h, i, 1);
    }
    if (first) a_movz(w, rd, 0, 0, 1);
}
static void a_mov(jw *w, int rd, int rm, int s) { if (rd != rm || s != 64) E(w, (s == 64 ? 0xAA0003E0u : 0x2A0003E0u) | (uint32_t)rm << 16 | (uint32_t)rd); }
/* data processing, shifted register: base | rm << 16 | rn << 5 | rd */
enum { OP_ADD = 0x0B000000u, OP_ADDS = 0x2B000000u, OP_SUB = 0x4B000000u, OP_SUBS = 0x6B000000u,
       OP_AND = 0x0A000000u, OP_ORR = 0x2A000000u, OP_EOR = 0x4A000000u, OP_ANDS = 0x6A000000u, OP_ORN = 0x2A200000u };
static void a_rrr(jw *w, uint32_t op, int s, int rd, int rn, int rm) { E(w, op | SF(s) | (uint32_t)rm << 16 | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_add_lsl(jw *w, int rd, int rn, int rm, int sh) { E(w, 0x8B000000u | (uint32_t)rm << 16 | (uint32_t)sh << 10 | (uint32_t)rn << 5 | (uint32_t)rd); }
/* add/sub immediate (12 bits): base | imm12 << 10 | rn << 5 | rd */
enum { OPI_ADD = 0x11000000u, OPI_ADDS = 0x31000000u, OPI_SUB = 0x51000000u, OPI_SUBS = 0x71000000u };
static void a_rri(jw *w, uint32_t op, int s, int rd, int rn, unsigned imm12) { E(w, op | SF(s) | (uint32_t)imm12 << 10 | (uint32_t)rn << 5 | (uint32_t)rd); }
/* rd = rn + v (64-bit, rd/rn may be any x register but not sp) */
static void a_addk(jw *w, int rd, int rn, int64_t v, int tmp)
{
    if (v >= 0 && v < 4096) { if (v || rd != rn) a_rri(w, OPI_ADD, 64, rd, rn, (unsigned)v); }
    else if (v < 0 && v > -4096) a_rri(w, OPI_SUB, 64, rd, rn, (unsigned)-v);
    else { a_mov_imm(w, tmp, (uint64_t)v); a_rrr(w, OP_ADD, 64, rd, rn, tmp); }
}
/* bitfield moves: UBFM/SBFM */
static void a_ubfm(jw *w, int s, int rd, int rn, unsigned immr, unsigned imms) { E(w, (s == 64 ? 0xD3400000u : 0x53000000u) | immr << 16 | imms << 10 | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_sbfm(jw *w, int s, int rd, int rn, unsigned immr, unsigned imms) { E(w, (s == 64 ? 0x93400000u : 0x13000000u) | immr << 16 | imms << 10 | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_lsl_i(jw *w, int s, int rd, int rn, unsigned n) { a_ubfm(w, s, rd, rn, (unsigned)(s - (int)n) % (unsigned)s, (unsigned)s - 1u - n); }
static void a_lsr_i(jw *w, int s, int rd, int rn, unsigned n) { a_ubfm(w, s, rd, rn, n, (unsigned)s - 1u); }
static void a_asr_i(jw *w, int s, int rd, int rn, unsigned n) { a_sbfm(w, s, rd, rn, n, (unsigned)s - 1u); }
static void a_bfi0(jw *w, int rd, int rn, unsigned width) { E(w, 0xB3400000u | (width - 1u) << 10 | (uint32_t)rn << 5 | (uint32_t)rd); }   /* rd[width-1:0] = rn */
/* loads and stores: unsigned scaled offset, register offset, unscaled */
static void a_ldr_x(jw *w, int rt, int rn, unsigned off) { E(w, 0xF9400000u | (off / 8u) << 10 | (uint32_t)rn << 5 | (uint32_t)rt); }
static void a_str_x(jw *w, int rt, int rn, unsigned off) { E(w, 0xF9000000u | (off / 8u) << 10 | (uint32_t)rn << 5 | (uint32_t)rt); }
static void a_ldr_w(jw *w, int rt, int rn, unsigned off) { E(w, 0xB9400000u | (off / 4u) << 10 | (uint32_t)rn << 5 | (uint32_t)rt); }
static void a_str_w(jw *w, int rt, int rn, unsigned off) { E(w, 0xB9000000u | (off / 4u) << 10 | (uint32_t)rn << 5 | (uint32_t)rt); }
static void a_ldp_x(jw *w, int r1, int r2, int rn, int off) { E(w, 0xA9400000u | ((uint32_t)(off / 8) & 0x7Fu) << 15 | (uint32_t)r2 << 10 | (uint32_t)rn << 5 | (uint32_t)r1); }
static void a_stp_x(jw *w, int r1, int r2, int rn, int off) { E(w, 0xA9000000u | ((uint32_t)(off / 8) & 0x7Fu) << 15 | (uint32_t)r2 << 10 | (uint32_t)rn << 5 | (uint32_t)r1); }
static void a_stur_x(jw *w, int rt, int rn, int off) { E(w, 0xF8000000u | ((uint32_t)off & 0x1FFu) << 12 | (uint32_t)rn << 5 | (uint32_t)rt); }
/* [rn + rm] by size: 8, 16, 32, 64 bits */
static void a_ldr_r(jw *w, int bytes, int rt, int rn, int rm)
{
    static const uint32_t op[9] = { 0, 0x38606800u, 0x78606800u, 0, 0xB8606800u, 0, 0, 0, 0xF8606800u };
    E(w, op[bytes] | (uint32_t)rm << 16 | (uint32_t)rn << 5 | (uint32_t)rt);
}
static void a_str_r(jw *w, int bytes, int rt, int rn, int rm)
{
    static const uint32_t op[9] = { 0, 0x38206800u, 0x78206800u, 0, 0xB8206800u, 0, 0, 0, 0xF8206800u };
    E(w, op[bytes] | (uint32_t)rm << 16 | (uint32_t)rn << 5 | (uint32_t)rt);
}
static void a_blr(jw *w, int rn) { E(w, 0xD63F0000u | (uint32_t)rn << 5); }
static void a_br(jw *w, int rn) { E(w, 0xD61F0000u | (uint32_t)rn << 5); }
static uint32_t *a_b_fix(jw *w) { uint32_t *p = w->p; E(w, 0x14000000u); return w->fail ? NULL : p; }
static uint32_t *a_bcond_fix(jw *w, int cond) { uint32_t *p = w->p; E(w, 0x54000000u | (uint32_t)cond); return w->fail ? NULL : p; }
static uint32_t *a_cbnz_fix(jw *w, int rt, int x) { uint32_t *p = w->p; E(w, (x ? 0xB5000000u : 0x35000000u) | (uint32_t)rt); return w->fail ? NULL : p; }
static uint32_t *a_cbz_fix(jw *w, int rt, int x) { uint32_t *p = w->p; E(w, (x ? 0xB4000000u : 0x34000000u) | (uint32_t)rt); return w->fail ? NULL : p; }
static uint32_t *a_tbnz_fix(jw *w, int rt, unsigned bit) { uint32_t *p = w->p; E(w, 0x37000000u | (bit & 32u) << 26 | (bit & 31u) << 19 | (uint32_t)rt); return w->fail ? NULL : p; }
/* point a branch at the current position (or at t) */
static int jit_fix_bad;                /* a branch that did not reach: the translation is dropped */
static void fix_to(uint32_t *at, const uint32_t *t)
{
    int64_t d;
    if (!at) return;
    d = t - at;
    if ((*at & 0xFC000000u) == 0x14000000u) *at |= (uint32_t)d & 0x03FFFFFFu;
    else if ((*at & 0x7E000000u) == 0x36000000u) { if (d < -8192 || d > 8191) jit_fix_bad = 1; *at |= ((uint32_t)d & 0x3FFFu) << 5; }   /* tbz/tbnz */
    else { if (d < -262144 || d > 262143) jit_fix_bad = 1; *at |= ((uint32_t)d & 0x7FFFFu) << 5; }                                   /* b.cond, cbz/cbnz */
}
static void a_b_to(jw *w, const uint32_t *t) { uint32_t *p = a_b_fix(w); fix_to(p, t); }
/* call a C function: x16 = its address */
static void a_call(jw *w, const void *fn) { a_mov_imm(w, IP0, (uint64_t)(uintptr_t)fn); a_blr(w, IP0); }
/* logical immediate (AND/ORR/EOR/ANDS #imm): 1 and the encoding, 0 if v has none */
static int a_logimm(uint64_t v, int s, uint32_t *enc)
{
    unsigned size, r, ones, n, immr, imms;
    uint64_t mask, e;
    if (s == 32) { v &= 0xFFFFFFFFull; v |= v << 32; }
    if (v == 0 || v == ~0ull) return 0;
    for (size = 64; size > 2; size >>= 1) {
        uint64_t m = (1ull << (size / 2)) - 1u;
        if (((v >> (size / 2)) & m) != (v & m)) break;
    }
    mask = size == 64 ? ~0ull : (1ull << size) - 1u;
    e = v & mask;
    ones = (unsigned)__builtin_popcountll(e);
    for (r = 0; r < size; r++) {                            /* rotate right until the ones sit at the bottom */
        uint64_t x = ((e >> r) | (e << ((size - r) % size))) & mask;
        if (x == (ones == 64 ? ~0ull : (1ull << ones) - 1u)) break;
    }
    if (r == size) return 0;
    n = size == 64;
    immr = (size - r) % size;
    imms = ((~(size * 2u - 1u)) & 0x3Fu) | (ones - 1u);
    if (s == 32 && n) return 0;
    *enc = n << 22 | immr << 16 | imms << 10;
    return 1;
}
enum { OPL_AND = 0x12000000u, OPL_ORR = 0x32000000u, OPL_EOR = 0x52000000u, OPL_ANDS = 0x72000000u };
static void a_logi(jw *w, uint32_t op, int s, int rd, int rn, uint32_t enc) { E(w, op | SF(s) | enc | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_mrs_nzcv(jw *w, int rt) { E(w, 0xD53B4200u | (uint32_t)rt); }
static void a_msr_nzcv(jw *w, int rt) { E(w, 0xD51B4200u | (uint32_t)rt); }
static void a_csel(jw *w, int s, int rd, int rn, int rm, int cond) { E(w, 0x1A800000u | SF(s) | (uint32_t)rm << 16 | (uint32_t)cond << 12 | (uint32_t)rn << 5 | (uint32_t)rd); }   /* rd = cond ? rn : rm */
static void a_cset(jw *w, int rd, int cond) { E(w, 0x1A9F07E0u | (uint32_t)(cond ^ 1) << 12 | (uint32_t)rd); }
/* lslv, lsrv, asrv, rorv (k = 0..3), ror by an immediate */
static void a_shv(jw *w, int s, int k, int rd, int rn, int rm) { E(w, 0x1AC02000u | SF(s) | (uint32_t)k << 10 | (uint32_t)rm << 16 | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_ror_i(jw *w, int s, int rd, int rn, unsigned n) { E(w, (s == 64 ? 0x93C00000u : 0x13800000u) | (uint32_t)rn << 16 | n << 10 | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_mul(jw *w, int s, int rd, int rn, int rm) { E(w, (s == 64 ? 0x9B007C00u : 0x1B007C00u) | (uint32_t)rm << 16 | (uint32_t)rn << 5 | (uint32_t)rd); }
enum { C_EQ = 0, C_NE, C_HS, C_LO, C_MI, C_PL, C_VS, C_VC, C_HI, C_LS, C_GE, C_LT, C_GT, C_LE, C_AL };

#define OFF(f) ((unsigned)offsetof(x64cpu, f))

/* NEON: q register vt at [rn + off] (off a multiple of 16 below 65536), or at [rn + rm] */
static void a_vmem(jw *w, int st, int vt, unsigned off) { E(w, (st ? 0x3D800000u : 0x3DC00000u) | (off / 16u) << 10 | (uint32_t)RC << 5 | (uint32_t)vt); }
static void a_vmem_r(jw *w, int st, int vt, int rn, int rm) { E(w, (st ? 0x3CA06800u : 0x3CE06800u) | (uint32_t)rm << 16 | (uint32_t)rn << 5 | (uint32_t)vt); }
static void a_v3(jw *w, uint32_t op, int rd, int rn, int rm) { E(w, op | (uint32_t)rm << 16 | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_v2(jw *w, uint32_t op, int rd, int rn) { E(w, op | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_vins_s(jw *w, int rd, int di, int rn, int si) { E(w, 0x6E000400u | ((uint32_t)di << 3 | 4u) << 16 | ((uint32_t)si << 2) << 11 | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_vext(jw *w, int rd, int rn, int rm, unsigned n) { E(w, 0x6E000000u | (uint32_t)rm << 16 | n << 11 | (uint32_t)rn << 5 | (uint32_t)rd); }
static void a_vzero(jw *w, int rd) { E(w, 0x6F00E400u | (uint32_t)rd); }
/* ---------------------------------------------------------------- helpers the translation calls */
#ifdef QRX_JIT_PROF
static uint64_t prof_gen[1 << 20], prof_kind[64], prof_ld, prof_st, prof_fp, prof_iops, prof_iblk, prof_cns, prof_last;
#include <sys/time.h>
static uint64_t prof_now(void) { struct timeval t; gettimeofday(&t, NULL); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_usec * 1000ull; }
static void prof_op(x64cpu *c, const blkop *op)
{   uint8_t b[4]; int i, k = 0; uint32_t key = 0;
    prof_kind[op->kind & 63]++;
    for (i = 0; i < 6 && k < 3; i++) { uint8_t v = m_r8(c, c->cur_eip + i);
        if (!k && (v == 0x66 || v == 0xF2 || v == 0xF3)) { key |= (v == 0x66 ? 1u : v == 0xF2 ? 2u : 3u) << 16; continue; }
        if (!k && (v & 0xF0) == 0x40) continue;
        if (!k && (v == 0x2E || v == 0x3E || v == 0x64 || v == 0x65 || v == 0x67)) continue;
        b[k++] = v; if (v != 0x0F && !(k == 2 && (v == 0x38 || v == 0x3A))) break; }
    key |= (uint32_t)b[0] << 8 | (k > 1 ? b[1] : 0); if (k > 2) key = (key & 0x300FF) | 0x80000 | (uint32_t)(b[1] == 0x3A) << 18 | (uint32_t)b[2] << 8;
    prof_gen[key & 0xFFFFF]++;
}
#define PROF_OP(c, op) prof_op(c, op)
#define PROF_LD prof_ld++
#define PROF_ST prof_st++
#define PROF_FP prof_fp++
#else
#define PROF_OP(c, op) (void)0
#define PROF_LD (void)0
#define PROF_ST (void)0
#define PROF_FP (void)0
#endif
static uint64_t jh_ld8(x64cpu *c, uint64_t a) { PROF_LD;  return m_r8(c, a); }
static uint64_t jh_ld16(x64cpu *c, uint64_t a) { PROF_LD;  return m_r16(c, a); }
static uint64_t jh_ld32(x64cpu *c, uint64_t a) { PROF_LD;  return m_r32(c, a); }
static uint64_t jh_ld64(x64cpu *c, uint64_t a) { PROF_LD;  return m_r64q(c, a); }
/* A store to a page with decoded code moves g_blk_gen: every translation is stale from then on, so the
 * running one ends without chaining into another (jit_break). The fast path never writes such a page:
 * the write TLB has no entry for it. */
#define JH_GEN(stmt) do { uint32_t g_ = g_blk_gen; stmt; if (g_ != g_blk_gen) c->jit_break = 1; } while (0)
static void jh_st8(x64cpu *c, uint64_t a, uint64_t v) { PROF_ST; JH_GEN(m_w8(c, a, (uint8_t)v)); }
static void jh_st16(x64cpu *c, uint64_t a, uint64_t v) { PROF_ST; JH_GEN(m_w16(c, a, (uint16_t)v)); }
static void jh_st32(x64cpu *c, uint64_t a, uint64_t v) { PROF_ST; JH_GEN(m_w32(c, a, (uint32_t)v)); }
static void jh_st64(x64cpu *c, uint64_t a, uint64_t v) { PROF_ST; JH_GEN(m_w64q(c, a, v)); }
/* an op the translation leaves to the interpreter (a copy of its blkop next to the code): 1 when it jumped */
static uint64_t jh_gen(x64cpu *c, const blkop *op) { PROF_OP(c, op); JH_GEN(fc_exec(c, op)); c->jit_rcbad = c->mxcsr & 0x6000u; return c->eip != c->cur_eip + op->len || c->jit_break; }
/* a miss of the translation's memory fast path. d: the five words after the call (rip, length/ops left/
 * bytes/write/sign, which of x20-x28 hold written guest registers); hr: x20-x28 as they were. */
static uint64_t jh_slow(x64cpu *c, const uint32_t *d, uint64_t a, uint64_t v, const uint64_t *hr)
{
    uint64_t pc = d[0] | (uint64_t)d[1] << 32, m = d[3] | (uint64_t)d[4] << 30;
    uint32_t f = d[2], rem = (f >> 8) & 255u;
    for (int k = 0; k < 9; k++, m >>= 5) if (m & 16u) c->r[m & 15u] = hr[k];
    c->cur_eip = pc;
    c->eip = pc + (f & 255u);
    c->blk_run = NULL;
    if (rem) c->jit_refund = rem;
    if (((f >> 16) & 31u) == 31u) {                     /* an SSE op whose result the host would not give as x86 does: a is its blkop */
        PROF_FP;
        JH_GEN(fc_exec(c, (const blkop *)(uintptr_t)a));
        if (rem) c->jit_refund = 0;
        return 0;
    }
    if ((f >> 21) & 1u) {
        switch ((f >> 16) & 31u) { case 1: jh_st8(c, a, v); break; case 2: jh_st16(c, a, v); break; case 4: jh_st32(c, a, v); break;
        case 16: jh_st64(c, a, c->jit_vq[0]); jh_st64(c, a + 8, c->jit_vq[1]); break; default: jh_st64(c, a, v); }
    } else {
        switch ((f >> 16) & 31u) { case 1: v = jh_ld8(c, a); break; case 2: v = jh_ld16(c, a); break; case 4: v = jh_ld32(c, a); break;
        case 16: { uint64_t lo = jh_ld64(c, a), hi = jh_ld64(c, a + 8); c->jit_vq[0] = lo; c->jit_vq[1] = hi; break; }
        default: v = jh_ld64(c, a); }
        if ((f >> 22) & 1u) v = (uint64_t)(int64_t)(int32_t)v;
    }
    if (rem) c->jit_refund = 0;
    return v;
}
static uint64_t jh_cond(x64cpu *c, uint64_t cc) { return (uint64_t)cond(c, (int)cc); }
static uint64_t jh_get_cf(x64cpu *c) { return (uint64_t)get_cf(c); }
/* bt and bsf/bsr set one flag and keep the others: as the interpreter does it; ret comes back for the host flags */
static uint64_t jh_setf(x64cpu *c, uint64_t mask, uint64_t val, uint64_t ret) { set_arith(c, (uint32_t)mask, (uint32_t)val); return ret; }

/* ---------------------------------------------------------------- the translator */
/* what the host's NZCV holds now. NZ_BT: C is the bit bt tested (CF); NZ_BSF: Z as bsf/bsr leave ZF;
 * NZ_FCMP: (u)comiss/sd, Z = ZF, C = !CF, V = PF (see x_comis) */
enum { NZ_NONE = 0, NZ_ADD, NZ_SUB, NZ_LOGIC, NZ_INCDEC, NZ_BT, NZ_BSF, NZ_FCMP };
typedef struct {
    jw w;
    x64cpu *c;
    const blk *e;
    int8_t host[16];                   /* guest register -> host register, -1 in c->r */
    uint16_t dirty;                    /* cached guest registers written and not yet stored */
    uint16_t cached;
    int nz;                            /* NZ_*: valid host flags from the last producer */
    uint64_t pc;                       /* the op's address, and the next one's */
    uint64_t next;
    int idx;
    /* vec 2: not a memory miss but an op to run through the interpreter (ra: its index, rv: a guest register it writes or -1) */
    struct { uint32_t *br1, *br2, *ret; int write, bytes, ra, rv, sign, rem, vec; uint64_t pc, next; uint16_t dirty; } slow[JIT_TRACE_OPS * 3];
    struct { uint32_t *br; uint64_t rip; uint16_t dirty; } xit[JIT_TRACE_OPS + 2 * JIT_TRACE_SEGS];   /* exits kept out of the straight path */
    int nxit;
    int segend, seam;                  /* the current block of the trace ends before this op index; its last op runs on into the next */
    uint64_t head_rip;                 /* the trace's start: a jump there stays in the translation (loop_jump) */
    uint32_t *loop_head;
    int head_n;
    uint16_t ever;                     /* cached guest registers written anywhere in the trace */
    uint8_t need[JIT_TRACE_OPS + 1];   /* the lazy flags must be in c before op i */
    uint8_t nzp[JIT_TRACE_OPS + 1];    /* NZ_* the host flags hold before op i */
    const blkop *ops;                  /* the block's ops, copied in front of its code */
    int nslow;
    int simd_live;                     /* c->simd_live is set on this path */
} jc;

static int jit_native(const blkop *o);
static int rm_load(jc *j, const blkop *o, int s, int rv);
/* a guest register for reading: its host register (or a scratch loaded from c->r) */
static int g_rd(jc *j, int g, int scratch)
{
    if (j->host[g] >= 0) return j->host[g];
    a_ldr_x(&j->w, scratch, RC, OFF(r) + 8u * (unsigned)g);
    return scratch;
}
/* the register to compute a guest register's new value in, and g_wr after it */
static int g_dst(jc *j, int g, int scratch) { return j->host[g] >= 0 ? j->host[g] : scratch; }
static void g_wr(jc *j, int g, int from, int s)
{
    if (j->host[g] >= 0) {
        if (from != j->host[g] || s == 32) a_mov(&j->w, j->host[g], from, s);   /* a 32-bit write zero-extends */
        j->dirty |= (uint16_t)(1u << g); j->ever |= (uint16_t)(1u << g);
    } else {
        if (s == 32) { a_mov(&j->w, IP1, from, 32); from = IP1; }
        a_str_x(&j->w, from, RC, OFF(r) + 8u * (unsigned)g);
    }
}
/* the written cached registers back to c->r (before a helper that can fault or read them, and at exits) */
static void store_dirty(jc *j, uint16_t mask)
{
    for (int g = 0; g < 16; g++) if ((mask >> g) & 1u) a_str_x(&j->w, j->host[g], RC, OFF(r) + 8u * (unsigned)g);
}
static void reload_cached(jc *j)
{
    for (int g = 0; g < 16; g++) if (j->host[g] >= 0) a_ldr_x(&j->w, j->host[g], RC, OFF(r) + 8u * (unsigned)g);
}
static void set_rip(jc *j, unsigned off, uint64_t v) { a_mov_imm(&j->w, IP1, v); a_str_x(&j->w, IP1, RC, off); }
/* before a helper that can fault: the ops after this one are given back then (blk_refund) */
static void set_refund(jc *j, int rem)
{
    a_str_x(&j->w, XZR, RC, OFF(blk_run));
    if (rem) { a_movz(&j->w, IP1, (unsigned)rem, 0, 0); a_str_w(&j->w, IP1, RC, OFF(jit_refund)); }
}
/* the effective address of a memory operand into rd */
static void ea(jc *j, const blkop *o, int rd)
{
    int b, x;
    if (o->ripr) a_mov_imm(&j->w, rd, j->next + (uint64_t)(int64_t)o->disp);
    else
    if (o->base != FC_NOREG && o->index != FC_NOREG) {
        b = g_rd(j, o->base, T2); x = g_rd(j, o->index, T3);
        a_add_lsl(&j->w, rd, b, x, o->scale);
        a_addk(&j->w, rd, rd, o->disp, IP1);
    } else if (o->base != FC_NOREG) {
        b = g_rd(j, o->base, T2);
        a_addk(&j->w, rd, b, o->disp, IP1);
    } else if (o->index != FC_NOREG) {
        x = g_rd(j, o->index, T3);
        a_lsl_i(&j->w, 64, rd, x, o->scale);
        a_addk(&j->w, rd, rd, o->disp, IP1);
    } else a_mov_imm(&j->w, rd, (uint64_t)(int64_t)o->disp);
    if (o->seg) {                                       /* fs:/gs: (TLS) */
        a_ldr_x(&j->w, IP1, RC, o->seg == X86_FS + 1 ? OFF(fs_base) : OFF(gs_base));
        a_rrr(&j->w, OP_ADD, 64, rd, rd, IP1);
    }
}
/* memory through the TLB; misses and page-crossing accesses go to an out-of-line call of the core's own
 * accessor. Uses x8, x16, x17; leaves the host flags alone (the slow path saves them). */
static void mem_access(jc *j, int write, int bytes, int ra, int rv, int sign)
{
    jw *w = &j->w;
    uint32_t enc;
    unsigned tag = write ? OFF(tlb_wtag) : OFF(tlb_rtag), ptr = write ? OFF(tlb_wptr) : OFF(tlb_rptr);
    uint32_t *miss1, *miss2 = NULL;
    a_ubfm(w, 64, IP0, ra, 12, 19);                     /* (a >> 12) & 255 */
    a_add_lsl(w, IP0, RC, IP0, 3);
    a_ldr_x(w, IP1, IP0, tag);
    (void)a_logimm(~(uint64_t)X86_PAGE_MASK, 64, &enc);
    a_logi(w, OPL_AND, 64, T8, ra, enc);
    (void)a_logimm(1, 64, &enc);
    a_logi(w, OPL_ORR, 64, T8, T8, enc);
    a_rrr(w, OP_EOR, 64, IP1, IP1, T8);
    miss1 = a_cbnz_fix(w, IP1, 1);
    (void)a_logimm(X86_PAGE_MASK, 32, &enc);
    a_logi(w, OPL_AND, 32, T8, ra, enc);                 /* the offset in the page */
    if (bytes > 1) { a_rri(w, OPI_ADD, 32, IP1, T8, (unsigned)bytes - 1u); miss2 = a_tbnz_fix(w, IP1, 12); }
    a_ldr_x(w, IP0, IP0, ptr);
    if (write) a_str_r(w, bytes, rv, IP0, T8);
    else {
        a_ldr_r(w, bytes, rv, IP0, T8);
        if (sign) a_sbfm(w, 64, rv, rv, 0, 31);            /* movsxd */
    }
    if (j->nslow < (int)(sizeof j->slow / sizeof j->slow[0])) {
        int k = j->nslow++;
        j->slow[k].br1 = miss1; j->slow[k].br2 = miss2; j->slow[k].ret = w->p;
        j->slow[k].write = write; j->slow[k].bytes = bytes; j->slow[k].ra = ra; j->slow[k].rv = rv; j->slow[k].sign = sign; j->slow[k].vec = 0;
        j->slow[k].pc = j->pc; j->slow[k].next = j->next; j->slow[k].dirty = j->dirty;
        j->slow[k].rem = j->segend - j->idx - 1;
    } else w->fail = 1;
}
/* a 16-byte operand: NEON register v at [ra] */
static void mem_access_v(jc *j, int write, int ra, int v)
{
    jw *w = &j->w;
    uint32_t enc;
    unsigned tag = write ? OFF(tlb_wtag) : OFF(tlb_rtag), ptr = write ? OFF(tlb_wptr) : OFF(tlb_rptr);
    uint32_t *miss1, *miss2;
    a_ubfm(w, 64, IP0, ra, 12, 19);
    a_add_lsl(w, IP0, RC, IP0, 3);
    a_ldr_x(w, IP1, IP0, tag);
    (void)a_logimm(~(uint64_t)X86_PAGE_MASK, 64, &enc);
    a_logi(w, OPL_AND, 64, T8, ra, enc);
    (void)a_logimm(1, 64, &enc);
    a_logi(w, OPL_ORR, 64, T8, T8, enc);
    a_rrr(w, OP_EOR, 64, IP1, IP1, T8);
    miss1 = a_cbnz_fix(w, IP1, 1);
    (void)a_logimm(X86_PAGE_MASK, 32, &enc);
    a_logi(w, OPL_AND, 32, T8, ra, enc);
    a_rri(w, OPI_ADD, 32, IP1, T8, 15u);
    miss2 = a_tbnz_fix(w, IP1, 12);
    a_ldr_x(w, IP0, IP0, ptr);
    a_vmem_r(w, write, v, IP0, T8);
    if (j->nslow < (int)(sizeof j->slow / sizeof j->slow[0])) {
        int k = j->nslow++;
        j->slow[k].br1 = miss1; j->slow[k].br2 = miss2; j->slow[k].ret = w->p;
        j->slow[k].write = write; j->slow[k].bytes = 16; j->slow[k].ra = ra; j->slow[k].rv = v; j->slow[k].sign = 0; j->slow[k].vec = 1;
        j->slow[k].pc = j->pc; j->slow[k].next = j->next; j->slow[k].dirty = j->dirty;
        j->slow[k].rem = j->segend - j->idx - 1;
    } else w->fail = 1;
}
/* The out-of-line misses: x0-x3 and the host flags are kept (the translation may hold values there), the
 * written cached registers and rip go to c, then the core's accessor, which faults as the interpreter does. */
static void emit_slow(jc *j)
{
    jw *w = &j->w;
    for (int k = 0; k < j->nslow; k++) {
        int rv = j->slow[k].rv, ra = j->slow[k].ra, g;
        uint64_t m = 0;
        fix_to(j->slow[k].br1, w->p);
        fix_to(j->slow[k].br2, w->p);
        for (g = 0; g < 16; g++) if ((j->slow[k].dirty >> g) & 1u) m |= (uint64_t)(16u | (unsigned)g) << (5 * (j->host[g] - 20));
        if (j->slow[k].vec == 2) {
            a_mov_imm(w, IP0, (uint64_t)(uintptr_t)&j->ops[ra]);
            E(w, 0x94000000u | ((uint32_t)(jit_slow - w->p) & 0x03FFFFFFu));
            E(w, (uint32_t)j->slow[k].pc);
            E(w, (uint32_t)(j->slow[k].pc >> 32));
            E(w, (uint32_t)(j->slow[k].next - j->slow[k].pc) | (uint32_t)j->slow[k].rem << 8 | 31u << 16);
            E(w, (uint32_t)(m & 0x3FFFFFFFu));
            E(w, (uint32_t)(m >> 30));
            if (rv >= 0 && j->host[rv] >= 0) a_ldr_x(w, j->host[rv], RC, OFF(r) + 8u * (unsigned)rv);
            a_b_to(w, j->slow[k].ret);
            continue;
        }
        a_mov(w, IP0, ra, 64);
        if (j->slow[k].vec) { if (j->slow[k].write) a_vmem(w, 1, rv, OFF(jit_vq)); }
        else if (j->slow[k].write) a_mov(w, IP1, rv, 64);
        E(w, 0x94000000u | ((uint32_t)(jit_slow - w->p) & 0x03FFFFFFu));   /* bl jit_slow: x30 = the words below */
        E(w, (uint32_t)j->slow[k].pc);
        E(w, (uint32_t)(j->slow[k].pc >> 32));
        E(w, (uint32_t)(j->slow[k].next - j->slow[k].pc) | (uint32_t)j->slow[k].rem << 8 | (uint32_t)j->slow[k].bytes << 16 |
             (uint32_t)j->slow[k].write << 21 | (uint32_t)j->slow[k].sign << 22);
        E(w, (uint32_t)(m & 0x3FFFFFFFu));
        E(w, (uint32_t)(m >> 30));
        if (j->slow[k].vec) { if (!j->slow[k].write) a_vmem(w, 0, rv, OFF(jit_vq)); }
        else if (!j->slow[k].write) a_mov(w, rv, IP0, 64);
        a_b_to(w, j->slow[k].ret);
    }
}
/* the lazy flags of a translated producer: lf_op/lf_sz, lf_res, lf_a, lf_b */
static void store_lf(jc *j, int op, int s, int rr, int ra, int rb)
{
    jw *w = &j->w;
    if (OFF(lf_sz) == OFF(lf_op) + 4u && OFF(lf_op) < 248u) {
        a_mov_imm(w, IP1, (uint64_t)(uint32_t)op | (uint64_t)(uint32_t)s << 32);
        a_stur_x(w, IP1, RC, (int)OFF(lf_op));
    } else {
        a_movz(w, IP1, (unsigned)op, 0, 0); a_str_w(w, IP1, RC, OFF(lf_op));
        a_movz(w, IP1, (unsigned)s, 0, 0); a_str_w(w, IP1, RC, OFF(lf_sz));
    }
    a_str_x(w, rr, RC, OFF(lf_res));
    a_str_x(w, ra, RC, OFF(lf_a));
    a_str_x(w, rb, RC, OFF(lf_b));
}
/* x86 condition -> host condition for the producer in NZCV, -1 when it cannot be mapped */
static int map_cc(int nz, int cc)
{
    static const int8_t sub[16] = { C_VS, C_VC, C_LO, C_HS, C_EQ, C_NE, C_LS, C_HI, C_MI, C_PL, -1, -1, C_LT, C_GE, C_LE, C_GT };
    static const int8_t add[16] = { C_VS, C_VC, C_HS, C_LO, C_EQ, C_NE, -1, -1, C_MI, C_PL, -1, -1, C_LT, C_GE, C_LE, C_GT };
    static const int8_t logic[16] = { -1, -1, -1, -1, C_EQ, C_NE, C_EQ, C_NE, C_MI, C_PL, -1, -1, C_LT, C_GE, C_LE, C_GT };
    static const int8_t incdec[16] = { C_VS, C_VC, -1, -1, C_EQ, C_NE, -1, -1, C_MI, C_PL, -1, -1, C_LT, C_GE, C_LE, C_GT };
    static const int8_t fcmp[16] = { -1, -1, C_LO, C_HS, C_EQ, C_NE, C_LS, C_HI, -1, -1, C_VS, C_VC, -1, -1, C_EQ, C_NE };   /* OF = SF = 0 */
    switch (nz) {
    case NZ_SUB: return sub[cc];
    case NZ_ADD: return add[cc];
    case NZ_LOGIC: return logic[cc];
    case NZ_INCDEC: return incdec[cc];
    case NZ_BT: return cc == 2 ? C_HS : cc == 3 ? C_LO : -1;
    case NZ_BSF: return cc == 4 ? C_EQ : cc == 5 ? C_NE : -1;
    case NZ_FCMP: return fcmp[cc];
    default: return -1;
    }
}
/* a guest register's value as an operand of size s into a register (an immediate: materialised) */
static int imm_reg(jc *j, int64_t v, int s, int scratch) { a_mov_imm(&j->w, scratch, s == 64 ? (uint64_t)v : (uint64_t)(uint32_t)v); return scratch; }
/* r = a OP b with flags; aop as x86 (0 add, 1 or, 4 and, 5 sub, 6 xor, 7 cmp). live: store lazy flags.
   b is a register, or (bimm) an immediate. Returns the register with the result (T0 unless no store). */
static int j_alu(jc *j, int aop, int s, int ra, int rb, int bimm, int64_t imm, int rr, int live)
{
    jw *w = &j->w;
    uint32_t enc;
    int lf = (aop == 0) ? LF_ADD : (aop == 5 || aop == 7) ? LF_SUB : LF_LOGIC;
    if (bimm) {
        uint64_t m = s == 64 ? ~0ull : 0xFFFFFFFFull, v = (uint64_t)imm & m;
        if ((aop == 0 || aop == 5 || aop == 7) && v < 4096u) {
            a_rri(w, aop == 0 ? OPI_ADDS : OPI_SUBS, s, rr, ra, (unsigned)v);
            if (live) { rb = imm_reg(j, (int64_t)v, s, T1); }
        } else if ((aop == 1 || aop == 4 || aop == 6) && a_logimm(v, s, &enc)) {
            a_logi(w, aop == 1 ? OPL_ORR : aop == 4 ? OPL_ANDS : OPL_EOR, s, rr, ra, enc);
            if (live) rb = imm_reg(j, (int64_t)v, s, T1);
        } else { rb = imm_reg(j, (int64_t)v, s, T1); bimm = 0; }
    }
    if (!bimm) {
        uint32_t op = aop == 0 ? OP_ADDS : (aop == 5 || aop == 7) ? OP_SUBS : aop == 1 ? OP_ORR : aop == 4 ? OP_ANDS : OP_EOR;
        a_rrr(w, op, s, rr, ra, rb);
    }
    if (aop == 1 || aop == 6) a_rrr(w, OP_ANDS, s, XZR, rr, rr);   /* orr/eor leave NZCV: tst the result */
    j->nz = lf == LF_ADD ? NZ_ADD : lf == LF_SUB ? NZ_SUB : NZ_LOGIC;
    if (live) store_lf(j, lf, s, rr, ra, rb);
    return rr;
}
/* 8 and 16 bits: both operands at the top of a 32-bit register, so that ADDS/SUBS/ANDS leave NZCV as the
   x86 op of that size leaves its flags. The result (masked) in x0; uses x1, x2. rb must not be x2. */
static int j_alu_small(jc *j, int aop, int s, int ra, int rb, int bimm, int64_t imm, int live)
{
    jw *w = &j->w;
    unsigned sh = 32u - (unsigned)s;
    int lf = (aop == 0) ? LF_ADD : (aop == 5 || aop == 7) ? LF_SUB : LF_LOGIC;
    a_lsl_i(w, 32, T2, ra, sh);
    if (bimm) a_mov_imm(w, T1, ((uint64_t)imm & (s == 8 ? 0xFFu : 0xFFFFu)) << sh);
    else a_lsl_i(w, 32, T1, rb, sh);
    a_rrr(w, aop == 0 ? OP_ADDS : (aop == 5 || aop == 7) ? OP_SUBS : aop == 1 ? OP_ORR : aop == 4 ? OP_ANDS : OP_EOR, 32, T0, T2, T1);
    if (aop == 1 || aop == 6) a_rrr(w, OP_ANDS, 32, XZR, T0, T0);
    j->nz = lf == LF_ADD ? NZ_ADD : lf == LF_SUB ? NZ_SUB : NZ_LOGIC;
    a_lsr_i(w, 32, T0, T0, sh);
    if (live) { a_lsr_i(w, 32, T2, T2, sh); a_lsr_i(w, 32, T1, T1, sh); store_lf(j, lf, s, T0, T2, T1); }
    return T0;
}
/* adc/sbb, the carry in: 0 when the host's C already holds it the way ADCS/SBCS want it; else it is put
   into c->lf_cf (through get_cf when the host flags do not say) and j_adc sets C from there */
static int adc_pre(jc *j, int aop, int live)
{
    jw *w = &j->w;
    int want = aop == 2 ? NZ_ADD : NZ_SUB;
    if (j->nz == want) {
        if (live) { a_cset(w, IP0, aop == 2 ? C_HS : C_LO); a_str_x(w, IP0, RC, OFF(lf_cf)); }
        return 0;
    }
    if (j->nz == NZ_ADD) a_cset(w, IP0, C_HS);
    else if (j->nz == NZ_SUB) a_cset(w, IP0, C_LO);
    else if (j->nz == NZ_LOGIC) a_movz(w, IP0, 0, 0, 1);
    else { a_mov(w, T0, RC, 64); a_call(w, (const void *)jh_get_cf); a_mov(w, IP0, T0, 64); }
    a_str_x(w, IP0, RC, OFF(lf_cf));
    return 1;
}
static int j_adc(jc *j, int aop, int s, int ra, int rb, int bimm, int64_t imm, int cmode, int live)
{
    jw *w = &j->w;
    if (bimm) rb = imm_reg(j, imm, s, T1);
    if (cmode) {
        a_ldr_x(w, IP0, RC, OFF(lf_cf));
        if (aop == 2) a_rri(w, OPI_SUBS, 32, XZR, IP0, 1);        /* C = cf */
        else a_rrr(w, OP_SUBS, 32, XZR, XZR, IP0);                /* C = !cf: SBCS subtracts the inverted carry */
    }
    E(w, (aop == 2 ? 0x3A000000u : 0x7A000000u) | SF(s) | (uint32_t)rb << 16 | (uint32_t)ra << 5 | T0);
    j->nz = aop == 2 ? NZ_ADD : NZ_SUB;
    if (live) store_lf(j, aop == 2 ? LF_ADC : LF_SBB, s, T0, ra, rb);
    return T0;
}
/* exit the block with c->eip = v (and the written registers stored). The jump is linked to v's translation
 * later (jit_run): until then it goes on to the next instruction, which reports itself in c->jit_link. */
static void exit_to(jc *j, uint64_t v, uint16_t dirty)
{
    jw *w = &j->w;
    uint32_t *site;
    store_dirty(j, dirty);
    set_rip(j, OFF(eip), v);
    site = w->p;
    E(w, 0x14000001u);                                   /* b .+4: the link */
    E(w, 0x10000000u | ((uint32_t)-1 & 0x7FFFFu) << 5 | T0);   /* adr x0, site */
    a_str_x(w, T0, RC, OFF(jit_link));
    a_b_to(w, jit_exit);
    (void)site;
}
static void exit_to_reg(jc *j, int r)
{
    if (r == IP0 || r == IP1) { a_mov(&j->w, T3, r, 64); r = T3; }
    store_dirty(j, j->dirty);
    a_str_x(&j->w, r, RC, OFF(eip));
    a_mov(&j->w, T0, r, 64);
    a_b_to(&j->w, jit_disp);
}
/* a jump to the trace's own start: the registers stay where they are. The first block is charged as its
   chain entry charges it; chaining off or the budget short leaves the usual way. Keeps NZCV, uses x16. */
static void loop_jump(jc *j, uint16_t dirty)
{
    jw *w = &j->w;
    uint32_t *b1, *b2;
    a_ldr_w(w, IP0, RC, OFF(jit_break));
    b1 = a_cbnz_fix(w, IP0, 0);
    a_ldr_w(w, IP0, RC, OFF(left));
    a_rri(w, OPI_SUB, 32, IP0, IP0, (unsigned)j->head_n);
    b2 = a_tbnz_fix(w, IP0, 31);
    a_str_w(w, IP0, RC, OFF(left));
    a_b_to(w, j->loop_head);
    fix_to(b1, w->p); fix_to(b2, w->p);
    exit_to(j, j->head_rip, dirty);
    jit_loops++;
}
static void leave_to(jc *j, uint64_t v, uint16_t dirty) { if (v == j->head_rip && j->loop_head) loop_jump(j, dirty); else exit_to(j, v, dirty); }
/* an exit emitted after the straight path: br branches there */
static void add_xit(jc *j, uint32_t *br, uint64_t rip)
{
    if (j->nxit < (int)(sizeof j->xit / sizeof j->xit[0])) { j->xit[j->nxit].br = br; j->xit[j->nxit].rip = rip; j->xit[j->nxit].dirty = j->dirty; j->nxit++; }
    else j->w.fail = 1;
}
/* between two blocks of a trace: the next one is charged; chaining off or the budget short ends here */
static void seam(jc *j, uint64_t rip, int n)
{
    jw *w = &j->w;
    uint32_t *ok;
    a_ldr_w(w, IP0, RC, OFF(jit_break));
    add_xit(j, a_cbnz_fix(w, IP0, 0), rip);
    a_ldr_w(w, IP0, RC, OFF(left));
    a_rri(w, OPI_SUB, 32, IP0, IP0, (unsigned)n);
    ok = w->p; E(w, 0x36000000u | 31u << 19 | IP0);       /* tbz w16, #31, ok */
    add_xit(j, a_b_fix(w), rip);
    fix_to(ok, w->p);
    a_str_w(w, IP0, RC, OFF(left));
}
/* push v (a host register): rsp -= 8, then the store, as push() */
static void push_reg(jc *j, int v)
{
    int sp = g_rd(j, X64_RSP, T2), nsp = g_dst(j, X64_RSP, T2);
    if (v != T1) { a_mov(&j->w, T1, v, 64); v = T1; }
    a_rri(&j->w, OPI_SUB, 64, nsp, sp, 8);
    g_wr(j, X64_RSP, nsp, 64);
    sp = g_rd(j, X64_RSP, T2);
    mem_access(j, 1, 8, sp, v, 0);
}
/* pop into T0: the load, then rsp += 8, as pop() */
static void pop_t0(jc *j)
{
    int sp = g_rd(j, X64_RSP, T2), nsp;
    mem_access(j, 0, 8, sp, T0, 0);
    sp = g_rd(j, X64_RSP, T2);
    nsp = g_dst(j, X64_RSP, T2);
    a_rri(&j->w, OPI_ADD, 64, nsp, sp, 8);
    g_wr(j, X64_RSP, nsp, 64);
}
/* an op left to the interpreter: written registers to c->r, the call, everything cached loaded again */
static void gen_op(jc *j, const blkop *o, int remaining)
{
    jw *w = &j->w;
    uint32_t *jumped;
    store_dirty(j, j->dirty);
    j->dirty = 0;
    set_rip(j, OFF(cur_eip), j->pc);
    set_rip(j, OFF(eip), j->next);
    set_refund(j, remaining);
    a_mov(w, T0, RC, 64);
    a_mov_imm(w, T1, (uint64_t)(uintptr_t)&j->ops[j->idx]);
    a_call(w, (const void *)jh_gen);
    if (remaining) a_str_w(w, XZR, RC, OFF(jit_refund));
    reload_cached(j);
    j->nz = NZ_NONE;
    jumped = a_cbnz_fix(w, T0, 1);
    {   /* jumped: the block ends here; the ops after it were charged, give them back */
        uint32_t *over = a_b_fix(w);
        fix_to(jumped, w->p);
        if (remaining) {
            a_ldr_w(w, T1, RC, OFF(left));
            a_rri(w, OPI_ADD, 32, T1, T1, (unsigned)remaining);
            a_str_w(w, T1, RC, OFF(left));
        }
        a_b_to(w, jit_exit);
        fix_to(over, w->p);
    }
}
/* what an instruction does with the arithmetic flags, as the processor defines it: nothing, it reads some
   (or keeps some, which is the same to a producer before it), or it sets all of them without reading */
enum { FU_NEUTRAL, FU_READ, FU_KILL };
static int flag_use(const blkop *o)
{
    switch (o->kind) {
    case FC_JCC: case FC_SETCC: case FC_CMOV: case FC_INCDEC: return FU_READ;
    case FC_ALU_RR: case FC_ALU_RI: case FC_ALU_RM_R: case FC_ALU_R_RM: case FC_GRP1: case FC_ALU_ACC:
        return o->aop == 2 || o->aop == 3 ? FU_READ : FU_KILL;
    case FC_TEST_RR: case FC_TEST: case FC_TEST_I: case FC_TEST_ACC: case FC_IMUL: return FU_KILL;
    case FC_NOTNEG: return o->aop == 3 ? FU_KILL : FU_NEUTRAL;
    case FC_MULDIV: return o->aop < 6 ? FU_KILL : FU_NEUTRAL;
    case FC_SHIFT:
        if (o->cc) return FU_READ;                      /* a count of 0 keeps them */
        if (!(o->imm & (o->s >= 64 ? 63 : 31))) return FU_NEUTRAL;
        return o->aop >= 4 ? FU_KILL : FU_READ;         /* rotates keep ZF, SF... */
    case FC_SIMD: {                                     /* the plain SSE moves and arithmetic touch none */
        uint8_t op2 = o->cc;
        if ((op2 >= 0x10 && op2 <= 0x17) || (op2 >= 0x28 && op2 <= 0x2D) || (op2 >= 0x50 && op2 <= 0x7F) || op2 == 0xC2 ||
            (op2 >= 0xC4 && op2 <= 0xC6) || op2 >= 0xC8 || op2 == 0xAE || op2 == 0xC3) return FU_NEUTRAL;
        if (op2 == 0x2E || op2 == 0x2F || op2 == 0xB0 || op2 == 0xB1 || op2 == 0xC0 || op2 == 0xC1) return FU_KILL;   /* (u)comis, cmpxchg, xadd */
        return FU_READ; }                               /* bt and bsf keep the flags they do not set */
    case FC_REPLAY: case FC_UNSUP: case FC_NONE: return FU_READ;
    default: return FU_NEUTRAL;
    }
}
/* can the flags be read at rip before something sets them? Asks the block decoded there, if there is one */
static int flags_live_at(x64cpu *c, uint64_t rip)
{
    const blk *b = &g_blk[BLK_SLOT(rip)];
    int i;
    if (b->rip != rip || b->gen != g_blk_gen || b->mem_id != c->mem->id) return 1;
    for (i = 0; i < b->nop; i++) {
        int u = flag_use(&b->ops[i]);
        if (u == FU_KILL) return 0;
        if (u == FU_READ || fc_terminator(b->ops[i].kind)) return 1;
    }
    return 1;
}
/* an 8-bit operand in AH, CH, DH or BH (no REX, register 4..7)? reg/rm: which fields are registers of size s */
static int lo8(const blkop *o, int reg, int rm)
{
    if (o->s != 8 || o->rex) return 1;
    if (reg && o->reg >= 4 && o->reg < 8) return 0;
    if (rm && o->isreg && o->rm >= 4 && o->rm < 8) return 0;
    return 1;
}
/* SSE forms the translation does itself with NEON and plain loads/stores on c->xmm: moves, bitwise ops,
 * integer arithmetic, shifts and shuffles of the xmm registers. No FP arithmetic (rounding mode, NaN results
 * and the MXCSR flags stay with the interpreter's engine), no MMX. None of them touches the arithmetic
 * flags; v0-v2 are scratch. j NULL: only asks whether o is one of them. */
#define XO(n) (OFF(xmm) + 16u * (unsigned)(n))
static void simd_mark(jc *j) { if (!j->simd_live) { a_movz(&j->w, IP1, 1, 0, 0); a_str_w(&j->w, IP1, RC, OFF(simd_live)); j->simd_live = 1; } }
static void v_src(jc *j, const blkop *o, int v)        /* the xmm/m128 operand into v */
{
    if (o->isreg) a_vmem(&j->w, 0, v, XO(o->rm));
    else { ea(j, o, T3); mem_access_v(j, 0, T3, v); }
}
static void x_zero(jc *j, int x) { a_str_x(&j->w, XZR, RC, XO(x)); a_str_x(&j->w, XZR, RC, XO(x) + 8u); }
/* SSE arithmetic as the host's own. The host rounds to nearest (a translation holding such ops is only
 * entered while MXCSR does too, see jit_fp_rc) and the two agree on every result that is a number; where the
 * result is a NaN (x86 picks another operand, and another default NaN) or a conversion leaves the range, the
 * op is run again by the interpreter before anything is stored (fp_slow). The MXCSR flags are not kept, as
 * the interpreter does not keep them. */
static void x_ldl(jw *w, int dbl, int v, unsigned off) { E(w, (dbl ? 0xFD400000u | (off / 8u) << 10 : 0xBD400000u | (off / 4u) << 10) | (uint32_t)RC << 5 | (uint32_t)v); }
static void x_stl(jw *w, int dbl, int v, unsigned off) { E(w, (dbl ? 0xFD000000u | (off / 8u) << 10 : 0xBD000000u | (off / 4u) << 10) | (uint32_t)RC << 5 | (uint32_t)v); }
/* the source operand into v: all of it, or (scal) its low element with the rest of v zero */
static void f_src(jc *j, const blkop *o, int scal, int dbl, int v)
{
    if (!scal) { v_src(j, o, v); return; }
    if (o->isreg) { x_ldl(&j->w, dbl, v, XO(o->rm)); return; }
    ea(j, o, T3); mem_access(j, 0, dbl ? 8 : 4, T3, T0, 0);
    E(&j->w, (dbl ? 0x9E670000u : 0x1E270000u) | (uint32_t)T0 << 5 | (uint32_t)v);     /* fmov */
}
/* a branch taken when v holds a NaN (scal: in its low element); leaves the host flags, uses v2 and x16 */
static uint32_t *f_nan(jw *w, int scal, int dbl, int v)
{
    uint32_t d = dbl ? 0x00400000u : 0u;
    if (scal) {
        E(w, 0x5E20E400u | d | (uint32_t)v << 16 | (uint32_t)v << 5 | 2u);              /* fcmeq s2, v, v */
        E(w, (dbl ? 0x9E660000u : 0x1E260000u) | 2u << 5 | (uint32_t)IP0);
        return a_cbz_fix(w, IP0, dbl);
    }
    E(w, 0x4E20E400u | d | (uint32_t)v << 16 | (uint32_t)v << 5 | 2u);
    if (dbl) {
        E(w, 0x5EF1B800u | 2u << 5 | 2u);                                              /* addp d2, v2.2d: -2 when both are numbers */
        E(w, 0x9E660000u | 2u << 5 | (uint32_t)IP0);
        a_rri(w, OPI_ADD, 64, IP0, IP0, 2);
        return a_cbnz_fix(w, IP0, 1);
    }
    E(w, 0x6EB1A800u | 2u << 5 | 2u);                                                  /* uminv s2, v2.4s */
    E(w, 0x1E260000u | 2u << 5 | (uint32_t)IP0);
    return a_cbz_fix(w, IP0, 0);
}
/* the branches go to a rerun of the op by the interpreter, which comes back here; greg: a register it writes */
static void fp_slow(jc *j, uint32_t *br1, uint32_t *br2, int greg)
{
    if (j->nslow < (int)(sizeof j->slow / sizeof j->slow[0])) {
        int k = j->nslow++;
        j->slow[k].br1 = br1; j->slow[k].br2 = br2; j->slow[k].ret = j->w.p;
        j->slow[k].write = 0; j->slow[k].bytes = 31; j->slow[k].ra = j->idx; j->slow[k].rv = greg; j->slow[k].sign = 0; j->slow[k].vec = 2;
        j->slow[k].pc = j->pc; j->slow[k].next = j->next; j->slow[k].dirty = j->dirty;
        j->slow[k].rem = j->segend - j->idx - 1;
    } else j->w.fail = 1;
}
static int fp_do(jc *j, const blkop *o, int live)
{
    jw *w = j ? &j->w : NULL;
    unsigned pf = o->aop & 7u, op = o->cc, ib = (unsigned)(o->imm >> 8) & 255u;
    int W = (o->rex & 8) != 0, r = o->reg, m = o->rm, a;
    int dbl = pf == 1 || pf == 2, scal = pf == 2 || pf == 4;
    uint32_t d = dbl ? 0x00400000u : 0u, *b1, *b2, enc;
#define Q do { if (!j) return 1; simd_mark(j); } while (0)
#define DST(v) do { if (scal) x_ldl(w, dbl, v, XO(r)); else a_vmem(w, 0, v, XO(r)); } while (0)
#define PUT(v) do { if (scal) x_stl(w, dbl, v, XO(r)); else a_vmem(w, 1, v, XO(r)); } while (0)
    switch (op) {
    case 0x51: case 0x58: case 0x59: case 0x5C: case 0x5E:      /* sqrt add mul sub div, ps/ss/pd/sd */
        if (!jit_fp_rc) return 0;
        Q; f_src(j, o, scal, dbl, 1);
        if (op == 0x51) E(w, (scal ? 0x1E21C000u : 0x6EA1F800u) | d | 1u << 5);
        else {
            DST(0);
            if (scal) E(w, (op == 0x58 ? 0x1E202800u : op == 0x5C ? 0x1E203800u : op == 0x59 ? 0x1E200800u : 0x1E201800u) | d | 1u << 16);
            else E(w, (op == 0x58 ? 0x4E20D400u : op == 0x5C ? 0x4EA0D400u : op == 0x59 ? 0x6E20DC00u : 0x6E20FC00u) | d | 1u << 16);
        }
        b1 = f_nan(w, scal, dbl, 0);
        PUT(0);
        fp_slow(j, b1, NULL, -1);
        return 1;
    case 0x5D: case 0x5F:                                       /* min max: the second operand unless the first is less/greater */
        Q; f_src(j, o, scal, dbl, 1); DST(0);
        E(w, 0x6EA0E400u | d | (op == 0x5D ? 0u << 16 | 1u << 5 : 1u << 16 | 0u << 5) | 2u);   /* fcmgt v2 = b > a / a > b */
        E(w, 0x6E601C00u | 1u << 16 | 0u << 5 | 2u);            /* bsl: v2 ? a : b */
        PUT(2);
        return 1;
    case 0xC2: {                                                /* cmpps/ss/pd/sd */
        unsigned pred = ib & 7u; int inv = (pred & 3u) == 3u ? !(pred & 4u) : (pred & 4u) != 0;
        Q; f_src(j, o, scal, dbl, 1); DST(0);
        switch (pred & 3u) {
        case 0: E(w, 0x4E20E400u | d | 1u << 16 | 0u << 5 | 2u); break;                 /* fcmeq */
        case 1: E(w, 0x6EA0E400u | d | 0u << 16 | 1u << 5 | 2u); break;                 /* b > a */
        case 2: E(w, 0x6E20E400u | d | 0u << 16 | 1u << 5 | 2u); break;                 /* b >= a */
        default:                                                                        /* ordered: a >= b or b > a */
            E(w, 0x6E20E400u | d | 1u << 16 | 0u << 5 | 2u);
            E(w, 0x6EA0E400u | d | 0u << 16 | 1u << 5 | 0u);
            E(w, 0x4EA01C00u | 0u << 16 | 2u << 5 | 2u);
            break;
        }
        if (inv) E(w, 0x6E205800u | 2u << 5 | 2u);                                      /* mvn */
        PUT(2);
        return 1; }
    case 0x14: case 0x15:                                       /* unpcklps/pd, unpckhps/pd */
        if (pf & 6) return 0;
        Q; v_src(j, o, 1); a_vmem(w, 0, 0, XO(r));
        E(w, (op == 0x14 ? 0x4E803800u : 0x4E807800u) | d | 1u << 16);
        a_vmem(w, 1, 0, XO(r));
        return 1;
    case 0x50:                                                  /* movmskps/pd r32, xmm */
        if ((pf & 6) || !o->isreg) return 0;
        Q; a_vmem(w, 0, 0, XO(m));
        if (dbl) E(w, 0x6F410400u); else { E(w, 0x6F210400u); E(w, 0x6F611400u); }      /* ushr #63 | ushr .4s #31, usra .2d #31 */
        E(w, 0x0E013C00u | (uint32_t)T0); E(w, 0x0E113C00u | (uint32_t)T1);
        E(w, 0x2A000000u | (uint32_t)T1 << 16 | (dbl ? 1u : 2u) << 10 | (uint32_t)T0 << 5 | (uint32_t)T0);
        g_wr(j, r, T0, 64);
        return 1;
    case 0x2E: case 0x2F:                                       /* (u)comiss/sd: Z = ZF, C = !CF, V = PF */
        if (pf & 6) return 0;
        Q; f_src(j, o, 1, dbl, 1); x_ldl(w, dbl, 0, XO(r));
        E(w, 0x1E202000u | d | 1u << 16);                       /* fcmp: unordered comes as C and V */
        E(w, 0x1E200405u | d | 1u << 16 | (uint32_t)C_VC << 12);   /* fccmp ..., #0101, vc: unordered becomes Z and V */
        j->nz = NZ_FCMP;
        if (live) {                                             /* into eflags, as set_arith(c, X86_ARITH, ...) */
            a_cset(w, T0, C_LO); a_cset(w, T1, C_VS); a_cset(w, T2, C_EQ);
            E(w, 0x2A000000u | (uint32_t)T1 << 16 | 2u << 10 | (uint32_t)T0 << 5 | (uint32_t)T0);
            E(w, 0x2A000000u | (uint32_t)T2 << 16 | 6u << 10 | (uint32_t)T0 << 5 | (uint32_t)T0);
            (void)a_logimm(2, 32, &enc); a_logi(w, OPL_ORR, 32, T0, T0, enc);
            a_ldr_w(w, IP0, RC, OFF(eflags));
            a_mov_imm(w, IP1, X86_ARITH);
            a_rrr(w, 0x0A200000u, 32, IP0, IP0, IP1);           /* bic */
            a_rrr(w, OP_ORR, 32, IP0, IP0, T0);
            a_str_w(w, IP0, RC, OFF(eflags));
            a_str_w(w, XZR, RC, OFF(lf_op));
        }
        return 1;
    case 0x2A:                                                  /* cvtsi2ss/sd xmm, r/m32/64 */
        if (!scal || (!jit_fp_rc && !(dbl && !W))) return 0;
        Q; a = rm_load(j, o, W ? 64 : 32, T0);
        E(w, 0x1E220000u | (W ? 0x80000000u : 0u) | d | (uint32_t)a << 5);
        x_stl(w, dbl, 0, XO(r));
        return 1;
    case 0x2C: case 0x2D: {                                     /* cvttss/sd2si, cvtss/sd2si r32/64 */
        int s = W ? 64 : 32;
        if (!scal || (op == 0x2D && !jit_fp_rc)) return 0;
        Q; f_src(j, o, 1, dbl, 1);
        b1 = f_nan(w, 1, dbl, 1);
        E(w, (op == 0x2C ? 0x1E380000u : 0x1E200000u) | (W ? 0x80000000u : 0u) | d | 1u << 5 | (uint32_t)T0);
        E(w, 0x4A800000u | SF(s) | (uint32_t)T0 << 16 | (uint32_t)(s - 1) << 10 | (uint32_t)T0 << 5 | (uint32_t)IP0);   /* eor x16, x0, x0, asr: the largest number */
        a_rri(w, OPI_ADD, s, IP0, IP0, 1);                      /* when the host saturated */
        b2 = a_tbnz_fix(w, IP0, (unsigned)(s - 1));
        g_wr(j, r, T0, 64);
        fp_slow(j, b1, b2, r);
        return 1; }
    case 0x5A:
        if (pf == 4) {                                          /* cvtss2sd */
            Q; f_src(j, o, 1, 0, 1); b1 = f_nan(w, 1, 0, 1);
            E(w, 0x1E22C000u | 1u << 5); x_stl(w, 1, 0, XO(r));
            fp_slow(j, b1, NULL, -1);
            return 1;
        }
        if (pf == 2) {                                          /* cvtsd2ss */
            if (!jit_fp_rc) return 0;
            Q; f_src(j, o, 1, 1, 1); b1 = f_nan(w, 1, 1, 1);
            E(w, 0x1E624000u | 1u << 5); x_stl(w, 0, 0, XO(r));
            fp_slow(j, b1, NULL, -1);
            return 1;
        }
        if (pf == 0) {                                          /* cvtps2pd xmm, xmm/m64 */
            Q; f_src(j, o, 1, 1, 1); b1 = f_nan(w, 0, 0, 1);
            E(w, 0x0E617800u | 1u << 5); a_vmem(w, 1, 0, XO(r));
            fp_slow(j, b1, NULL, -1);
            return 1;
        }
        return 0;
    case 0x5B:
        if (pf == 0) {                                          /* cvtdq2ps */
            if (!jit_fp_rc) return 0;
            Q; v_src(j, o, 1); E(w, 0x4E21D800u | 1u << 5); a_vmem(w, 1, 0, XO(r));
            return 1;
        }
        if (pf != 1 && pf != 4) return 0;                       /* cvtps2dq, cvttps2dq */
        if (pf == 1 && !jit_fp_rc) return 0;
        Q; v_src(j, o, 1); b1 = f_nan(w, 0, 0, 1);
        E(w, (pf == 4 ? 0x4EA1B800u : 0x4E21A800u) | 1u << 5);
        E(w, 0x4F210400u | 0u << 5 | 2u); E(w, 0x6E201C00u | 0u << 16 | 2u << 5 | 2u);   /* sshr #31, eor: the largest number in a lane */
        E(w, 0x6EB0A800u | 2u << 5 | 2u); E(w, 0x1E260000u | 2u << 5 | (uint32_t)IP0);  /* umaxv, fmov */
        a_rri(w, OPI_ADD, 32, IP0, IP0, 1);
        b2 = a_tbnz_fix(w, IP0, 31);
        a_vmem(w, 1, 0, XO(r));
        fp_slow(j, b1, b2, -1);
        return 1;
    case 0xE6:                                                  /* cvtdq2pd xmm, xmm/m64: exact */
        if (pf != 4) return 0;
        Q; f_src(j, o, 1, 1, 1);
        E(w, 0x0F20A400u | 1u << 5 | 1u); E(w, 0x4E61D800u | 1u << 5);
        a_vmem(w, 1, 0, XO(r));
        return 1;
    case 0xC6:                                                  /* shufpd */
        if (pf != 1) return 0;
        Q; v_src(j, o, 1); a_vmem(w, 0, 0, XO(r));
        E(w, 0x6E000400u | 8u << 16 | ((ib & 1u) << 3) << 11 | 0u << 5 | 2u);
        E(w, 0x6E000400u | 0x18u << 16 | (((ib >> 1) & 1u) << 3) << 11 | 1u << 5 | 2u);
        a_vmem(w, 1, 2, XO(r));
        return 1;
    default: return 0;
    }
#undef Q
#undef DST
#undef PUT
}
static int simd_do(jc *j, const blkop *o, int live)
{
    static const struct { uint8_t op; uint32_t enc; } t3[] = {      /* 66 0F op: xmm = xmm OP xmm/m128, one NEON op */
        { 0xFC, 0x4E208400u }, { 0xFD, 0x4E608400u }, { 0xFE, 0x4EA08400u }, { 0xD4, 0x4EE08400u },     /* padd b w d q */
        { 0xF8, 0x6E208400u }, { 0xF9, 0x6E608400u }, { 0xFA, 0x6EA08400u }, { 0xFB, 0x6EE08400u },     /* psub */
        { 0x74, 0x6E208C00u }, { 0x75, 0x6E608C00u }, { 0x76, 0x6EA08C00u },                           /* pcmpeq */
        { 0x64, 0x4E203400u }, { 0x65, 0x4E603400u }, { 0x66, 0x4EA03400u },                           /* pcmpgt */
        { 0xD5, 0x4E609C00u },                                                                         /* pmullw */
        { 0xDA, 0x6E206C00u }, { 0xDE, 0x6E206400u }, { 0xEA, 0x4E606C00u }, { 0xEE, 0x4E606400u },     /* pminub pmaxub pminsw pmaxsw */
        { 0xDC, 0x6E200C00u }, { 0xDD, 0x6E600C00u }, { 0xD8, 0x6E202C00u }, { 0xD9, 0x6E602C00u },     /* paddus, psubus b w */
        { 0xEC, 0x4E200C00u }, { 0xED, 0x4E600C00u }, { 0xE8, 0x4E202C00u }, { 0xE9, 0x4E602C00u },     /* padds, psubs b w */
        { 0xE0, 0x6E201400u }, { 0xE3, 0x6E601400u },                                                   /* pavg b w */
        { 0x60, 0x4E003800u }, { 0x61, 0x4E403800u }, { 0x62, 0x4E803800u }, { 0x6C, 0x4EC03800u },     /* punpckl */
        { 0x68, 0x4E007800u }, { 0x69, 0x4E407800u }, { 0x6A, 0x4E807800u }, { 0x6D, 0x4EC07800u } };   /* punpckh */
    jw *w = j ? &j->w : NULL;
    unsigned pf = o->aop & 7u, op = o->cc, op3 = (unsigned)o->imm & 255u, ib = (unsigned)(o->imm >> 8) & 255u, n, k;
    int W = (o->rex & 8) != 0, r = o->reg, m = o->rm, a, s;
#define Q do { if (!j) return 1; simd_mark(j); } while (0)
    if (pf != 0 && pf != 1 && pf != 2 && pf != 4) return 0;
    if (fp_do(NULL, o, 0)) return j ? fp_do(j, o, live) : 1;
    switch (op) {
    case 0x10: case 0x28: case 0x6F:                    /* movups/movaps/movdqa/movdqu xmm, xmm/m128; movss/movsd */
        if (op == 0x10 && (pf & 6)) {
            s = pf == 4 ? 32 : 64; Q;
            if (o->isreg) {                             /* the low element only */
                if (s == 32) { a_ldr_w(w, T0, RC, XO(m)); a_str_w(w, T0, RC, XO(r)); }
                else { a_ldr_x(w, T0, RC, XO(m)); a_str_x(w, T0, RC, XO(r)); }
            } else { ea(j, o, T3); mem_access(j, 0, s / 8, T3, T0, 0); a_str_x(w, T0, RC, XO(r)); a_str_x(w, XZR, RC, XO(r) + 8u); }
            return 1;
        }
        if (op == 0x6F) { if (pf != 1 && pf != 4) return 0; } else if (pf & 6) return 0;
        Q; v_src(j, o, 0); a_vmem(w, 1, 0, XO(r)); return 1;
    case 0x11: case 0x29: case 0x7F: case 0x2B: case 0xE7:   /* the stores; movntps/movntdq */
        if (op == 0x11 && (pf & 6)) {
            s = pf == 4 ? 32 : 64; Q;
            if (o->isreg) {
                if (s == 32) { a_ldr_w(w, T0, RC, XO(r)); a_str_w(w, T0, RC, XO(m)); }
                else { a_ldr_x(w, T0, RC, XO(r)); a_str_x(w, T0, RC, XO(m)); }
            } else { ea(j, o, T3); if (s == 32) a_ldr_w(w, T1, RC, XO(r)); else a_ldr_x(w, T1, RC, XO(r)); mem_access(j, 1, s / 8, T3, T1, 0); }
            return 1;
        }
        if (op == 0x7F) { if (pf != 1 && pf != 4) return 0; } else if (op == 0xE7) { if (pf != 1) return 0; } else if (pf & 6) return 0;
        if ((op == 0x2B || op == 0xE7) && o->isreg) return 0;
        Q;
        if (o->isreg) { a_vmem(w, 0, 0, XO(r)); a_vmem(w, 1, 0, XO(m)); }
        else { ea(j, o, T3); a_vmem(w, 0, 0, XO(r)); mem_access_v(j, 1, T3, 0); }
        return 1;
    case 0x6E:                                          /* movd/movq xmm, r/m */
        if (pf != 1) return 0;
        Q; s = W ? 64 : 32;
        a = rm_load(j, o, s, T0);
        if (s == 32) { a_mov(w, T0, a, 32); a = T0; }
        a_str_x(w, a, RC, XO(r)); a_str_x(w, XZR, RC, XO(r) + 8u);
        return 1;
    case 0x7E:
        if (pf == 1) {                                  /* movd/movq r/m, xmm */
            Q; s = W ? 64 : 32;
            if (o->isreg) { int d = g_dst(j, m, T0); if (s == 64) a_ldr_x(w, d, RC, XO(r)); else a_ldr_w(w, d, RC, XO(r)); g_wr(j, m, d, 64); }
            else { ea(j, o, T3); if (s == 64) a_ldr_x(w, T1, RC, XO(r)); else a_ldr_w(w, T1, RC, XO(r)); mem_access(j, 1, s / 8, T3, T1, 0); }
            return 1;
        }
        if (pf != 4) return 0;                          /* movq xmm, xmm/m64 */
        Q;
        if (o->isreg) a_ldr_x(w, T0, RC, XO(m)); else { ea(j, o, T3); mem_access(j, 0, 8, T3, T0, 0); }
        a_str_x(w, T0, RC, XO(r)); a_str_x(w, XZR, RC, XO(r) + 8u);
        return 1;
    case 0xD6:                                          /* movq xmm/m64, xmm */
        if (pf != 1) return 0;
        Q;
        if (o->isreg) { a_ldr_x(w, T1, RC, XO(r)); a_str_x(w, T1, RC, XO(m)); a_str_x(w, XZR, RC, XO(m) + 8u); }
        else { ea(j, o, T3); a_ldr_x(w, T1, RC, XO(r)); mem_access(j, 1, 8, T3, T1, 0); }
        return 1;
    case 0x12: case 0x16:                               /* movlps/movhps xmm, m64; movhlps/movlhps xmm, xmm */
        if ((pf & 6) || (o->isreg && pf)) return 0;
        Q;
        if (o->isreg) a_ldr_x(w, T0, RC, XO(m) + (op == 0x12 ? 8u : 0u));
        else { ea(j, o, T3); mem_access(j, 0, 8, T3, T0, 0); }
        a_str_x(w, T0, RC, XO(r) + (op == 0x16 ? 8u : 0u));
        return 1;
    case 0x13: case 0x17:                               /* movlps/movhps m64, xmm */
        if ((pf & 6) || o->isreg) return 0;
        Q; ea(j, o, T3); a_ldr_x(w, T1, RC, XO(r) + (op == 0x17 ? 8u : 0u)); mem_access(j, 1, 8, T3, T1, 0);
        return 1;
    case 0x54: case 0x55: case 0x56: case 0x57:         /* andps andnps orps xorps (and the pd forms) */
    case 0xDB: case 0xDF: case 0xEB: case 0xEF:         /* pand pandn por pxor */
        if (op < 0x60 ? (pf & 6) != 0 : pf != 1) return 0;
        Q;
        if ((op == 0x57 || op == 0xEF) && o->isreg && r == m) { x_zero(j, r); return 1; }
        v_src(j, o, 1); a_vmem(w, 0, 0, XO(r));
        switch (op) {
        case 0x54: case 0xDB: a_v3(w, 0x4E201C00u, 0, 0, 1); break;
        case 0x55: case 0xDF: a_v3(w, 0x4E601C00u, 0, 1, 0); break;      /* bic: source and not destination */
        case 0x56: case 0xEB: a_v3(w, 0x4EA01C00u, 0, 0, 1); break;
        default: a_v3(w, 0x6E201C00u, 0, 0, 1); break;
        }
        a_vmem(w, 1, 0, XO(r));
        return 1;
    case 0xF4:                                          /* pmuludq */
        if (pf != 1) return 0;
        Q; v_src(j, o, 1); a_vmem(w, 0, 0, XO(r));
        a_v2(w, 0x0EA12800u, 0, 0); a_v2(w, 0x0EA12800u, 1, 1); a_v3(w, 0x2EA0C000u, 0, 0, 1);
        a_vmem(w, 1, 0, XO(r));
        return 1;
    case 0x63: case 0x67: case 0x6B:                    /* packsswb packuswb packssdw */
        if (pf != 1) return 0;
        Q; v_src(j, o, 1); a_vmem(w, 0, 0, XO(r));
        {   uint32_t e1 = op == 0x67 ? 0x2E212800u : op == 0x63 ? 0x0E214800u : 0x0E614800u;
            a_v2(w, e1, 2, 0); a_v2(w, e1 | 0x40000000u, 2, 1); }
        a_vmem(w, 1, 2, XO(r));
        return 1;
    case 0xD7:                                          /* pmovmskb r32, xmm */
        if (pf != 1 || !o->isreg) return 0;
        Q; a_vmem(w, 0, 0, XO(m));
        E(w, 0x6F090400u); E(w, 0x6F191400u); E(w, 0x6F321400u); E(w, 0x6F641400u);   /* ushr b #7; usra h #7, s #14, d #28 */
        E(w, 0x0E013C00u | (uint32_t)T0); E(w, 0x0E113C00u | (uint32_t)T1);           /* umov w0, v0.b[0]; umov w1, v0.b[8] */
        E(w, 0x2A002000u | (uint32_t)T1 << 16 | (uint32_t)T0 << 5 | (uint32_t)T0);    /* orr w0, w0, w1, lsl #8 */
        g_wr(j, r, T0, 64);
        return 1;
    case 0x70:                                          /* pshufd */
        if (pf != 1) return 0;
        Q; v_src(j, o, 1);
        for (k = 0; k < 4; k++) a_vins_s(w, 0, (int)k, 1, (int)((ib >> (2 * k)) & 3u));
        a_vmem(w, 1, 0, XO(r));
        return 1;
    case 0xC6:                                          /* shufps */
        if (pf != 0) return 0;
        Q; v_src(j, o, 1); a_vmem(w, 0, 0, XO(r));
        a_vins_s(w, 2, 0, 0, (int)(ib & 3u)); a_vins_s(w, 2, 1, 0, (int)((ib >> 2) & 3u));
        a_vins_s(w, 2, 2, 1, (int)((ib >> 4) & 3u)); a_vins_s(w, 2, 3, 1, (int)((ib >> 6) & 3u));
        a_vmem(w, 1, 2, XO(r));
        return 1;
    case 0x71: case 0x72: case 0x73: {                  /* shifts by imm8 of the xmm register in rm */
        unsigned es = op == 0x71 ? 16u : op == 0x72 ? 32u : 64u, sub = (unsigned)r & 7u;
        if (pf != 1 || !o->isreg) return 0;
        if (op == 0x73 && (sub == 3 || sub == 7)) {     /* psrldq, pslldq: by bytes */
            Q;
            if (ib > 15) { x_zero(j, m); return 1; }
            if (!ib) return 1;
            a_vmem(w, 0, 0, XO(m)); a_vzero(w, 1);
            if (sub == 3) a_vext(w, 0, 0, 1, ib); else a_vext(w, 0, 1, 0, 16u - ib);
            a_vmem(w, 1, 0, XO(m));
            return 1;
        }
        if (sub != 2 && sub != 6 && !(sub == 4 && op != 0x73)) return 0;
        Q; n = ib;
        if (sub == 4) { if (n >= es) n = es - 1u; }
        else if (n >= es) { x_zero(j, m); return 1; }
        if (!n) return 1;
        a_vmem(w, 0, 0, XO(m));
        E(w, sub == 2 ? 0x6F000400u | (2u * es - n) << 16 : sub == 4 ? 0x4F000400u | (2u * es - n) << 16 : 0x4F005400u | (es + n) << 16);
        a_vmem(w, 1, 0, XO(m));
        return 1; }
    case 0x38:                                          /* pshufb */
        if (pf != 1 || op3 != 0x00) return 0;
        Q; v_src(j, o, 1); a_vmem(w, 0, 0, XO(r));
        E(w, 0x4F04E5E2u);                              /* movi v2.16b, #0x8f: an index with bit 7 gives zero */
        a_v3(w, 0x4E201C00u, 1, 1, 2);
        a_v3(w, 0x4E000000u, 0, 0, 1);                  /* tbl: an index above 15 gives zero */
        a_vmem(w, 1, 0, XO(r));
        return 1;
    case 0x3A:                                          /* palignr */
        if (pf != 1 || op3 != 0x0F) return 0;
        Q;
        if (ib > 31) { if (!o->isreg) { v_src(j, o, 1); } x_zero(j, r); return 1; }   /* the operand is still read (it may fault) */
        v_src(j, o, 1); a_vmem(w, 0, 0, XO(r));
        if (ib < 16) a_vext(w, 0, 1, 0, ib); else { a_vzero(w, 2); a_vext(w, 0, 0, 2, ib - 16u); }
        a_vmem(w, 1, 0, XO(r));
        return 1;
    default: break;
    }
    if (pf != 1) return 0;
    for (k = 0; k < sizeof t3 / sizeof t3[0]; k++) if (t3[k].op == op) {
        Q; v_src(j, o, 1); a_vmem(w, 0, 0, XO(r));
        a_v3(w, t3[k].enc, 0, 0, 1);
        a_vmem(w, 1, 0, XO(r));
        return 1;
    }
    return 0;
#undef Q
}
/* 0F ops on the general registers the translation does itself (32 and 64 bits): bswap, bt/bts/btr/btc,
 * bsf/bsr, cmpxchg and xadd (a lock prefix needs nothing: one host thread runs the guest's), movnti.
 * live: the flags are read from c later. j NULL: only asks. */
static int x0f_do(jc *j, const blkop *o, int live)
{
    jw *w = j ? &j->w : NULL;
    unsigned pf = o->aop & 7u, op = o->cc, ib = (unsigned)(o->imm >> 8) & 255u;
    int s = (o->rex & 8) ? 64 : 32, r = o->reg, m = o->rm, a, b, d;
    uint32_t enc;
    if (pf && !(pf == 4 && op == 0xBC)) return 0;       /* rep bsf (tzcnt where there is BMI): bsf here, as the interpreter */
    if (op >= 0xC8 && op <= 0xCF) {                     /* bswap */
        int g = (int)(op & 7u) | ((o->rex & 1) << 3);
        if (!j) return 1;
        a = g_rd(j, g, T0); d = g_dst(j, g, T0);
        E(w, (s == 64 ? 0xDAC00C00u : 0x5AC00800u) | (uint32_t)a << 5 | (uint32_t)d);   /* rev */
        g_wr(j, g, d, 64);
        return 1;
    }
    switch (op) {
    case 0xA3: case 0xAB: case 0xB3: case 0xBB: case 0xBA: {   /* bt, bts, btr, btc: the bit into x2, the new value into x0 */
        int kind = op == 0xBA ? (r & 7) - 4 : op == 0xA3 ? 0 : op == 0xAB ? 1 : op == 0xB3 ? 2 : 3;
        if (kind < 0) return 0;
        if (!j) return 1;
        if (op == 0xBA) {
            unsigned n = ib & (unsigned)(s - 1);
            if (o->isreg) a = g_rd(j, m, T0); else { ea(j, o, T3); mem_access(j, 0, s / 8, T3, T0, 0); a = T0; }
            a_ubfm(w, s, T2, a, n, n);
            if (kind) {
                uint64_t bit = 1ull << n, full = s == 64 ? ~0ull : 0xFFFFFFFFull;
                (void)a_logimm(kind == 2 ? ~bit & full : bit, s, &enc);
                a_logi(w, kind == 1 ? OPL_ORR : kind == 2 ? OPL_AND : OPL_EOR, s, T0, a, enc);
            }
        } else {
            b = g_rd(j, r, T1);
            if (o->isreg) a = g_rd(j, m, T0);
            else {                                      /* the offset reaches beyond the operand: a signed count of them */
                ea(j, o, T3);
                if (s == 32) a_sbfm(w, 64, IP1, b, 5, 31); else a_asr_i(w, 64, IP1, b, 6);
                a_add_lsl(w, T3, T3, IP1, s == 32 ? 2 : 3);
                mem_access(j, 0, s / 8, T3, T0, 0); a = T0;
            }
            a_shv(w, s, 1, T2, a, b);                   /* lsrv takes the count modulo the size */
            (void)a_logimm(1, s, &enc); a_logi(w, OPL_AND, s, T2, T2, enc);
            if (kind) {
                a_movz(w, IP0, 1, 0, 1); a_shv(w, s, 0, IP0, IP0, b);
                a_rrr(w, kind == 1 ? OP_ORR : kind == 2 ? 0x0A200000u : OP_EOR, s, T0, a, IP0);   /* 2: bic */
            }
        }
        if (kind) { if (o->isreg) g_wr(j, m, T0, s); else mem_access(j, 1, s / 8, T3, T0, 0); }
        if (live) {
            a_mov(w, T0, RC, 64); a_movz(w, T1, X86_CF, 0, 1); a_mov(w, T3, T2, 64);
            a_call(w, (const void *)jh_setf);
            a_rri(w, OPI_SUBS, 32, XZR, T0, 1);
        } else a_rri(w, OPI_SUBS, 32, XZR, T2, 1);      /* C = the bit */
        j->nz = NZ_BT;
        return 1; }
    case 0xBC: case 0xBD:                               /* bsf, bsr: a zero source leaves the destination alone */
        if (!j) return 1;
        a = rm_load(j, o, s, T0);
        if (op == 0xBC) { E(w, (s == 64 ? 0xDAC00000u : 0x5AC00000u) | (uint32_t)a << 5 | T1); E(w, (s == 64 ? 0xDAC01000u : 0x5AC01000u) | (uint32_t)T1 << 5 | T1); }   /* rbit, clz */
        else { E(w, (s == 64 ? 0xDAC01000u : 0x5AC01000u) | (uint32_t)a << 5 | T1); (void)a_logimm((uint64_t)(s - 1), s, &enc); a_logi(w, OPL_EOR, s, T1, T1, enc); }
        a_rri(w, OPI_SUBS, s, XZR, a, 0);
        b = g_rd(j, r, T2);
        a_csel(w, 64, T1, b, T1, C_EQ);
        g_wr(j, r, T1, 64);
        if (live) {
            a_cset(w, T3, C_NE); a_cset(w, T2, C_EQ); a_lsl_i(w, 32, T2, T2, 6);
            a_mov(w, T0, RC, 64); a_movz(w, T1, X86_ZF, 0, 1);
            a_call(w, (const void *)jh_setf);
            a_rri(w, OPI_SUBS, 32, XZR, T0, 0);         /* Z again */
        }
        j->nz = NZ_BSF;
        return 1;
    case 0xB1:                                          /* cmpxchg m, r: the memory is written either way */
        if (o->isreg) return 0;
        if (!j) return 1;
        ea(j, o, T3); mem_access(j, 0, s / 8, T3, T0, 0);
        a = g_rd(j, X64_RAX, T1);
        (void)j_alu(j, 7, s, a, T0, 0, 0, T2, live);
        b = g_rd(j, r, T2);
        a_csel(w, s, T2, b, T0, C_EQ);
        mem_access(j, 1, s / 8, T3, T2, 0);
        d = g_dst(j, X64_RAX, T1);
        a_csel(w, 64, d, a, T0, C_EQ);                  /* equal: rax as it is; else the value read, zero-extended */
        g_wr(j, X64_RAX, d, 64);
        return 1;
    case 0xC1:                                          /* xadd */
        if (!j) return 1;
        b = g_rd(j, r, T1);
        if (o->isreg) a = g_rd(j, m, T0); else { ea(j, o, T3); mem_access(j, 0, s / 8, T3, T0, 0); a = T0; }
        (void)j_alu(j, 0, s, a, b, 0, 0, T2, live);
        if (o->isreg) { if (r != m) g_wr(j, r, a, s); g_wr(j, m, T2, s); }
        else { mem_access(j, 1, s / 8, T3, T2, 0); g_wr(j, r, T0, s); }
        return 1;
    case 0xC3:                                          /* movnti */
        if (o->isreg) return 0;
        if (!j) return 1;
        ea(j, o, T3); b = g_rd(j, r, T1); mem_access(j, 1, s / 8, T3, b, 0);
        return 1;
    default: return 0;
    }
}
/* the host flags after a native FC_SIMD op */
static int x0f_nz(const blkop *o, int nz)
{
    switch (o->cc) {
    case 0xA3: case 0xAB: case 0xB3: case 0xBB: case 0xBA: return NZ_BT;
    case 0xBC: case 0xBD: return NZ_BSF;
    case 0xB1: return NZ_SUB;
    case 0xC1: return NZ_ADD;
    case 0x2E: case 0x2F: return NZ_FCMP;
    default: return nz;
    }
}
/* the ops the translation does itself (32 and 64 bits; the rest go through jh_gen) */
static int jit_native(const blkop *o)
{
    int plain = o->aop != 2 && o->aop != 3;
    switch (o->kind) {
    case FC_MOV_RR: case FC_MOV_LD: case FC_MOV_ST: case FC_LEA: case FC_MOV_R_IMM: case FC_MOVSXD:
    case FC_JCC: case FC_JMP: case FC_CALL: case FC_RET: case FC_PUSH: case FC_POP: case FC_NOP:
    case FC_CALL_IND: case FC_JMP_IND: case FC_PUSH_RM: case FC_LEAVE: return 1;
    case FC_ALU_RR: case FC_ALU_RI: case FC_TEST_RR: case FC_TEST_ACC: return 1;
    case FC_ALU_RM_R: case FC_ALU_R_RM: case FC_TEST: return o->s >= 32 || (plain && lo8(o, 1, 1));
    case FC_GRP1: case FC_TEST_I: case FC_INCDEC: return o->s >= 32 || (plain && lo8(o, 0, 1));
    case FC_ALU_ACC: return o->s >= 32 || plain;
    case FC_MOV_RM_IMM: return o->s >= 16 || lo8(o, 0, 1);
    case FC_MOVZX: return 1;
    case FC_SIMD: return (jit_simd_now && simd_do(NULL, o, 0)) || (jit_x0f_now && x0f_do(NULL, o, 0));
    case FC_XCHG: return o->s >= 32 || lo8(o, 1, 1);
    case FC_MOVSX: return o->sz >= 32 && lo8(o, 0, 1);
    case FC_MOV_RM_R: case FC_MOV_R_RM: return lo8(o, 1, 1);   /* 8 and 16 bits (32/64 are MOV_RR/LD/ST) */
    case FC_NOTNEG: case FC_IMUL: case FC_CONV: case FC_MULDIV: case FC_CMOV: return o->s >= 32;
    case FC_SETCC: return lo8(o, 0, 1);
    case FC_SHIFT: return o->s >= 32 && o->aop != 2 && o->aop != 3 && (o->cc || (o->imm & (o->s == 64 ? 63 : 31)));
    default: return 0;
    }
}
/* an r/m operand of size s into a register: the guest register, or a load into rv */
static int rm_load(jc *j, const blkop *o, int s, int rv)
{
    if (o->isreg) return g_rd(j, o->rm, rv);
    ea(j, o, T3);
    mem_access(j, 0, s / 8, T3, rv, 0);
    return rv;
}
/* the low s bits (8/16) of v into guest register g, the rest of g kept */
static void put_low(jc *j, int g, int v, int s)
{
    if (j->host[g] >= 0) { a_bfi0(&j->w, j->host[g], v, (unsigned)s); j->dirty |= (uint16_t)(1u << g); j->ever |= (uint16_t)(1u << g); return; }
    a_ldr_x(&j->w, T8, RC, OFF(r) + 8u * (unsigned)g);
    a_bfi0(&j->w, T8, v, (unsigned)s);
    a_str_x(&j->w, T8, RC, OFF(r) + 8u * (unsigned)g);
}
/* does jit_op hand this op to the interpreter (need_after: its flags are read later)? */
static int op_gen(const blkop *o, int need_after)
{
    if (!jit_native(o)) return 1;
    if (!need_after) return 0;
    return o->kind == FC_IMUL || (o->kind == FC_MULDIV && o->aop < 6) || (o->kind == FC_SHIFT && (o->aop < 2 || o->cc));
}
/* NZ_* after the op, as jit_op leaves j->nz (the plan the flag liveness is worked out from) */
static int nz_after(const blkop *o, int nz)
{
    if (!jit_native(o)) return NZ_NONE;
    switch (o->kind) {
    case FC_ALU_RR: case FC_ALU_RI: case FC_ALU_RM_R: case FC_ALU_R_RM: case FC_GRP1: case FC_ALU_ACC:
        if (o->kind == FC_ALU_RR && o->aop == 6 && o->reg == o->rm) return NZ_NONE;
        return o->aop == 0 || o->aop == 2 ? NZ_ADD : o->aop == 3 || o->aop == 5 || o->aop == 7 ? NZ_SUB : NZ_LOGIC;
    case FC_TEST_RR: case FC_TEST: case FC_TEST_I: case FC_TEST_ACC: return NZ_LOGIC;
    case FC_INCDEC: return NZ_INCDEC;
    case FC_NOTNEG: return o->aop == 3 ? NZ_SUB : nz;
    case FC_SHIFT: case FC_IMUL: case FC_MULDIV: return NZ_NONE;
    case FC_SETCC: case FC_CMOV: case FC_JCC: return map_cc(nz, o->cc) >= 0 ? nz : NZ_NONE;
    case FC_SIMD: return x0f_nz(o, nz);
    default: return nz;
    }
}
/* translate one op; 0 when the block cannot be translated */
static int jit_op(jc *j, const blkop *o, int live_after, int remaining)
{
    jw *w = &j->w;
    int s = o->s, sz = o->sz, d, a, b, r;
    if (!jit_native(o)) { gen_op(j, o, remaining); return 1; }
    switch (o->kind) {
    case FC_NOP: return 1;
    case FC_SIMD: return jit_simd_now && simd_do(NULL, o, 0) ? simd_do(j, o, live_after) : x0f_do(j, o, live_after);
    case FC_XCHG:
        if (o->isreg) {
            if (o->reg == o->rm) { if (s == 32) { a = g_rd(j, o->reg, T0); g_wr(j, o->reg, a, 32); } return 1; }
            a = g_rd(j, o->reg, T0); b = g_rd(j, o->rm, T1);
            a_mov(w, T2, a, 64);
            if (s >= 32) { g_wr(j, o->reg, b, s); g_wr(j, o->rm, T2, s); }
            else { put_low(j, o->reg, b, s); put_low(j, o->rm, T2, s); }
        } else {                                        /* the load, the store, then the register: as the interpreter */
            ea(j, o, T3); mem_access(j, 0, s / 8, T3, T0, 0);
            b = g_rd(j, o->reg, T1); mem_access(j, 1, s / 8, T3, b, 0);
            if (s >= 32) g_wr(j, o->reg, T0, s); else put_low(j, o->reg, T0, s);
        }
        return 1;
    case FC_MOV_RR:
        a = g_rd(j, o->rm, T0);
        g_wr(j, o->reg, a, s);
        return 1;
    case FC_MOV_R_IMM:
        d = g_dst(j, o->reg, T0);
        a_mov_imm(w, d, s == 64 ? (uint64_t)o->imm : (uint64_t)(uint32_t)o->imm);
        g_wr(j, o->reg, d, 64);
        return 1;
    case FC_LEA:
        d = g_dst(j, o->reg, T0);
        ea(j, o, d);
        g_wr(j, o->reg, d, sz);
        return 1;
    case FC_MOV_LD:
        ea(j, o, T3);
        d = g_dst(j, o->reg, T0);
        mem_access(j, 0, s / 8, T3, d, 0);
        g_wr(j, o->reg, d, 64);
        return 1;
    case FC_MOV_ST:
        ea(j, o, T3);
        b = g_rd(j, o->reg, T1);
        if (b == T3) { a_mov(w, T1, T3, 64); b = T1; }
        mem_access(j, 1, s / 8, T3, b, 0);
        return 1;
    case FC_MOVSXD:
        if (o->isreg) {
            a = g_rd(j, o->rm, T0);
            if (sz == 64) { a_sbfm(w, 64, T0, a, 0, 31); g_wr(j, o->reg, T0, 64); }
            else g_wr(j, o->reg, a, 32);
        } else {
            ea(j, o, T3);
            mem_access(j, 0, 4, T3, T0, sz == 64);
            g_wr(j, o->reg, T0, 64);
        }
        return 1;
    case FC_MOVZX:
        if (o->isreg) {
            if (!lo8(o, 0, 1)) { a = g_rd(j, o->rm - 4, T0); a_ubfm(w, 32, T0, a, 8, 15); }   /* AH, CH, DH, BH */
            else { a = g_rd(j, o->rm, T0); a_ubfm(w, 32, T0, a, 0, s == 8 ? 7u : 15u); }
        } else { ea(j, o, T3); mem_access(j, 0, s / 8, T3, T0, 0); }
        g_wr(j, o->reg, T0, 64);
        return 1;
    case FC_MOV_RM_IMM:
        if (o->isreg && s < 32) { a_mov_imm(w, T1, (uint64_t)o->imm & (s == 8 ? 0xFFu : 0xFFFFu)); put_low(j, o->rm, T1, s); }
        else if (o->isreg) { d = g_dst(j, o->rm, T0); a_mov_imm(w, d, s == 64 ? (uint64_t)o->imm : (uint64_t)(uint32_t)o->imm); g_wr(j, o->rm, d, 64); }
        else { ea(j, o, T3); imm_reg(j, o->imm, s, T1); mem_access(j, 1, s / 8, T3, T1, 0); }
        return 1;
    case FC_MOV_RM_R:                                   /* 8/16 bits: r/m = reg */
        if (o->isreg) { b = g_rd(j, o->reg, T1); put_low(j, o->rm, b, s); return 1; }
        ea(j, o, T3);
        b = g_rd(j, o->reg, T1);
        if (b == T3) { a_mov(w, T1, T3, 64); b = T1; }
        mem_access(j, 1, s / 8, T3, b, 0);
        return 1;
    case FC_MOV_R_RM:                                   /* 8/16 bits: reg = r/m */
        if (o->isreg) a = g_rd(j, o->rm, T0);
        else { ea(j, o, T3); mem_access(j, 0, s / 8, T3, T0, 0); a = T0; }
        put_low(j, o->reg, a, s);
        return 1;
    case FC_MOVSX:
        if (o->isreg) a = g_rd(j, o->rm, T0);
        else { ea(j, o, T3); mem_access(j, 0, s / 8, T3, T0, 0); a = T0; }
        a_sbfm(w, sz, T0, a, 0, (unsigned)s - 1u);
        g_wr(j, o->reg, T0, sz);
        return 1;
    case FC_NOTNEG:
        a = rm_load(j, o, s, T2);
        if (s == 32 || a != T2) { a_mov(w, T2, a, s); a = T2; }   /* lf_b is the masked operand */
        if (o->aop == 2) a_rrr(w, OP_ORN, s, T0, XZR, a);
        else {
            a_rrr(w, OP_SUBS, s, T0, XZR, a);           /* 0 - v: NZCV as the sub mapping reads them */
            j->nz = NZ_SUB;
            if (live_after) store_lf(j, LF_NEG, s, T0, XZR, a);
        }
        if (o->isreg) g_wr(j, o->rm, T0, s);
        else mem_access(j, 1, s / 8, T3, T0, 0);
        return 1;
    case FC_CONV:
        a = g_rd(j, X64_RAX, T2);
        if (o->aop == 0) { d = g_dst(j, X64_RAX, T0); a_sbfm(w, s, d, a, 0, s == 64 ? 31u : 15u); g_wr(j, X64_RAX, d, s); }
        else { d = g_dst(j, X64_RDX, T0); a_asr_i(w, s, d, a, (unsigned)s - 1u); g_wr(j, X64_RDX, d, s); }
        return 1;
    case FC_LEAVE:
        a = g_rd(j, X64_RBP, T1);
        d = g_dst(j, X64_RSP, T2);
        a_mov(w, d, a, 64);
        g_wr(j, X64_RSP, d, 64);
        pop_t0(j);
        g_wr(j, X64_RBP, T0, 64);
        return 1;
    case FC_IMUL:
        if (live_after) { gen_op(j, o, remaining); return 1; }   /* CF/OF read: the interpreter's imul */
        if (o->cc) { a = rm_load(j, o, s, T2); b = imm_reg(j, o->imm, s, T1); }
        else { b = rm_load(j, o, s, T1); a = g_rd(j, o->reg, T2); }
        a_mul(w, s, T0, a, b);
        g_wr(j, o->reg, T0, s);
        j->nz = NZ_NONE;
        return 1;
    case FC_ALU_RR: case FC_ALU_RI: case FC_ALU_ACC: case FC_ALU_R_RM: case FC_ALU_RM_R: case FC_GRP1: {
        int dst = -1, mem = 0, bimm = 0, carry = o->aop == 2 || o->aop == 3, cmode = 0;
        if (o->kind == FC_ALU_RR && o->aop == 6 && o->reg == o->rm && !live_after) {   /* xor r, r */
            d = g_dst(j, o->reg, T0);
            a_movz(w, d, 0, 0, 0);
            g_wr(j, o->reg, d, 64);
            j->nz = NZ_NONE;
            return 1;
        }
        if (carry) cmode = adc_pre(j, o->aop, live_after);   /* may call a helper: before an operand sits in a scratch register */
        b = -1;
        switch (o->kind) {
        case FC_ALU_RR: dst = o->reg; b = g_rd(j, o->rm, T1); break;
        case FC_ALU_RI: dst = o->reg; bimm = 1; break;
        case FC_ALU_ACC: dst = X64_RAX; bimm = 1; break;
        case FC_ALU_R_RM: dst = o->reg; b = rm_load(j, o, s, T1); break;
        default:
            if (o->isreg) dst = o->rm; else mem = 1;
            if (o->kind == FC_ALU_RM_R) b = g_rd(j, o->reg, T1); else bimm = 1;
            break;
        }
        if (mem) { ea(j, o, T3); mem_access(j, 0, s / 8, T3, T2, 0); a = T2; }
        else a = g_rd(j, dst, T2);
        if (carry) r = j_adc(j, o->aop, s, a, b, bimm, o->imm, cmode, live_after);
        else if (s < 32) r = j_alu_small(j, o->aop, s, a, b, bimm, o->imm, live_after);
        else r = j_alu(j, o->aop, s, a, b, bimm, o->imm, (mem || o->aop == 7 || live_after) ? T0 : g_dst(j, dst, T0), live_after);
        if (o->aop != 7) {
            if (mem) mem_access(j, 1, s / 8, T3, r, 0);    /* x3 still holds the address */
            else if (s < 32) put_low(j, dst, r, s);
            else g_wr(j, dst, r, s);
        }
        return 1; }
    case FC_TEST_RR: case FC_TEST: case FC_TEST_I: case FC_TEST_ACC: {
        int bimm = o->kind == FC_TEST_I || o->kind == FC_TEST_ACC;
        if (o->kind == FC_TEST_RR) { a = g_rd(j, o->reg, T2); b = g_rd(j, o->rm, T1); }
        else if (o->kind == FC_TEST) { b = rm_load(j, o, s, T1); a = g_rd(j, o->reg, T2); }
        else { a = o->kind == FC_TEST_ACC ? g_rd(j, X64_RAX, T2) : rm_load(j, o, s, T2); b = -1; }
        if (s < 32) j_alu_small(j, 4, s, a, b, bimm, o->imm, live_after);
        else j_alu(j, 4, s, a, b, bimm, o->imm, T0, live_after);
        return 1; }
    case FC_INCDEC: {
        int dec = o->aop == 1;
        if (live_after) {                                /* CF stays: the old one goes into lf_cf */
            int cfc = -1;
            if (j->nz == NZ_SUB) cfc = C_LO; else if (j->nz == NZ_ADD) cfc = C_HS;
            if (j->nz == NZ_LOGIC) a_movz(w, T1, 0, 0, 1);
            else if (cfc >= 0) a_cset(w, T1, cfc);
            else { a_mov(w, T0, RC, 64); a_call(w, (const void *)jh_get_cf); a_mov(w, T1, T0, 64); }
            a_str_x(w, T1, RC, OFF(lf_cf));
        }
        a = rm_load(j, o, s, T2);
        if (s < 32) {                                    /* at the top of a 32-bit register, as j_alu_small */
            unsigned sh = 32u - (unsigned)s;
            a_lsl_i(w, 32, T2, a, sh);
            a_mov_imm(w, T1, 1ull << sh);
            a_rrr(w, dec ? OP_SUBS : OP_ADDS, 32, T0, T2, T1);
            j->nz = NZ_INCDEC;
            a_lsr_i(w, 32, T0, T0, sh);
            if (live_after) { a_lsr_i(w, 32, T2, T2, sh); store_lf(j, dec ? LF_DEC : LF_INC, s, T0, T2, T2); }
            if (o->isreg) put_low(j, o->rm, T0, s);
            else mem_access(j, 1, s / 8, T3, T0, 0);
            return 1;
        }
        if (a != T2) { a_mov(w, T2, a, 64); a = T2; }
        a_rri(w, dec ? OPI_SUBS : OPI_ADDS, s, T0, a, 1);
        j->nz = NZ_INCDEC;
        if (live_after) { a_movz(w, T1, 1, 0, 1); store_lf(j, dec ? LF_DEC : LF_INC, s, T0, a, T1); }
        if (o->isreg) g_wr(j, o->rm, T0, s);
        else mem_access(j, 1, s / 8, T3, T0, 0);
        return 1; }
    case FC_SHIFT: {                                    /* shl/sal, shr, sar, rol, ror by an immediate or CL */
        unsigned mask = s == 64 ? 63u : 31u, n = (unsigned)o->imm & mask;
        int rot = o->aop < 2;
        if ((rot || o->cc) && live_after) { gen_op(j, o, remaining); return 1; }   /* their flags: the interpreter */
        a = rm_load(j, o, s, T2);
        if (a != T2) { a_mov(w, T2, a, 64); a = T2; }
        if (s == 32) a_mov(w, T2, T2, 32);               /* lf_a is the masked operand */
        if (o->cc) {
            int cnt = g_rd(j, X64_RCX, T1);
            if (o->aop == 0) { a_rrr(w, OP_SUB, 32, T1, XZR, cnt); cnt = T1; }   /* rol n = ror -n */
            a_shv(w, s, o->aop < 2 ? 3 : o->aop == 5 ? 1 : o->aop == 7 ? 2 : 0, T0, T2, cnt);
        } else if (rot) a_ror_i(w, s, T0, T2, o->aop == 1 ? n : ((unsigned)s - n) & mask);
        else if (o->aop == 5) a_lsr_i(w, s, T0, T2, n);
        else if (o->aop == 7) a_asr_i(w, s, T0, T2, n);
        else a_lsl_i(w, s, T0, T2, n);
        j->nz = NZ_NONE;
        if (live_after) { a_movz(w, T1, n, 0, 1); store_lf(j, o->aop == 5 ? LF_SHR : o->aop == 7 ? LF_SAR : LF_SHL, s, T0, T2, T1); }
        if (o->isreg) g_wr(j, o->rm, T0, s);
        else mem_access(j, 1, s / 8, T3, T0, 0);
        return 1; }
    case FC_MULDIV: {
        int sgn = o->aop & 1;
        uint32_t *slow[4], *done;
        int ns = 0, k;
        if (o->aop < 6) {                                /* mul, imul: rdx:rax = rax * r/m */
            if (live_after) { gen_op(j, o, remaining); return 1; }
            b = rm_load(j, o, s, T1);
            a = g_rd(j, X64_RAX, T2);
            if (s == 64) { E(w, (sgn ? 0x9B407C00u : 0x9BC07C00u) | (uint32_t)b << 16 | (uint32_t)a << 5 | T3); a_mul(w, 64, T0, a, b); }
            else { E(w, (sgn ? 0x9B207C00u : 0x9BA07C00u) | (uint32_t)b << 16 | (uint32_t)a << 5 | T0); a_lsr_i(w, 64, T3, T0, 32); }
            g_wr(j, X64_RAX, T0, s);
            g_wr(j, X64_RDX, T3, 64);
            j->nz = NZ_NONE;
            return 1;
        }
        /* div, idiv: the plain cases here (no fault, the quotient fits), everything else in the interpreter */
        store_dirty(j, j->dirty);
        j->dirty = 0;
        b = rm_load(j, o, s, T1);
        a = g_rd(j, X64_RAX, T2);
        d = g_rd(j, X64_RDX, T3);
        if (s == 64) {
            {   uint32_t *nz = a_cbnz_fix(w, b, 1);     /* divisor 0: slow */
                slow[ns++] = a_b_fix(w);
                fix_to(nz, w->p); }
            if (sgn) {
                E(w, 0xCA800000u | (uint32_t)a << 16 | 63u << 10 | (uint32_t)d << 5 | IP0);   /* eor x16, d, a, asr #63 */
                slow[ns++] = a_cbnz_fix(w, IP0, 1);     /* rdx is not the sign of rax */
                a_rri(w, OPI_ADD, 64, IP0, b, 1);
                {   uint32_t *nz = a_cbnz_fix(w, IP0, 1);   /* divisor -1: slow (the overflow case) */
                    slow[ns++] = a_b_fix(w);
                    fix_to(nz, w->p); }
            } else slow[ns++] = a_cbnz_fix(w, d, 1);    /* a 128-bit dividend */
            E(w, (sgn ? 0x9AC00C00u : 0x9AC00800u) | (uint32_t)b << 16 | (uint32_t)a << 5 | T0);
            E(w, 0x9B008000u | (uint32_t)b << 16 | (uint32_t)a << 10 | (uint32_t)T0 << 5 | T3);   /* msub x3, x0, b, a */
        } else {
            a_mov(w, T2, a, 32);
            E(w, 0xAA000000u | (uint32_t)d << 16 | 32u << 10 | (uint32_t)T2 << 5 | T2);   /* orr x2, x2, d, lsl #32 */
            if (sgn) a_sbfm(w, 64, T1, b, 0, 31); else a_mov(w, T1, b, 32);
            {   uint32_t *nz = a_cbnz_fix(w, T1, 1);
                slow[ns++] = a_b_fix(w);
                fix_to(nz, w->p); }
            E(w, (sgn ? 0x9AC00C00u : 0x9AC00800u) | (uint32_t)T1 << 16 | (uint32_t)T2 << 5 | T0);
            if (sgn) { a_sbfm(w, 64, IP0, T0, 0, 31); a_rrr(w, OP_EOR, 64, IP0, IP0, T0); }
            else a_lsr_i(w, 64, IP0, T0, 32);
            slow[ns++] = a_cbnz_fix(w, IP0, 1);         /* the quotient does not fit */
            E(w, 0x9B008000u | (uint32_t)T1 << 16 | (uint32_t)T2 << 10 | (uint32_t)T0 << 5 | T3);
        }
        g_wr(j, X64_RAX, T0, s);
        g_wr(j, X64_RDX, T3, s);
        store_dirty(j, j->dirty);
        j->dirty = 0;
        done = a_b_fix(w);
        for (k = 0; k < ns; k++) fix_to(slow[k], w->p);
        gen_op(j, o, remaining);
        fix_to(done, w->p);
        j->nz = NZ_NONE;
        return 1; }
    case FC_SETCC: case FC_CMOV: {
        int hc = map_cc(j->nz, o->cc);
        if (hc < 0) {
            a_mov(w, T0, RC, 64);
            a_movz(w, T1, o->cc, 0, 1);
            a_call(w, (const void *)jh_cond);
            j->nz = NZ_NONE;
        }
        if (o->kind == FC_SETCC) {
            if (hc >= 0) a_cset(w, T0, hc);
            if (o->isreg) put_low(j, o->rm, T0, 8);
            else { ea(j, o, T3); mem_access(j, 1, 1, T3, T0, 0); }
            return 1;
        }
        b = rm_load(j, o, s, T1);
        a = g_rd(j, o->reg, T2);
        if (hc < 0) { a_rri(w, OPI_SUBS, 64, XZR, T0, 0); hc = C_NE; }
        E(w, 0x1A800000u | SF(s) | (uint32_t)a << 16 | (uint32_t)hc << 12 | (uint32_t)b << 5 | T0);   /* csel x0, b, a, hc */
        g_wr(j, o->reg, T0, s);
        return 1; }
    case FC_PUSH:
        a = g_rd(j, o->reg, T1);
        if (a != T1) { a_mov(w, T1, a, 64); }
        push_reg(j, T1);
        return 1;
    case FC_PUSH_RM:
        a = rm_load(j, o, 64, T1);
        if (a != T1) a_mov(w, T1, a, 64);
        push_reg(j, T1);
        return 1;
    case FC_POP:
        pop_t0(j);
        g_wr(j, o->reg, T0, 64);
        return 1;
    case FC_JMP:
        leave_to(j, j->next + (uint64_t)o->imm, j->dirty);
        return 1;
    case FC_CALL:
        a_mov_imm(w, T1, j->next);
        push_reg(j, T1);
        exit_to(j, j->next + (uint64_t)o->imm, j->dirty);
        return 1;
    case FC_RET:
        pop_t0(j);
        exit_to_reg(j, T0);
        return 1;
    case FC_CALL_IND:
        a = rm_load(j, o, 64, T0);
        a_mov(w, T0, a, 64);                             /* the target, read before the push (it may use rsp) */
        a_mov_imm(w, T1, j->next);
        push_reg(j, T1);                                 /* keeps x0 (its slow path too) */
        exit_to_reg(j, T0);
        return 1;
    case FC_JMP_IND:
        a = rm_load(j, o, 64, T0);
        exit_to_reg(j, a);
        return 1;
    case FC_JCC: {
        int hc = map_cc(j->nz, o->cc);
        uint32_t *taken;
        if (hc >= 0) taken = a_bcond_fix(w, hc);
        else {
            a_mov(w, T0, RC, 64);
            a_movz(w, T1, o->cc, 0, 1);
            a_call(w, (const void *)jh_cond);
            taken = a_cbnz_fix(w, T0, 1);
            j->nz = NZ_NONE;
        }
        add_xit(j, taken, j->next + (uint64_t)o->imm);  /* the taken side leaves (or loops) out of line */
        if (!j->seam) leave_to(j, j->next, j->dirty);
        return 1; }
    default:
        return 0;
    }
}

static void jit_report(void)
{
    fprintf(stderr, "[QRX64-JIT] blocks=%llu traces=%llu loops=%llu entries=%llu links=%llu failed=%llu flushes=%llu code=%lu KiB\n", (unsigned long long)jit_blocks,
            (unsigned long long)jit_traces, (unsigned long long)jit_loops, (unsigned long long)jit_runs, (unsigned long long)jit_links, (unsigned long long)jit_fail, (unsigned long long)jit_resets,
            (unsigned long)((jit_ptr - jit_arena) * 4u / 1024u));
#ifdef QRX_JIT_PROF
    if (getenv("QRX_X64_JIT_DUMP")) { FILE *f = fopen(getenv("QRX_X64_JIT_DUMP"), "wb"); if (f) { fwrite(jit_arena, 4, (size_t)(jit_ptr - jit_arena), f); fclose(f); } }
    {   uint32_t i; uint64_t t = 0;
        for (i = 0; i < 64; i++) if (prof_kind[i]) { fprintf(stderr, "PROFK %u %llu\n", i, (unsigned long long)prof_kind[i]); t += prof_kind[i]; }
        fprintf(stderr, "PROFT gen=%llu slowld=%llu slowst=%llu fpslow=%llu interp-blocks=%llu interp-ops=%llu compile-ms=%llu\n", (unsigned long long)t, (unsigned long long)prof_ld, (unsigned long long)prof_st, (unsigned long long)prof_fp,
                (unsigned long long)prof_iblk, (unsigned long long)prof_iops, (unsigned long long)(prof_cns / 1000000u));
        fprintf(stderr, "PROFB gen=%u builds=%llu touches:", g_blk_gen, (unsigned long long)g_prof_build);
        for (i = 0; i < 4096; i++) if (g_touch_line[i]) fprintf(stderr, " line%u=%llu", i, (unsigned long long)g_touch_line[i]);
        fprintf(stderr, "\n");
        for (i = 0; i < (1u << 20); i++) if (prof_gen[i] * 500 > t) fprintf(stderr, "PROFO %05x %llu\n", i, (unsigned long long)prof_gen[i]); }
#endif
}
/* the arena starts over: every translation is gone (the blocks' generation has moved, or it is full) */
static void jit_flush(x64cpu *c)
{
    jit_ptr = jit_base;                                  /* jit_enter, jit_exit and jit_disp stay */
    jit_resets++;
    jit_arena_gen = g_blk_gen;
    jit_link_site = NULL;
    jit_ibt_clear();
    (void)c;
}
static void jit_reset(x64cpu *c)
{
    g_blk_gen++;                                         /* every block is decoded again, without its code */
    jit_flush(c);
}
static int jit_init(void)
{
    jw w;
    int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    void *m;
    if (g_jit_on >= 0) return g_jit_on;
    {   const char *e = getenv("QRX_X64_JIT"), *h = getenv("QRX_X64_JIT_HOT");
        g_jit_on = !(e && !strcmp(e, "0"));
        if (h && atoi(h) > 0) jit_hot = (uint32_t)atoi(h);
        h = getenv("QRX_X64_JIT_SIMD");
        if (h && !strcmp(h, "0")) jit_simd = 0;
        h = getenv("QRX_X64_JIT_TRACE");
        if (h && atoi(h) > 0) jit_trace_segs = atoi(h) > JIT_TRACE_SEGS ? JIT_TRACE_SEGS : atoi(h);
        if (g_jit_on && getenv("QRX_X64_JIT_STATS")) atexit(jit_report); }
    if (!g_jit_on) return 0;
#if defined(__APPLE__)
    flags |= MAP_JIT;
#endif
    m = mmap(NULL, JIT_ARENA, PROT_READ | PROT_WRITE | PROT_EXEC, flags, -1, 0);
    jit_ibt = (jit_ibt_e *)calloc(JIT_IBT_N, sizeof *jit_ibt);
    if (m == MAP_FAILED || !jit_ibt) { g_jit_on = 0; return 0; }
    jit_arena = (uint32_t *)m;
    jit_end = jit_arena + JIT_ARENA / 4u;
    jit_w(1);
    w.p = jit_arena; w.end = jit_end; w.fail = 0;
    /* jit_enter(c, code): save x19-x30, x19 = c, jump to the block */
    E(&w, 0xA9BA7BFDu);                                  /* stp x29, x30, [sp, #-96]! */
    a_stp_x(&w, 19, 20, 31, 16); a_stp_x(&w, 21, 22, 31, 32); a_stp_x(&w, 23, 24, 31, 48);
    a_stp_x(&w, 25, 26, 31, 64); a_stp_x(&w, 27, 28, 31, 80);
    a_mov(&w, RC, T0, 64);
    a_br(&w, T1);
    jit_exit = w.p;
    a_ldp_x(&w, 19, 20, 31, 16); a_ldp_x(&w, 21, 22, 31, 32); a_ldp_x(&w, 23, 24, 31, 48);
    a_ldp_x(&w, 25, 26, 31, 64); a_ldp_x(&w, 27, 28, 31, 80);
    E(&w, 0xA8C67BFDu);                                  /* ldp x29, x30, [sp], #96 */
    E(&w, 0xD65F03C0u);                                  /* ret */
    jit_enter = (void (*)(x64cpu *, const void *))(void *)jit_arena;
    /* jit_disp: x0 = rip; x1 = &ibt[(rip ^ rip >> 13) & (N - 1)]; its chain entry when it is rip's */
    jit_disp = w.p;
    {   uint32_t enc; uint32_t *miss;
        a_ldr_x(&w, T1, RC, OFF(jit_ibt));
        E(&w, 0xCA400000u | (uint32_t)T0 << 16 | 13u << 10 | (uint32_t)T0 << 5 | T2);   /* eor x2, x0, x0, lsr #13 */
        (void)a_logimm(JIT_IBT_N - 1u, 64, &enc);
        a_logi(&w, OPL_AND, 64, T2, T2, enc);
        a_add_lsl(&w, T1, T1, T2, 4);
        a_ldp_x(&w, T2, T3, T1, 0);
        a_rrr(&w, OP_SUBS, 64, XZR, T2, T0);
        miss = a_bcond_fix(&w, C_NE);
        a_br(&w, T3);
        fix_to(miss, jit_exit);
    }
    /* jit_slow: x16 = address, x17 = value of a store, x30 = the access's words; the loaded value comes back
     * in x16. x0-x3 and the host flags are kept (the translation may hold values there). */
    jit_slow = w.p;
    E(&w, 0xA9B707E0u);                                  /* stp x0, x1, [sp, #-144]! */
    a_stp_x(&w, 2, 3, 31, 16);
    a_mrs_nzcv(&w, T8);
    a_stp_x(&w, T8, 30, 31, 32);
    a_stp_x(&w, 20, 21, 31, 48); a_stp_x(&w, 22, 23, 31, 64); a_stp_x(&w, 24, 25, 31, 80); a_stp_x(&w, 26, 27, 31, 96);
    a_str_x(&w, 28, 31, 112);
    a_mov(&w, T0, RC, 64); a_mov(&w, T1, 30, 64); a_mov(&w, T2, IP0, 64); a_mov(&w, T3, IP1, 64);
    a_rri(&w, OPI_ADD, 64, 4, 31, 48);
    a_call(&w, (const void *)jh_slow);
    a_mov(&w, IP0, T0, 64);
    a_ldp_x(&w, T8, 30, 31, 32);
    a_msr_nzcv(&w, T8);
    a_ldp_x(&w, 2, 3, 31, 16);
    E(&w, 0xA8C907E0u);                                  /* ldp x0, x1, [sp], #144 */
    a_rri(&w, OPI_ADD, 64, 30, 30, 20);                  /* past the five words */
    E(&w, 0xD65F03C0u);                                  /* ret */
    jit_ptr = jit_base = w.p + 8;
    jit_arena_gen = g_blk_gen;
    __builtin___clear_cache((char *)jit_arena, (char *)w.p);
    jit_w(0);
    return 1;
}
/* translate e (its ops, from e->rip) and the blocks it runs on into; 1 when e->code is set */
static int jit_compile(x64cpu *c, blk *e)
{
    static jc jj;
    static blkop tops[JIT_TRACE_OPS];
    jc *j = &jj;
    uint32_t *jit_bail[2], *code, *start;
    int use[16], i, g, k, n = 0, nseg = 0, pass, back = 0, seg, fpblk = 0;
    int segn[JIT_TRACE_SEGS], segat[JIT_TRACE_SEGS + 1];
    uint64_t segrip[JIT_TRACE_SEGS], pc, endpc = 0;
    if (!jit_init()) return 0;
    if (jit_arena_gen != g_blk_gen) jit_flush(c);       /* code was written since: the old translations are void */
    else if (jit_end - jit_ptr < 65536) { jit_reset(c); e->gen = g_blk_gen; }   /* full (a trace's worst case is well below 256 KiB) */
    memset(j, 0, sizeof *j);
    jit_x0f_now = !c->cpu_level;
    jit_simd_now = jit_simd && !c->cpu_level && OFF(xmm) % 16u == 0 && OFF(jit_vq) % 16u == 0 && OFF(jit_vq) < 65536u;
    j->c = c; j->e = e;
    /* the trace: e, then the block after its last op (the fall-through of a conditional jump, the target of a
       jump) while the cache has it decoded, it is not yet in the trace and it fits */
    {   const blk *b = e;
        uint64_t rip = e->rip, next;
        for (;;) {
            const blkop *last;
            memcpy(tops + n, b->ops, (size_t)b->nop * sizeof(blkop));
            segrip[nseg] = rip; segat[nseg] = n; segn[nseg++] = b->nop;
            for (i = 0, endpc = rip; i < b->nop; i++) endpc += b->ops[i].len;
            n += b->nop;
            last = &tops[n - 1];
            if (last->kind == FC_JMP) next = endpc + (uint64_t)last->imm;
            else if (last->kind == FC_JCC || !fc_terminator(last->kind)) next = endpc;
            else break;
            if (nseg >= jit_trace_segs || next == e->rip) break;
            for (i = 0; i < nseg && segrip[i] != next; i++) ;
            if (i < nseg) break;
            b = &g_blk[BLK_SLOT(next)];
            if (b->rip != next || b->gen != g_blk_gen || b->mem_id != c->mem->id || !b->nop || n + b->nop > JIT_TRACE_OPS) break;
            rip = next;
        }
        segat[nseg] = n; }
    /* SSE arithmetic that rounds is the host's own only while MXCSR rounds to nearest: such a translation
       checks that where it is entered (jit_rcbad, with jit_break), so nothing in it may load MXCSR */
    jit_fp_rc = OFF(jit_break) % 8u == 0 && OFF(jit_rcbad) == OFF(jit_break) + 4u;
    for (i = 0; i < n; i++) if (tops[i].kind == FC_SIMD && tops[i].cc == 0xAE) jit_fp_rc = 0;   /* ldmxcsr, fxrstor */
    if (jit_fp_rc && jit_simd_now)
        for (i = 0; i < n && !fpblk; i++) if (tops[i].kind == FC_SIMD && simd_do(NULL, &tops[i], 0)) {
            jit_fp_rc = 0; fpblk = !simd_do(NULL, &tops[i], 0); jit_fp_rc = 1;
        }
    /* the host flags before each op (forwards), then where the lazy flags have to be in c (backwards): at an
       exit when the code there can read them, before an op that reads them and cannot take them from NZCV */
    j->nzp[0] = NZ_NONE;
    for (i = 0; i < n; i++) j->nzp[i + 1] = (uint8_t)nz_after(&tops[i], j->nzp[i]);
    {   const blkop *last = &tops[n - 1];
        if (last->kind == FC_JMP || last->kind == FC_CALL) j->need[n] = (uint8_t)flags_live_at(c, endpc + (uint64_t)last->imm);
        else if (!fc_terminator(last->kind)) j->need[n] = (uint8_t)flags_live_at(c, endpc);
        else j->need[n] = 1; }                          /* ret, indirect: unknown; a conditional jump works its own out */
    for (i = n - 1, seg = nseg - 1, pc = endpc; i >= 0; i--) {
        const blkop *o = &tops[i];
        int na = j->need[i + 1], u = flag_use(o), nz = j->nzp[i], known = nz == NZ_ADD || nz == NZ_SUB || nz == NZ_LOGIC, r;
        if (i < segat[seg]) { seg--; for (k = segat[seg], pc = segrip[seg]; k <= i; k++) pc += tops[k].len; }   /* pc: the address after op i */
        if (op_gen(o, na)) r = u == FU_READ ? 1 : u == FU_KILL ? 0 : na;
        else switch (o->kind) {
        case FC_JCC: {
            uint64_t tgt = pc + (uint64_t)o->imm;
            int ft = i == n - 1 ? flags_live_at(c, pc) : na;
            if (tgt == e->rip || (i == n - 1 && pc == e->rip)) back = 1;
            r = map_cc(nz, o->cc) >= 0 ? (ft || flags_live_at(c, tgt)) : 1;
            break; }
        case FC_SETCC: case FC_CMOV: r = map_cc(nz, o->cc) >= 0 ? na : 1; break;
        case FC_INCDEC: r = na && !known; break;        /* the carry it keeps comes from NZCV where they hold it */
        case FC_ALU_RR: case FC_ALU_RI: case FC_ALU_RM_R: case FC_ALU_R_RM: case FC_GRP1: case FC_ALU_ACC:
            r = (o->aop == 2 || o->aop == 3) ? !known : 0;
            break;
        case FC_JMP: if (i == n - 1 && pc + (uint64_t)o->imm == e->rip) back = 1; r = na; break;
        default: r = u == FU_KILL ? 0 : na; break;      /* native rotates and shifts by CL: only where na is 0 */
        }
        j->need[i] = (uint8_t)r;
        pc -= o->len;
    }
    if (!fc_terminator(tops[n - 1].kind) && endpc == e->rip) back = 1;
    jit_w(1);
    /* the ops, for jh_gen (the block cache reuses e->ops; a linked translation outlives its entry) */
    jit_ptr = (uint32_t *)(((uintptr_t)jit_ptr + 7u) & ~(uintptr_t)7u);
    memcpy(jit_ptr, tops, (size_t)n * sizeof(blkop));
    j->ops = (const blkop *)(void *)jit_ptr;
    start = jit_ptr + (size_t)n * sizeof(blkop) / 4u;
    /* the most used guest registers get x20..x28 */
    memset(use, 0, sizeof use);
    for (i = 0; i < n; i++) {
        const blkop *o = &tops[i];
        if (!jit_native(o)) continue;
        if (o->base != FC_NOREG && !o->isreg && !o->ripr) use[o->base] += 2;
        if (o->index != FC_NOREG && !o->isreg) use[o->index] += 2;
        if (o->kind == FC_SIMD) {                       /* reg and rm are xmm registers, but for the integer 0F ops */
            if (jit_simd_now && simd_do(NULL, o, 0)) continue;
            if (o->cc >= 0xC8) { use[(o->cc & 7) | ((o->rex & 1) << 3)] += 2; continue; }
            if (o->cc != 0xBA) use[o->reg & 15] += 2;
            if (o->isreg) use[o->rm & 15] += 2;
            if (o->cc == 0xB1) use[X64_RAX] += 2;
            continue;
        }
        switch (o->kind) {
        case FC_PUSH: case FC_POP: case FC_CALL: case FC_RET: case FC_PUSH_RM: case FC_CALL_IND: use[X64_RSP] += 3; break;
        default: break;
        }
        if (o->kind == FC_ALU_ACC || o->kind == FC_TEST_ACC || o->kind == FC_CONV) use[X64_RAX] += 2;
        if (o->kind == FC_MULDIV) { use[X64_RAX] += 2; use[X64_RDX] += 2; if (o->isreg) use[o->rm & 15] += 2; continue; }
        if (o->kind == FC_SHIFT && o->cc) use[X64_RCX] += 2;
        if (o->kind == FC_GRP1 || o->kind == FC_TEST_I || o->kind == FC_INCDEC || o->kind == FC_SHIFT || o->kind == FC_NOTNEG ||
            o->kind == FC_MOV_RM_IMM || o->kind == FC_SETCC) { if (o->isreg) use[o->rm & 15] += 2; continue; }   /* reg is the /r field */
        if (o->kind == FC_LEAVE) { use[X64_RSP] += 3; use[X64_RBP] += 3; continue; }
        if (o->kind == FC_CONV) { use[X64_RDX] += o->aop; continue; }
        if (o->kind != FC_JCC && o->kind != FC_JMP && o->kind != FC_CALL && o->kind != FC_RET && o->kind != FC_NOP) {
            use[o->reg & 15] += 2;
            if (o->isreg) use[o->rm & 15] += 2;
        }
    }
    for (g = 0; g < 16; g++) j->host[g] = -1;
    for (k = 0; k < JIT_GREGS; k++) {
        int best = -1;
        for (g = 0; g < 16; g++) if (j->host[g] < 0 && use[g] > 0 && (best < 0 || use[g] > use[best])) best = g;
        if (best < 0) break;
        j->host[best] = (int8_t)(20 + k);
        j->cached |= (uint16_t)(1u << best);
    }
    j->head_rip = e->rip; j->head_n = segn[0];
    /* A trace that jumps back to its start keeps its registers across the jump, so at the start every
       register the trace writes counts as written: the first pass finds out which those are. */
    for (pass = back ? 0 : 1; pass < 2; pass++) {
        jw *w = &j->w;
        uint32_t *b1, *b2;
        uint16_t ever = j->ever;
        w->p = start; w->end = jit_end; w->fail = 0;
        j->nslow = 0; j->nxit = 0; j->nz = NZ_NONE; j->ever = 0; j->simd_live = 0;
        /* the chain entry: another translation jumps here; it ends there when chaining is off or the budget
           is short (c->eip is already this block's), else it charges the block as blk_step does */
        if (fpblk) a_ldr_x(w, T0, RC, OFF(jit_break)); else a_ldr_w(w, T0, RC, OFF(jit_break));   /* with jit_rcbad */
        b1 = a_cbnz_fix(w, T0, fpblk);
        a_ldr_w(w, T0, RC, OFF(left));
        a_rri(w, OPI_SUBS, 32, T0, T0, (unsigned)segn[0]);
        b2 = a_bcond_fix(w, C_LO);
        a_str_w(w, T0, RC, OFF(left));
        jit_bail[0] = b1; jit_bail[1] = b2;
        code = w->p;
        reload_cached(j);
        j->loop_head = w->p;
        j->dirty = pass ? ever : 0;
        for (pc = e->rip, i = 0, seg = 0; i < n && !w->fail; i++) {
            const blkop *o = &tops[i];
            if (i == segat[seg + 1]) { seg++; pc = segrip[seg]; seam(j, pc, segn[seg]); }
            j->pc = pc; j->next = pc + o->len; j->idx = i; j->segend = segat[seg + 1];
            j->seam = i == j->segend - 1 && seg + 1 < nseg;
            if (j->nz != j->nzp[i]) { if (j->nzp[i] == NZ_NONE) j->nz = NZ_NONE; else { w->fail = 1; break; } }   /* the plan is what the liveness stands on */
            pc = j->next;
            if (j->seam && o->kind == FC_JMP) continue;        /* the trace goes on at its target */
            if (!jit_op(j, o, j->need[i + 1], j->segend - i - 1)) { w->fail = 1; break; }
        }
        if (!w->fail && !fc_terminator(tops[n - 1].kind)) leave_to(j, pc, j->dirty);
        fix_to(jit_bail[0], w->p); fix_to(jit_bail[1], w->p);
        a_b_to(w, jit_exit);
        for (k = 0; k < j->nxit && !w->fail; k++) { fix_to(j->xit[k].br, w->p); leave_to(j, j->xit[k].rip, j->xit[k].dirty); }
        emit_slow(j);
        if (w->fail || jit_fix_bad) { jit_fix_bad = 0; jit_fail++; jit_w(0); return 0; }
    }
    __builtin___clear_cache((char *)jit_ptr, (char *)j->w.p);
    jit_w(0);
    e->code = code;
    jit_ptr = j->w.p;
    jit_blocks++;
    if (nseg > 1) jit_traces++;
    return 1;
}
/* run e's translation; link the exit that led here, when it was a linkable one */
#ifdef QRX_JIT_PROF
static int jit_compile_p(x64cpu *c, blk *e) { uint64_t t = prof_now(); int r = jit_compile(c, e); prof_cns += prof_now() - t; return r; }
#define jit_compile(c, e) jit_compile_p(c, e)
#endif
/* 0: not run (its SSE arithmetic rounds to nearest, MXCSR does not: the interpreter runs the block) */
static int jit_run(x64cpu *c, blk *e)
{
    uint32_t *code = (uint32_t *)e->code;
#ifdef QRX_JIT_PROF
    if (!(jit_runs & 0xFFFFFu) && getenv("QRX_X64_JIT_STATS")) { uint64_t t = prof_now(); if (t - prof_last > 30000000000ull) { prof_last = t; jit_report(); } }
#endif
    c->jit_rcbad = c->mxcsr & 0x6000u;
    if (c->jit_rcbad && (code[-JIT_PRO] >> 30) == 3u) return 0;   /* the chain entry loads jit_break and jit_rcbad as one */
    if (c->mem->id != jit_ibt_mem) { jit_ibt_clear(); jit_ibt_mem = c->mem->id; jit_link_site = NULL; }   /* another address space: other code at the same rips */
    if (jit_link_site && jit_link_rip == e->rip) {
        uint32_t *site = jit_link_site, *to = code - JIT_PRO;
        jit_w(1);
        *site = 0x14000000u | ((uint32_t)(to - site) & 0x03FFFFFFu);
        jit_w(0);
        __builtin___clear_cache((char *)site, (char *)(site + 1));
        jit_links++;
    }
    jit_link_site = NULL;
    c->jit_link = NULL;
    c->jit_break = c->jit_nochain;
    c->jit_ibt = jit_ibt;
    {   jit_ibt_e *t = &jit_ibt[(e->rip ^ (e->rip >> 13)) & (JIT_IBT_N - 1u)];
        t->rip = e->rip; t->entry = code - JIT_PRO; }
    jit_runs++;
    jit_enter(c, code);
    if (c->jit_link) { jit_link_site = (uint32_t *)c->jit_link; jit_link_rip = c->eip; }
    return 1;
}
