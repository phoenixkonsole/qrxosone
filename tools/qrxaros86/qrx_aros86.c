/*
 * QRXAROS86 core: guest memory and heap, the ELF loader for AROS i386/x86_64 executables
 * (relocatable objects, as AROS' LoadSeg takes them), the library vectors and their trap, calls
 * into guest code, guest lists and the start of a program.
 *
 * A library base in guest memory is laid out as AROS does it on x86: the jump table of
 * struct JumpVec (one pointer each) below the base, struct Library and its positive part above.
 * Each vector points to an 8-byte stub "mov eax, LIB<<16|VECTOR; int 0xA0; ret": the interpreter
 * calls our int hook, which runs the HLE function with the caller's arguments (cdecl on i386,
 * the System V registers on x86_64; the library base is the last argument on both) and puts the
 * result into eax/rax before the stub returns.
 */
#include "qrx_aros86.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
static int trace_skip(const char *name);

#define SENTINEL (QA_STUBS)            /* returning here ends a guest call */
#define NVEC 400u                      /* vectors of every library base (unknown ones log) */

/* ------------------------------------------------------------------ memory */
uint8_t qa_rd8(qa_ctx *q, uint64_t a) { uint8_t v = 0; qa_read(q, a, &v, 1); return v; }
uint16_t qa_rd16(qa_ctx *q, uint64_t a) { uint8_t b[2] = { 0, 0 }; qa_read(q, a, b, 2); return (uint16_t)(b[0] | b[1] << 8); }
uint32_t qa_rd32(qa_ctx *q, uint64_t a) { uint8_t b[4] = { 0 }; qa_read(q, a, b, 4); return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
uint64_t qa_rd64(qa_ctx *q, uint64_t a) { return (uint64_t)qa_rd32(q, a) | (uint64_t)qa_rd32(q, a + 4) << 32; }
uint64_t qa_rdptr(qa_ctx *q, uint64_t a) { return q->is64 ? qa_rd64(q, a) : qa_rd32(q, a); }
void qa_wr8(qa_ctx *q, uint64_t a, uint8_t v) { qa_write(q, a, &v, 1); }
void qa_wr16(qa_ctx *q, uint64_t a, uint16_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; qa_write(q, a, b, 2); }
void qa_wr32(qa_ctx *q, uint64_t a, uint32_t v) { uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; qa_write(q, a, b, 4); }
void qa_wr64(qa_ctx *q, uint64_t a, uint64_t v) { qa_wr32(q, a, (uint32_t)v); qa_wr32(q, a + 4, (uint32_t)(v >> 32)); }
void qa_wrptr(qa_ctx *q, uint64_t a, uint64_t v) { if (q->is64) qa_wr64(q, a, v); else qa_wr32(q, a, (uint32_t)v); }

int qa_read(qa_ctx *q, uint64_t a, void *dst, uint64_t n)
{
    if (a >> 32 || n > 0xFFFFFFFFu) { memset(dst, 0, n); return 0; }
    if (q->arm) return a64_read_mem(&q->ca, a, dst, n);
    if (q->arm32) return arm_read_mem(&q->cr, (uint32_t)a, dst, (uint32_t)n);
    return q->is64 ? x64_read_mem(&q->c64, a, dst, n) : x86_read_mem(&q->c32, (uint32_t)a, dst, (uint32_t)n);
}

int qa_write(qa_ctx *q, uint64_t a, const void *src, uint64_t n)
{
    if (a >> 32 || n > 0xFFFFFFFFu) return 0;
    if (q->arm) return a64_write_mem(&q->ca, a, src, n);
    if (q->arm32) return arm_write_mem(&q->cr, (uint32_t)a, src, (uint32_t)n);
    return q->is64 ? x64_write_mem(&q->c64, a, src, n) : x86_write_mem(&q->c32, (uint32_t)a, src, (uint32_t)n);
}

static int map(qa_ctx *q, uint64_t a, uint64_t n)
{
    if (q->arm) return a64_map(&q->ca, a, n);
    if (q->arm32) return arm_map(&q->cr, (uint32_t)a, (uint32_t)n);
    return q->is64 ? x64_map(&q->c64, a, n, 1) : x86_map(&q->c32, (uint32_t)a, (uint32_t)n, 1);
}

size_t qa_str(qa_ctx *q, uint64_t a, char *dst, size_t n)
{
    size_t i = 0;
    if (!n) return 0;
    while (a && i + 1 < n) {
        uint8_t c = qa_rd8(q, a + i);
        if (!c) break;
        dst[i++] = (char)c;
    }
    dst[i] = 0;
    return i;
}

uint64_t qa_strdup(qa_ctx *q, const char *s)
{
    size_t n = strlen(s) + 1;
    uint64_t a = qa_alloc(q, n, 0);
    if (a) qa_write(q, a, s, n);
    return a;
}

/* -------------------------------------------------------------------- heap */
/* A sorted block table on the host: the guest cannot corrupt it. Pages are mapped as the heap
 * grows; freed blocks are reused first fit and merged with free neighbours. */
uint64_t qa_alloc(qa_ctx *q, uint64_t size, int clear)
{
    uint32_t i;
    uint64_t a;
    size = (size + 15) & ~(uint64_t)15;
    if (!size) size = 16;
    for (i = 0; i < q->nblk; i++) {
        struct qa_blk *b = &q->blk[i];
        if (!b->used && b->size >= size) {
            if (b->size > size) {            /* split */
                if (q->nblk == q->capblk) break;
                memmove(&q->blk[i + 1], &q->blk[i], (q->nblk - i) * sizeof(*b));
                q->nblk++;
                q->blk[i + 1].addr = b->addr + size;
                q->blk[i + 1].size = b->size - size;
                q->blk[i + 1].used = 0;
                b->size = size;
            }
            b->used = 1;
            if (clear) {
                static const uint8_t z[4096];
                uint64_t o;
                for (o = 0; o < size; o += sizeof(z))
                    qa_write(q, b->addr + o, z, size - o < sizeof(z) ? size - o : sizeof(z));
            }
            return b->addr;
        }
    }
    if (q->heap_top + size > q->heap_hi) return 0;
    if (q->nblk == q->capblk) {
        uint32_t cap = q->capblk ? q->capblk * 2 : 4096;
        struct qa_blk *nb = (struct qa_blk *)realloc(q->blk, cap * sizeof(*nb));
        if (!nb) return 0;
        q->blk = nb;
        q->capblk = cap;
    }
    a = q->heap_top;
    {   /* map the pages the block reaches into */
        uint64_t mapped = (q->heap_top + 0xFFFu) & ~(uint64_t)0xFFFu, end = (a + size + 0xFFFu) & ~(uint64_t)0xFFFu;
        if (a == q->heap_lo) mapped = a;
        if (end > mapped && !map(q, mapped, end - mapped)) return 0;
    }
    q->heap_top += size;
    q->blk[q->nblk].addr = a;
    q->blk[q->nblk].size = size;
    q->blk[q->nblk].used = 1;
    q->nblk++;
    return a;                                /* fresh pages are zero */
}

static int find_blk(qa_ctx *q, uint64_t addr)
{
    uint32_t lo = 0, hi = q->nblk;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (q->blk[mid].addr < addr) lo = mid + 1; else hi = mid;
    }
    return lo < q->nblk && q->blk[lo].addr == addr ? (int)lo : -1;
}

void qa_free(qa_ctx *q, uint64_t addr)
{
    int i = find_blk(q, addr);
    if (i < 0 || !q->blk[i].used) return;
    q->blk[i].used = 0;
    if ((uint32_t)i + 1 < q->nblk && !q->blk[i + 1].used) {
        q->blk[i].size += q->blk[i + 1].size;
        memmove(&q->blk[i + 1], &q->blk[i + 2], (q->nblk - i - 2) * sizeof(q->blk[0]));
        q->nblk--;
    }
    if (i > 0 && !q->blk[i - 1].used) {
        q->blk[i - 1].size += q->blk[i].size;
        memmove(&q->blk[i], &q->blk[i + 1], (q->nblk - i - 1) * sizeof(q->blk[0]));
        q->nblk--;
    }
}

uint64_t qa_alloc_size(qa_ctx *q, uint64_t addr)
{
    int i = find_blk(q, addr);
    return i >= 0 && q->blk[i].used ? q->blk[i].size : 0;
}

/* ------------------------------------------------------------------- lists */
#define L (q->L)
void qa_newlist(qa_ctx *q, uint64_t l)
{
    qa_wrptr(q, l + L->List_lh_Head, l + L->List_lh_Tail);
    qa_wrptr(q, l + L->List_lh_Tail, 0);
    qa_wrptr(q, l + L->List_lh_TailPred, l + L->List_lh_Head);
}

void qa_addtail(qa_ctx *q, uint64_t l, uint64_t n)
{
    uint64_t tail = l + L->List_lh_Tail, pred = qa_rdptr(q, l + L->List_lh_TailPred);
    qa_wrptr(q, n + L->Node_ln_Succ, tail);
    qa_wrptr(q, n + L->Node_ln_Pred, pred);
    qa_wrptr(q, pred + L->Node_ln_Succ, n);
    qa_wrptr(q, l + L->List_lh_TailPred, n);
}

void qa_remove(qa_ctx *q, uint64_t n)
{
    uint64_t s = qa_rdptr(q, n + L->Node_ln_Succ), p = qa_rdptr(q, n + L->Node_ln_Pred);
    qa_wrptr(q, p + L->Node_ln_Succ, s);
    qa_wrptr(q, s + L->Node_ln_Pred, p);
}

uint64_t qa_remhead(qa_ctx *q, uint64_t l)
{
    uint64_t n = qa_rdptr(q, l + L->List_lh_Head);
    if (!n || !qa_rdptr(q, n + L->Node_ln_Succ)) return 0;
    qa_remove(q, n);
    return n;
}

