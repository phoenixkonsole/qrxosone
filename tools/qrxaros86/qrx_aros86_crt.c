/*
 * QRXAROS86: the AROS C runtime libraries (crt.library and stdlib.library of the current ABI;
 * stdc.library, stdcio.library and posixc.library of the earlier one) for AROS x86 programs.
 *
 * Every library gets its jump table from aros86_vectors.h (gen_conf.py, from the AROS .conf
 * files); a function is implemented once, by name, and serves every library that has it. The
 * functions work on the host's C library: strings and memory in guest memory, FILE * as small
 * guest blocks standing for host FILEs, the printf family with a reader for the guest's variable
 * arguments (the i386 stack, the System V registers and va_list of x86_64), setjmp/longjmp on the
 * guest's registers, and the program start of crt (main called with argc/argv).
 */
#include "qrx_aros86.h"
#include "aros86_vectors.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define A(i) qa_arg(q, (i))
#define MAXF 128

typedef struct {
    uint64_t fileblk[MAXF];
    FILE *file[MAXF];
    uint64_t stdin_, stdout_, stderr_;
    uint64_t exitjmp, errorptr;
    uint64_t atexit_fn[32];
    int natexit;
    uint64_t errno_addr;
    uint64_t strtok_last;
    uint32_t rand_state;
    uint64_t arosc_ud, arosc_ctype;   /* old i386 arosc.library: its userdata (stdin/out/err) and ctype block */
} crt_t;

static crt_t *crt(qa_ctx *q)
{
    if (!q->crt) {
        crt_t *c = (crt_t *)calloc(1, sizeof(crt_t));
        q->crt = c;
        c->rand_state = 1;
        c->errno_addr = qa_alloc(q, 16, 1);
    }
    return (crt_t *)q->crt;
}

/* --------------------------------------------------------- guest strings */
static char *gstr(qa_ctx *q, uint64_t a)              /* a host copy, freed by the caller */
{
    size_t cap = 256, n = 0;
    char *s = (char *)malloc(cap);
    if (!s) return NULL;
    while (a) {
        uint8_t c = qa_rd8(q, a + n);
        if (n + 1 >= cap) { char *t = (char *)realloc(s, cap * 2); if (!t) break; s = t; cap *= 2; }
        s[n++] = (char)c;
        if (!c) return s;
    }
    s[n] = 0;
    return s;
}
static uint64_t gstrlen(qa_ctx *q, uint64_t a) { uint64_t n = 0; if (!a) return 0; while (qa_rd8(q, a + n)) n++; return n; }

/* ------------------------------------------------------------------ FILE */
static uint64_t file_new(qa_ctx *q, FILE *f)
{
    crt_t *c = crt(q);
    int i;
    for (i = 0; i < MAXF; i++)
        if (!c->file[i]) {
            uint64_t b = qa_alloc(q, 64, 1);
            if (!b) return 0;
            qa_wr32(q, b, 0xF11E0000u | (uint32_t)i);
            c->file[i] = f;
            c->fileblk[i] = b;
            return b;
        }
    return 0;
}
static int file_slot(qa_ctx *q, uint64_t b)
{
    crt_t *c = crt(q);
    uint32_t m;
    if (!b) return -1;
    m = qa_rd32(q, b);
    if ((m & 0xFFFF0000u) != 0xF11E0000u || (m & 0xFFFF) >= MAXF || !c->file[m & 0xFFFF]) return -1;
    return (int)(m & 0xFFFF);
}
static FILE *F(qa_ctx *q, uint64_t b) { int i = file_slot(q, b); return i >= 0 ? crt(q)->file[i] : NULL; }
static void std_files(qa_ctx *q)
{
    crt_t *c = crt(q);
    if (!c->stdout_) { c->stdin_ = file_new(q, stdin); c->stdout_ = file_new(q, stdout); c->stderr_ = file_new(q, stderr); }
}

static void set_errno(qa_ctx *q, int e) { qa_wr32(q, crt(q)->errno_addr, (uint32_t)e); }

/* ------------------------------------------------------- variable arguments */
typedef struct {
    qa_ctx *q;
    int list;               /* a va_list (x86_64: struct in guest memory; i386: a stack pointer) */
    uint64_t va;            /* x86_64 va_list address */
    int gp, fp;             /* direct call (x86_64): next register argument; ARM: next word (r0-r3, stack) */
    int vfp;                /* ARM: a hard-float call (m.library): doubles in d0-d7, floats in s0-s15 */
    uint32_t sused;         /* ARM hard-float: the s registers taken */
    uint64_t stack;         /* the next stack argument */
} varg;

/* 32-bit ARM: the argument words of a direct call, r0-r3 and then the stack; 'al' 2 for a double word */
static uint32_t a32_word(varg *v, int al)
{
    qa_ctx *q = v->q;
    uint32_t r;
    if (v->list) {
        if (al == 2) v->stack = (v->stack + 7) & ~(uint64_t)7;
        r = qa_rd32(q, v->stack); v->stack += 4;
        return r;
    }
    if (al == 2 && (v->gp & 1)) v->gp++;
    if (v->gp < 4) return q->cr.r[v->gp++];
    v->gp++;
    if (al == 2) v->stack = (v->stack + 7) & ~(uint64_t)7;
    r = qa_rd32(q, v->stack); v->stack += 4;
    return r;
}
static uint64_t a32_dword(varg *v)
{
    uint64_t lo, hi;
    if (!v->list && v->gp == 3) v->gp = 4;   /* a double word is not split between r3 and the stack */
    lo = a32_word(v, 2);
    hi = a32_word(v, 1);
    return lo | hi << 32;
}

/* the variadic arguments of the call being handled, after 'fixed' named arguments */
static void va_direct(qa_ctx *q, varg *v, int fixed)
{
    memset(v, 0, sizeof(*v));
    v->q = q;
    if (q->arm) { v->gp = fixed; v->fp = 0; v->stack = q->ca.sp + (fixed > 8 ? 8 * (uint64_t)(fixed - 8) : 0); }
    else if (q->arm32) { v->gp = fixed; v->stack = q->cr.r[13] + (fixed > 4 ? 4 * (uint64_t)(fixed - 4) : 0); }
    else if (q->is64) { v->gp = fixed; v->fp = 0; v->stack = q->c64.r[X64_RSP] + 8 + (fixed > 6 ? 8 * (uint64_t)(fixed - 6) : 0); }
    else v->stack = q->c32.r[X86_ESP] + 4 + 4 * (uint64_t)fixed;
}
static void va_list_at(qa_ctx *q, varg *v, uint64_t va)
{
    memset(v, 0, sizeof(*v));
    v->q = q;
    v->list = 1;
    v->va = va;
    v->stack = va;           /* i386: va_list is the pointer to the next argument */
}
static uint64_t va_int(varg *v)
{
    qa_ctx *q = v->q;
    uint64_t r;
    if (q->arm32) return a32_word(v, 1);
    if (!q->is64) { r = qa_rd32(q, v->stack); v->stack += 4; return r; }
    if (q->arm) {   /* AAPCS64 va_list: __stack 0, __gr_top 8, __vr_top 16, __gr_offs 24, __vr_offs 28 */
        if (v->list) {
            int32_t go = (int32_t)qa_rd32(q, v->va + 24);
            if (go < 0) { r = qa_rd64(q, qa_rd64(q, v->va + 8) + (uint64_t)(int64_t)go); qa_wr32(q, v->va + 24, (uint32_t)(go + 8)); return r; }
            r = qa_rd64(q, qa_rd64(q, v->va));
            qa_wr64(q, v->va, qa_rd64(q, v->va) + 8);
            return r;
        }
        if (v->gp < 8) return q->ca.x[v->gp++];
        r = qa_rd64(q, v->stack);
        v->stack += 8;
        return r;
    }
    if (v->list) {
        uint32_t gpo = qa_rd32(q, v->va);
        if (gpo < 48) { r = qa_rd64(q, qa_rd64(q, v->va + 16) + gpo); qa_wr32(q, v->va, gpo + 8); return r; }
        r = qa_rd64(q, qa_rd64(q, v->va + 8));
        qa_wr64(q, v->va + 8, qa_rd64(q, v->va + 8) + 8);
        return r;
    }
    if (v->gp < 6) return qa_arg(q, v->gp++);
    r = qa_rd64(q, v->stack);
    v->stack += 8;
    return r;
}
static uint64_t va_int64(varg *v)       /* long long on i386 takes two slots */
{
    if (v->q->arm32) return a32_dword(v);
    if (!v->q->is64) { uint64_t lo = va_int(v); return lo | va_int(v) << 32; }
    return va_int(v);
}
static double va_double(varg *v)
{
    qa_ctx *q = v->q;
    uint64_t b;
    double d;
    if (q->arm32 && v->vfp) {   /* the first two free s registers at an even place */
        int k;
        for (k = 0; k < 16 && (v->sused >> k & 3); k += 2) ;
        if (k < 16) { v->sused |= 3u << k; b = q->cr.d[k / 2]; }
        else { v->stack = (v->stack + 7) & ~(uint64_t)7; b = qa_rd64(q, v->stack); v->stack += 8; }
    } else if (q->arm32) b = a32_dword(v);
    else if (!q->is64) { b = qa_rd64(q, v->stack); v->stack += 8; }
    else if (q->arm) {
        if (v->list) {
            int32_t vo = (int32_t)qa_rd32(q, v->va + 28);
            if (vo < 0) { b = qa_rd64(q, qa_rd64(q, v->va + 16) + (uint64_t)(int64_t)vo); qa_wr32(q, v->va + 28, (uint32_t)(vo + 16)); }
            else { b = qa_rd64(q, qa_rd64(q, v->va)); qa_wr64(q, v->va, qa_rd64(q, v->va) + 8); }
        } else if (v->fp < 8) b = q->ca.vr[v->fp++].d[0];
        else { b = qa_rd64(q, v->stack); v->stack += 8; }
    } else if (v->list) {
        uint32_t fpo = qa_rd32(q, v->va + 4);
        if (fpo < 176) { b = qa_rd64(q, qa_rd64(q, v->va + 16) + fpo); qa_wr32(q, v->va + 4, fpo + 16); }
        else { b = qa_rd64(q, qa_rd64(q, v->va + 8)); qa_wr64(q, v->va + 8, qa_rd64(q, v->va + 8) + 8); }
    } else if (v->fp < 8) {
        b = (uint64_t)q->c64.xmm[v->fp][0] | (uint64_t)q->c64.xmm[v->fp][1] << 32;
        v->fp++;
    } else { b = qa_rd64(q, v->stack); v->stack += 8; }
    memcpy(&d, &b, 8);
    return d;
}