/* ------------------------------------------------------------------- calls */
uint64_t qa_arg(qa_ctx *q, int i)
{
    if (q->arm) {   /* AAPCS64: x0-x7, then 8-byte stack slots */
        if (i < 8) return q->ca.x[i];
        return qa_rd64(q, q->ca.sp + 8 * (uint64_t)(i - 8));
    }
    if (q->arm32) {   /* AAPCS: r0-r3, then 4-byte stack slots */
        if (i < 4) return q->cr.r[i];
        return qa_rd32(q, q->cr.r[13] + 4 * (uint32_t)(i - 4));
    }
    if (q->is64) {
        static const int regs[6] = { X64_RDI, X64_RSI, X64_RDX, X64_RCX, X64_R8, X64_R9 };
        if (i < 6) return q->c64.r[regs[i]];
        return qa_rd64(q, q->c64.r[X64_RSP] + 8 + 8 * (uint64_t)(i - 6));
    }
    return qa_rd32(q, q->c32.r[X86_ESP] + 4 + 4 * (uint32_t)i);
}

uint64_t qa_call_guest(qa_ctx *q, uint64_t fn, int nargs, const uint64_t *args, int *ok)
{
    if (q->arm) {
        a64cpu *c = &q->ca;
        uint64_t saved[31], sp = c->sp, pc = c->pc, r;
        int i, f;
        memcpy(saved, c->x, sizeof(saved));
        c->sp = (c->sp - 256) & ~(uint64_t)15;
        if (nargs > 8) {
            c->sp -= (uint64_t)((nargs - 8 + 1) & ~1) * 8;
            for (i = 8; i < nargs; i++) qa_wr64(q, c->sp + 8 * (uint64_t)(i - 8), args[i]);
        }
        for (i = 0; i < nargs && i < 8; i++) c->x[i] = args[i];
        c->x[30] = SENTINEL;
        c->pc = fn;
        c->depth++;
        f = a64_run(c, SENTINEL);
        c->depth--;
        r = c->x[0];
        if (ok) *ok = (f == A64_OK && !c->stop);
        memcpy(c->x, saved, sizeof(saved));
        c->sp = sp;
        c->pc = pc;
        return r;
    }
    if (q->arm32) {
        armcpu *c = &q->cr;
        uint32_t saved[16], r;
        int i, f;
        memcpy(saved, c->r, sizeof(saved));
        c->r[13] = (c->r[13] - 256) & ~(uint32_t)7;
        if (nargs > 4) {
            c->r[13] -= (uint32_t)((nargs - 4 + 1) & ~1) * 4;
            for (i = 4; i < nargs; i++) qa_wr32(q, c->r[13] + 4 * (uint32_t)(i - 4), (uint32_t)args[i]);
        }
        for (i = 0; i < nargs && i < 4; i++) c->r[i] = (uint32_t)args[i];
        if (q->call_base) { c->r[12] = (uint32_t)q->call_base; q->call_base = 0; }   /* a library function's base */
        c->r[14] = (uint32_t)SENTINEL;
        c->r[15] = (uint32_t)fn;
        c->depth++;
        f = arm_run(c, (uint32_t)SENTINEL);
        c->depth--;
        r = c->r[0];
        if (ok) *ok = (f == ARM_OK && !c->stop);
        memcpy(c->r, saved, sizeof(saved));
        return r;
    }
    if (!q->is64) {
        uint32_t a[16];
        int i;
        for (i = 0; i < nargs && i < 16; i++) a[i] = (uint32_t)args[i];
        return x86_call(&q->c32, (uint32_t)fn, nargs, a, ok);
    } else {
        x64cpu *c = &q->c64;
        static const int regs[6] = { X64_RDI, X64_RSI, X64_RDX, X64_RCX, X64_R8, X64_R9 };
        uint64_t saved[16], rip = c->eip, cur = c->cur_eip, r;
        int i, f;
        memcpy(saved, c->r, sizeof(saved));
        c->r[X64_RSP] = (c->r[X64_RSP] - 256) & ~(uint64_t)15;   /* below the red zone, aligned */
        for (i = nargs - 1; i >= 6; i--) { c->r[X64_RSP] -= 8; qa_wr64(q, c->r[X64_RSP], args[i]); }
        if (nargs > 6 && (nargs - 6) % 2) { c->r[X64_RSP] -= 8; }
        for (i = 0; i < nargs && i < 6; i++) c->r[regs[i]] = args[i];
        if (q->call_base) { c->r[X64_R12] = q->call_base; q->call_base = 0; }   /* a library function's base */
        c->r[X64_RSP] -= 8;
        qa_wr64(q, c->r[X64_RSP], SENTINEL);
        c->eip = fn;
        c->depth++;
        f = x64_run(c, SENTINEL);
        c->depth--;
        r = c->r[X64_RAX];
        if (ok) *ok = (f == X86_OK && !c->stop);
        memcpy(c->r, saved, sizeof(saved));
        c->eip = rip;
        c->cur_eip = cur;
        return r;
    }
}

void qa_log(qa_ctx *q, const char *fmt, ...)
{
    va_list ap;
#ifdef __AROS__
    /* QRX OS One 64: the messages go with the program's output. A process started with Run gets
     * the error stream of the shell it came from, and once that shell has ended (a script) the
     * first write there never returns: the program stood still after its first message. */
    FILE *o = stdout;
#else
    FILE *o = stderr;
#endif
    (void)q;
    fputs("[aros86] ", o);
    va_start(ap, fmt);
    vfprintf(o, fmt, ap);
    va_end(ap);
    fputc('\n', o);
    fflush(o);
}

static int trap(qa_ctx *q, uint32_t idx)
{
    uint32_t li = idx >> 16, vec = idx & 0xFFFFu;
    qa_lib *lib;
    uint32_t i;
    uint64_t r = 0;
    if (li >= q->nlibs) return 0;
    lib = &q->libs[li];
    lib->calls++;
    q->lib_calls++;
    q->cur_lib = li;
    q->cur_lvo = (int16_t)(-(int)vec * 6);
    q->last_ret = q->arm ? q->ca.x[30] : q->arm32 ? q->cr.r[14] : q->is64 ? qa_rd64(q, q->c64.r[X64_RSP]) : qa_rd32(q, q->c32.r[X86_ESP]);
    snprintf(q->last_call, sizeof(q->last_call), "%s vector %u", lib->def->name, vec);
    for (i = 0; i < lib->def->nfuncs; i++)
        if (lib->def->funcs[i].lvo == q->cur_lvo && lib->def->funcs[i].fn) {
            if (q->trace && !trace_skip(lib->def->funcs[i].name))
                qa_log(q, "%s/%s(%llx, %llx, %llx, %llx)", lib->def->name, lib->def->funcs[i].name,
                       (unsigned long long)qa_arg(q, 0), (unsigned long long)qa_arg(q, 1),
                       (unsigned long long)qa_arg(q, 2), (unsigned long long)qa_arg(q, 3));
            r = lib->def->funcs[i].fn(q);
            break;
        }
    if (i == lib->def->nfuncs) {
        const char *fn = "?";
        uint32_t k;
        for (k = 0; k < lib->def->nnames; k++) if (lib->def->names[k].vec == vec) fn = lib->def->names[k].name;
        lib->missing++;
        qa_log(q, "%s vector %u (%s) not implemented (args %llx %llx %llx)", lib->def->name, vec, fn,
               (unsigned long long)qa_arg(q, 0), (unsigned long long)qa_arg(q, 1), (unsigned long long)qa_arg(q, 2));
    }
    if (q->arm) q->ca.x[0] = r;
    else if (q->arm32) { q->cr.r[0] = (uint32_t)r; q->cr.r[1] = (uint32_t)(r >> 32); }
    else if (q->is64) q->c64.r[X64_RAX] = r; else q->c32.r[X86_EAX] = (uint32_t)r;
    if (q->exited) {
        if (q->arm) q->ca.stop = 1; else if (q->arm32) q->cr.stop = 1; else if (q->is64) q->c64.stop = 1; else q->c32.stop = 1;
    }
    return 1;
}

/* 32-bit ARM: each vector's stub is SVC #(library << 16 | vector) */
static int svc32_hook(armcpu *c, uint32_t imm) { return trap((qa_ctx *)c->user, imm); }

/* AArch64: SVC #0xA0 with the vector in x16 */
static int svc_hook(a64cpu *c, uint32_t imm) { return imm == QA_TRAP_VECTOR && trap((qa_ctx *)c->user, (uint32_t)c->x[16]); }

static int int32_hook(x86cpu *c, int v) { return v == QA_TRAP_VECTOR && trap((qa_ctx *)c->user, c->r[X86_EAX]); }
static int int64_hook(x64cpu *c, int v) { return v == QA_TRAP_VECTOR && trap((qa_ctx *)c->user, (uint32_t)c->r[X64_RAX]); }

/* QRX_AROS86_TRACE_SKIP=name,name...: calls --trace leaves out (a program's hot loops; in QRX OS One
 * 64 every trace line goes through the console and slows the program down) */
static int trace_skip(const char *name)
{
    static char list[1024];
    static int init;
    const char *p;
    size_t n = strlen(name);
    if (!init) {
        const char *e = getenv("QRX_AROS86_TRACE_SKIP");
        init = 1;
        snprintf(list, sizeof(list), ",%s,", e ? e : "");
    }
    for (p = list; (p = strstr(p, name)) != NULL; p++)
        if (p[-1] == ',' && p[n] == ',') return 1;
    return 0;
}

/* --------------------------------------------------------------- libraries */
static const qa_libdef *const known[] = { &qa_exec_lib, &qa_dos_lib, &qa_utility_lib, &qa_locale_lib,
                                          &qa_autoinit_lib, &qa_timer_dev, &qa_input_dev, &qa_amigaguide_lib, &qa_bsdsocket_lib, &qa_iffparse_lib,
                                          &qa_rexxsyslib_lib, &qa_z1_lib };

static uint64_t make_lib(qa_ctx *q, const qa_libdef *def);
uint64_t qa_make_lib(qa_ctx *q, const qa_libdef *def) { return make_lib(q, def); }

static uint64_t make_lib(qa_ctx *q, const qa_libdef *def)
{
    uint32_t li = q->nlibs, v, pos = L->Library_SIZE + def->possize, nvec = def->nvec ? def->nvec : NVEC;
    uint32_t ssz = q->arm ? 16 : 8;     /* AArch64 stub: movz/movk x16, svc #0xA0, ret */
    uint64_t blk, base, stubs;
    uint8_t code[8] = { 0xB8, 0, 0, 0, 0, 0xCD, QA_TRAP_VECTOR, 0xC3 };
    if (li >= QA_MAX_LIBS) return 0;
    blk = qa_alloc(q, nvec * q->psize + pos, 1);
    stubs = q->stub_next;
    if (!blk || stubs + nvec * ssz > QA_STUBS + 0x100000u) return 0;
    q->stub_next += nvec * ssz;
    base = blk + nvec * q->psize;
    for (v = 1; v < nvec; v++) {
        uint32_t idx = li << 16 | v;
        memcpy(code + 1, &idx, 4);             /* little endian imm32 */
        code[1] = (uint8_t)idx; code[2] = (uint8_t)(idx >> 8); code[3] = (uint8_t)(idx >> 16); code[4] = (uint8_t)(idx >> 24);
        if (q->arm) {
            uint64_t at = stubs + v * 16;
            qa_wr32(q, at, 0xD2800010u | (idx & 0xFFFFu) << 5);           /* movz x16, #lo */
            qa_wr32(q, at + 4, 0xF2A00010u | (idx >> 16) << 5);           /* movk x16, #hi, lsl #16 */
            qa_wr32(q, at + 8, 0xD4000001u | QA_TRAP_VECTOR << 5);        /* svc #0xA0 */
            qa_wr32(q, at + 12, 0xD65F03C0u);                             /* ret */
            qa_wrptr(q, base - (uint64_t)v * q->psize, at);
            continue;
        }
        if (q->arm32) {   /* svc #idx ; bx lr */
            uint64_t at = stubs + v * 8;
            qa_wr32(q, at, 0xEF000000u | (idx & 0xFFFFFFu));
            qa_wr32(q, at + 4, 0xE12FFF1Eu);
            qa_wrptr(q, base - (uint64_t)v * q->psize, at);
            continue;
        }
        if (q->is64) x64_write_mem_force(&q->c64, stubs + v * 8, code, 8);
        else x86_write_mem(&q->c32, (uint32_t)(stubs + v * 8), code, 8);
        qa_wrptr(q, base - (uint64_t)v * q->psize, stubs + v * 8);
    }
    qa_wr8(q, base + L->Library_lib_Node + L->Node_ln_Type, 9);         /* NT_LIBRARY */
    qa_wrptr(q, base + L->Library_lib_Node + L->Node_ln_Name, qa_strdup(q, def->name));
    qa_wr16(q, base + L->Library_lib_NegSize, (uint16_t)(nvec * q->psize));
    qa_wr16(q, base + L->Library_lib_PosSize, (uint16_t)pos);
    qa_wr16(q, base + L->Library_lib_Version, def->version);
    qa_wr16(q, base + L->Library_lib_OpenCnt, 1);
    q->libs[li].def = def;
    q->libs[li].base = base;
    q->libs[li].nvec = nvec;
    q->nlibs++;
    return base;
}

static int load_at(qa_ctx *q, const uint8_t *e, size_t size, uint64_t *entry, uint64_t at, int is_lib);

/* A library from disk: an AROS ELF library of the program's architecture, as LDDemon finds it (the
 * name as given, PROGDIR:, PROGDIR:Libs/, LIBS:). It is loaded after the program, its ROMTag's
 * InitTable builds the base (the function table's pointers become the jump table), InitLib runs and
 * then the library's Open vector, as exec's OpenLibrary does. Its code then runs like the program's,
 * and its own calls go to this layer's libraries. x86_64 for now: the base travels in %r12. */
static uint64_t disk_library(qa_ctx *q, const char *name, const char *b, uint32_t version)
{
    static const char *const dirs[] = { "", "PROGDIR:", "PROGDIR:Libs/", "LIBS:" };
    char path[QA_PATH], host[QA_PATH];
    uint64_t entry, start, end, a, tag = 0, init, ft, dsize, initfn, blk, base, n, k, p = q->psize, r;
    uint8_t *e = NULL;
    size_t size = 0;
    unsigned d;
    int ok = 0, li = (int)q->nlibs;
    qa_libdef *def;
    if (li >= QA_MAX_LIBS) return 0;
    for (d = 0; d < sizeof(dirs) / sizeof(dirs[0]) && !e; d++) {
        FILE *f;
        long sz;
        if (d == 0) snprintf(path, sizeof(path), "%s", name);
        else snprintf(path, sizeof(path), "%s%s", dirs[d], b);
        if (!qa_host_path(q, path, host, sizeof(host)) || !(f = fopen(host, "rb"))) continue;
        if (fseek(f, 0, SEEK_END) == 0 && (sz = ftell(f)) > 64 && sz < (64L << 20) && fseek(f, 0, SEEK_SET) == 0
            && (e = (uint8_t *)malloc((size_t)sz)) && fread(e, 1, (size_t)sz, f) == (size_t)sz) size = (size_t)sz;
        else { free(e); e = NULL; }
        fclose(f);
        if (e && (size < 20 || memcmp(e, "\177ELF", 4) || (e[18] | e[19] << 8) != (q->arm ? 183 : q->arm32 ? 40 : q->is64 ? 62 : 3))) { free(e); e = NULL; }
    }
    if (!e) return 0;
    start = (q->image_end + 0xFFFF) & ~(uint64_t)0xFFFF;
    q->error[0] = 0;
    if (load_at(q, e, size, &entry, start, 1)) {
        qa_log(q, "OpenLibrary(\"%s\"): %s", path, q->error);
        q->error[0] = 0;
        free(e);
        return 0;
    }
    free(e);
    end = q->image_end;
    for (a = start; a + 64 <= end && !tag; a += 2)            /* the ROMTag: RTC_MATCHWORD, rt_MatchTag = itself */
        if (qa_rd16(q, a) == 0x4AFC && qa_rdptr(q, a + p) == a) tag = a;
    if (!tag || !(qa_rd8(q, tag + 3 * p) & 0x80)) {           /* RTF_AUTOINIT */
        qa_log(q, "OpenLibrary(\"%s\"): no auto-init ROMTag", path);
        return 0;
    }
    init = qa_rdptr(q, tag + 3 * p + 4 + 2 * p);               /* rt_Init: dataSize, funcTable, dataTable, initRoutine */
    if (p == 8) init = qa_rdptr(q, tag + 48);
    dsize = qa_rdptr(q, init); ft = qa_rdptr(q, init + p); initfn = qa_rdptr(q, init + 3 * p);
    for (n = 0; n < 1024 && qa_rdptr(q, ft + n * p) != (p == 8 ? ~(uint64_t)0 : 0xFFFFFFFFu); n++) ;
    if (!n || n >= 1024 || dsize < L->Library_SIZE || dsize > 65536) {
        qa_log(q, "OpenLibrary(\"%s\"): unexpected InitTable", path);
        return 0;
    }
    blk = qa_alloc(q, n * p + dsize, 1);
    if (!blk) return 0;
    base = blk + n * p;
    for (k = 0; k < n; k++) qa_wrptr(q, base - (k + 1) * p, qa_rdptr(q, ft + k * p));
    qa_wr8(q, base + L->Library_lib_Node + L->Node_ln_Type, 9);         /* NT_LIBRARY */
    qa_wrptr(q, base + L->Library_lib_Node + L->Node_ln_Name, qa_rdptr(q, tag + (p == 8 ? 32 : 16)));
    qa_wr16(q, base + L->Library_lib_NegSize, (uint16_t)(n * p));
    qa_wr16(q, base + L->Library_lib_PosSize, (uint16_t)dsize);
    qa_wr16(q, base + L->Library_lib_Version, qa_rd8(q, tag + 3 * p + 1));
    qa_wrptr(q, base + L->Library_lib_IdString, qa_rdptr(q, tag + (p == 8 ? 40 : 20)));
    if (initfn) {
        uint64_t args[3];
        args[0] = base; args[1] = 0; args[2] = q->sysbase;
        r = qa_call_guest(q, initfn, 3, args, &ok);
        if (!ok || !r) { qa_log(q, "OpenLibrary(\"%s\"): its init routine failed", path); return 0; }
        base = r;
    }
    if (qa_rd16(q, base + L->Library_lib_Version) < version) {
        qa_log(q, "OpenLibrary(\"%s\", %u): version %u", path, version, qa_rd16(q, base + L->Library_lib_Version));
        return 0;
    }
    {   /* LVO 1: Open(version); the base in %r12 (x86_64) or as the last argument (i386, AArch64) */
        uint64_t args[2];
        args[0] = version;
        args[1] = base;
        if ((q->is64 && !q->arm) || q->arm32) q->call_base = base;
        r = qa_call_guest(q, qa_rdptr(q, base - p), 2, args, &ok);
        if (!ok || !r) { qa_log(q, "OpenLibrary(\"%s\"): its Open vector failed", path); return 0; }
    }
    def = (qa_libdef *)calloc(1, sizeof(*def));
    if (!def) return r;
    def->name = strdup(b);
    def->version = qa_rd16(q, base + L->Library_lib_Version);
    def->nvec = (uint32_t)n + 1;
    q->libs[li].def = def;
    q->libs[li].base = base;
    q->libs[li].nvec = (uint32_t)n + 1;
    q->libs[li].disk = 1;
    q->nlibs++;
    if (q->trace) qa_log(q, "OpenLibrary(\"%s\"): loaded at %llx, %llu vectors", path, (unsigned long long)start, (unsigned long long)n);
    return r;
}

uint64_t qa_open_library(qa_ctx *q, const char *name, uint32_t version)
{
    const char *b = strrchr(name, '/');
    uint32_t i;
    b = b ? b + 1 : (strchr(name, ':') ? strchr(name, ':') + 1 : name);
    for (i = 0; i < q->nlibs; i++)
        if (!strcmp(q->libs[i].def->name, b))
            return q->libs[i].def->version >= version ? q->libs[i].base : 0;
    for (i = 0; i < sizeof(known) / sizeof(known[0]); i++)
        if (!strcmp(known[i]->name, b))
            return known[i]->version >= version ? make_lib(q, known[i]) : 0;
    {
        const qa_libdef *d = qa_crt_libdef(q, b);
        if (d) {
            uint64_t base = make_lib(q, d);
            if (base && q->ctype_off && (!strcmp(b, "stdc.library") || !strcmp(b, "stdlib.library"))) qa_crt_ctype(q, base + q->ctype_off);
            return base;
        }
        d = qa_gui_libdef(q, b, version);
        if (d) return make_lib(q, d);
    }
    {
        uint64_t base = disk_library(q, name, b, version);
        if (base) return base;
    }
    qa_log(q, "OpenLibrary(\"%s\", %u): not available in QRXAROS86", name, version);
    return 0;
}