/* the C printf format with the guest's arguments, into a host buffer (malloc'd) */
static char *vformat(qa_ctx *q, const char *f, varg *v, size_t *len)
{
    size_t cap = 256, n = 0;
    char *out = (char *)malloc(cap);
#define PUTS(s, k) do { size_t _k = (k); while (n + _k + 1 > cap) { char *_t = (char *)realloc(out, cap * 2); if (!_t) goto done; out = _t; cap *= 2; } memcpy(out + n, (s), _k); n += _k; } while (0)
    if (!out) return NULL;
    while (*f) {
        char spec[64], buf[512];
        int sl = 0, lng = 0, hh = 0, star;
        char conv;
        if (*f != '%') { PUTS(f, 1); f++; continue; }
        spec[sl++] = *f++;
        if (*f == '%') { PUTS("%", 1); f++; continue; }
        while (*f && strchr("-+ #0", *f) && sl < 40) spec[sl++] = *f++;
        for (star = 0; star < 2; star++) {             /* width, then precision */
            if (star == 1) { if (*f != '.') break; spec[sl++] = *f++; }
            if (*f == '*') { int w = (int)(int32_t)va_int(v); f++; sl += snprintf(spec + sl, sizeof(spec) - (size_t)sl - 8, "%d", w); }
            else while (*f >= '0' && *f <= '9' && sl < 50) spec[sl++] = *f++;
        }
        while (*f && strchr("hlLqjzt", *f)) {
            if (*f == 'h') hh++;
            else if (*f == 'l') lng++;
            else if (*f == 'q' || *f == 'j') lng = 2;
            else if (*f == 'z' || *f == 't') lng = q->is64 ? 1 : 0;
            else if (*f == 'L') lng = 3;
            f++;
        }
        conv = *f ? *f++ : 0;
        switch (conv) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c': {
            uint64_t val = (lng == 2 || (lng == 1 && q->is64)) ? va_int64(v) : (uint32_t)va_int(v);
            if (conv == 'c') { spec[sl++] = 'c'; spec[sl] = 0; snprintf(buf, sizeof(buf), spec, (int)(uint8_t)val); break; }
            spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = conv; spec[sl] = 0;
            if (conv == 'd' || conv == 'i') {
                long long sv = (lng == 2 || (lng == 1 && q->is64)) ? (long long)(int64_t)val : (long long)(int32_t)(uint32_t)val;
                if (hh == 1) sv = (short)sv; else if (hh >= 2) sv = (signed char)sv;
                snprintf(buf, sizeof(buf), spec, sv);
            } else {
                unsigned long long uv = val;
                if (hh == 1) uv = (unsigned short)uv; else if (hh >= 2) uv = (unsigned char)uv;
                snprintf(buf, sizeof(buf), spec, uv);
            }
            break;
        }
        case 'p': snprintf(buf, sizeof(buf), "0x%llx", (unsigned long long)(q->is64 ? va_int(v) : (uint32_t)va_int(v))); break;
        case 's': {
            uint64_t a = q->is64 ? va_int(v) : (uint32_t)va_int(v);
            char *s = a ? gstr(q, a) : NULL;
            spec[sl++] = 's'; spec[sl] = 0;
            {
                int need = snprintf(NULL, 0, spec, s ? s : "(null)");
                char *t = (char *)malloc((size_t)need + 1);
                if (t) { snprintf(t, (size_t)need + 1, spec, s ? s : "(null)"); PUTS(t, (size_t)need); free(t); }
            }
            free(s);
            continue;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
            double d = va_double(v);
            spec[sl++] = conv; spec[sl] = 0;
            snprintf(buf, sizeof(buf), spec, d);
            break;
        }
        case 'n': {
            uint64_t a = q->is64 ? va_int(v) : (uint32_t)va_int(v);
            if (a) qa_wr32(q, a, (uint32_t)n);
            continue;
        }
        default:
            buf[0] = 0;
        }
        PUTS(buf, strlen(buf));
    }
done:
    out[n] = 0;
    if (len) *len = n;
    return out;
#undef PUTS
}

static uint64_t out_to_file(qa_ctx *q, FILE *f, char *s, size_t n)
{
    if (!s) return (uint64_t)-1;
    if (f) { fwrite(s, 1, n, f); if (f == stdout || f == stderr) fflush(f); }
    free(s);
    return n;
}
static uint64_t out_to_buf(qa_ctx *q, uint64_t buf, uint64_t max, char *s, size_t n)
{
    if (!s) return (uint64_t)-1;
    if (buf && max) {
        size_t k = n < max - 1 ? n : (size_t)max - 1;
        qa_write(q, buf, s, k);
        qa_wr8(q, buf + k, 0);
    }
    free(s);
    return n;
}
#define FMT(fixed, fmtarg) varg v; char *fs = gstr(q, A(fmtarg)), *s; size_t n = 0; va_direct(q, &v, fixed); s = fs ? vformat(q, fs, &v, &n) : NULL; free(fs)
#define VFMT(fmtarg, valist) varg v; char *fs = gstr(q, A(fmtarg)), *s; size_t n = 0; va_list_at(q, &v, A(valist)); s = fs ? vformat(q, fs, &v, &n) : NULL; free(fs)

static uint64_t c_printf(qa_ctx *q) { FMT(1, 0); std_files(q); return out_to_file(q, stdout, s, n); }
static uint64_t c_fprintf(qa_ctx *q) { FMT(2, 1); std_files(q); return out_to_file(q, F(q, A(0)), s, n); }
static uint64_t c_sprintf(qa_ctx *q) { FMT(2, 1); return out_to_buf(q, A(0), (uint64_t)-1 >> 1, s, n); }
static uint64_t c_snprintf(qa_ctx *q) { FMT(3, 2); return out_to_buf(q, A(0), A(1), s, n); }
static uint64_t c_vprintf(qa_ctx *q) { VFMT(0, 1); std_files(q); return out_to_file(q, stdout, s, n); }
static uint64_t c_vfprintf(qa_ctx *q) { VFMT(1, 2); std_files(q); return out_to_file(q, F(q, A(0)), s, n); }
static uint64_t c_vsprintf(qa_ctx *q) { VFMT(1, 2); return out_to_buf(q, A(0), (uint64_t)-1 >> 1, s, n); }
static uint64_t c_vsnprintf(qa_ctx *q) { VFMT(2, 3); return out_to_buf(q, A(0), A(1), s, n); }

/* -------------------------------------------------------------- stdio */
static uint64_t c_getstdin(qa_ctx *q) { std_files(q); return crt(q)->stdin_; }
static uint64_t c_getstdout(qa_ctx *q) { std_files(q); return crt(q)->stdout_; }
static uint64_t c_getstderr(qa_ctx *q) { std_files(q); return crt(q)->stderr_; }
static uint64_t c_fopen(qa_ctx *q)
{
    char *name = gstr(q, A(0)), *mode = gstr(q, A(1)), host[QA_PATH * 2];
    FILE *f = NULL;
    if (name && mode && qa_host_path(q, name, host, sizeof(host))) f = fopen(host, mode);
    if (!f) set_errno(q, errno);
    free(name); free(mode);
    return f ? file_new(q, f) : 0;
}
static uint64_t c_fclose(qa_ctx *q)
{
    int i = file_slot(q, A(0));
    crt_t *c = crt(q);
    if (i < 0) return (uint64_t)-1;
    if (c->file[i] != stdin && c->file[i] != stdout && c->file[i] != stderr) fclose(c->file[i]);
    c->file[i] = NULL;
    qa_free(q, c->fileblk[i]);
    return 0;
}
static uint64_t c_fread(qa_ctx *q)
{
    FILE *f = F(q, A(3));
    uint64_t sz = A(1), nm = A(2), total = sz * nm, got;
    uint8_t *b;
    if (!q->is64) { sz &= 0xFFFFFFFFu; nm &= 0xFFFFFFFFu; total = sz * nm; }
    if (!f || !total || total > (256u << 20) || !(b = (uint8_t *)malloc((size_t)total))) return 0;
    got = fread(b, 1, (size_t)total, f);
    qa_write(q, A(0), b, got);
    free(b);
    return sz ? got / sz : 0;
}
static uint64_t c_fwrite(qa_ctx *q)
{
    FILE *f = F(q, A(3));
    uint64_t sz = A(1), nm = A(2), total, put;
    uint8_t *b;
    if (!q->is64) { sz &= 0xFFFFFFFFu; nm &= 0xFFFFFFFFu; }
    total = sz * nm;
    if (!f || !total || total > (256u << 20) || !(b = (uint8_t *)malloc((size_t)total))) return 0;
    qa_read(q, A(0), b, total);
    put = fwrite(b, 1, (size_t)total, f);
    if (f == stdout || f == stderr) fflush(f);
    free(b);
    return sz ? put / sz : 0;
}
static uint64_t c_fputs(qa_ctx *q) { char *s = gstr(q, A(0)); FILE *f = (std_files(q), F(q, A(1))); int r = s && f ? fputs(s, f) : EOF; if (f == stdout) fflush(f); free(s); return (uint64_t)(int64_t)r; }
static uint64_t c_puts(qa_ctx *q) { char *s = gstr(q, A(0)); int r = s ? puts(s) : EOF; fflush(stdout); free(s); return (uint64_t)(int64_t)r; }
static uint64_t c_fputc(qa_ctx *q) { FILE *f = (std_files(q), F(q, A(1))); int r = f ? fputc((int)(A(0) & 0xFF), f) : EOF; if (f == stdout) fflush(f); return (uint64_t)(int64_t)r; }
static uint64_t c_putchar(qa_ctx *q) { int r = putchar((int)(A(0) & 0xFF)); fflush(stdout); return (uint64_t)(int64_t)r; }
static uint64_t c_fgetc(qa_ctx *q) { FILE *f = (std_files(q), F(q, A(0))); return (uint64_t)(int64_t)(f ? fgetc(f) : EOF); }
static uint64_t c_getchar(qa_ctx *q) { (void)q; return (uint64_t)(int64_t)getchar(); }
static uint64_t c_ungetc(qa_ctx *q) { FILE *f = F(q, A(1)); return (uint64_t)(int64_t)(f ? ungetc((int)A(0), f) : EOF); }
static uint64_t c_fgets(qa_ctx *q)
{
    FILE *f = (std_files(q), F(q, A(2)));
    int n = (int)(int32_t)A(1);
    char *b;
    if (!f || n <= 0 || !(b = (char *)malloc((size_t)n))) return 0;
    if (!fgets(b, n, f)) { free(b); return 0; }
    qa_write(q, A(0), b, strlen(b) + 1);
    free(b);
    return A(0);
}
static uint64_t c_fflush(qa_ctx *q) { FILE *f = F(q, A(0)); fflush(f ? f : NULL); return 0; }
static uint64_t c_fseek(qa_ctx *q) { FILE *f = F(q, A(0)); return (uint64_t)(int64_t)(f ? fseek(f, q->is64 ? (long)A(1) : (long)(int32_t)A(1), (int)A(2)) : -1); }
static uint64_t c_ftell(qa_ctx *q) { FILE *f = F(q, A(0)); return (uint64_t)(int64_t)(f ? ftell(f) : -1); }
static uint64_t c_rewind(qa_ctx *q) { FILE *f = F(q, A(0)); if (f) rewind(f); return 0; }
static uint64_t c_feof(qa_ctx *q) { FILE *f = F(q, A(0)); return f ? (uint64_t)(feof(f) != 0) : 1; }
static uint64_t c_ferror(qa_ctx *q) { FILE *f = F(q, A(0)); return f ? (uint64_t)(ferror(f) != 0) : 1; }
static uint64_t c_clearerr(qa_ctx *q) { FILE *f = F(q, A(0)); if (f) clearerr(f); return 0; }
static uint64_t c_remove(qa_ctx *q) { char *n = gstr(q, A(0)), h[QA_PATH * 2]; int r = n && qa_host_path(q, n, h, sizeof(h)) ? remove(h) : -1; free(n); return (uint64_t)(int64_t)r; }
static uint64_t c_rename(qa_ctx *q)
{
    char *a = gstr(q, A(0)), *b = gstr(q, A(1)), ha[QA_PATH * 2], hb[QA_PATH * 2];
    int r = a && b && qa_host_path(q, a, ha, sizeof(ha)) && qa_host_path(q, b, hb, sizeof(hb)) ? rename(ha, hb) : -1;
    free(a); free(b);
    return (uint64_t)(int64_t)r;
}
static uint64_t c_setvbuf(qa_ctx *q) { (void)q; return 0; }
static uint64_t c_mkdir(qa_ctx *q)
{
    char *n = gstr(q, A(0)), h[QA_PATH * 2];
    int r = n && qa_host_path(q, n, h, sizeof(h)) ? mkdir(h, 0755) : -1;
    if (r) set_errno(q, errno);
    free(n);
    return (uint64_t)(int64_t)r;
}
static uint64_t c_chdir(qa_ctx *q)
{
    char *n = gstr(q, A(0)), h[QA_PATH * 2];
    struct stat st;
    int r = -1;
    if (n && qa_host_path(q, n, h, sizeof(h)) && !stat(h, &st) && S_ISDIR(st.st_mode)) {
        snprintf(q->curdir, sizeof(q->curdir), "%s", h);
        r = 0;
    } else set_errno(q, n ? ENOENT : EFAULT);
    free(n);
    return (uint64_t)(int64_t)r;
}
static uint64_t c_getcwd(qa_ctx *q)
{
    const char *n = q->curdir[0] ? q->curdir : (q->progdir[0] ? q->progdir : "SYS:");
    uint64_t buf = A(0), max = q->is64 ? A(1) : (uint32_t)A(1), len = strlen(n);
    if (!buf) { max = max ? max : len + 1; buf = qa_alloc(q, max, 0); }
    if (!buf || len + 1 > max) { set_errno(q, ERANGE); return 0; }
    qa_write(q, buf, n, len + 1);
    return buf;
}
static uint64_t c_fileno(qa_ctx *q)
{
    int i = file_slot(q, A(0));
    FILE *f = i >= 0 ? crt(q)->file[i] : NULL;
    if (!f) { set_errno(q, EBADF); return (uint64_t)-1; }
    if (f == stdin) return 0;
    if (f == stdout) return 1;
    if (f == stderr) return 2;
    return (uint64_t)(i + 3);
}
static uint64_t c_isatty(qa_ctx *q)
{
    int fd = (int)(int32_t)A(0);
    return fd >= 0 && fd <= 2 ? (uint64_t)(isatty(fd) ? 1 : 0) : 0;
}

/* -------------------------------------------------------------- memory */
static uint64_t c_malloc(qa_ctx *q) { uint64_t n = q->is64 ? A(0) : (uint32_t)A(0); return qa_alloc(q, n ? n : 1, 0); }
static uint64_t c_calloc(qa_ctx *q) { uint64_t n = (q->is64 ? A(0) : (uint32_t)A(0)) * (q->is64 ? A(1) : (uint32_t)A(1)); return qa_alloc(q, n ? n : 1, 1); }
static uint64_t c_free(qa_ctx *q) { if (A(0)) qa_free(q, A(0)); return 0; }
static uint64_t c_realloc(qa_ctx *q)
{
    uint64_t old = A(0), n = q->is64 ? A(1) : (uint32_t)A(1), osz, nw;
    uint8_t b[4096];
    if (!old) return qa_alloc(q, n ? n : 1, 0);
    if (!n) { qa_free(q, old); return 0; }
    osz = qa_alloc_size(q, old);
    if (osz >= n) return old;
    nw = qa_alloc(q, n, 0);
    if (!nw) return 0;
    {
        uint64_t o;
        for (o = 0; o < osz; o += sizeof(b)) {
            uint64_t k = osz - o < sizeof(b) ? osz - o : sizeof(b);
            qa_read(q, old + o, b, k);
            qa_write(q, nw + o, b, k);
        }
    }
    qa_free(q, old);
    return nw;
}
static uint64_t c_memcpy(qa_ctx *q)
{
    uint64_t d = A(0), s = A(1), n = q->is64 ? A(2) : (uint32_t)A(2), o;
    uint8_t *b = (uint8_t *)malloc(n ? (size_t)n : 1);
    if (b) { qa_read(q, s, b, n); qa_write(q, d, b, n); free(b); }
    else for (o = 0; o < n; o++) qa_wr8(q, d + o, qa_rd8(q, s + o));
    return d;
}
static uint64_t c_memset(qa_ctx *q)
{
    uint64_t d = A(0), n = q->is64 ? A(2) : (uint32_t)A(2);
    uint8_t *b = (uint8_t *)malloc(n ? (size_t)n : 1);
    if (!b) return d;
    memset(b, (int)(A(1) & 0xFF), (size_t)n);
    qa_write(q, d, b, n);
    free(b);
    return d;
}
static uint64_t c_memcmp(qa_ctx *q)
{
    uint64_t n = q->is64 ? A(2) : (uint32_t)A(2), i;
    for (i = 0; i < n; i++) { int d = qa_rd8(q, A(0) + i) - qa_rd8(q, A(1) + i); if (d) return (uint64_t)(int64_t)d; }
    return 0;
}
static uint64_t c_memchr(qa_ctx *q)
{
    uint64_t n = q->is64 ? A(2) : (uint32_t)A(2), i;
    for (i = 0; i < n; i++) if (qa_rd8(q, A(0) + i) == (A(1) & 0xFF)) return A(0) + i;
    return 0;
}