/* --------------------------------------------------------------- RawDoFmt */
size_t qa_rawdofmt(qa_ctx *q, const char *f, uint64_t data, char *out, size_t outsz, uint64_t *data_end)
{
    size_t n = 0;
    char tmp[600];
#define PUT(ch) do { if (n + 1 < outsz) out[n] = (ch); n++; } while (0)
    while (*f) {
        int left = 0, zero = 0, width = 0, prec = -1, size = 'h', k;
        char conv, *t;
        uint64_t v;
        if (*f != '%') { PUT(*f++); continue; }
        f++;
        if (*f == '%') { PUT('%'); f++; continue; }
        if (*f == '-') { left = 1; f++; }
        if (*f == '0') { zero = 1; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        if (*f == '.') { prec = 0; f++; while (*f >= '0' && *f <= '9') prec = prec * 10 + (*f++ - '0'); }
        if (*f == 'l' || *f == 'i') size = *f++;
        conv = *f ? *f++ : 0;
        t = tmp;
        switch (conv) {
        case 'b': case 's': {                   /* pointers: IPTR wide */
            uint64_t p = qa_rdptr(q, data);
            data += q->psize;
            qa_str(q, p, tmp, (prec >= 0 && (size_t)prec < sizeof(tmp)) ? (size_t)prec + 1 : sizeof(tmp));
            break;
        }
        case 'c':
            if (size == 'h') { v = qa_rd16(q, data); data += 2; }
            else if (size == 'l') { v = qa_rd32(q, data); data += 4; }
            else { v = qa_rdptr(q, data); data += q->psize; }
            tmp[0] = (char)v; tmp[1] = 0;
            break;
        case 'd': case 'u': case 'x': case 'X': case 'p': {
            int64_t sv;
            if (conv == 'p') { v = qa_rdptr(q, data); data += q->psize; sv = (int64_t)v; conv = 'x'; }
            else if (size == 'h') { v = qa_rd16(q, data); data += 2; sv = (int16_t)v; }
            else if (size == 'l') { v = qa_rd32(q, data); data += 4; sv = (int32_t)v; }
            else { v = qa_rdptr(q, data); data += q->psize; sv = q->is64 ? (int64_t)v : (int32_t)v; }
            if (conv == 'd') snprintf(tmp, sizeof(tmp), "%lld", (long long)sv);
            else if (conv == 'u') snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)v);
            else snprintf(tmp, sizeof(tmp), conv == 'X' ? "%llX" : "%llx", (unsigned long long)v);
            break;
        }
        default:
            tmp[0] = 0;
        }
        k = (int)strlen(t);
        if (!left) while (k < width) { PUT(zero && conv != 's' ? '0' : ' '); width--; }
        while (*t) PUT(*t++);
        if (left) while (k < width) { PUT(' '); width--; }
    }
    if (outsz) out[n < outsz ? n : outsz - 1] = 0;
    if (data_end) *data_end = data;
    return n;
#undef PUT
}
#undef L

/* ------------------------------------------------------------- the loader */
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* AArch64 (ELF for the Arm 64-bit Architecture): V = S + A, at P; 0 when done */
static int arm_reloc(qa_ctx *q, uint32_t type, uint64_t V, uint64_t P)
{
    uint32_t ins = qa_rd32(q, P);
    int64_t d;
    switch (type) {
    case 257: qa_wr64(q, P, V); return 0;                                      /* ABS64 */
    case 258: qa_wr32(q, P, (uint32_t)V); return 0;                            /* ABS32 */
    case 259: qa_wr16(q, P, (uint16_t)V); return 0;                            /* ABS16 */
    case 260: qa_wr64(q, P, V - P); return 0;                                  /* PREL64 */
    case 261: qa_wr32(q, P, (uint32_t)(V - P)); return 0;                      /* PREL32 */
    case 262: qa_wr16(q, P, (uint16_t)(V - P)); return 0;                      /* PREL16 */
    case 263: case 264: case 265: case 266: case 267: case 268: case 269: {    /* MOVW_UABS_G0..G3 (_NC) */
        unsigned g = type == 263 || type == 264 ? 0 : type == 265 || type == 266 ? 1 : type == 267 || type == 268 ? 2 : 3;
        ins = (ins & ~(0xFFFFu << 5)) | (uint32_t)((V >> (16 * g)) & 0xFFFF) << 5;
        break;
    }
    case 275: case 276:                                                         /* ADR_PREL_PG_HI21 (_NC) */
        d = (int64_t)((V & ~(uint64_t)0xFFF) - (P & ~(uint64_t)0xFFF)) >> 12;
        ins = (ins & 0x9F00001Fu) | (uint32_t)(d & 3) << 29 | (uint32_t)((d >> 2) & 0x7FFFF) << 5;
        break;
    case 274:                                                                   /* ADR_PREL_LO21 */
        d = (int64_t)(V - P);
        ins = (ins & 0x9F00001Fu) | (uint32_t)(d & 3) << 29 | (uint32_t)((d >> 2) & 0x7FFFF) << 5;
        break;
    case 277: ins = (ins & ~(0xFFFu << 10)) | (uint32_t)(V & 0xFFF) << 10; break;               /* ADD_ABS_LO12_NC */
    case 278: ins = (ins & ~(0xFFFu << 10)) | (uint32_t)(V & 0xFFF) << 10; break;               /* LDST8_ABS_LO12_NC */
    case 284: ins = (ins & ~(0xFFFu << 10)) | (uint32_t)((V & 0xFFF) >> 1) << 10; break;        /* LDST16 */
    case 285: ins = (ins & ~(0xFFFu << 10)) | (uint32_t)((V & 0xFFF) >> 2) << 10; break;        /* LDST32 */
    case 286: ins = (ins & ~(0xFFFu << 10)) | (uint32_t)((V & 0xFFF) >> 3) << 10; break;        /* LDST64 */
    case 299: ins = (ins & ~(0xFFFu << 10)) | (uint32_t)((V & 0xFFF) >> 4) << 10; break;        /* LDST128 */
    case 279: d = (int64_t)(V - P) >> 2; ins = (ins & ~(0x3FFFu << 5)) | (uint32_t)(d & 0x3FFF) << 5; break;    /* TSTBR14 */
    case 280: case 273:                                                          /* CONDBR19, LD_PREL_LO19 */
        d = (int64_t)(V - P) >> 2; ins = (ins & ~(0x7FFFFu << 5)) | (uint32_t)(d & 0x7FFFF) << 5; break;
    case 282: case 283:                                                          /* JUMP26, CALL26 */
        d = (int64_t)(V - P) >> 2;
        ins = (ins & 0xFC000000u) | (uint32_t)(d & 0x3FFFFFF);
        break;
    default:
        snprintf(q->error, sizeof(q->error), "AArch64 relocation type %u", type);
        return -1;
    }
    qa_wr32(q, P, ins);
    return 0;
}

/* AArch64 AROS programs call the C libraries (stdc, posixc, stdcio) through stubs linked in from
 * the SDK, whose vector numbers differ from the x86 AROS ones this layer's tables come from:
 *   ldr x16, =XBase ; ldr x16, [x16] ; mov x17, #vec*8 ; sub x17, x16, x17 ; ldr x17, [x17] ; br x17
 * The stub's symbol is the function's name: read the program's own vector table from them. */