/* -------------------------------------------------------------- strings */
static uint64_t c_strlen(qa_ctx *q) { return gstrlen(q, A(0)); }
static uint64_t c_strcpy(qa_ctx *q) { uint64_t i = 0; uint8_t c; do { c = qa_rd8(q, A(1) + i); qa_wr8(q, A(0) + i, c); i++; } while (c); return A(0); }
static uint64_t c_strncpy(qa_ctx *q)
{
    uint64_t n = q->is64 ? A(2) : (uint32_t)A(2), i;
    int end = 0;
    for (i = 0; i < n; i++) { uint8_t c = end ? 0 : qa_rd8(q, A(1) + i); if (!c) end = 1; qa_wr8(q, A(0) + i, c); }
    return A(0);
}
static uint64_t c_strcat(qa_ctx *q) { uint64_t d = A(0) + gstrlen(q, A(0)), i = 0; uint8_t c; do { c = qa_rd8(q, A(1) + i); qa_wr8(q, d + i, c); i++; } while (c); return A(0); }
static uint64_t c_strncat(qa_ctx *q)
{
    uint64_t d = A(0) + gstrlen(q, A(0)), n = q->is64 ? A(2) : (uint32_t)A(2), i;
    for (i = 0; i < n; i++) { uint8_t c = qa_rd8(q, A(1) + i); if (!c) break; qa_wr8(q, d + i, c); }
    qa_wr8(q, d + i, 0);
    return A(0);
}
static uint64_t cmp(qa_ctx *q, uint64_t a, uint64_t b, uint64_t n, int nocase)
{
    uint64_t i;
    for (i = 0; i < n; i++) {
        int x = qa_rd8(q, a + i), y = qa_rd8(q, b + i);
        if (nocase) { x = tolower(x); y = tolower(y); }
        if (x != y || !x) return (uint64_t)(int64_t)(x - y);
    }
    return 0;
}
static uint64_t c_strcmp(qa_ctx *q) { return cmp(q, A(0), A(1), (uint64_t)-1, 0); }
static uint64_t c_strncmp(qa_ctx *q) { return cmp(q, A(0), A(1), q->is64 ? A(2) : (uint32_t)A(2), 0); }
static uint64_t c_strcasecmp(qa_ctx *q) { return cmp(q, A(0), A(1), (uint64_t)-1, 1); }
static uint64_t c_strncasecmp(qa_ctx *q) { return cmp(q, A(0), A(1), q->is64 ? A(2) : (uint32_t)A(2), 1); }
static uint64_t c_strchr(qa_ctx *q)
{
    uint64_t i;
    uint8_t want = (uint8_t)A(1);
    for (i = 0;; i++) { uint8_t c = qa_rd8(q, A(0) + i); if (c == want) return A(0) + i; if (!c) return 0; }
}
static uint64_t c_strrchr(qa_ctx *q)
{
    uint64_t i, r = 0;
    uint8_t want = (uint8_t)A(1);
    for (i = 0;; i++) { uint8_t c = qa_rd8(q, A(0) + i); if (c == want) r = A(0) + i; if (!c) return r; }
}
/* strspn/strcspn(s, set), strpbrk(s, set) */
static int in_set(qa_ctx *q, uint64_t set, uint8_t c)
{
    uint64_t i;
    for (i = 0; i < 256; i++) { uint8_t k = qa_rd8(q, set + i); if (!k) return 0; if (k == c) return 1; }
    return 0;
}
static uint64_t c_strspn(qa_ctx *q)
{
    uint64_t i;
    for (i = 0;; i++) { uint8_t c = qa_rd8(q, A(0) + i); if (!c || !in_set(q, A(1), c)) return i; }
}
static uint64_t c_strcspn(qa_ctx *q)
{
    uint64_t i;
    for (i = 0;; i++) { uint8_t c = qa_rd8(q, A(0) + i); if (!c || in_set(q, A(1), c)) return i; }
}
static uint64_t c_strpbrk(qa_ctx *q)
{
    uint64_t i;
    for (i = 0;; i++) { uint8_t c = qa_rd8(q, A(0) + i); if (!c) return 0; if (in_set(q, A(1), c)) return A(0) + i; }
}
static uint64_t c_strstr(qa_ctx *q)
{
    char *h = gstr(q, A(0)), *n = gstr(q, A(1)), *p;
    uint64_t r = 0;
    if (h && n && (p = strstr(h, n))) r = A(0) + (uint64_t)(p - h);
    free(h); free(n);
    return r;
}
static uint64_t c_strdup(qa_ctx *q) { char *s = gstr(q, A(0)); uint64_t r = s ? qa_strdup(q, s) : 0; free(s); return r; }
static uint64_t c_strtol(qa_ctx *q)
{
    char *s = gstr(q, A(0)), *e;
    long long v;
    if (!s) return 0;
    v = strtoll(s, &e, (int)A(2));
    if (A(1)) qa_wrptr(q, A(1), A(0) + (uint64_t)(e - s));
    free(s);
    if (!q->is64) { if (v > 2147483647LL) v = 2147483647LL; if (v < -2147483648LL) v = -2147483648LL; }
    return (uint64_t)v;
}
static uint64_t c_strtoul(qa_ctx *q)
{
    char *s = gstr(q, A(0)), *e;
    unsigned long long v;
    if (!s) return 0;
    v = strtoull(s, &e, (int)A(2));
    if (A(1)) qa_wrptr(q, A(1), A(0) + (uint64_t)(e - s));
    free(s);
    return q->is64 ? v : (v > 0xFFFFFFFFull ? 0xFFFFFFFFull : v);
}
static uint64_t c_atoi(qa_ctx *q) { char *s = gstr(q, A(0)); long v = s ? atol(s) : 0; free(s); return (uint64_t)(int64_t)v; }
static uint64_t c_toupper(qa_ctx *q) { return (uint64_t)toupper((int)(A(0) & 0xFF)); }
static uint64_t c_tolower(qa_ctx *q) { return (uint64_t)tolower((int)(A(0) & 0xFF)); }
static uint64_t c_strtok(qa_ctx *q)
{
    crt_t *c = crt(q);
    uint64_t s = A(0) ? A(0) : c->strtok_last, start;
    char *delim = gstr(q, A(1));
    if (!s || !delim) { free(delim); return 0; }
    while (qa_rd8(q, s) && strchr(delim, qa_rd8(q, s))) s++;
    if (!qa_rd8(q, s)) { c->strtok_last = 0; free(delim); return 0; }
    start = s;
    while (qa_rd8(q, s) && !strchr(delim, qa_rd8(q, s))) s++;
    if (qa_rd8(q, s)) { qa_wr8(q, s, 0); c->strtok_last = s + 1; } else c->strtok_last = 0;
    free(delim);
    return start;
}

/* -------------------------------------------------------- stdlib, misc */
static uint64_t c_getenv(qa_ctx *q)
{
    char *n = gstr(q, A(0));
    const char *v = n ? getenv(n) : NULL;
    static uint64_t last;
    free(n);
    if (!v) return 0;
    if (last) qa_free(q, last);
    last = qa_strdup(q, v);
    return last;
}
static uint64_t c_exit(qa_ctx *q) { q->exited = 1; q->exit_code = (int32_t)A(0); return 0; }
static uint64_t c_abort(qa_ctx *q) { qa_log(q, "the program called abort()"); q->exited = 1; q->exit_code = 20; return 0; }
static uint64_t c_atexit(qa_ctx *q) { crt_t *c = crt(q); if (c->natexit < 32) c->atexit_fn[c->natexit++] = A(0); return 0; }
static uint64_t c_rand(qa_ctx *q) { crt_t *c = crt(q); c->rand_state = c->rand_state * 1103515245u + 12345u; return (c->rand_state >> 16) & 0x7FFF; }
static uint64_t c_srand(qa_ctx *q) { crt(q)->rand_state = (uint32_t)A(0); return 0; }
/* time_t is 32 bits on every AROS (aros/types/time_t.h); struct timeval is 32/32 */
static uint64_t c_time(qa_ctx *q) { time_t t = time(NULL); if (A(0)) qa_wr32(q, A(0), (uint32_t)t); return (uint64_t)(int64_t)(int32_t)t; }
static uint64_t c_gettimeofday(qa_ctx *q)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    if (A(0)) { qa_wr32(q, A(0), (uint32_t)ts.tv_sec); qa_wr32(q, A(0) + 4, (uint32_t)(ts.tv_nsec / 1000)); }
    if (A(1)) { qa_wr32(q, A(1), 0); qa_wr32(q, A(1) + 4, 0); }
    return 0;
}
/* struct tm: nine ints, long tm_gmtoff, const char *tm_zone */
static void tm_put(qa_ctx *q, uint64_t a, const struct tm *t)
{
    int v[9] = { t->tm_sec, t->tm_min, t->tm_hour, t->tm_mday, t->tm_mon, t->tm_year, t->tm_wday, t->tm_yday, t->tm_isdst }, i;
    for (i = 0; i < 9; i++) qa_wr32(q, a + 4 * (uint64_t)i, (uint32_t)v[i]);
    if (q->is64) { qa_wr64(q, a + 40, (uint64_t)(int64_t)t->tm_gmtoff); qa_wr64(q, a + 48, 0); }
    else { qa_wr32(q, a + 36, (uint32_t)t->tm_gmtoff); qa_wr32(q, a + 40, 0); }
}
static void tm_get(qa_ctx *q, uint64_t a, struct tm *t)
{
    memset(t, 0, sizeof(*t));
    t->tm_sec = (int32_t)qa_rd32(q, a); t->tm_min = (int32_t)qa_rd32(q, a + 4); t->tm_hour = (int32_t)qa_rd32(q, a + 8);
    t->tm_mday = (int32_t)qa_rd32(q, a + 12); t->tm_mon = (int32_t)qa_rd32(q, a + 16); t->tm_year = (int32_t)qa_rd32(q, a + 20);
    t->tm_wday = (int32_t)qa_rd32(q, a + 24); t->tm_yday = (int32_t)qa_rd32(q, a + 28); t->tm_isdst = (int32_t)qa_rd32(q, a + 32);
}
static uint64_t tm_static(qa_ctx *q) { static uint64_t b; static qa_ctx *owner; if (!b || owner != q) { b = qa_alloc(q, 64, 1); owner = q; } return b; }
static uint64_t time_conv(qa_ctx *q, uint64_t tp, uint64_t out, int local)
{
    time_t t;
    struct tm r;
    if (!tp || !out) return 0;
    t = (time_t)(int32_t)qa_rd32(q, tp);
    if (local) localtime_r(&t, &r); else gmtime_r(&t, &r);
    tm_put(q, out, &r);
    return out;
}
static uint64_t c_localtime(qa_ctx *q) { return time_conv(q, A(0), tm_static(q), 1); }
static uint64_t c_gmtime(qa_ctx *q) { return time_conv(q, A(0), tm_static(q), 0); }
static uint64_t c_localtime_r(qa_ctx *q) { return time_conv(q, A(0), A(1), 1); }
static uint64_t c_gmtime_r(qa_ctx *q) { return time_conv(q, A(0), A(1), 0); }
static uint64_t c_mktime(qa_ctx *q)
{
    struct tm t;
    time_t r;
    if (!A(0)) return (uint64_t)-1;
    tm_get(q, A(0), &t);
    r = mktime(&t);
    tm_put(q, A(0), &t);
    return (uint64_t)(int64_t)(int32_t)r;
}
static uint64_t c_strftime(qa_ctx *q)
{
    char fmt[256], out[1024];
    struct tm t;
    size_t n, max = (size_t)A(1);
    qa_str(q, A(2), fmt, sizeof(fmt));
    tm_get(q, A(3), &t);
    n = strftime(out, sizeof(out), fmt, &t);
    if (n + 1 > max) return 0;
    qa_write(q, A(0), out, n + 1);
    return n;
}
/* sscanf/vsscanf: %d %i %u %x %X %o %c %s %[...] %n %f %e %g with h, hh, l, ll and * */
static int scan(qa_ctx *q, const char *in, const char *f, varg *v)
{
    const char *p = in;
    int n = 0;
    while (*f) {
        if (*f == ' ' || *f == '\t' || *f == '\n') { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++; f++; continue; }
        if (*f != '%') { if (*p != *f) return n; p++; f++; continue; }
        f++;
        if (*f == '%') { if (*p != '%') return n; p++; f++; continue; }
        {
            int skip = 0, width = 0, sz = 0;
            char conv;
            if (*f == '*') { skip = 1; f++; }
            while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
            while (*f == 'h' || *f == 'l' || *f == 'L' || *f == 'z' || *f == 'j' || *f == 't' || *f == 'q') {
                if (*f == 'h') sz = sz == -1 ? -2 : -1; else if (*f == 'l' || *f == 'q') sz = sz == 1 ? 2 : 1; else sz = 1;
                f++;
            }
            conv = *f++;
            if (conv != 'c' && conv != '[' && conv != 'n') while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (conv == 'n') { if (!skip) qa_wr32(q, va_int(v), (uint32_t)(p - in)); continue; }
            if (!*p) return n ? n : -1;
            if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o' || conv == 'p') {
                char buf[64], *e;
                int k = 0, base = conv == 'x' || conv == 'X' || conv == 'p' ? 16 : conv == 'o' ? 8 : conv == 'i' ? 0 : 10;
                long long val;
                while (p[k] && k < 63 && (!width || k < width) && (isxdigit((unsigned char)p[k]) || (k == 0 && (p[k] == '-' || p[k] == '+')) || ((p[k] == 'x' || p[k] == 'X') && k <= 2))) k++;
                memcpy(buf, p, (size_t)k); buf[k] = 0;
                val = (conv == 'd' || conv == 'i') ? strtoll(buf, &e, base) : (long long)strtoull(buf, &e, base);
                if (e == buf) return n;
                p += e - buf;
                if (!skip) {
                    uint64_t a = va_int(v);
                    if (sz == -2) qa_wr8(q, a, (uint8_t)val);
                    else if (sz == -1) qa_wr16(q, a, (uint16_t)val);
                    else if (sz == 2 || (sz == 1 && q->is64) || conv == 'p') { if (q->is64 || sz == 2) qa_wr64(q, a, (uint64_t)val); else qa_wr32(q, a, (uint32_t)val); }
                    else qa_wr32(q, a, (uint32_t)val);
                    n++;
                }
            } else if (conv == 'f' || conv == 'e' || conv == 'g' || conv == 'E' || conv == 'G' || conv == 'a') {
                char *e;
                double d = strtod(p, &e);
                if (e == p) return n;
                p = e;
                if (!skip) {
                    uint64_t a = va_int(v);
                    if (sz >= 1) { uint64_t b; memcpy(&b, &d, 8); qa_wr64(q, a, b); }
                    else { float fl = (float)d; uint32_t b; memcpy(&b, &fl, 4); qa_wr32(q, a, b); }
                    n++;
                }
            } else if (conv == 's' || conv == 'c' || conv == '[') {
                char set[256] = {0};
                int neg = 0, k = 0;
                uint64_t a = skip ? 0 : va_int(v);
                if (conv == '[') {
                    if (*f == '^') { neg = 1; f++; }
                    if (*f == ']') { set[(unsigned char)']'] = 1; f++; }
                    while (*f && *f != ']') {
                        if (f[1] == '-' && f[2] && f[2] != ']') { int c; for (c = (unsigned char)f[0]; c <= (unsigned char)f[2]; c++) set[c] = 1; f += 3; }
                        else set[(unsigned char)*f++] = 1;
                    }
                    if (*f == ']') f++;
                }
                if (conv == 'c' && !width) width = 1;
                while (p[k] && (!width || k < width)) {
                    unsigned char c = (unsigned char)p[k];
                    if (conv == 's' && (c == ' ' || c == '\t' || c == '\n' || c == '\r')) break;
                    if (conv == '[' && (set[c] != 0) == neg) break;
                    if (a) qa_wr8(q, a + (uint64_t)k, c);
                    k++;
                }
                if (!k) return n;
                if (a && conv != 'c') qa_wr8(q, a + (uint64_t)k, 0);
                p += k;
                if (!skip) n++;
            } else return n;
        }
    }
    return n;
}
static uint64_t c_sscanf(qa_ctx *q)
{
    varg v;
    char *in = gstr(q, A(0)), *f = gstr(q, A(1));
    int r = -1;
    va_direct(q, &v, 2);
    if (in && f) r = scan(q, in, f, &v);
    free(in); free(f);
    return (uint64_t)(int64_t)r;
}
static uint64_t c_vsscanf(qa_ctx *q)
{
    varg v;
    char *in = gstr(q, A(0)), *f = gstr(q, A(1));
    int r = -1;
    va_list_at(q, &v, A(2));
    if (in && f) r = scan(q, in, f, &v);
    free(in); free(f);
    return (uint64_t)(int64_t)r;
}
static uint64_t c_clock(qa_ctx *q) { (void)q; return (uint64_t)clock(); }
static uint64_t c_errno(qa_ctx *q) { return crt(q)->errno_addr; }     /* __stdc_geterrnoptr and friends */
static uint64_t c_abs(qa_ctx *q) { int32_t v = (int32_t)A(0); return (uint64_t)(int64_t)(v < 0 ? -v : v); }
static uint64_t c_labs(qa_ctx *q) { int64_t v = q->is64 ? (int64_t)A(0) : (int32_t)A(0); return (uint64_t)(v < 0 ? -v : v); }
static uint64_t c_sleep(qa_ctx *q) { sleep((unsigned)A(0)); return 0; }
static uint64_t c_usleep(qa_ctx *q) { usleep((useconds_t)A(0)); return 0; }