static void arm_stubs(qa_ctx *q, const uint8_t *e, size_t size, uint64_t shoff, uint32_t shentsz,
                      uint32_t shnum, uint32_t symsec, const uint64_t *sbase)
{
    const uint8_t *sh = e + shoff + (uint64_t)symsec * shentsz, *strsh;
    uint64_t off = le64(sh + 24), n = le64(sh + 32) / 24, k, j, stroff, strsz;
    uint32_t link = le32(sh + 40);
    if (link >= shnum || off + n * 24 > size) return;
    strsh = e + shoff + (uint64_t)link * shentsz;
    stroff = le64(strsh + 24); strsz = le64(strsh + 32);
    if (stroff + strsz > size) return;
#define SYM_ADDR(p) (le16((p) + 6) && le16((p) + 6) < shnum && sbase[le16((p) + 6)] ? sbase[le16((p) + 6)] + le64((p) + 8) : 0)
#define SYM_NAME(p) (le32(p) < strsz ? (const char *)e + stroff + le32(p) : "")
    for (k = 1; k < n; k++) {
        const uint8_t *sy = e + off + k * 24;
        uint64_t a = SYM_ADDR(sy), lit, var;
        uint32_t w[6], vec;
        const char *nm = SYM_NAME(sy);
        int i;
        if ((sy[4] & 15) != 2 /* STT_FUNC */ || !a || !*nm) continue;
        if (!strcmp(nm, "__ctype_init")) {   /* __ctype_b_ptr = &StdCBase->__ctype_b: the field's offset */
            uint32_t o;
            for (o = 0; o < 256 && !q->ctype_off; o++) {
                if (q->arm) {
                    uint32_t x = qa_rd32(q, a + (o & ~3u));
                    if (!(o & 3) && (x & 0xFFC003E0u) == 0x91000000u) q->ctype_off = (x >> 10) & 0xFFF;   /* add xd, x0, #off */
                } else if (qa_rd8(q, a + o) == 0x48 && qa_rd8(q, a + o + 1) == 0x8D) {               /* lea off(%rdx),%rax */
                    if (qa_rd8(q, a + o + 2) == 0x82) q->ctype_off = qa_rd32(q, a + o + 3);
                    else if (qa_rd8(q, a + o + 2) == 0x42) q->ctype_off = qa_rd8(q, a + o + 3);
                }
            }
            if (q->ctype_off >= 512) q->ctype_off = 0;
        }
        for (i = 0; i < 6; i++) w[i] = qa_rd32(q, a + 4u * i);
        if (!q->arm) {   /* x86_64: movabs $XBase,%r11 ; mov (%r11),%r11 ; jmp *-vec*8(%r11) */
            int32_t disp;
            if ((w[0] & 0xFFFF) != 0xBB49u || qa_rd32(q, a + 10) != 0x411B8B4Du
                || (qa_rd32(q, a + 14) & 0xFFFF) != 0xA3FFu) continue;
            disp = (int32_t)qa_rd32(q, a + 16);
            if (disp >= 0 || (-disp) % 8) continue;
            var = qa_rd64(q, a + 2);
            vec = (uint32_t)(-disp) / 8;
        } else {
            if ((w[0] & 0xFF00001Fu) != 0x58000010u || w[1] != 0xF9400210u || (w[2] & 0xFFE0001Fu) != 0xD2800011u
                || w[3] != 0xCB110211u || w[4] != 0xF9400231u || w[5] != 0xD61F0220u) continue;
            lit = a + (uint64_t)(((int64_t)(int32_t)(w[0] << 8) >> 13) * 4);
            var = qa_rd64(q, lit);
            vec = ((w[2] >> 5) & 0xFFFF) / 8;
        }
        for (j = 1; j < n; j++) {
            const uint8_t *s2 = e + off + j * 24;
            const char *bn = SYM_NAME(s2);
            size_t L = strlen(bn), c;
            qa_armstub *t;
            if (SYM_ADDR(s2) != var || L < 5 || strcmp(bn + L - 4, "Base")) continue;
            t = (qa_armstub *)realloc(q->armstub, (q->narmstub + 1) * sizeof(*t));
            if (!t) return;
            q->armstub = t;
            t += q->narmstub++;
            for (c = 0; c < L - 4 && c < 16; c++) t->lib[c] = (char)(bn[c] >= 'A' && bn[c] <= 'Z' ? bn[c] + 32 : bn[c]);
            strcpy(t->lib + c, ".library");
            t->v.vec = (unsigned short)vec;
            {   /* "__mkdir_PosixCBase_wrapper": a stub the SDK names after its base */
                size_t nl = strlen(nm), bl = strlen(bn);
                if (nl > bl + 11 && !strncmp(nm, "__", 2) && !strcmp(nm + nl - 8, "_wrapper")
                    && !strncmp(nm + nl - 8 - bl, bn, bl) && nm[nl - 9 - bl] == '_')
                    t->v.name = strndup(nm + 2, nl - 11 - bl);
                else
                    t->v.name = strdup(nm);
            }
            break;
        }
    }
#undef SYM_ADDR
#undef SYM_NAME
}

/* 32-bit ARM (ELF for the Arm Architecture): REL sections keep the addend in place; 0 when done */
static int arm32_reloc(qa_ctx *q, uint32_t type, uint32_t S, uint32_t P, int rela, uint32_t A)
{
    uint32_t ins = qa_rd32(q, P), v;
    switch (type) {
    case 0: case 40: return 0;                                                 /* NONE, V4BX */
    case 2: qa_wr32(q, P, S + (rela ? A : ins)); return 0;                     /* ABS32 */
    case 3: qa_wr32(q, P, S + (rela ? A : ins) - P); return 0;                 /* REL32 */
    case 42:                                                                   /* PREL31 */
        if (!rela) A = (uint32_t)((int32_t)(ins << 1) >> 1);
        qa_wr32(q, P, (ins & 0x80000000u) | ((S + A - P) & 0x7FFFFFFFu));
        return 0;
    case 1: case 28: case 29:                                                  /* PC24, CALL, JUMP24 */
        if (!rela) A = (uint32_t)(((int32_t)(ins << 8)) >> 6);
        v = (S + A - P) >> 2;
        qa_wr32(q, P, (ins & 0xFF000000u) | (v & 0x00FFFFFFu));
        return 0;
    case 43: case 44:                                                          /* MOVW_ABS_NC, MOVT_ABS */
        if (!rela) A = (uint32_t)(int32_t)(int16_t)(((ins >> 4) & 0xF000) | (ins & 0xFFF));
        v = S + A;
        if (type == 44) v >>= 16;
        qa_wr32(q, P, (ins & 0xFFF0F000u) | ((v & 0xF000) << 4) | (v & 0xFFF));
        return 0;
    default:
        snprintf(q->error, sizeof(q->error), "ARM relocation type %u", type);
        return -1;
    }
}

/* arm-aros programs of the old SDK call arosc.library through named stubs, as i386 ones do:
 * "printf: ldr r12, [pc, #4] ; ldr r12, [r12] ; ldr pc, [r12, #-vec*4] ; .word aroscbase" */
static void arm32_stubs(qa_ctx *q, const uint8_t *e, size_t size, uint64_t shoff, uint32_t shentsz,
                        uint32_t shnum, uint32_t symsec, const uint64_t *sbase)
{
    const uint8_t *sh = e + shoff + (uint64_t)symsec * shentsz, *strsh;
    uint64_t off = le32(sh + 16), n = le32(sh + 20) / 16, k, j, stroff, strsz;
    uint32_t link = le32(sh + 24), arosc = 0;
    if (link >= shnum || off + n * 16 > size) return;
    strsh = e + shoff + (uint64_t)link * shentsz;
    stroff = le32(strsh + 16); strsz = le32(strsh + 20);
    if (stroff + strsz > size) return;
#define SYM_ADDR(p) (le16((p) + 14) && le16((p) + 14) < shnum && sbase[le16((p) + 14)] ? sbase[le16((p) + 14)] + le32((p) + 4) : 0)
#define SYM_NAME(p) (le32(p) < strsz ? (const char *)e + stroff + le32(p) : "")
    for (j = 1; j < n && !arosc; j++) {   /* aroscbase is COMMON: its address from __aros_getbase_aroscbase */
        const uint8_t *sy = e + off + j * 16;
        uint64_t a = SYM_ADDR(sy);
        uint32_t w;
        if (!a || strcmp(SYM_NAME(sy), "__aros_getbase_aroscbase")) continue;
        w = qa_rd32(q, a);
        if ((w & 0xFFFF0000u) == 0xE59F0000u) arosc = qa_rd32(q, a + 8 + (w & 0xFFF));   /* ldr rN, [pc, #imm] */
    }
    if (!arosc) return;
    for (k = 1; k < n; k++) {
        const uint8_t *sy = e + off + k * 16;
        uint64_t a = SYM_ADDR(sy);
        const char *nm = SYM_NAME(sy);
        uint32_t w2;
        qa_armstub *t;
        if (((sy[12] & 15) != 2 && (sy[12] & 15) != 0) || !a || !*nm) continue;
        if (qa_rd32(q, a) != 0xE59FC004u || qa_rd32(q, a + 4) != 0xE59CC000u) continue;
        w2 = qa_rd32(q, a + 8);
        if ((w2 & 0xFFFFF000u) != 0xE51CF000u || (w2 & 3) || qa_rd32(q, a + 12) != arosc) continue;
        t = (qa_armstub *)realloc(q->armstub, (q->narmstub + 1) * sizeof(*t));
        if (!t) return;
        q->armstub = t;
        t += q->narmstub++;
        strcpy(t->lib, "arosc.library");
        t->v.vec = (unsigned short)((w2 & 0xFFF) / 4);
        t->v.name = strdup(nm);
    }
#undef SYM_ADDR
#undef SYM_NAME
}

/* the old arosc.library's vectors, read from the named stubs of other old-SDK programs (i386 and
 * arm-aros: scan of the AROS Archives' uploads) plus a few that follow from their neighbours and
 * the name's length: for programs whose symbol names are made unreadable ("xxxxxxx") */
static const struct { unsigned short vec; const char *name; } old_arosc[] = {
    { 5, "fopen" },
    { 6, "fdopen" },
    { 7, "fclose" },
    { 8, "printf" },
    { 9, "vprintf" },
    { 10, "fprintf" },
    { 11, "vfprintf" },
    { 12, "fputc" },
    { 12, "putc" },
    { 13, "fputs" },
    { 14, "puts" },
    { 15, "fflush" },
    { 16, "fgetc" },
    { 16, "getc" },
    { 17, "ungetc" },
    { 18, "fgets" },
    { 19, "feof" },
    { 20, "ferror" },
    { 21, "fileno" },
    { 23, "clearerr" },
    { 24, "fread" },
    { 25, "fwrite" },
    { 26, "rename" },
    { 27, "sprintf" },
    { 29, "snprintf" },
    { 30, "vsnprintf" },
    { 35, "sscanf" },
    { 37, "fseek" },
    { 38, "ftell" },
    { 39, "rewind" },
    { 42, "remove" },
    { 45, "setvbuf" },
    { 48, "access" },
    { 49, "close" },
    { 52, "getcwd" },
    { 53, "isatty" },
    { 55, "read" },
    { 59, "open" },
    { 65, "atoi" },
    { 67, "strtol" },
    { 68, "strtoul" },
    { 87, "malloc" },
    { 88, "calloc" },
    { 89, "realloc" },
    { 90, "free" },
    { 91, "getenv" },
    { 97, "mkdir" },
    { 98, "stat" },
    { 99, "fstat" },
    { 100, "opendir" },
    { 101, "readdir" },
    { 102, "rewinddir" },
    { 103, "closedir" },
    { 106, "gettimeofday" },
    { 108, "arosc_internalinit" },
    { 109, "arosc_internalexit" },
    { 112, "exit" },
    { 113, "abort" },
    { 114, "chmod" },
    { 115, "localtime" },
    { 116, "time" },
    { 124, "strftime" },
    { 130, "chdir" },
    { 167, "mkstemp" },
    { 169, "rmdir" },
    { 172, "__get_arosc_userdata" },
    { 244, "putc" },
    { 245, "getc" },
    { 270, "__arosc_program_startup" },
    { 271, "__arosc_program_end" },
    { 284, "__get_arosc_ctype" },
};
static const char *old_arosc_name(unsigned vec, size_t len)
{
    size_t i;
    for (i = 0; i < sizeof(old_arosc) / sizeof(old_arosc[0]); i++)
        if (old_arosc[i].vec == vec && strlen(old_arosc[i].name) == len) return old_arosc[i].name;
    return NULL;
}
static int all_x(const char *s) { if (!*s) return 0; while (*s == 'x') s++; return !*s; }

/* i386 programs of the old SDK call arosc.library through named stubs, "printf: movl ArosCBase,%eax;
 * jmp *-vec*4(%eax)": its vector numbers come from them (no .conf of that library is at hand) */
static void i386_stubs(qa_ctx *q, const uint8_t *e, size_t size, uint64_t shoff, uint32_t shentsz,
                       uint32_t shnum, uint32_t symsec, const uint64_t *sbase)
{
    const uint8_t *sh = e + shoff + (uint64_t)symsec * shentsz, *strsh;
    uint64_t off = le32(sh + 16), n = le32(sh + 20) / 16, k, j, stroff, strsz, arosc = 0;
    uint32_t link = le32(sh + 24);
    if (link >= shnum || off + n * 16 > size) return;
    strsh = e + shoff + (uint64_t)link * shentsz;
    stroff = le32(strsh + 16); strsz = le32(strsh + 20);
    if (stroff + strsz > size) return;
#define SYM_ADDR(p) (le16((p) + 14) && le16((p) + 14) < shnum && sbase[le16((p) + 14)] ? sbase[le16((p) + 14)] + le32((p) + 4) : 0)
#define SYM_NAME(p) (le32(p) < strsz ? (const char *)e + stroff + le32(p) : "")
    for (j = 1; j < n && !arosc; j++) {   /* aroscbase is a COMMON symbol: its address from __aros_getbase_aroscbase */
        const uint8_t *sy = e + off + j * 16;
        uint64_t a = SYM_ADDR(sy);
        if (a && !strcmp(SYM_NAME(sy), "__aros_getbase_aroscbase")) {
            if (qa_rd8(q, a) == 0x55 && qa_rd8(q, a + 1) == 0xA1) arosc = qa_rd32(q, a + 2);
            else if (qa_rd8(q, a) == 0xA1) arosc = qa_rd32(q, a + 1);
        }
    }
    if (!arosc) {   /* names made unreadable: the base the most stubs load */
        uint32_t cand[16] = { 0 }, cnt[16] = { 0 }, best = 0;
        int nc = 0, c;
        for (k = 1; k < n; k++) {
            const uint8_t *sy = e + off + k * 16;
            uint64_t a = SYM_ADDR(sy);
            uint32_t b;
            if (!a || qa_rd8(q, a) != 0xA1 || qa_rd8(q, a + 5) != 0xFF || (qa_rd8(q, a + 6) != 0xA0 && qa_rd8(q, a + 6) != 0x60)) continue;
            b = qa_rd32(q, a + 1);
            for (c = 0; c < nc && cand[c] != b; c++) ;
            if (c == nc) { if (nc == 16) continue; cand[nc++] = b; }
            cnt[c]++;
        }
        for (c = 0; c < nc; c++) if (cnt[c] > best) { best = cnt[c]; arosc = cand[c]; }
        if (best < 5) arosc = 0;
        if (arosc && q->trace) qa_log(q, "old arosc stubs without names: base variable at %llx (%u stubs)", (unsigned long long)arosc, best);
    }
    if (!arosc) return;
    for (k = 1; k < n; k++) {
        const uint8_t *sy = e + off + k * 16;
        uint64_t a = SYM_ADDR(sy);
        const char *nm = SYM_NAME(sy);
        int32_t disp;
        qa_armstub *t;
        if (((sy[12] & 15) != 2 && (sy[12] & 15) != 0) /* FUNC, or NOTYPE (the SDK's asm stubs) */ || !a || !*nm) continue;
        if (qa_rd8(q, a) != 0xA1 || qa_rd32(q, a + 1) != (uint32_t)arosc || qa_rd8(q, a + 5) != 0xFF) continue;
        if (qa_rd8(q, a + 6) == 0x60) disp = (int8_t)qa_rd8(q, a + 7);
        else if (qa_rd8(q, a + 6) == 0xA0) disp = (int32_t)qa_rd32(q, a + 7);
        else continue;
        if (disp >= 0 || (-disp) % 4) continue;
        t = (qa_armstub *)realloc(q->armstub, (q->narmstub + 1) * sizeof(*t));
        if (!t) return;
        q->armstub = t;
        t += q->narmstub++;
        strcpy(t->lib, "arosc.library");
        t->v.vec = (unsigned short)((-disp) / 4);
        if (all_x(nm)) {
            const char *real = old_arosc_name(t->v.vec, strlen(nm));
            if (!real) { if (q->trace) qa_log(q, "old arosc vector %u (a name of %u letters): not known", t->v.vec, (unsigned)strlen(nm)); q->narmstub--; continue; }
            nm = real;
        }
        t->v.name = strdup(nm);
    }
#undef SYM_ADDR
#undef SYM_NAME
}

static int load_at(qa_ctx *q, const uint8_t *e, size_t size, uint64_t *entry, uint64_t at, int is_lib);
int qa_load(qa_ctx *q, const uint8_t *e, size_t size, uint64_t *entry)
{
    return load_at(q, e, size, entry, QA_IMAGE, 0);
}
/* LoadSeg: the ELF's allocated sections, each a hunk as AROS' ELF loader makes them ("ULONG size,
 * BPTR next" before the data; the BPTR is the next field's address), linked in file order */
uint64_t qa_loadseg_mem(qa_ctx *q, const uint8_t *e, size_t size)
{
    uint64_t entry, start = (q->image_end + 0xFFFF) & ~(uint64_t)0xFFFF, P = q->psize;
    int i, rc;
    q->seg_mode = 1; q->nseg = 0; q->error[0] = 0;
    if (!map(q, start, 0x10000)) { q->seg_mode = 0; return 0; }
    rc = load_at(q, e, size, &entry, start, 1);
    q->seg_mode = 0;
    if (rc || !q->nseg) { qa_log(q, "LoadSeg: %s", q->error[0] ? q->error : "no sections"); q->error[0] = 0; return 0; }
    for (i = 0; i < q->nseg; i++) {
        uint64_t h = q->seg_at[i] - 2 * P;
        qa_wr32(q, h, (uint32_t)(q->seg_size[i] + 2 * P));
        qa_wrptr(q, h + P, i + 1 < q->nseg ? q->seg_at[i + 1] - P : 0);
    }
    if (q->trace) qa_log(q, "LoadSeg: %d hunks, the first's data at %llx", q->nseg, (unsigned long long)q->seg_at[0]);
    return q->seg_at[0] - P;
}