/* qsort(base, n, size, compar): compar is guest code */
static qa_ctx *qs_q;
static uint64_t qs_fn, qs_tmpa, qs_tmpb, qs_size;
static int qs_cmp(const void *a, const void *b)
{
    uint64_t args[2];
    qa_write(qs_q, qs_tmpa, a, qs_size);
    qa_write(qs_q, qs_tmpb, b, qs_size);
    args[0] = qs_tmpa; args[1] = qs_tmpb;
    return (int)(int32_t)qa_call_guest(qs_q, qs_fn, 2, args, NULL);
}
static uint64_t c_qsort(qa_ctx *q)
{
    uint64_t base = A(0), n = q->is64 ? A(1) : (uint32_t)A(1), sz = q->is64 ? A(2) : (uint32_t)A(2);
    uint8_t *b;
    if (!n || !sz || n * sz > (64u << 20) || !(b = (uint8_t *)malloc((size_t)(n * sz)))) return 0;
    qa_read(q, base, b, n * sz);
    qs_q = q; qs_fn = A(3); qs_size = sz;
    qs_tmpa = qa_alloc(q, sz, 0); qs_tmpb = qa_alloc(q, sz, 0);
    qsort(b, (size_t)n, (size_t)sz, qs_cmp);
    qa_free(q, qs_tmpa); qa_free(q, qs_tmpb);
    qa_write(q, base, b, n * sz);
    free(b);
    return 0;
}

/* ------------------------------------------------------ setjmp/longjmp */
/* our own record in the guest's jmp_buf: the callee-saved registers, the stack pointer after
 * the return and the return address */
static uint64_t c_setjmp(qa_ctx *q)
{
    uint64_t b = A(0);
    if (q->arm) {   /* x19-x30, sp, d8-d15 */
        a64cpu *c = &q->ca;
        int i;
        for (i = 0; i < 12; i++) qa_wr64(q, b + 8 * (uint64_t)i, c->x[19 + i]);
        qa_wr64(q, b + 96, c->sp);
        for (i = 0; i < 8; i++) qa_wr64(q, b + 104 + 8 * (uint64_t)i, c->vr[8 + i].d[0]);
    } else if (q->arm32) {   /* r4-r11, sp, lr, d8-d15 (AROS' arm jmp_buf has 63 words) */
        armcpu *c = &q->cr;
        int i;
        for (i = 0; i < 8; i++) qa_wr32(q, b + 4 * (uint64_t)i, c->r[4 + i]);
        qa_wr32(q, b + 32, c->r[13]);
        qa_wr32(q, b + 36, c->r[14]);
        for (i = 0; i < 8; i++) qa_wr64(q, b + 40 + 8 * (uint64_t)i, c->d[8 + i]);
    } else if (q->is64) {
        x64cpu *c = &q->c64;
        static const int regs[6] = { X64_RBX, X64_RBP, X64_R12, X64_R13, X64_R14, X64_R15 };
        int i;
        for (i = 0; i < 6; i++) qa_wr64(q, b + 8 * (uint64_t)i, c->r[regs[i]]);
        qa_wr64(q, b + 48, c->r[X64_RSP] + 8);
        qa_wr64(q, b + 56, qa_rd64(q, c->r[X64_RSP]));
    } else {
        x86cpu *c = &q->c32;
        qa_wr32(q, b, c->r[X86_EBX]); qa_wr32(q, b + 4, c->r[X86_ESI]); qa_wr32(q, b + 8, c->r[X86_EDI]);
        qa_wr32(q, b + 12, c->r[X86_EBP]); qa_wr32(q, b + 16, c->r[X86_ESP] + 4); qa_wr32(q, b + 20, qa_rd32(q, c->r[X86_ESP]));
    }
    return 0;
}
static uint64_t c_longjmp(qa_ctx *q)
{
    uint64_t b = A(0), val = (uint32_t)A(1) ? (uint32_t)A(1) : 1;
    if (q->arm) {   /* back to the saved lr (the stub's ret), x0 = val */
        a64cpu *c = &q->ca;
        int i;
        for (i = 0; i < 12; i++) c->x[19 + i] = qa_rd64(q, b + 8 * (uint64_t)i);
        c->sp = qa_rd64(q, b + 96);
        for (i = 0; i < 8; i++) { c->vr[8 + i].d[0] = qa_rd64(q, b + 104 + 8 * (uint64_t)i); c->vr[8 + i].d[1] = 0; }
    } else if (q->arm32) {   /* the stub's "bx lr" goes back to the setjmp caller */
        armcpu *c = &q->cr;
        int i;
        for (i = 0; i < 8; i++) c->r[4 + i] = qa_rd32(q, b + 4 * (uint64_t)i);
        c->r[13] = qa_rd32(q, b + 32);
        c->r[14] = qa_rd32(q, b + 36);
        for (i = 0; i < 8; i++) c->d[8 + i] = qa_rd64(q, b + 40 + 8 * (uint64_t)i);
    } else if (q->is64) {
        x64cpu *c = &q->c64;
        static const int regs[6] = { X64_RBX, X64_RBP, X64_R12, X64_R13, X64_R14, X64_R15 };
        int i;
        for (i = 0; i < 6; i++) c->r[regs[i]] = qa_rd64(q, b + 8 * (uint64_t)i);
        c->r[X64_RSP] = qa_rd64(q, b + 48) - 8;          /* the stub's ret pops the saved return address */
        qa_wr64(q, c->r[X64_RSP], qa_rd64(q, b + 56));
    } else {
        x86cpu *c = &q->c32;
        c->r[X86_EBX] = qa_rd32(q, b); c->r[X86_ESI] = qa_rd32(q, b + 4); c->r[X86_EDI] = qa_rd32(q, b + 8);
        c->r[X86_EBP] = qa_rd32(q, b + 12); c->r[X86_ESP] = qa_rd32(q, b + 16) - 4;
        qa_wr32(q, c->r[X86_ESP], qa_rd32(q, b + 20));
    }
    return val;
}

/* ----------------------------------------------------- crt program start */
static uint64_t c_program_startup(qa_ctx *q) { crt_t *c = crt(q); c->exitjmp = A(0); c->errorptr = A(1); std_files(q); return 0; }
static uint64_t c_nixmain(qa_ctx *q)
{
    uint64_t a[2];
    int ok = 0;
    uint64_t r;
    a[0] = A(1); a[1] = A(2);
    r = qa_call_guest(q, A(0), 2, a, &ok);
    return r;
}
static uint64_t c_zero(qa_ctx *q) { (void)q; return 0; }
/* arosc.library (old i386 SDK): __get_arosc_userdata()->stdin/stdout/stderr at 0/4/8 */
static uint64_t c_arosc_userdata(qa_ctx *q)
{
    crt_t *c = crt(q);
    std_files(q);
    if (!c->arosc_ud && (c->arosc_ud = qa_alloc(q, 256, 1))) {
        qa_wrptr(q, c->arosc_ud, c->stdin_);
        qa_wrptr(q, c->arosc_ud + q->psize, c->stdout_);
        qa_wrptr(q, c->arosc_ud + 2 * q->psize, c->stderr_);
    }
    return c->arosc_ud;
}
/* __get_arosc_ctype(): the class table and case maps' pointers, read by the program's __ctype_init */
static uint64_t c_arosc_ctype(qa_ctx *q)
{
    crt_t *c = crt(q);
    if (!c->arosc_ctype && (c->arosc_ctype = qa_alloc(q, 3 * q->psize, 1))) qa_crt_ctype(q, c->arosc_ctype);
    return c->arosc_ctype;
}
static uint64_t c_getuid(qa_ctx *q) { (void)q; return 0; }   /* AROS: one user, root-like ids 0 */

void qa_crt_exit(qa_ctx *q)
{
    crt_t *c = (crt_t *)q->crt;
    int i;
    if (!c) return;
    for (i = c->natexit - 1; i >= 0; i--) qa_call_guest(q, c->atexit_fn[i], 0, NULL, NULL);
    fflush(stdout);
}