static int load_at(qa_ctx *q, const uint8_t *e, size_t size, uint64_t *entry, uint64_t at, int is_lib)
{
    int is64;
    uint64_t shoff, *sbase = NULL, common = 0;
    uint32_t shnum, shentsz, i, symsec = 0;
    if (size < 64 || memcmp(e, "\177ELF", 4) || e[5] != 1) { snprintf(q->error, sizeof(q->error), "not a little-endian ELF file"); return -1; }
    is64 = e[4] == 2;
    if (is64 != q->is64 || le16(e + 16) != 1 /* ET_REL */ || le16(e + 18) != (q->arm ? 183 : q->arm32 ? 40 : is64 ? 62 : 3)) {
        snprintf(q->error, sizeof(q->error), "not an AROS %s %s (ET_REL)", q->arm ? "AArch64" : q->arm32 ? "ARM" : q->is64 ? "x86_64" : "i386",
                 is_lib ? "library" : "executable");
        return -1;
    }
    shoff = is64 ? le64(e + 40) : le32(e + 32);
    shentsz = le16(e + (is64 ? 58 : 46));
    shnum = le16(e + (is64 ? 60 : 48));
    if (!shnum || shoff + (uint64_t)shnum * shentsz > size) { snprintf(q->error, sizeof(q->error), "bad section table"); return -1; }
    sbase = (uint64_t *)calloc(shnum, sizeof(uint64_t));
    if (!sbase) return -1;
#define SH(i) (e + shoff + (uint64_t)(i) * shentsz)
#define SH_TYPE(i) le32(SH(i) + 4)
#define SH_FLAGS(i) (is64 ? le64(SH(i) + 8) : le32(SH(i) + 8))
#define SH_OFF(i) (is64 ? le64(SH(i) + 24) : le32(SH(i) + 16))
#define SH_SIZE(i) (is64 ? le64(SH(i) + 32) : le32(SH(i) + 20))
#define SH_LINK(i) le32(SH(i) + (is64 ? 40 : 24))
#define SH_INFO(i) le32(SH(i) + (is64 ? 44 : 28))
#define SH_ALIGN(i) (is64 ? le64(SH(i) + 48) : le32(SH(i) + 32))
#define SH_ENT(i) (is64 ? le64(SH(i) + 56) : le32(SH(i) + 36))
    *entry = 0;
    /* the allocated sections, in file order: code first, as AROS' LoadSeg keeps them */
    for (i = 1; i < shnum; i++) {
        uint64_t al = SH_ALIGN(i), sz = SH_SIZE(i);
        if (!(SH_FLAGS(i) & 2 /* SHF_ALLOC */) || !sz) continue;
        if (al < 16) al = 16;
        if (q->seg_mode) at += 2 * q->psize;                        /* LoadSeg: the hunk's size and next BPTR */
        at = (at + al - 1) & ~(al - 1);
        sbase[i] = at;
        if (q->seg_mode && q->nseg < 32) { q->seg_at[q->nseg] = at; q->seg_size[q->nseg++] = sz; }
        if (getenv("QRX_AROS86_MAP")) fprintf(stderr, "[aros86] section %u at %llx size %llx\n", i, (unsigned long long)at, (unsigned long long)sz);
        if (!map(q, at & ~(uint64_t)0xFFF, ((at + sz + 0xFFF) & ~(uint64_t)0xFFF) - (at & ~(uint64_t)0xFFF))) goto fail;
        if (SH_TYPE(i) != 8 /* NOBITS */) {
            if (SH_OFF(i) + sz > size) goto fail;
            if (!qa_write(q, at, e + SH_OFF(i), sz)) goto fail;
        }
        if (!*entry && (SH_FLAGS(i) & 4 /* SHF_EXECINSTR */)) *entry = at;
        at += sz;
    }
    for (i = 1; i < shnum; i++) if (SH_TYPE(i) == 2 /* SYMTAB */) symsec = i;
    /* COMMON symbols get room after the image */
    common = (at + 15) & ~(uint64_t)15;
    /* relocations */
    for (i = 1; i < shnum; i++) {
        uint32_t t = SH_TYPE(i), tgt = SH_INFO(i), st = SH_LINK(i);
        uint64_t n, k, entsz = SH_ENT(i);
        if ((t != 9 && t != 4) || tgt >= shnum || !sbase[tgt] || st != symsec || !entsz) continue;
        n = SH_SIZE(i) / entsz;
        for (k = 0; k < n; k++) {
            const uint8_t *r = e + SH_OFF(i) + k * entsz;
            uint64_t off = is64 ? le64(r) : le32(r), info = is64 ? le64(r + 8) : le32(r + 4);
            uint32_t type = is64 ? (uint32_t)info : (uint32_t)(info & 0xFF);
            uint32_t symi = is64 ? (uint32_t)(info >> 32) : (uint32_t)(info >> 8);
            const uint8_t *sy = e + SH_OFF(symsec) + (uint64_t)symi * (is64 ? 24 : 16);
            uint16_t shndx = le16(sy + (is64 ? 6 : 14));
            uint64_t value = is64 ? le64(sy + 8) : le32(sy + 4), S, P = sbase[tgt] + off, A;
            if (type == 0) continue;                                /* R_*_NONE */
            if (shndx == 0xFFF1) S = value;                         /* SHN_ABS */
            else if (shndx == 0xFFF2) {                             /* SHN_COMMON: value is the alignment */
                uint64_t sz = is64 ? le64(sy + 16) : le32(sy + 8);
                common = (common + value - 1) & ~(value - 1);
                if (!map(q, common & ~(uint64_t)0xFFF, ((common + sz + 0xFFF) & ~(uint64_t)0xFFF) - (common & ~(uint64_t)0xFFF))) goto fail;
                S = common;
                common += sz;
            } else if (shndx && shndx < shnum) S = sbase[shndx] + value;
            else {
                snprintf(q->error, sizeof(q->error), "relocation against an undefined symbol (section %u)", shndx);
                goto fail;
            }
            A = t == 4 ? (is64 ? le64(r + 16) : le32(r + 8)) : 0;   /* RELA addend; REL: in place */
            if (q->arm) {
                if (t == 9) { snprintf(q->error, sizeof(q->error), "AArch64 REL relocations"); goto fail; }
                if (arm_reloc(q, type, S + A, P)) goto fail;
            } else if (q->arm32) {
                if (arm32_reloc(q, type, (uint32_t)S, (uint32_t)P, t == 4, (uint32_t)A)) goto fail;
            } else if (!is64) {
                uint32_t old = qa_rd32(q, P);
                if (type == 1) qa_wr32(q, P, (uint32_t)(S + old));             /* R_386_32 */
                else if (type == 2) qa_wr32(q, P, (uint32_t)(S + old - P));    /* R_386_PC32 */
                else { snprintf(q->error, sizeof(q->error), "i386 relocation type %u", type); goto fail; }
            } else {
                if (t == 9) A = type == 1 ? qa_rd64(q, P) : (uint64_t)(int64_t)(int32_t)qa_rd32(q, P);
                switch (type) {
                case 1: qa_wr64(q, P, S + A); break;                            /* R_X86_64_64 */
                case 2: case 4: qa_wr32(q, P, (uint32_t)(S + A - P)); break;    /* PC32, PLT32 */
                case 10: case 11: qa_wr32(q, P, (uint32_t)(S + A)); break;      /* 32, 32S */
                case 24: qa_wr64(q, P, S + A - P); break;                       /* PC64 */
                default: snprintf(q->error, sizeof(q->error), "x86_64 relocation type %u", type); goto fail;
                }
            }
        }
    }
    if ((q->arm || q->is64) && symsec && !is_lib) arm_stubs(q, e, size, shoff, shentsz, shnum, symsec, sbase);
    else if (q->arm32 && symsec && !is_lib) arm32_stubs(q, e, size, shoff, shentsz, shnum, symsec, sbase);
    else if (symsec && !is_lib) i386_stubs(q, e, size, shoff, shentsz, shnum, symsec, sbase);
    if (!q->arm && !q->arm32 && !is64 && symsec && !is_lib) {   /* i386: where __ctype_init stores StdlibBase's tables */
        uint64_t so = SH_OFF(symsec), sn = SH_SIZE(symsec) / 16, k;
        uint32_t lk = SH_LINK(symsec);
        if (lk < shnum && so + sn * 16 <= size && SH_OFF(lk) + SH_SIZE(lk) <= size)
            for (k = 1; k < sn; k++) {
                const uint8_t *sy = e + so + k * 16;
                uint32_t nm = le32(sy), o;
                uint16_t sx = le16(sy + 14);
                uint64_t a;
                if (nm >= SH_SIZE(lk) || strcmp((const char *)e + SH_OFF(lk) + nm, "__ctype_init")) continue;
                if (!sx || sx >= shnum || !sbase[sx]) break;
                a = sbase[sx] + le32(sy + 4);
                /* newer startups: "lea o(%eax),%edx; mov %edx,__ctype_b_ptr" first (toupper and
                 * tolower at o+4, o+8 after it) */
                for (o = 0; o < 160 && !q->ctype_off; o++)
                    if (qa_rd8(q, a + o) == 0x8D && qa_rd8(q, a + o + 1) == 0x50 && qa_rd8(q, a + o + 3) == 0x89 && qa_rd8(q, a + o + 4) == 0x15)
                        q->ctype_off = qa_rd8(q, a + o + 2);
                for (o = 0; o < 160 && !q->ctype_off; o++)
                    if (qa_rd8(q, a + o) == 0x83 && qa_rd8(q, a + o + 1) == 0xC0 && qa_rd8(q, a + o + 3) == 0xA3)
                        q->ctype_off = qa_rd8(q, a + o + 2);
                break;
            }
    }
    if (q->arm && !q->ctype_off) {
        /* an unnamed __ctype_init (faedit): "add xA, x0, #o; add xB, x0, #o+8; add xC, x0, #o+16",
         * the addresses of StdCBase's __ctype_b, __ctype_toupper and __ctype_tolower */
        size_t i;
        for (i = 0; i + 12 <= size && !q->ctype_off; i += 4) {
            uint32_t a0 = le32(e + i), a1 = le32(e + i + 4), a2 = le32(e + i + 8), o;
            if ((a0 & 0xFFC003E0u) != 0x91000000u || (a1 & 0xFFC003E0u) != 0x91000000u || (a2 & 0xFFC003E0u) != 0x91000000u) continue;
            o = (a0 >> 10) & 0xFFF;
            if (o >= 0x20 && o < 512 && ((a1 >> 10) & 0xFFF) == o + 8 && ((a2 >> 10) & 0xFFF) == o + 16) q->ctype_off = o;
        }
    }
    q->image_end = common > q->image_end ? common : q->image_end;
    free(sbase);
    if (!*entry) { snprintf(q->error, sizeof(q->error), "no code section"); return -1; }
    return 0;
fail:
    if (!q->error[0]) snprintf(q->error, sizeof(q->error), "cannot load the sections");
    free(sbase);
    return -1;
}

/* ------------------------------------------------------------ setup and run */
/* AArch64 programs come from two SDKs: most read pr_CLI at 0x180 (a struct Task of 192 bytes), some
 * (MilkyTracker) at 0x170 as x86_64 does. The startup code shows which: FindTask(NULL) ("sub xN, xM,
 * #0x188" for the vector) and within a few instructions "ldr xN, [x0, #0x170]" or "#0x180]". */
int qa_arm_short_task(const uint8_t *e, size_t size)
{
    size_t i, k;
    for (i = 0; i + 4 <= size; i += 4) {
        uint32_t w = (uint32_t)e[i] | (uint32_t)e[i + 1] << 8 | (uint32_t)e[i + 2] << 16 | (uint32_t)e[i + 3] << 24;
        if ((w & 0xFFFFFC00u) != 0xD1062000u) continue;          /* sub xN, xM, #0x188 */
        for (k = i + 4; k < i + 64 && k + 4 <= size; k += 4) {
            uint32_t v = (uint32_t)e[k] | (uint32_t)e[k + 1] << 8 | (uint32_t)e[k + 2] << 16 | (uint32_t)e[k + 3] << 24;
            if ((v & 0xFFFFFFE0u) == 0xF940B800u) return 1;       /* ldr xN, [x0, #0x170] */
            if ((v & 0xFFFFFFE0u) == 0xF940C000u) return 0;       /* ldr xN, [x0, #0x180] */
        }
    }
    return 0;
}

/* i386: the startup's __startup_fromwb_prelibopen reads pr_CLI right after FindTask(NULL)
 * ("call *-0xc4(%reg)", then "mov disp32(%eax),%reg"); older SDKs have it at 0xB8, not 0xC0 */
uint32_t qa_i386_cli_offset(const uint8_t *e, size_t size)
{
    size_t i;
    for (i = 0; i + 14 <= size; i++) {
        uint32_t d;
        if (e[i] != 0xFF || (e[i + 1] & 0xF8) != 0x90 || e[i + 2] != 0x3C || e[i + 3] != 0xFF || e[i + 4] != 0xFF || e[i + 5] != 0xFF) continue;
        {   /* Free Pascal: "add $8,%esp; mov %eax,%ebx; cmpl $0,disp32(%eax)" */
            size_t k;
            for (k = i + 6; k < i + 16 && k + 7 <= size; k++)
                if (e[k] == 0x83 && e[k + 1] == 0xB8 && e[k + 6] == 0 && ((d = le32(e + k + 2)) == 0xB8 || d == 0xC0)) return d;
        }
        if (e[i + 6] != 0x8B || (e[i + 7] & 0xC7) != 0x80) continue;          /* mov disp32(%eax),%r32 */
        d = le32(e + i + 8);
        if (d == 0xB8 || d == 0xC0) {   /* the two layouts seen; then test/cmp within the next instructions */
            size_t k;
            for (k = i + 12; k < i + 18 && k < size; k++) if (e[k] == 0x85 || e[k] == 0x83) return d;
        }
    }
    return 0;
}