/* ------------------------------------------------- m.library (<math.h>) on qmath */
double qm_sin(double); double qm_cos(double); double qm_tan(double); double qm_atan(double); double qm_atan2(double, double);
double qm_asin(double); double qm_acos(double); double qm_exp(double); double qm_log(double); double qm_log10(double); double qm_pow(double, double);
double qm_sinh(double); double qm_cosh(double); double qm_tanh(double); double qm_expm1(double); double qm_log1p(double);
double qm_floor(double); double qm_ceil(double); double qm_trunc(double); double qm_frexp(double, int *);
double qm_ldexp(double, int); double qm_fmod(double, double); double qm_remainder(double, double); double qm_remquo(double, double, int *);
double qm_modf(double, double *); double qm_rint(double); double qm_sqrt(double);
static uint64_t qm_bits_(double x) { uint64_t u; memcpy(&u, &x, 8); return u; }
static double qm_dbl_(uint64_t u) { double x; memcpy(&x, &u, 8); return x; }
static double fabs_(double a) { return qm_dbl_(qm_bits_(a) & ~(1ull << 63)); }
static double copysign_(double a, double b) { return qm_dbl_((qm_bits_(a) & ~(1ull << 63)) | (qm_bits_(b) & (1ull << 63))); }
static double qnan_(void) { return qm_dbl_(0x7FF8000000000000ull); }
static int fpclass_(double a)   /* AROS FP_NAN 0, FP_INFINITE 1, FP_ZERO 2, FP_SUBNORMAL 3, FP_NORMAL 4 */
{
    uint64_t u = qm_bits_(a), e = u >> 52 & 0x7FF, m = u & 0xFFFFFFFFFFFFFull;
    if (e == 0x7FF) return m ? 0 : 1;
    if (!e) return m ? 3 : 2;
    return 4;
}
static int ilogb_(double a) { int e = 0; if (a == 0) return -2147483647 - 1; qm_frexp(a, &e); return e - 1; }
static double round_(double a) { double t = qm_trunc(a); if (fabs_(a - t) >= 0.5) t += a < 0 ? -1.0 : 1.0; return t; }
static double nextafter_(double a, double b)
{
    uint64_t u;
    if (a != a || b != b) return a + b;
    if (a == b) return b;
    if (a == 0) return copysign_(qm_dbl_(1), b);
    u = qm_bits_(a);
    if ((a < b) == (a > 0)) u++; else u--;
    return qm_dbl_(u);
}
static double erf_(double x)   /* Abramowitz-Stegun 7.1.26 */
{
    double t = 1.0 / (1.0 + 0.3275911 * fabs_(x));
    double y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * qm_exp(-x * x);
    return x < 0 ? -y : y;
}
static double tgamma_(double x)   /* Lanczos */
{
    static const double g[] = { 0.99999999999980993, 676.5203681218851, -1259.1392167224028, 771.32342877765313,
        -176.61503916999185, 12.507343278686905, -0.13857109526572012, 9.9843695780195716e-6, 1.5056327351493116e-7 };
    double a, t;
    int i;
    if (x < 0.5) return 3.14159265358979323846 / (qm_sin(3.14159265358979323846 * x) * tgamma_(1 - x));
    x -= 1; a = g[0]; t = x + 7.5;
    for (i = 1; i < 9; i++) a += g[i] / (x + i);
    return 2.5066282746310002 * qm_pow(t, x + 0.5) * qm_exp(-t) * a;
}
static double va_float(varg *v)
{
    qa_ctx *q = v->q;
    uint32_t b;
    float f;
    if (q->arm32 && v->vfp) {
        int k;
        for (k = 0; k < 16 && (v->sused >> k & 1); k++) ;
        if (k < 16) { v->sused |= 1u << k; b = (uint32_t)(q->cr.d[k / 2] >> (32 * (k & 1))); }
        else { b = qa_rd32(q, v->stack); v->stack += 4; }
    } else if (!q->is64) { b = qa_rd32(q, v->stack); v->stack += 4; }
    else if (q->arm) { if (v->fp < 8) b = (uint32_t)q->ca.vr[v->fp++].d[0]; else { b = qa_rd32(q, v->stack); v->stack += 8; } }
    else if (v->fp < 8) b = q->c64.xmm[v->fp++][0];
    else { b = qa_rd32(q, v->stack); v->stack += 8; }
    memcpy(&f, &b, 4);
    return f;
}
static uint64_t m_ret_d(qa_ctx *q, double d)
{
    uint64_t u = qm_bits_(d);
    if (q->arm) { q->ca.vr[0].d[0] = u; q->ca.vr[0].d[1] = 0; }
    else if (q->arm32) q->cr.d[0] = u;
    else if (q->is64) { q->c64.xmm[0][0] = (uint32_t)u; q->c64.xmm[0][1] = (uint32_t)(u >> 32); q->c64.xmm[0][2] = q->c64.xmm[0][3] = 0; }
    else x86_fpu_push(&q->c32, d);
    return 0;
}
static uint64_t m_ret_f(qa_ctx *q, double d)
{
    float f = (float)d;
    uint32_t u;
    memcpy(&u, &f, 4);
    if (q->arm) { q->ca.vr[0].d[0] = u; q->ca.vr[0].d[1] = 0; }
    else if (q->arm32) q->cr.d[0] = (q->cr.d[0] & ~(uint64_t)0xFFFFFFFFu) | u;
    else if (q->is64) { q->c64.xmm[0][0] = u; q->c64.xmm[0][1] = q->c64.xmm[0][2] = q->c64.xmm[0][3] = 0; }
    else x86_fpu_push(&q->c32, (double)f);
    return 0;
}
#define MA varg v; va_direct(q, &v, 0); v.vfp = 1
#define M_D() va_double(&v)
#define M_F() va_float(&v)
#define M_I() va_int(&v)
#define M_RD(x) m_ret_d(q, (x))
#define M_RF(x) m_ret_f(q, (x))
#define M_STD(p, x) qa_wr64(q, (p), qm_bits_(x))
#define M_STF(p, x) do { float _f = (float)(x); uint32_t _u; memcpy(&_u, &_f, 4); qa_wr32(q, (p), _u); } while (0)
#include "qrx_aros86_m.h"

/* ---------------------------------------------------------- the table */
static const struct { const char *name; qa_fn fn; } impl[] = {
    { "__progonly_program_startup", c_program_startup }, { "__progonly_program_end", c_zero },
    { "__progonly_nixmain", c_nixmain }, { "__progonly_allow_shareable", c_zero },
    { "getuid", c_getuid }, { "geteuid", c_getuid }, { "getgid", c_getuid }, { "getegid", c_getuid },
    { "__arosc_program_startup", c_program_startup }, { "__arosc_program_end", c_zero },
    { "__cxa_atexit", c_zero },   /* C++ static destructors: not run at exit */
    { "__get_arosc_userdata", c_arosc_userdata }, { "__get_arosc_ctype", c_arosc_ctype },
    { "__stdc_program_startup", c_program_startup }, { "__stdc_program_end", c_zero },   /* AArch64 stdc */
    { "__stdc_threaderrnoptr", c_errno }, { "unlink", c_remove }, { "mkdir", c_mkdir },
    { "__modonly_exit", c_exit }, { "__modonly_abort", c_abort },
    { "__stdio_getstdin", c_getstdin }, { "__stdio_getstdout", c_getstdout }, { "__stdio_getstderr", c_getstderr },
    { "__stdc_geterrnoptr", c_errno }, { "__posixc_geterrnoptr", c_errno }, { "__stdc_get_errno_ptr", c_errno },
    { "___geterrnoptr", c_errno }, { "__geterrnoptr", c_errno }, { "chdir", c_chdir },
    { "getcwd", c_getcwd }, { "fileno", c_fileno }, { "isatty", c_isatty },
    { "printf", c_printf }, { "fprintf", c_fprintf }, { "sprintf", c_sprintf }, { "snprintf", c_snprintf },
    { "vprintf", c_vprintf }, { "vfprintf", c_vfprintf }, { "vsprintf", c_vsprintf }, { "vsnprintf", c_vsnprintf },
    { "fopen", c_fopen }, { "fclose", c_fclose }, { "fread", c_fread }, { "fwrite", c_fwrite },
    { "fputs", c_fputs }, { "puts", c_puts }, { "fputc", c_fputc }, { "putc", c_fputc }, { "putchar", c_putchar },
    { "fgetc", c_fgetc }, { "getc", c_fgetc }, { "getchar", c_getchar }, { "ungetc", c_ungetc }, { "fgets", c_fgets },
    { "fflush", c_fflush }, { "fseek", c_fseek }, { "ftell", c_ftell }, { "rewind", c_rewind },
    { "feof", c_feof }, { "ferror", c_ferror }, { "clearerr", c_clearerr }, { "remove", c_remove },
    { "rename", c_rename }, { "setvbuf", c_setvbuf }, { "setbuf", c_setvbuf },
    { "malloc", c_malloc }, { "calloc", c_calloc }, { "free", c_free }, { "realloc", c_realloc },
    { "memcpy", c_memcpy }, { "memmove", c_memcpy }, { "memset", c_memset }, { "memcmp", c_memcmp }, { "memchr", c_memchr },
    { "strlen", c_strlen }, { "strcpy", c_strcpy }, { "strncpy", c_strncpy }, { "strcat", c_strcat },
    { "strncat", c_strncat }, { "strcmp", c_strcmp }, { "strncmp", c_strncmp }, { "strcasecmp", c_strcasecmp },
    { "strncasecmp", c_strncasecmp }, { "strchr", c_strchr }, { "strrchr", c_strrchr }, { "strstr", c_strstr }, { "strspn", c_strspn }, { "strcspn", c_strcspn }, { "strpbrk", c_strpbrk },
    { "strdup", c_strdup }, { "strtol", c_strtol }, { "strtoul", c_strtoul }, { "atoi", c_atoi }, { "atol", c_atoi },
    { "strtok", c_strtok }, { "toupper", c_toupper }, { "tolower", c_tolower }, { "strcoll", c_strcmp },
    { "getenv", c_getenv }, { "exit", c_exit }, { "_exit", c_exit }, { "abort", c_abort }, { "atexit", c_atexit },
    { "rand", c_rand }, { "srand", c_srand }, { "time", c_time }, { "clock", c_clock },
    { "gettimeofday", c_gettimeofday }, { "localtime", c_localtime }, { "gmtime", c_gmtime },
    { "localtime_r", c_localtime_r }, { "gmtime_r", c_gmtime_r }, { "mktime", c_mktime }, { "strftime", c_strftime },
    { "sscanf", c_sscanf }, { "vsscanf", c_vsscanf },
    { "abs", c_abs }, { "labs", c_labs }, { "qsort", c_qsort }, { "sleep", c_sleep }, { "usleep", c_usleep },
    { "setjmp", c_setjmp }, { "_setjmp", c_setjmp }, { "longjmp", c_longjmp }, { "_longjmp", c_longjmp },
    M_IMPL,
};