/* 32-bit ARM: the same two layouts; "ldr ip, [rN, #-0xc4] ; blx ip" (FindTask), then within a few
 * instructions "ldr rD, [rM, #0xb8]" or "#0xc0]" */
uint32_t qa_arm32_cli_offset(const uint8_t *e, size_t size)
{
    size_t i, k;
    for (i = 0; i + 16 <= size; i += 4) {
        size_t b;
        if ((le32(e + i) & 0xFFF00FFFu) != 0xE51000C4u) continue;          /* ldr rX, [rY, #-0xc4] */
        for (b = i + 4; b < i + 16 && (le32(e + b) & 0xFFFFFFF0u) != 0xE12FFF30u; b += 4) ;   /* blx rX */
        if (b >= i + 16) continue;
        for (k = b + 4; k < b + 24 && k + 4 <= size; k += 4) {
            uint32_t w = le32(e + k), d = w & 0xFFF;
            if ((w & 0xFFF00000u) == 0xE5900000u && (d == 0xB8 || d == 0xC0)) return d;
        }
    }
    return 0;
}

int qa_init(qa_ctx *q, int arch)
{
    int shorttask = arch == QA_AARCH64_SHORTTASK;
    int is64;
    if (shorttask) arch = QA_AARCH64;
    is64 = arch != QA_I386 && arch != QA_ARM;
    memset(q, 0, sizeof(*q));
    q->is64 = is64;
    q->arm32 = arch == QA_ARM;
    q->arm = arch == QA_AARCH64;
    q->psize = is64 ? 8 : 4;
    q->L = is64 ? &aros86_layout_x64 : &aros86_layout_i386;
    if (arch == QA_AARCH64 && !shorttask) {
        /* AROS AArch64 lays its structures out as x86_64 does (LP64, natural alignment), but its
         * struct Task is 16 bytes longer (192): the released programs' startup code reads
         * pr_MsgPort at 0xC0 and pr_CLI at 0x180, x86_64's at 0xB0 and 0x170. The Task fields
         * the guest itself reads (ln_Name, tc_SPLower/Upper, tc_UserData) keep their places. */
        static aros86_layout a64;
        a64 = aros86_layout_x64;
        a64.Task_SIZE += 16;
        a64.Process_pr_MsgPort += 16; a64.Process_pr_SegList += 16; a64.Process_pr_StackSize += 16;
        a64.Process_pr_Result2 += 16; a64.Process_pr_CurrentDir += 16; a64.Process_pr_CIS += 16;
        a64.Process_pr_COS += 16; a64.Process_pr_ConsoleTask += 16; a64.Process_pr_WindowPtr += 16;
        a64.Process_pr_HomeDir += 16; a64.Process_pr_Flags += 16; a64.Process_pr_CLI += 16;
        a64.Process_pr_Arguments += 16; a64.Process_pr_CES += 16; a64.Process_SIZE += 16;
        a64.IntuitionBase_ActiveWindow += 16; a64.IntuitionBase_ActiveScreen += 16; a64.IntuitionBase_FirstScreen += 16;
        a64.IntuitionBase_SIZE += 16; a64.ExecBase_TaskReady += 16; a64.ExecBase_TaskWait += 16;
        a64.ExecBase_AttnFlags += 16; a64.ExecBase_MaxLocMem += 16; a64.ExecBase_SIZE += 16;
        q->L = &a64;
    }
    if (q->arm) { a64_init(&q->ca); q->ca.user = q; q->ca.svc_hook = svc_hook; }
    else if (q->arm32) { arm_init(&q->cr); q->cr.user = q; q->cr.svc_hook = svc32_hook; }
    else if (is64) { x64_init(&q->c64); q->c64.user = q; q->c64.int_hook = int64_hook; }
    else { x86_init(&q->c32); q->c32.user = q; q->c32.int_hook = int32_hook; }
    q->heap_lo = q->heap_top = QA_HEAP;
    q->heap_hi = QA_HEAP + QA_HEAP_SIZE;
    q->stub_next = QA_STUBS + 16;
    if (!map(q, QA_STUBS, 0x100000u) || !map(q, QA_STACK_TOP - QA_STACK_SIZE, QA_STACK_SIZE)) return -1;
    {   /* the sentinel: a guest call that returns here stops the run (x86: HLT; AArch64: BRK) */
        static const uint8_t hlt[16] = { 0xF4 }, brk[4] = { 0x00, 0x00, 0x20, 0xD4 };
        static const uint8_t bkpt[4] = { 0x70, 0x00, 0x20, 0xE1 };   /* A32: bkpt #0 */
        if (q->arm) qa_write(q, SENTINEL, brk, sizeof(brk));
        else if (q->arm32) qa_write(q, SENTINEL, bkpt, sizeof(bkpt));
        else qa_write(q, SENTINEL, hlt, sizeof(hlt));
    }
    q->sysbase = qa_open_library(q, "exec.library", 0);
    if (!q->sysbase) return -1;
    qa_newlist(q, q->sysbase + q->L->ExecBase_TaskReady);   /* the other tasks (qrx_aros86_task.c) */
    qa_newlist(q, q->sysbase + q->L->ExecBase_TaskWait);
    qa_dos_init(q);
    return 0;
}

int qa_run(qa_ctx *q, uint64_t entry, const char *args)
{
    size_t n = strlen(args);
    uint64_t argstr = qa_alloc(q, n + 2, 1);
    uint64_t a[3];
    int ok = 0;
    uint64_t r;
    qa_write(q, argstr, args, n);
    qa_wr8(q, argstr + n, '\n');
    q->argstr = argstr;
    qa_wrptr(q, q->process + q->L->Process_pr_Arguments, argstr);
    if (q->arm) q->ca.sp = QA_STACK_TOP - 64;
    else if (q->arm32) q->cr.r[13] = (uint32_t)(QA_STACK_TOP - 64);
    else if (q->is64) q->c64.r[X64_RSP] = QA_STACK_TOP - 64;
    else q->c32.r[X86_ESP] = QA_STACK_TOP - 64;
    a[0] = argstr; a[1] = n + 1; a[2] = q->sysbase;            /* AROS_PROCH(argstr, argsize, SysBase) */
    if (q->wb) {
        /* a Workbench start: no CLI, the WBStartup message waits on pr_MsgPort with one WBArg, the
         * program's drawer (a lock) and its name */
        const aros86_layout *Lt = q->L;
        uint64_t wb = qa_alloc(q, Lt->WBStartup_SIZE, 1), arg = qa_alloc(q, Lt->WBArg_SIZE, 1);
        uint64_t port = q->process + Lt->Process_pr_MsgPort;
        qa_wr8(q, wb + Lt->WBStartup_sm_Message + Lt->Message_mn_Node + Lt->Node_ln_Type, 5);
        qa_wr16(q, wb + Lt->WBStartup_sm_Message + Lt->Message_mn_Length, (uint16_t)Lt->WBStartup_SIZE);
        qa_wrptr(q, wb + Lt->WBStartup_sm_Process, port);
        qa_wr32(q, wb + Lt->WBStartup_sm_NumArgs, 1);
        qa_wrptr(q, wb + Lt->WBStartup_sm_ArgList, arg);
        qa_wrptr(q, arg + Lt->WBArg_wa_Lock, qa_dos_lock_path(q, "PROGDIR:"));
        qa_wrptr(q, arg + Lt->WBArg_wa_Name, qa_strdup(q, q->progname));
        qa_wrptr(q, q->process + Lt->Process_pr_CLI, 0);
        if (q->cli_alias) qa_wrptr(q, q->process + q->cli_alias, 0);
        qa_addtail(q, port + Lt->MsgPort_mp_MsgList, wb);
        q->sig_recvd |= 1u << 8;                                   /* SIGF_DOS */
        a[0] = 0; a[1] = 0;
    }
    qa_task_init(q);
    r = qa_task_run(q, entry, 3, a, &ok);
    if (!ok && !q->exited) {   /* describe the fault now: the atexit functions below change the CPU state */
        char buf[400];
        if (q->arm) a64_describe_fault(&q->ca, buf, sizeof(buf));
        else if (q->arm32) arm_describe_fault(&q->cr, buf, sizeof(buf));
        else if (q->is64) x64_describe_fault(&q->c64, buf, sizeof(buf)); else x86_describe_fault(&q->c32, buf, sizeof(buf));
        if (q->last_call[0])
            snprintf(q->error, sizeof(q->error), "%s\nQRXAROS86: last library call: %s, returning to %llx", buf, q->last_call,
                     (unsigned long long)q->last_ret);
        else
            snprintf(q->error, sizeof(q->error), "%s", buf);
    }
    {   /* atexit functions of the C runtime (they may call exit() again: ignored) */
        int was = q->exited;
        q->exited = 0;
        if (q->arm) q->ca.stop = 0; else if (q->arm32) q->cr.stop = 0; else if (q->is64) q->c64.stop = 0; else q->c32.stop = 0;
        qa_crt_exit(q);
        qa_net_cleanup(q);
        qa_mui_cleanup(q);
        qa_cx_cleanup(q);
        qa_rexx_cleanup(q);
        q->exited = was;
    }
    if (q->exited) return (int)q->exit_code;
    if (!ok) return -1;
    return (int)(int32_t)r;
}

void qa_free_all(qa_ctx *q)
{
    uint32_t i;
    for (i = 0; i < QA_MAX_FILES; i++)
        if (q->files[i].used && q->files[i].f && q->files[i].f != stdin && q->files[i].f != stdout && q->files[i].f != stderr)
            fclose(q->files[i].f);
    if (q->arm) a64_free(&q->ca); else if (q->arm32) arm_free(&q->cr); else if (q->is64) x64_free(&q->c64); else x86_free(&q->c32);
    for (i = 0; i < q->narmstub; i++) free((void *)q->armstub[i].v.name);
    for (i = 0; i < 6; i++) { free(q->armfuncs[i]); free((void *)q->armdef[i].names); }
    free(q->armstub);
    for (i = 0; i < q->nlibs; i++)
        if (q->libs[i].disk) { free((void *)q->libs[i].def->name); free((void *)q->libs[i].def); }
    qa_task_free(q);
    free(q->blk);
}