/* The C locale's class table and case maps (AROS <aros/stdc/ctype.h> flags), for programs whose
 * <ctype.h> macros read them through StdCBase */
void qa_crt_ctype(qa_ctx *q, uint64_t field)
{
    /* i386 ABI v0 (stdlib.library): the case maps are int arrays */
    unsigned w = (!q->is64 && !q->arm) ? 4 : 1;
    uint64_t b = qa_alloc(q, 512 + 512 * w, 1), up = b + 512, lo = up + 256 * w;
    int c;
    if (!b) return;
    for (c = 0; c < 256; c++) {
        unsigned f = 0;
        if (c < 128) {
            if (isupper(c)) f |= 0x0001 | 0x0004;
            if (islower(c)) f |= 0x0002 | 0x0004;
            if (isdigit(c)) f |= 0x0008;
            if (isxdigit(c)) f |= 0x0010;
            if (isspace(c)) f |= 0x0020;
            if (isprint(c)) f |= 0x0040;
            if (isgraph(c)) f |= 0x0080;
            if (c == ' ' || c == '\t') f |= 0x0100;
            if (iscntrl(c)) f |= 0x0200;
            if (ispunct(c)) f |= 0x0400;
        }
        qa_wr8(q, b + 2 * c, (uint8_t)f); qa_wr8(q, b + 2 * c + 1, (uint8_t)(f >> 8));
        if (w == 4) {
            qa_wr32(q, up + 4u * c, (uint32_t)(c < 128 ? toupper(c) : c));
            qa_wr32(q, lo + 4u * c, (uint32_t)(c < 128 ? tolower(c) : c));
        } else {
            qa_wr8(q, up + c, (uint8_t)(c < 128 ? toupper(c) : c));
            qa_wr8(q, lo + c, (uint8_t)(c < 128 ? tolower(c) : c));
        }
    }
    qa_wrptr(q, field, b);
    qa_wrptr(q, field + (q->is64 ? 8 : 4), up);
    qa_wrptr(q, field + (q->is64 ? 16 : 8), lo);
}

typedef struct { const char *name; const aros86_vec *v; uint32_t n; qa_libdef def; qa_func *funcs; } crtlib_t;
static crtlib_t libs[] = {
    { "crt.library", aros86_vec_crt_library, AROS86_NVEC_crt_library },
    { "stdlib.library", aros86_vec_stdlib_library, AROS86_NVEC_stdlib_library },
    { "stdc.library", aros86_vec_stdc_library, AROS86_NVEC_stdc_library },
    { "stdcio.library", aros86_vec_stdcio_library, AROS86_NVEC_stdcio_library },
    { "posixc.library", aros86_vec_posixc_library, AROS86_NVEC_posixc_library },
    { "m.library", aros86_vec_m_library, AROS86_NVEC_m_library },
    { "arosc.library", NULL, 0 },   /* old i386 SDK: numbered by the program's stubs only */
};

/* AArch64: the library as the program's own stubs number it (qa_load read them) */
static const qa_libdef *arm_libdef(qa_ctx *q, const char *name)
{
    uint32_t i, k, j, n = 0, maxv = 0, slot;
    qa_func *f;
    qa_vecname *nm;
    for (slot = 0; slot < 8 && q->armdef[slot].name; slot++)
        if (!strcmp(q->armdef[slot].name, name)) return &q->armdef[slot];
    if (slot == 8) return NULL;
    for (i = 0, k = 0; i < q->narmstub; i++) if (!strcmp(q->armstub[i].lib, name)) k++;
    if (!k) return NULL;
    f = (qa_func *)calloc(k, sizeof(*f));
    nm = (qa_vecname *)calloc(k, sizeof(*nm));
    if (!f || !nm) { free(f); free(nm); return NULL; }
    for (i = 0, k = 0; i < q->narmstub; i++) {
        const qa_armstub *t = &q->armstub[i];
        if (strcmp(t->lib, name)) continue;
        nm[k++] = t->v;
        if (t->v.vec > maxv) maxv = t->v.vec;
        for (j = 0; j < sizeof(impl) / sizeof(impl[0]); j++)
            if (!strcmp(impl[j].name, t->v.name)) {
                f[n].lvo = (int16_t)(-6 * (int)t->v.vec);
                f[n].name = t->v.name;
                f[n].fn = impl[j].fn;
                n++;
                break;
            }
    }
    for (i = 0; i < sizeof(libs) / sizeof(libs[0]); i++)
        if (!strcmp(libs[i].name, name)) { q->armdef[slot].name = libs[i].name; break; }
    if (!q->armdef[slot].name) { free(f); free(nm); return NULL; }
    if (!strcmp(name, "stdc.library")) {   /* the startup code's calls (vectors 5-18) may have no named
         * stub; stdc's first vectors are the same in every numbering, so take them from the table */
        const crtlib_t *l = &libs[i];
        uint32_t m, have;
        for (m = 0; m < l->n; m++) {
            if (l->v[m].vec > 18) continue;
            for (have = 0, j = 0; j < k; j++) if (nm[j].vec == l->v[m].vec) have = 1;
            if (have) continue;
            f = (qa_func *)realloc(f, (n + 1) * sizeof(*f));
            nm = (qa_vecname *)realloc(nm, (k + 1) * sizeof(*nm));
            nm[k].vec = l->v[m].vec; nm[k].name = l->v[m].name; k++;
            if (l->v[m].vec > maxv) maxv = l->v[m].vec;
            for (j = 0; j < sizeof(impl) / sizeof(impl[0]); j++)
                if (!strcmp(impl[j].name, l->v[m].name)) {
                    f[n].lvo = (int16_t)(-6 * (int)l->v[m].vec); f[n].name = l->v[m].name; f[n].fn = impl[j].fn; n++;
                    break;
                }
        }
    }
    q->armfuncs[slot] = f;
    q->armdef[slot].version = 99;
    q->armdef[slot].funcs = f;
    q->armdef[slot].nfuncs = n;
    q->armdef[slot].possize = 256;
    q->armdef[slot].nvec = maxv + 1;
    q->armdef[slot].names = nm;
    q->armdef[slot].nnames = k;
    return &q->armdef[slot];
}

const qa_libdef *qa_crt_libdef(qa_ctx *q, const char *name)
{
    uint32_t i, k, j, n, maxv;
    if (q->narmstub) {   /* AArch64, or x86_64 with the SDK's named stubs: the program's own numbering */
        const qa_libdef *d = arm_libdef(q, name);
        if (d) return d;
    }
    for (i = 0; i < sizeof(libs) / sizeof(libs[0]); i++) {
        crtlib_t *l = &libs[i];
        if (strcmp(l->name, name)) continue;
        if (!l->funcs) {
            l->funcs = (qa_func *)calloc(l->n, sizeof(qa_func));
            if (!l->funcs) return NULL;
            for (k = 0, n = 0, maxv = 0; k < l->n; k++) {
                if (l->v[k].vec > maxv) maxv = l->v[k].vec;
                for (j = 0; j < sizeof(impl) / sizeof(impl[0]); j++)
                    if (!strcmp(impl[j].name, l->v[k].name)) {
                        l->funcs[n].lvo = (int16_t)(-6 * (int)l->v[k].vec);
                        l->funcs[n].name = l->v[k].name;
                        l->funcs[n].fn = impl[j].fn;
                        n++;
                        break;
                    }
            }
            l->def.name = l->name;
            l->def.version = 99;
            l->def.funcs = l->funcs;
            l->def.nfuncs = n;
            l->def.possize = 256;
            l->def.nvec = maxv + 1;
            l->def.names = (const qa_vecname *)l->v;
            l->def.nnames = l->n;
        }
        return &l->def;
    }
    return NULL;
}
