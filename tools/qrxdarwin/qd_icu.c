/* QRXDarwin: ICU (libicucore) for WebKit, bridged to the host's ICU.
 *
 * The PowerPC side keeps its text in big-endian UTF-16; each call copies it into host buffers, calls the host
 * ICU and copies the results back. ICU objects (break iterators, converters, collators, regular expressions,
 * searches, sets, charset detectors) stay on the host; the program holds small handles for them.
 * Without the host ICU (ICU=0 or no libicu) a small fallback answers from the C library: character classes,
 * case mapping, code-point breaks, UTF-8/Latin-1/UTF-16 converters. See docs/QRXDARWIN.md. */
#define _GNU_SOURCE
#include "qd.h"

#include <stdlib.h>
#include <string.h>
#include <wctype.h>

#ifdef QD_HAVE_ICU
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"   /* unorm_* and uidna_IDN* are what WebKit calls */
#include <unicode/ubrk.h>
#include <unicode/uchar.h>
#include <unicode/ucnv.h>
#include <unicode/ucnv_cb.h>
#include <unicode/ucol.h>
#include <unicode/ucsdet.h>
#include <unicode/uidna.h>
#include <unicode/unorm.h>
#include <unicode/uregex.h>
#include <unicode/uscript.h>
#include <unicode/usearch.h>
#include <unicode/uset.h>
#include <unicode/ustring.h>
#endif

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

/* ---- the program's UErrorCode ---- */
static int err_failed(qd_t *q, uint32_t e) { return e && (int32_t)qd_r32(q, e) > 0; }
static void err_set(qd_t *q, uint32_t e, int v) { if (e && (v > 0 || (int32_t)qd_r32(q, e) <= 0)) qd_w32(q, e, (uint32_t)v); }
enum { E_ILLEGAL_ARGUMENT = 1, E_MEMORY = 7, E_BUFFER_OVERFLOW = 15, E_UNSUPPORTED = 16, E_STRING_NOT_TERMINATED = -124 };

/* ---- UTF-16 between the program (big-endian) and the host ---- */
static int32_t g_ulen(qd_t *q, uint32_t s, int32_t n)
{
    if (n >= 0 || !s) return n < 0 ? 0 : n;
    int32_t k = 0;
    while (qd_r16(q, s + 2u * (uint32_t)k)) k++;
    return k;
}
static uint16_t *g_uget(qd_t *q, uint32_t s, int32_t n)      /* malloc'ed, n units plus a 0 */
{
    uint16_t *b = malloc(((size_t)(n > 0 ? n : 0) + 1) * 2);
    for (int32_t i = 0; i < n; i++) b[i] = qd_r16(q, s + 2u * (uint32_t)i);
    b[n > 0 ? n : 0] = 0;
    return b;
}
static void g_uput(qd_t *q, uint32_t d, const uint16_t *b, int32_t n)
{
    for (int32_t i = 0; i < n; i++) qd_w16(q, d + 2u * (uint32_t)i, b[i]);
}
/* the result of a "preflighting" ICU function: n units written up to cap, NUL-terminated when it fits */
static void g_uresult(qd_t *q, uint32_t d, int32_t cap, const uint16_t *b, int32_t n, uint32_t e)
{
    if (d && cap > 0) g_uput(q, d, b, n < cap ? n : cap);
    if (n < cap && d) qd_w16(q, d + 2u * (uint32_t)n, 0);
    if (n > cap) err_set(q, e, E_BUFFER_OVERFLOW);
    else if (n == cap) err_set(q, e, E_STRING_NOT_TERMINATED);
}

/* C strings handed to the program: one permanent copy each */
static uint32_t g_cstr(qd_t *q, const char *s)
{
    static struct { char *s; uint32_t a; } tab[1024];
    static int n;
    if (!s) return 0;
    for (int i = 0; i < n; i++) if (!strcmp(tab[i].s, s)) return tab[i].a;
    uint32_t len = (uint32_t)strlen(s) + 1, a = qd_data_alloc(q, len, 4);
    memcpy(qd_ptr(q, a), s, len);
    if (n < 1024) { tab[n].s = strdup(s); tab[n++].a = a; }
    return a;
}

/* ---- handles: host objects with their own copies of the texts they work on ---- */
enum { H_BRK = 1, H_CNV, H_COL, H_CSD, H_CSM, H_REX, H_SRCH, H_SET };
typedef struct {
    int kind;
    void *p;
    uint16_t *text, *text2;            /* the texts the ICU object points into */
    char *bytes;
    uint32_t matches;                  /* charset detector: the program's array of match handles */
    int owned;
} hobj_t;
#define MAXH 4096
static hobj_t hobjs[MAXH];
#define HBASE 0x7E000000u
static uint32_t h_new(int kind, void *p)
{
    if (!p) return 0;
    for (int i = 1; i < MAXH; i++)
        if (!hobjs[i].kind) {
            memset(&hobjs[i], 0, sizeof hobjs[i]);
            hobjs[i].kind = kind;
            hobjs[i].p = p;
            hobjs[i].owned = 1;
            return HBASE + 16u * (uint32_t)i;
        }
    return 0;
}
static hobj_t *h_get(uint32_t h, int kind)
{
    if (h < HBASE + 16 || h >= HBASE + 16u * MAXH || (h - HBASE) % 16) return NULL;
    hobj_t *o = &hobjs[(h - HBASE) / 16];
    return o->kind == kind ? o : NULL;
}
static uint32_t h_find(int kind, void *p)        /* the handle of a host object, made when it has none */
{
    for (int i = 1; i < MAXH; i++) if (hobjs[i].kind == kind && hobjs[i].p == p) return HBASE + 16u * (uint32_t)i;
    uint32_t h = h_new(kind, p);
    if (h) hobjs[(h - HBASE) / 16].owned = 0;
    return h;
}
static void h_free(uint32_t h)
{
    if (h < HBASE + 16 || h >= HBASE + 16u * MAXH) return;
    hobj_t *o = &hobjs[(h - HBASE) / 16];
    free(o->text);
    free(o->text2);
    free(o->bytes);
    memset(o, 0, sizeof *o);
}
static void *HP(qd_t *q, int i, int kind) { hobj_t *o = h_get(A(i), kind); (void)q; return o ? o->p : NULL; }

#ifdef QD_HAVE_ICU
/* ====================================================================================================== */
/* character properties */
static void f_u_charDirection(qd_t *q) { RET(u_charDirection((UChar32)A(0))); }
static void f_u_charMirror(qd_t *q) { RET(u_charMirror((UChar32)A(0))); }
static void f_u_charType(qd_t *q) { RET(u_charType((UChar32)A(0))); }
static int icu_type(uint32_t c) { return u_charType((UChar32)c); }
static int icu_dir(uint32_t c) { return u_charDirection((UChar32)c); }
static int icu_ccc(uint32_t c) { return u_getCombiningClass((UChar32)c); }
static void f_u_foldCase(qd_t *q) { RET(u_foldCase((UChar32)A(0), A(1))); }
static void f_u_getCombiningClass(qd_t *q) { RET(u_getCombiningClass((UChar32)A(0))); }
static void f_u_getIntPropertyValue(qd_t *q) { RET(u_getIntPropertyValue((UChar32)A(0), (UProperty)A(1))); }
static void f_u_hasBinaryProperty(qd_t *q) { RET(u_hasBinaryProperty((UChar32)A(0), (UProperty)A(1))); }
static void f_u_getPropertyValueEnum(qd_t *q) { RET(u_getPropertyValueEnum((UProperty)A(0), qd_str(q, A(1)))); }
static void f_u_isUWhiteSpace(qd_t *q) { RET(u_isUWhiteSpace((UChar32)A(0))); }
static void f_u_isprint(qd_t *q) { RET(u_isprint((UChar32)A(0))); }
static void f_u_ispunct(qd_t *q) { RET(u_ispunct((UChar32)A(0))); }
static void f_u_isspace(qd_t *q) { RET(u_isspace((UChar32)A(0))); }
static void f_u_isalpha(qd_t *q) { RET(u_isalpha((UChar32)A(0))); }
static void f_u_isalnum(qd_t *q) { RET(u_isalnum((UChar32)A(0))); }
static void f_u_isdigit(qd_t *q) { RET(u_isdigit((UChar32)A(0))); }
static void f_u_islower(qd_t *q) { RET(u_islower((UChar32)A(0))); }
static void f_u_isupper(qd_t *q) { RET(u_isupper((UChar32)A(0))); }
static void f_u_tolower(qd_t *q) { RET(u_tolower((UChar32)A(0))); }
static void f_u_toupper(qd_t *q) { RET(u_toupper((UChar32)A(0))); }
static void f_u_totitle(qd_t *q) { RET(u_totitle((UChar32)A(0))); }
static void f_u_charDigitValue(qd_t *q) { RET(u_charDigitValue((UChar32)A(0))); }
static void f_ublock_getCode(qd_t *q) { RET(ublock_getCode((UChar32)A(0))); }
static void f_uscript_getScript(qd_t *q)
{
    if (err_failed(q, A(1))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    RET(uscript_getScript((UChar32)A(0), &e));
    err_set(q, A(1), e);
}

/* strings */
static void f_u_strlen(qd_t *q) { RET(g_ulen(q, A(0), -1)); }
typedef int32_t (*casefn_t)(UChar *, int32_t, const UChar *, int32_t, const char *, UErrorCode *);
static void case_map(qd_t *q, casefn_t fn)       /* (dest, cap, src, len, locale, status) */
{
    if (err_failed(q, A(5))) { RET(0); return; }
    int32_t n = g_ulen(q, A(2), (int32_t)A(3)), cap = (int32_t)A(1);
    uint16_t *src = g_uget(q, A(2), n), *dst = malloc(((size_t)n * 3 + 16) * 2);
    UErrorCode e = U_ZERO_ERROR;
    int32_t r = fn(dst, n * 3 + 16, src, n, A(4) ? qd_str(q, A(4)) : "", &e);
    if (U_FAILURE(e) && e != U_BUFFER_OVERFLOW_ERROR) err_set(q, A(5), e);
    else g_uresult(q, A(0), cap, dst, r, A(5));
    free(src);
    free(dst);
    RET(r);
}
static void f_u_strToLower(qd_t *q) { case_map(q, u_strToLower); }
static void f_u_strToUpper(qd_t *q) { case_map(q, u_strToUpper); }
static void f_u_strFoldCase(qd_t *q)            /* (dest, cap, src, len, options, status) */
{
    if (err_failed(q, A(5))) { RET(0); return; }
    int32_t n = g_ulen(q, A(2), (int32_t)A(3)), cap = (int32_t)A(1);
    uint16_t *src = g_uget(q, A(2), n), *dst = malloc(((size_t)n * 3 + 16) * 2);
    UErrorCode e = U_ZERO_ERROR;
    int32_t r = u_strFoldCase(dst, n * 3 + 16, src, n, A(4), &e);
    if (U_FAILURE(e)) err_set(q, A(5), e);
    else g_uresult(q, A(0), cap, dst, r, A(5));
    free(src);
    free(dst);
    RET(r);
}
static void f_u_memcasecmp(qd_t *q)
{
    int32_t n = (int32_t)A(2);
    uint16_t *a = g_uget(q, A(0), n), *b = g_uget(q, A(1), n);
    RET(u_memcasecmp(a, b, n, A(3)));
    free(a);
    free(b);
}
static void f_u_strcasecmp(qd_t *q)
{
    int32_t na = g_ulen(q, A(0), -1), nb = g_ulen(q, A(1), -1);
    uint16_t *a = g_uget(q, A(0), na), *b = g_uget(q, A(1), nb);
    RET(u_strcasecmp(a, b, A(2)));
    free(a);
    free(b);
}
static void f_u_strFromUTF8(qd_t *q)            /* (dest, cap, *destLength, src, srcLength, status) */
{
    if (err_failed(q, A(5))) { RET(0); return; }
    const char *s = (const char *)qd_ptr(q, A(3));
    int32_t n = (int32_t)A(4) < 0 ? (int32_t)strlen(s) : (int32_t)A(4), cap = (int32_t)A(1);
    uint16_t *dst = malloc(((size_t)n + 1) * 2);
    UErrorCode e = U_ZERO_ERROR;
    int32_t r = 0;
    u_strFromUTF8(dst, n + 1, &r, s, n, &e);
    if (U_FAILURE(e) && e != U_BUFFER_OVERFLOW_ERROR) err_set(q, A(5), e);
    else g_uresult(q, A(0), cap, dst, r, A(5));
    if (A(2)) qd_w32(q, A(2), (uint32_t)r);
    free(dst);
    RET(A(0));
}
static void f_u_strToUTF8(qd_t *q)              /* (dest, cap, *destLength, src, srcLength, status) */
{
    if (err_failed(q, A(5))) { RET(0); return; }
    int32_t n = g_ulen(q, A(3), (int32_t)A(4)), cap = (int32_t)A(1);
    uint16_t *src = g_uget(q, A(3), n);
    char *dst = malloc((size_t)n * 3 + 1);
    UErrorCode e = U_ZERO_ERROR;
    int32_t r = 0;
    u_strToUTF8(dst, n * 3 + 1, &r, src, n, &e);
    if (A(0) && cap > 0) memcpy(qd_ptr(q, A(0)), dst, (size_t)(r < cap ? r : cap));
    if (r < cap && A(0)) qd_ptr(q, A(0))[r] = 0;
    if (r > cap) err_set(q, A(5), E_BUFFER_OVERFLOW);
    if (A(2)) qd_w32(q, A(2), (uint32_t)r);
    free(src);
    free(dst);
    RET(A(0));
}

/* normalization and IDNA */
static void f_unorm_normalize(qd_t *q)          /* (src, len, mode, options, dest, cap, status) */
{
    if (err_failed(q, A(6))) { RET(0); return; }
    int32_t n = g_ulen(q, A(0), (int32_t)A(1)), cap = (int32_t)A(5);
    uint16_t *src = g_uget(q, A(0), n), *dst = malloc(((size_t)n * 4 + 16) * 2);
    UErrorCode e = U_ZERO_ERROR;
    int32_t r = unorm_normalize(src, n, (UNormalizationMode)A(2), (int32_t)A(3), dst, n * 4 + 16, &e);
    if (U_FAILURE(e)) err_set(q, A(6), e);
    else g_uresult(q, A(4), cap, dst, r, A(6));
    free(src);
    free(dst);
    RET(r);
}
static void f_unorm_quickCheck(qd_t *q)
{
    if (err_failed(q, A(3))) { RET(0); return; }
    int32_t n = g_ulen(q, A(0), (int32_t)A(1));
    uint16_t *src = g_uget(q, A(0), n);
    UErrorCode e = U_ZERO_ERROR;
    RET(unorm_quickCheck(src, n, (UNormalizationMode)A(2), &e));
    err_set(q, A(3), e);
    free(src);
}
typedef int32_t (*idnafn_t)(const UChar *, int32_t, UChar *, int32_t, int32_t, UParseError *, UErrorCode *);
static void idna(qd_t *q, idnafn_t fn)          /* (src, len, dest, cap, options, parseError, status) */
{
    if (err_failed(q, A(6))) { RET(0); return; }
    int32_t n = g_ulen(q, A(0), (int32_t)A(1)), cap = (int32_t)A(3);
    uint16_t *src = g_uget(q, A(0), n), *dst = malloc(((size_t)n * 4 + 64) * 2);
    UErrorCode e = U_ZERO_ERROR;
    UParseError pe;
    int32_t r = fn(src, n, dst, n * 4 + 64, (int32_t)A(4), &pe, &e);
    if (U_FAILURE(e)) err_set(q, A(6), e);
    else g_uresult(q, A(2), cap, dst, r, A(6));
    free(src);
    free(dst);
    RET(r);
}
static void f_uidna_IDNToASCII(qd_t *q) { idna(q, uidna_IDNToASCII); }
static void f_uidna_IDNToUnicode(qd_t *q) { idna(q, uidna_IDNToUnicode); }

/* break iterators */
static void brk_text(qd_t *q, hobj_t *o, uint32_t text, int32_t len, UErrorCode *e)
{
    int32_t n = g_ulen(q, text, len);
    free(o->text);
    o->text = g_uget(q, text, n);
    ubrk_setText(o->p, o->text, n, e);
}
static void f_ubrk_open(qd_t *q)                /* (type, locale, text, len, status) */
{
    if (err_failed(q, A(4))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    UBreakIterator *b = ubrk_open((UBreakIteratorType)A(0), A(1) ? qd_str(q, A(1)) : "", NULL, 0, &e);
    uint32_t h = U_SUCCESS(e) ? h_new(H_BRK, b) : 0;
    if (h && A(2)) brk_text(q, h_get(h, H_BRK), A(2), (int32_t)A(3), &e);
    err_set(q, A(4), e);
    RET(h);
}
static void f_ubrk_openRules(qd_t *q)           /* (rules, rulesLength, text, textLength, parseErr, status) */
{
    if (err_failed(q, A(5))) { RET(0); return; }
    int32_t n = g_ulen(q, A(0), (int32_t)A(1));
    uint16_t *rules = g_uget(q, A(0), n);
    UErrorCode e = U_ZERO_ERROR;
    UParseError pe;
    UBreakIterator *b = ubrk_openRules(rules, n, NULL, 0, &pe, &e);
    free(rules);
    uint32_t h = U_SUCCESS(e) ? h_new(H_BRK, b) : 0;
    if (h && A(2)) brk_text(q, h_get(h, H_BRK), A(2), (int32_t)A(3), &e);
    err_set(q, A(5), e);
    RET(h);
}
static void f_ubrk_setText(qd_t *q)
{
    hobj_t *o = h_get(A(0), H_BRK);
    if (!o || err_failed(q, A(3))) return;
    UErrorCode e = U_ZERO_ERROR;
    brk_text(q, o, A(1), (int32_t)A(2), &e);
    err_set(q, A(3), e);
}
static void f_ubrk_close(qd_t *q) { hobj_t *o = h_get(A(0), H_BRK); if (o) { ubrk_close(o->p); h_free(A(0)); } }
#define BRK1(name) static void f_ubrk_##name(qd_t *q) { void *b = HP(q, 0, H_BRK); RET(b ? ubrk_##name(b) : -1); }
#define BRK2(name) static void f_ubrk_##name(qd_t *q) { void *b = HP(q, 0, H_BRK); RET(b ? ubrk_##name(b, (int32_t)A(1)) : -1); }
BRK1(first) BRK1(last) BRK1(next) BRK1(previous) BRK1(current) BRK2(following) BRK2(preceding)
static void f_ubrk_isBoundary(qd_t *q) { void *b = HP(q, 0, H_BRK); RET(b ? ubrk_isBoundary(b, (int32_t)A(1)) : 0); }
static void f_ubrk_getRuleStatus(qd_t *q) { void *b = HP(q, 0, H_BRK); RET(b ? ubrk_getRuleStatus(b) : 0); }

/* converters. The program's callbacks stay on its side: the ones of ICU itself (substitute, escape) map to
 * the host's, others become escapes (encoding) or substitutions (decoding) */
static uint32_t stub_from_escape, stub_from_subst, stub_to_subst, stub_from_skip, stub_to_skip, stub_from_stop, stub_to_stop;
static void icu_stubs(qd_t *q)
{
    if (stub_from_escape) return;
    stub_from_escape = qd_system_symbol(q, "_UCNV_FROM_U_CALLBACK_ESCAPE");
    stub_from_subst = qd_system_symbol(q, "_UCNV_FROM_U_CALLBACK_SUBSTITUTE");
    stub_to_subst = qd_system_symbol(q, "_UCNV_TO_U_CALLBACK_SUBSTITUTE");
    stub_from_skip = qd_system_symbol(q, "_UCNV_FROM_U_CALLBACK_SKIP");
    stub_to_skip = qd_system_symbol(q, "_UCNV_TO_U_CALLBACK_SKIP");
    stub_from_stop = qd_system_symbol(q, "_UCNV_FROM_U_CALLBACK_STOP");
    stub_to_stop = qd_system_symbol(q, "_UCNV_TO_U_CALLBACK_STOP");
}
static void f_ucnv_open(qd_t *q)
{
    if (err_failed(q, A(1))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    UConverter *c = ucnv_open(A(0) ? qd_str(q, A(0)) : NULL, &e);
    err_set(q, A(1), e);
    RET(U_SUCCESS(e) ? h_new(H_CNV, c) : 0);
}
static void f_ucnv_close(qd_t *q) { hobj_t *o = h_get(A(0), H_CNV); if (o) { ucnv_close(o->p); h_free(A(0)); } }
static void f_ucnv_getName(qd_t *q)
{
    void *c = HP(q, 0, H_CNV);
    if (!c || err_failed(q, A(1))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    const char *n = ucnv_getName(c, &e);
    err_set(q, A(1), e);
    RET(g_cstr(q, n));
}
static void f_ucnv_countAvailable(qd_t *q) { RET(ucnv_countAvailable()); }
static void f_ucnv_getAvailableName(qd_t *q) { RET(g_cstr(q, ucnv_getAvailableName((int32_t)A(0)))); }
static void f_ucnv_countAliases(qd_t *q)
{
    if (err_failed(q, A(1))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    RET(ucnv_countAliases(qd_str(q, A(0)), &e));
    err_set(q, A(1), e);
}
static void f_ucnv_getAlias(qd_t *q)
{
    if (err_failed(q, A(2))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    const char *n = ucnv_getAlias(qd_str(q, A(0)), (uint16_t)A(1), &e);
    err_set(q, A(2), e);
    RET(g_cstr(q, n));
}
static void f_ucnv_getStandardName(qd_t *q)
{
    if (err_failed(q, A(2))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    const char *n = ucnv_getStandardName(qd_str(q, A(0)), qd_str(q, A(1)), &e);
    err_set(q, A(2), e);
    RET(g_cstr(q, n));
}
static void f_ucnv_setFallback(qd_t *q) { void *c = HP(q, 0, H_CNV); if (c) ucnv_setFallback(c, (UBool)(A(1) & 0xFF)); }
static void f_ucnv_setSubstChars(qd_t *q)
{
    void *c = HP(q, 0, H_CNV);
    if (!c || err_failed(q, A(3))) return;
    UErrorCode e = U_ZERO_ERROR;
    ucnv_setSubstChars(c, (const char *)qd_ptr(q, A(1)), (int8_t)A(2), &e);
    err_set(q, A(3), e);
}
/* setToUCallBack/setFromUCallBack(conv, action, context, *oldAction, *oldContext, status) */
static void f_ucnv_setToUCallBack(qd_t *q)
{
    void *c = HP(q, 0, H_CNV);
    if (!c || err_failed(q, A(5))) return;
    icu_stubs(q);
    UErrorCode e = U_ZERO_ERROR;
    UConverterToUCallback cb = A(1) == stub_to_skip ? UCNV_TO_U_CALLBACK_SKIP : A(1) == stub_to_stop ? UCNV_TO_U_CALLBACK_STOP
                                                                                                    : UCNV_TO_U_CALLBACK_SUBSTITUTE;
    ucnv_setToUCallBack(c, cb, NULL, NULL, NULL, &e);
    if (A(3)) qd_w32(q, A(3), stub_to_subst);
    if (A(4)) qd_w32(q, A(4), 0);
    err_set(q, A(5), e);
}
static void f_ucnv_setFromUCallBack(qd_t *q)
{
    void *c = HP(q, 0, H_CNV);
    if (!c || err_failed(q, A(5))) return;
    icu_stubs(q);
    UErrorCode e = U_ZERO_ERROR;
    UConverterFromUCallback cb = UCNV_FROM_U_CALLBACK_ESCAPE;
    const void *ctx = UCNV_ESCAPE_XML_DEC;
    if (A(1) == stub_from_subst) { cb = UCNV_FROM_U_CALLBACK_SUBSTITUTE; ctx = NULL; }
    else if (A(1) == stub_from_skip) { cb = UCNV_FROM_U_CALLBACK_SKIP; ctx = NULL; }
    else if (A(1) == stub_from_stop) { cb = UCNV_FROM_U_CALLBACK_STOP; ctx = NULL; }
    else if (A(1) == stub_from_escape && A(2)) {
        static char escbuf[8];
        snprintf(escbuf, sizeof escbuf, "%s", qd_str(q, A(2)));
        ctx = escbuf;
    }
    ucnv_setFromUCallBack(c, cb, ctx, NULL, NULL, &e);
    if (A(3)) qd_w32(q, A(3), stub_from_subst);
    if (A(4)) qd_w32(q, A(4), 0);
    err_set(q, A(5), e);
}
/* toUnicode(conv, **target, targetLimit, **source, sourceLimit, offsets, flush, status) */
static void f_ucnv_toUnicode(qd_t *q)
{
    void *c = HP(q, 0, H_CNV);
    if (!c || err_failed(q, A(7))) return;
    uint32_t t = qd_r32(q, A(1)), s = qd_r32(q, A(3));
    int32_t tn = (int32_t)(A(2) - t) / 2, sn = (int32_t)(A(4) - s);
    if (tn < 0) tn = 0;
    if (sn < 0) sn = 0;
    uint16_t *tb = malloc(((size_t)tn + 1) * 2), *tp = tb;
    const char *sb = (const char *)qd_ptr(q, s), *sp = sb;
    UErrorCode e = U_ZERO_ERROR;
    ucnv_toUnicode(c, &tp, tb + tn, &sp, sb + sn, NULL, (UBool)(A(6) & 0xFF), &e);
    g_uput(q, t, tb, (int32_t)(tp - tb));
    qd_w32(q, A(1), t + 2u * (uint32_t)(tp - tb));
    qd_w32(q, A(3), s + (uint32_t)(sp - sb));
    free(tb);
    err_set(q, A(7), e);
}
/* fromUnicode(conv, **target, targetLimit, **source, sourceLimit, offsets, flush, status) */
static void f_ucnv_fromUnicode(qd_t *q)
{
    void *c = HP(q, 0, H_CNV);
    if (!c || err_failed(q, A(7))) return;
    uint32_t t = qd_r32(q, A(1)), s = qd_r32(q, A(3));
    int32_t tn = (int32_t)(A(2) - t), sn = (int32_t)(A(4) - s) / 2;
    if (tn < 0) tn = 0;
    if (sn < 0) sn = 0;
    uint16_t *sb = g_uget(q, s, sn);
    const UChar *sp = sb;
    char *tb = malloc((size_t)tn + 1), *tp = tb;
    UErrorCode e = U_ZERO_ERROR;
    ucnv_fromUnicode(c, &tp, tb + tn, &sp, sb + sn, NULL, (UBool)(A(6) & 0xFF), &e);
    memcpy(qd_ptr(q, t), tb, (size_t)(tp - tb));
    qd_w32(q, A(1), t + (uint32_t)(tp - tb));
    qd_w32(q, A(3), s + 2u * (uint32_t)(sp - sb));
    free(tb);
    free(sb);
    err_set(q, A(7), e);
}
static void f_ucnv_cbFromUWriteBytes(qd_t *q) { (void)q; }
static void f_ucnv_cbFromUWriteUChars(qd_t *q) { (void)q; }
static void f_ucnv_reset(qd_t *q) { void *c = HP(q, 0, H_CNV); if (c) ucnv_reset(c); }

/* collators and searches */
static void f_ucol_open(qd_t *q)
{
    if (err_failed(q, A(1))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    UCollator *c = ucol_open(A(0) ? qd_str(q, A(0)) : "", &e);
    err_set(q, A(1), e > 0 ? e : U_ZERO_ERROR);
    RET(U_SUCCESS(e) ? h_new(H_COL, c) : 0);
}
static void f_ucol_close(qd_t *q) { hobj_t *o = h_get(A(0), H_COL); if (o) { if (o->owned) ucol_close(o->p); h_free(A(0)); } }
static void f_ucol_strcoll(qd_t *q)              /* (coll, s, slen, t, tlen) */
{
    void *c = HP(q, 0, H_COL);
    int32_t na = g_ulen(q, A(1), (int32_t)A(2)), nb = g_ulen(q, A(3), (int32_t)A(4));
    uint16_t *a = g_uget(q, A(1), na), *b = g_uget(q, A(3), nb);
    RET(c ? ucol_strcoll(c, a, na, b, nb) : u_strCompare(a, na, b, nb, 0) < 0 ? -1 : u_strCompare(a, na, b, nb, 0) > 0);
    free(a);
    free(b);
}
static void f_ucol_setAttribute(qd_t *q)
{
    void *c = HP(q, 0, H_COL);
    if (!c || err_failed(q, A(3))) return;
    UErrorCode e = U_ZERO_ERROR;
    ucol_setAttribute(c, (UColAttribute)A(1), (UColAttributeValue)A(2), &e);
    err_set(q, A(3), e);
}
static void f_ucol_getAttribute(qd_t *q)
{
    void *c = HP(q, 0, H_COL);
    if (!c || err_failed(q, A(2))) { RET(-1); return; }
    UErrorCode e = U_ZERO_ERROR;
    RET(ucol_getAttribute(c, (UColAttribute)A(1), &e));
    err_set(q, A(2), e);
}
static void f_ucol_setStrength(qd_t *q) { void *c = HP(q, 0, H_COL); if (c) ucol_setStrength(c, (UCollationStrength)A(1)); }
static void f_ucol_getStrength(qd_t *q) { void *c = HP(q, 0, H_COL); RET(c ? ucol_getStrength(c) : 2); }
static void f_ucol_getLocaleByType(qd_t *q)
{
    void *c = HP(q, 0, H_COL);
    if (!c || err_failed(q, A(2))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    const char *l = ucol_getLocaleByType(c, (ULocDataLocaleType)A(1), &e);
    err_set(q, A(2), e);
    RET(g_cstr(q, l));
}
static void srch_new(qd_t *q, uint32_t pat, int32_t plen, uint32_t text, int32_t tlen, UCollator *coll, const char *loc,
                     uint32_t brk, uint32_t status)
{
    if (err_failed(q, status)) { RET(0); return; }
    int32_t np = g_ulen(q, pat, plen), nt = g_ulen(q, text, tlen);
    uint16_t *p = g_uget(q, pat, np), *t = g_uget(q, text, nt);
    hobj_t *bo = h_get(brk, H_BRK);
    UErrorCode e = U_ZERO_ERROR;
    UStringSearch *s = coll ? usearch_openFromCollator(p, np, t, nt, coll, bo ? bo->p : NULL, &e)
                            : usearch_open(p, np, t, nt, loc, bo ? bo->p : NULL, &e);
    uint32_t h = U_SUCCESS(e) ? h_new(H_SRCH, s) : 0;
    if (h) { hobj_t *o = h_get(h, H_SRCH); o->text = t; o->text2 = p; }
    else { free(p); free(t); }
    err_set(q, status, e);
    RET(h);
}
static void f_usearch_open(qd_t *q) { srch_new(q, A(0), (int32_t)A(1), A(2), (int32_t)A(3), NULL, A(4) ? qd_str(q, A(4)) : "", A(5), A(6)); }
static void f_usearch_openFromCollator(qd_t *q)
{
    srch_new(q, A(0), (int32_t)A(1), A(2), (int32_t)A(3), HP(q, 4, H_COL), NULL, A(5), A(6));
}
static void f_usearch_close(qd_t *q) { hobj_t *o = h_get(A(0), H_SRCH); if (o) { usearch_close(o->p); h_free(A(0)); } }
static void f_usearch_setText(qd_t *q)
{
    hobj_t *o = h_get(A(0), H_SRCH);
    if (!o || err_failed(q, A(3))) return;
    int32_t n = g_ulen(q, A(1), (int32_t)A(2));
    uint16_t *t = g_uget(q, A(1), n);
    UErrorCode e = U_ZERO_ERROR;
    usearch_setText(o->p, t, n, &e);
    free(o->text);
    o->text = t;
    err_set(q, A(3), e);
}
static void f_usearch_setPattern(qd_t *q)
{
    hobj_t *o = h_get(A(0), H_SRCH);
    if (!o || err_failed(q, A(3))) return;
    int32_t n = g_ulen(q, A(1), (int32_t)A(2));
    uint16_t *t = g_uget(q, A(1), n);
    UErrorCode e = U_ZERO_ERROR;
    usearch_setPattern(o->p, t, n, &e);
    free(o->text2);
    o->text2 = t;
    err_set(q, A(3), e);
}
static void f_usearch_setOffset(qd_t *q)
{
    void *s = HP(q, 0, H_SRCH);
    if (!s || err_failed(q, A(2))) return;
    UErrorCode e = U_ZERO_ERROR;
    usearch_setOffset(s, (int32_t)A(1), &e);
    err_set(q, A(2), e);
}
#define SRCH(name) static void f_usearch_##name(qd_t *q) \
    { void *s = HP(q, 0, H_SRCH); if (!s || err_failed(q, A(1))) { RET(-1); return; } \
      UErrorCode e = U_ZERO_ERROR; RET(usearch_##name(s, &e)); err_set(q, A(1), e); }
SRCH(first) SRCH(last) SRCH(next) SRCH(previous)
static void f_usearch_getMatchedLength(qd_t *q) { void *s = HP(q, 0, H_SRCH); RET(s ? usearch_getMatchedLength(s) : 0); }
static void f_usearch_getMatchedStart(qd_t *q) { void *s = HP(q, 0, H_SRCH); RET(s ? usearch_getMatchedStart(s) : -1); }
static void f_usearch_reset(qd_t *q) { void *s = HP(q, 0, H_SRCH); if (s) usearch_reset(s); }
static void f_usearch_getCollator(qd_t *q) { void *s = HP(q, 0, H_SRCH); RET(s ? h_find(H_COL, usearch_getCollator(s)) : 0); }
static void f_usearch_setAttribute(qd_t *q)
{
    void *s = HP(q, 0, H_SRCH);
    if (!s || err_failed(q, A(3))) return;
    UErrorCode e = U_ZERO_ERROR;
    usearch_setAttribute(s, (USearchAttribute)A(1), (USearchAttributeValue)A(2), &e);
    err_set(q, A(3), e);
}

/* regular expressions */
static void f_uregex_open(qd_t *q)               /* (pattern, len, flags, parseErr, status) */
{
    if (err_failed(q, A(4))) { RET(0); return; }
    int32_t n = g_ulen(q, A(0), (int32_t)A(1));
    uint16_t *p = g_uget(q, A(0), n);
    UErrorCode e = U_ZERO_ERROR;
    UParseError pe;
    URegularExpression *r = uregex_open(p, n, A(2), &pe, &e);
    free(p);
    err_set(q, A(4), e);
    RET(U_SUCCESS(e) ? h_new(H_REX, r) : 0);
}
static void f_uregex_clone(qd_t *q)
{
    void *r = HP(q, 0, H_REX);
    if (!r || err_failed(q, A(1))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    URegularExpression *c = uregex_clone(r, &e);
    err_set(q, A(1), e);
    RET(U_SUCCESS(e) ? h_new(H_REX, c) : 0);
}
static void f_uregex_close(qd_t *q) { hobj_t *o = h_get(A(0), H_REX); if (o) { uregex_close(o->p); h_free(A(0)); } }
static void f_uregex_setText(qd_t *q)
{
    hobj_t *o = h_get(A(0), H_REX);
    if (!o || err_failed(q, A(3))) return;
    int32_t n = g_ulen(q, A(1), (int32_t)A(2));
    uint16_t *t = g_uget(q, A(1), n);
    UErrorCode e = U_ZERO_ERROR;
    uregex_setText(o->p, t, n, &e);
    free(o->text);
    o->text = t;
    err_set(q, A(3), e);
}
#define REX1(name, bad) static void f_uregex_##name(qd_t *q) \
    { void *r = HP(q, 0, H_REX); if (!r || err_failed(q, A(1))) { RET(bad); return; } \
      UErrorCode e = U_ZERO_ERROR; RET(uregex_##name(r, &e)); err_set(q, A(1), e); }
#define REX2(name, bad) static void f_uregex_##name(qd_t *q) \
    { void *r = HP(q, 0, H_REX); if (!r || err_failed(q, A(2))) { RET(bad); return; } \
      UErrorCode e = U_ZERO_ERROR; RET(uregex_##name(r, (int32_t)A(1), &e)); err_set(q, A(2), e); }
REX1(findNext, 0) REX1(groupCount, 0) REX2(start, -1) REX2(end, -1) REX2(matches, 0) REX2(find, 0) REX2(lookingAt, 0)
static void f_uregex_reset(qd_t *q)
{
    void *r = HP(q, 0, H_REX);
    if (!r || err_failed(q, A(2))) return;
    UErrorCode e = U_ZERO_ERROR;
    uregex_reset(r, (int32_t)A(1), &e);
    err_set(q, A(2), e);
}

/* sets */
static void f_uset_openPattern(qd_t *q)
{
    if (err_failed(q, A(2))) { RET(0); return; }
    int32_t n = g_ulen(q, A(0), (int32_t)A(1));
    uint16_t *p = g_uget(q, A(0), n);
    UErrorCode e = U_ZERO_ERROR;
    USet *s = uset_openPattern(p, n, &e);
    free(p);
    err_set(q, A(2), e);
    RET(U_SUCCESS(e) ? h_new(H_SET, s) : 0);
}
static void f_uset_close(qd_t *q) { hobj_t *o = h_get(A(0), H_SET); if (o) { uset_close(o->p); h_free(A(0)); } }
static void f_uset_contains(qd_t *q) { void *s = HP(q, 0, H_SET); RET(s ? uset_contains(s, (UChar32)A(1)) : 0); }

/* charset detection */
static void f_ucsdet_open(qd_t *q)
{
    if (err_failed(q, A(0))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    UCharsetDetector *d = ucsdet_open(&e);
    err_set(q, A(0), e);
    RET(U_SUCCESS(e) ? h_new(H_CSD, d) : 0);
}
static void f_ucsdet_close(qd_t *q) { hobj_t *o = h_get(A(0), H_CSD); if (o) { ucsdet_close(o->p); h_free(A(0)); } }
static void f_ucsdet_setText(qd_t *q)
{
    hobj_t *o = h_get(A(0), H_CSD);
    if (!o || err_failed(q, A(3))) return;
    int32_t n = (int32_t)A(2) < 0 ? (int32_t)strlen(qd_str(q, A(1))) : (int32_t)A(2);
    free(o->bytes);
    o->bytes = malloc((size_t)n + 1);
    memcpy(o->bytes, qd_ptr(q, A(1)), (size_t)n);
    UErrorCode e = U_ZERO_ERROR;
    ucsdet_setText(o->p, o->bytes, n, &e);
    err_set(q, A(3), e);
}
static void f_ucsdet_enableInputFilter(qd_t *q) { void *d = HP(q, 0, H_CSD); RET(d ? ucsdet_enableInputFilter(d, (UBool)(A(1) & 0xFF)) : 0); }
static void f_ucsdet_detectAll(qd_t *q)          /* (det, *count, status): an array of match handles */
{
    hobj_t *o = h_get(A(0), H_CSD);
    if (!o || err_failed(q, A(2))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    int32_t n = 0;
    const UCharsetMatch **m = ucsdet_detectAll(o->p, &n, &e);
    err_set(q, A(2), e);
    if (A(1)) qd_w32(q, A(1), (uint32_t)n);
    if (!m || n <= 0) { RET(0); return; }
    if (!o->matches) o->matches = qd_data_alloc(q, 4 * 64, 4);
    for (int32_t i = 0; i < n && i < 64; i++) qd_w32(q, o->matches + 4u * (uint32_t)i, h_find(H_CSM, (void *)m[i]));
    if (n > 64 && A(1)) qd_w32(q, A(1), 64);
    RET(o->matches);
}
static void f_ucsdet_detect(qd_t *q)
{
    hobj_t *o = h_get(A(0), H_CSD);
    if (!o || err_failed(q, A(1))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    const UCharsetMatch *m = ucsdet_detect(o->p, &e);
    err_set(q, A(1), e);
    RET(m ? h_find(H_CSM, (void *)m) : 0);
}
static void f_ucsdet_getName(qd_t *q)
{
    void *m = HP(q, 0, H_CSM);
    if (!m || err_failed(q, A(1))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    const char *n = ucsdet_getName(m, &e);
    err_set(q, A(1), e);
    RET(g_cstr(q, n));
}
static void f_ucsdet_getConfidence(qd_t *q)
{
    void *m = HP(q, 0, H_CSM);
    if (!m || err_failed(q, A(1))) { RET(0); return; }
    UErrorCode e = U_ZERO_ERROR;
    RET(ucsdet_getConfidence(m, &e));
    err_set(q, A(1), e);
}

#else /* ====================================================================================================== */
/* the fallback from the C library */
static uint32_t wc(qd_t *q, int i) { return A(i); }
static void f_u_charDirection(qd_t *q) { uint32_t c = wc(q, 0); RET(c >= 0x590 && c < 0x900 ? 1 : c >= '0' && c <= '9' ? 2 : c == ' ' ? 9 : c < 0x80 && !iswalnum(c) ? 10 : 0); }
static void f_u_charMirror(qd_t *q)
{
    uint32_t c = wc(q, 0);
    RET(c == '(' ? ')' : c == ')' ? '(' : c == '[' ? ']' : c == ']' ? '[' : c == '{' ? '}' : c == '}' ? '{' : c == '<' ? '>' : c == '>' ? '<' : c);
}
static void f_u_charType(qd_t *q)
{
    uint32_t c = wc(q, 0);
    RET(iswupper(c) ? 1 : iswlower(c) ? 2 : iswdigit(c) ? 9 : iswspace(c) ? 12 : iswpunct(c) ? 23 : iswcntrl(c) ? 15 : iswalpha(c) ? 5 : 0);
}
static int icu_type(uint32_t c) { return iswupper(c) ? 1 : iswlower(c) ? 2 : iswdigit(c) ? 9 : iswspace(c) ? 12 : iswpunct(c) ? 23 : iswcntrl(c) ? 15 : iswalpha(c) ? 5 : 0; }
static int icu_dir(uint32_t c) { return c >= 0x590 && c < 0x900 ? 1 : c >= '0' && c <= '9' ? 2 : c == ' ' ? 9 : c < 0x80 && !iswalnum(c) ? 10 : 0; }
static int icu_ccc(uint32_t c) { return c >= 0x300 && c < 0x370 ? 230 : 0; }
static void f_u_foldCase(qd_t *q) { RET(towlower(wc(q, 0))); }
static void f_u_getCombiningClass(qd_t *q) { uint32_t c = wc(q, 0); RET(c >= 0x300 && c < 0x370 ? 230 : 0); }
static void f_u_getIntPropertyValue(qd_t *q) { RET(0); }
static void f_u_hasBinaryProperty(qd_t *q) { RET(0); }
static void f_u_getPropertyValueEnum(qd_t *q) { RET(-1); }
static void f_u_isUWhiteSpace(qd_t *q) { RET(iswspace(wc(q, 0)) != 0); }
static void f_u_isprint(qd_t *q) { RET(iswprint(wc(q, 0)) != 0); }
static void f_u_ispunct(qd_t *q) { RET(iswpunct(wc(q, 0)) != 0); }
static void f_u_isspace(qd_t *q) { RET(iswspace(wc(q, 0)) != 0); }
static void f_u_isalpha(qd_t *q) { RET(iswalpha(wc(q, 0)) != 0); }
static void f_u_isalnum(qd_t *q) { RET(iswalnum(wc(q, 0)) != 0); }
static void f_u_isdigit(qd_t *q) { RET(iswdigit(wc(q, 0)) != 0); }
static void f_u_islower(qd_t *q) { RET(iswlower(wc(q, 0)) != 0); }
static void f_u_isupper(qd_t *q) { RET(iswupper(wc(q, 0)) != 0); }
static void f_u_tolower(qd_t *q) { RET(towlower(wc(q, 0))); }
static void f_u_toupper(qd_t *q) { RET(towupper(wc(q, 0))); }
static void f_u_totitle(qd_t *q) { RET(towupper(wc(q, 0))); }
static void f_u_charDigitValue(qd_t *q) { uint32_t c = wc(q, 0); RET(c >= '0' && c <= '9' ? c - '0' : (uint32_t)-1); }
static void f_ublock_getCode(qd_t *q) { uint32_t c = wc(q, 0); RET(c < 0x80 ? 1 : c < 0x100 ? 2 : 0); }
static void f_uscript_getScript(qd_t *q) { uint32_t c = wc(q, 0); RET(c < 0x250 && iswalpha(c) ? 25 : 0); }
static void f_u_strlen(qd_t *q) { RET(g_ulen(q, A(0), -1)); }
static void map_case(qd_t *q, wint_t (*fn)(wint_t), int lo)
{
    if (err_failed(q, A(5))) { RET(0); return; }
    int32_t n = g_ulen(q, A(2), (int32_t)A(3));
    uint16_t *b = g_uget(q, A(2), n);
    for (int32_t i = 0; i < n; i++) b[i] = (uint16_t)fn(b[i]);
    g_uresult(q, A(0), (int32_t)A(1), b, n, A(5));
    free(b);
    (void)lo;
    RET(n);
}
static void f_u_strToLower(qd_t *q) { map_case(q, towlower, 1); }
static void f_u_strToUpper(qd_t *q) { map_case(q, towupper, 0); }
static void f_u_strFoldCase(qd_t *q) { map_case(q, towlower, 1); }
static void f_u_memcasecmp(qd_t *q)
{
    for (uint32_t i = 0; i < A(2); i++) {
        int a = (int)towlower(qd_r16(q, A(0) + 2 * i)), b = (int)towlower(qd_r16(q, A(1) + 2 * i));
        if (a != b) { RET(a - b); return; }
    }
    RET(0);
}
static void f_u_strcasecmp(qd_t *q)
{
    for (uint32_t i = 0;; i++) {
        int a = (int)towlower(qd_r16(q, A(0) + 2 * i)), b = (int)towlower(qd_r16(q, A(1) + 2 * i));
        if (a != b || !a) { RET(a - b); return; }
    }
}
static int32_t utf8_to_16(const uint8_t *s, int32_t n, uint16_t *d)
{
    int32_t k = 0;
    for (int32_t i = 0; i < n;) {
        uint32_t c = s[i++];
        if (c >= 0xF0 && i + 2 < n + 0) { c = (c & 7) << 18 | (s[i] & 0x3Fu) << 12 | (s[i + 1] & 0x3Fu) << 6 | (s[i + 2] & 0x3Fu); i += 3; }
        else if (c >= 0xE0 && i + 1 < n) { c = (c & 15) << 12 | (s[i] & 0x3Fu) << 6 | (s[i + 1] & 0x3Fu); i += 2; }
        else if (c >= 0xC0 && i < n) { c = (c & 31) << 6 | (s[i] & 0x3Fu); i++; }
        if (c >= 0x10000) { c -= 0x10000; d[k++] = (uint16_t)(0xD800 | c >> 10); d[k++] = (uint16_t)(0xDC00 | (c & 0x3FF)); }
        else d[k++] = (uint16_t)c;
    }
    return k;
}
static void f_u_strFromUTF8(qd_t *q)
{
    if (err_failed(q, A(5))) { RET(0); return; }
    const uint8_t *s = qd_ptr(q, A(3));
    int32_t n = (int32_t)A(4) < 0 ? (int32_t)strlen((const char *)s) : (int32_t)A(4);
    uint16_t *d = malloc(((size_t)n + 1) * 4);
    int32_t r = utf8_to_16(s, n, d);
    g_uresult(q, A(0), (int32_t)A(1), d, r, A(5));
    if (A(2)) qd_w32(q, A(2), (uint32_t)r);
    free(d);
    RET(A(0));
}
static void f_u_strToUTF8(qd_t *q) { err_set(q, A(5), E_UNSUPPORTED); RET(0); }
static void f_unorm_normalize(qd_t *q)
{
    if (err_failed(q, A(6))) { RET(0); return; }
    int32_t n = g_ulen(q, A(0), (int32_t)A(1));
    uint16_t *b = g_uget(q, A(0), n);
    g_uresult(q, A(4), (int32_t)A(5), b, n, A(6));
    free(b);
    RET(n);
}
static void f_unorm_quickCheck(qd_t *q) { RET(1); }
static void f_uidna_IDNToASCII(qd_t *q)
{
    if (err_failed(q, A(6))) { RET(0); return; }
    int32_t n = g_ulen(q, A(0), (int32_t)A(1));
    uint16_t *b = g_uget(q, A(0), n);
    g_uresult(q, A(2), (int32_t)A(3), b, n, A(6));
    free(b);
    RET(n);
}
static void f_uidna_IDNToUnicode(qd_t *q) { f_uidna_IDNToASCII(q); }
/* break iterators: code points (characters, lines at spaces, words at letters and digits) */
typedef struct { int type; int32_t n, pos; } fbrk_t;
static int fb_boundary(hobj_t *o, int32_t i)
{
    fbrk_t *b = o->p;
    if (i <= 0 || i >= b->n) return 1;
    uint16_t c = o->text[i], p = o->text[i - 1];
    if (c >= 0xDC00 && c < 0xE000 && p >= 0xD800 && p < 0xDC00) return 0;
    if (b->type == 0) return 1;
    if (b->type == 2) return p == ' ' || p == '\n' || p == '\t' || p == '-';
    if (b->type == 1) return iswalnum(c) != iswalnum(p) || !iswalnum(c);
    return p == '.' || p == '!' || p == '?' || p == '\n';
}
static void f_ubrk_open(qd_t *q)
{
    if (err_failed(q, A(4))) { RET(0); return; }
    fbrk_t *b = calloc(1, sizeof *b);
    b->type = (int)A(0);
    uint32_t h = h_new(H_BRK, b);
    hobj_t *o = h_get(h, H_BRK);
    b->n = g_ulen(q, A(2), (int32_t)A(3));
    o->text = g_uget(q, A(2), b->n);
    RET(h);
}
static void f_ubrk_openRules(qd_t *q) { err_set(q, A(5), E_UNSUPPORTED); RET(0); }
static void f_ubrk_setText(qd_t *q)
{
    hobj_t *o = h_get(A(0), H_BRK);
    if (!o) return;
    fbrk_t *b = o->p;
    free(o->text);
    b->n = g_ulen(q, A(1), (int32_t)A(2));
    o->text = g_uget(q, A(1), b->n);
    b->pos = 0;
}
static void f_ubrk_close(qd_t *q) { hobj_t *o = h_get(A(0), H_BRK); if (o) { free(o->p); h_free(A(0)); } }
static void f_ubrk_first(qd_t *q) { hobj_t *o = h_get(A(0), H_BRK); if (o) ((fbrk_t *)o->p)->pos = 0; RET(0); }
static void f_ubrk_last(qd_t *q) { hobj_t *o = h_get(A(0), H_BRK); fbrk_t *b = o ? o->p : NULL; if (b) b->pos = b->n; RET(b ? b->n : 0); }
static void f_ubrk_current(qd_t *q) { hobj_t *o = h_get(A(0), H_BRK); RET(o ? ((fbrk_t *)o->p)->pos : 0); }
static void fb_move(qd_t *q, int32_t from, int dir)
{
    hobj_t *o = h_get(A(0), H_BRK);
    if (!o) { RET(-1); return; }
    fbrk_t *b = o->p;
    int32_t i = from + dir;
    while (i > 0 && i < b->n && !fb_boundary(o, i)) i += dir;
    if (i < 0 || i > b->n || (dir < 0 && from <= 0) || (dir > 0 && from >= b->n)) { RET(-1); return; }
    b->pos = i;
    RET(i);
}
static void f_ubrk_next(qd_t *q) { hobj_t *o = h_get(A(0), H_BRK); fb_move(q, o ? ((fbrk_t *)o->p)->pos : 0, 1); }
static void f_ubrk_previous(qd_t *q) { hobj_t *o = h_get(A(0), H_BRK); fb_move(q, o ? ((fbrk_t *)o->p)->pos : 0, -1); }
static void f_ubrk_following(qd_t *q) { fb_move(q, (int32_t)A(1), 1); }
static void f_ubrk_preceding(qd_t *q) { fb_move(q, (int32_t)A(1), -1); }
static void f_ubrk_isBoundary(qd_t *q) { hobj_t *o = h_get(A(0), H_BRK); RET(o ? fb_boundary(o, (int32_t)A(1)) : 1); }
static void f_ubrk_getRuleStatus(qd_t *q) { RET(0); }
/* converters: UTF-8, Latin-1 and UTF-16 */
typedef struct { int kind; char name[32]; } fcnv_t;
static void f_ucnv_open(qd_t *q)
{
    const char *n = A(0) ? qd_str(q, A(0)) : "UTF-8";
    int k = !strcasecmp(n, "UTF-8") || !strcasecmp(n, "utf8") ? 1 : !strncasecmp(n, "UTF-16", 6) ? 2 :
            !strcasecmp(n, "ISO-8859-1") || !strcasecmp(n, "latin1") || !strcasecmp(n, "windows-1252") || !strcasecmp(n, "US-ASCII") ? 3 : 0;
    if (!k) { err_set(q, A(1), 2); RET(0); return; }
    fcnv_t *c = calloc(1, sizeof *c);
    c->kind = k;
    snprintf(c->name, sizeof c->name, "%s", k == 1 ? "UTF-8" : k == 2 ? "UTF-16BE" : "ISO-8859-1");
    RET(h_new(H_CNV, c));
}
static void f_ucnv_close(qd_t *q) { hobj_t *o = h_get(A(0), H_CNV); if (o) { free(o->p); h_free(A(0)); } }
static void f_ucnv_getName(qd_t *q) { fcnv_t *c = HP(q, 0, H_CNV); RET(c ? g_cstr(q, c->name) : 0); }
static void f_ucnv_countAvailable(qd_t *q) { RET(3); }
static void f_ucnv_getAvailableName(qd_t *q) { static const char *n[] = { "UTF-8", "UTF-16BE", "ISO-8859-1" }; RET(A(0) < 3 ? g_cstr(q, n[A(0)]) : 0); }
static void f_ucnv_countAliases(qd_t *q) { RET(1); }
static void f_ucnv_getAlias(qd_t *q) { RET(A(1) == 0 ? A(0) : 0); }
static void f_ucnv_getStandardName(qd_t *q) { RET(A(0)); }
static void f_ucnv_setFallback(qd_t *q) { (void)q; }
static void f_ucnv_setSubstChars(qd_t *q) { (void)q; }
static void f_ucnv_setToUCallBack(qd_t *q) { if (A(3)) qd_w32(q, A(3), 0); if (A(4)) qd_w32(q, A(4), 0); }
static void f_ucnv_setFromUCallBack(qd_t *q) { if (A(3)) qd_w32(q, A(3), 0); if (A(4)) qd_w32(q, A(4), 0); }
static void f_ucnv_toUnicode(qd_t *q)
{
    fcnv_t *c = HP(q, 0, H_CNV);
    if (!c || err_failed(q, A(7))) return;
    uint32_t t = qd_r32(q, A(1)), s = qd_r32(q, A(3)), tl = A(2), sl = A(4);
    while (s < sl && t + 2 <= tl) {
        uint32_t ch = qd_ptr(q, s)[0];
        uint32_t used = 1;
        if (c->kind == 2) { if (s + 1 >= sl) break; ch = qd_r16(q, s); used = 2; }
        else if (c->kind == 1 && ch >= 0xC0) {
            uint32_t need = ch >= 0xF0 ? 3 : ch >= 0xE0 ? 2 : 1;
            if (s + need >= sl && !(A(6) & 0xFF)) break;
            uint16_t d[2];
            int32_t k = utf8_to_16(qd_ptr(q, s), (int32_t)(need + 1), d);
            if (k == 2 && t + 4 > tl) break;
            qd_w16(q, t, d[0]); t += 2;
            if (k == 2) { qd_w16(q, t, d[1]); t += 2; }
            s += need + 1;
            continue;
        }
        qd_w16(q, t, (uint16_t)ch);
        t += 2;
        s += used;
    }
    if (s < sl) err_set(q, A(7), E_BUFFER_OVERFLOW);
    qd_w32(q, A(1), t);
    qd_w32(q, A(3), s);
}
static void f_ucnv_fromUnicode(qd_t *q)
{
    fcnv_t *c = HP(q, 0, H_CNV);
    if (!c || err_failed(q, A(7))) return;
    uint32_t t = qd_r32(q, A(1)), s = qd_r32(q, A(3)), tl = A(2), sl = A(4);
    while (s + 1 < sl) {
        uint32_t ch = qd_r16(q, s);
        if (c->kind == 2) { if (t + 2 > tl) break; qd_w16(q, t, (uint16_t)ch); t += 2; s += 2; continue; }
        if (c->kind == 3) { if (t + 1 > tl) break; qd_ptr(q, t)[0] = (uint8_t)(ch < 256 ? ch : '?'); t++; s += 2; continue; }
        uint8_t b[4];
        int n = ch < 0x80 ? (b[0] = (uint8_t)ch, 1) : ch < 0x800 ? (b[0] = (uint8_t)(0xC0 | ch >> 6), b[1] = (uint8_t)(0x80 | (ch & 63)), 2)
                                                                  : (b[0] = (uint8_t)(0xE0 | ch >> 12), b[1] = (uint8_t)(0x80 | ((ch >> 6) & 63)), b[2] = (uint8_t)(0x80 | (ch & 63)), 3);
        if (t + (uint32_t)n > tl) break;
        memcpy(qd_ptr(q, t), b, (size_t)n);
        t += (uint32_t)n;
        s += 2;
    }
    if (s + 1 < sl) err_set(q, A(7), E_BUFFER_OVERFLOW);
    qd_w32(q, A(1), t);
    qd_w32(q, A(3), s);
}
static void f_ucnv_cbFromUWriteBytes(qd_t *q) { (void)q; }
static void f_ucnv_cbFromUWriteUChars(qd_t *q) { (void)q; }
static void f_ucnv_reset(qd_t *q) { (void)q; }
/* collation by code units; no searches, expressions, sets or detection */
static void f_ucol_open(qd_t *q) { static int dummy; RET(h_new(H_COL, &dummy)); }
static void f_ucol_close(qd_t *q) { h_free(A(0)); }
static void f_ucol_strcoll(qd_t *q)
{
    int32_t na = g_ulen(q, A(1), (int32_t)A(2)), nb = g_ulen(q, A(3), (int32_t)A(4));
    for (int32_t i = 0; i < na && i < nb; i++) {
        int a = (int)towlower(qd_r16(q, A(1) + 2u * (uint32_t)i)), b = (int)towlower(qd_r16(q, A(3) + 2u * (uint32_t)i));
        if (a != b) { RET(a < b ? -1 : 1); return; }
    }
    RET(na < nb ? -1 : na > nb);
}
static void f_ucol_setAttribute(qd_t *q) { (void)q; }
static void f_ucol_getAttribute(qd_t *q) { RET(-1); }
static void f_ucol_setStrength(qd_t *q) { (void)q; }
static void f_ucol_getStrength(qd_t *q) { RET(2); }
static void f_ucol_getLocaleByType(qd_t *q) { RET(g_cstr(q, "root")); }
#define UNSUP(name, st) static void f_##name(qd_t *q) { err_set(q, A(st), E_UNSUPPORTED); RET(0); }
UNSUP(usearch_open, 6) UNSUP(usearch_openFromCollator, 6) UNSUP(uregex_open, 4) UNSUP(uregex_clone, 1)
UNSUP(uset_openPattern, 2) UNSUP(ucsdet_open, 0)
static void f_usearch_close(qd_t *q) { (void)q; }
static void f_usearch_setText(qd_t *q) { (void)q; }
static void f_usearch_setPattern(qd_t *q) { (void)q; }
static void f_usearch_setOffset(qd_t *q) { (void)q; }
static void f_usearch_first(qd_t *q) { RET(-1); }
static void f_usearch_last(qd_t *q) { RET(-1); }
static void f_usearch_next(qd_t *q) { RET(-1); }
static void f_usearch_previous(qd_t *q) { RET(-1); }
static void f_usearch_getMatchedLength(qd_t *q) { RET(0); }
static void f_usearch_getMatchedStart(qd_t *q) { RET(-1); }
static void f_usearch_reset(qd_t *q) { (void)q; }
static void f_usearch_getCollator(qd_t *q) { RET(0); }
static void f_usearch_setAttribute(qd_t *q) { (void)q; }
static void f_uregex_close(qd_t *q) { (void)q; }
static void f_uregex_setText(qd_t *q) { (void)q; }
static void f_uregex_findNext(qd_t *q) { RET(0); }
static void f_uregex_groupCount(qd_t *q) { RET(0); }
static void f_uregex_start(qd_t *q) { RET(-1); }
static void f_uregex_end(qd_t *q) { RET(-1); }
static void f_uregex_matches(qd_t *q) { RET(0); }
static void f_uregex_find(qd_t *q) { RET(0); }
static void f_uregex_lookingAt(qd_t *q) { RET(0); }
static void f_uregex_reset(qd_t *q) { (void)q; }
static void f_uset_close(qd_t *q) { (void)q; }
static void f_uset_contains(qd_t *q) { RET(0); }
static void f_ucsdet_close(qd_t *q) { (void)q; }
static void f_ucsdet_setText(qd_t *q) { (void)q; }
static void f_ucsdet_enableInputFilter(qd_t *q) { RET(0); }
static void f_ucsdet_detectAll(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET(0); }
static void f_ucsdet_detect(qd_t *q) { RET(0); }
static void f_ucsdet_getName(qd_t *q) { RET(0); }
static void f_ucsdet_getConfidence(qd_t *q) { RET(0); }
#endif

/* UCGetCharProperty(const UniChar *, UniCharCount, UCCharPropertyType, UCCharPropertyValue *): Apple's general category
 * (1), combining class (2), bidi category (3) and decimal digit value (4) of the first character */
static void f_UCGetCharProperty(qd_t *q)
{
    static const uint8_t gc[30] = { 0, 14, 15, 16, 17, 18, 5, 7, 6, 8, 9, 10, 11, 12, 13, 1, 2, 4, 3, 21, 22, 23, 20, 26, 28, 29, 30, 31, 24, 25 };
    static const uint8_t bd[19] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 12, 14, 16, 17, 18, 19 };
    uint32_t p = A(0), n = A(1), type = A(2), out = A(3);
    if (!p || !n || !out) { RET(-50); return; }
    uint32_t c = qd_r16(q, p);
    if (c >= 0xD800 && c < 0xDC00 && n > 1) {
        uint32_t lo = qd_r16(q, p + 2);
        if (lo >= 0xDC00 && lo < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
    }
    uint32_t v;
    switch (type) {
    case 1: { int t = icu_type(c); v = t >= 0 && t < 30 ? gc[t] : 0; break; }
    case 2: v = (uint32_t)icu_ccc(c); break;
    case 3: { int d = icu_dir(c); v = d >= 0 && d < 19 ? bd[d] : 0; break; }
    case 4: if (icu_type(c) != 9) { RET(-25341); return; } v = c >= '0' && c <= '9' ? c - '0' : (c & 15) % 10; break;
    default: RET(-50); return;
    }
    qd_w32(q, out, v);
    RET(0);
}

/* UTF-8 appending (used by the U8_APPEND macros): (s, i, length, c, *isError) -> the new index */
static void f_utf8_appendCharSafeBody(qd_t *q)
{
    uint32_t s = A(0), c = A(3);
    int32_t i = (int32_t)A(1), len = (int32_t)A(2);
    uint8_t b[4];
    int n = c < 0x80 ? (b[0] = (uint8_t)c, 1) : c < 0x800 ? (b[0] = (uint8_t)(0xC0 | c >> 6), b[1] = (uint8_t)(0x80 | (c & 63)), 2)
          : c < 0x10000 ? (b[0] = (uint8_t)(0xE0 | c >> 12), b[1] = (uint8_t)(0x80 | ((c >> 6) & 63)), b[2] = (uint8_t)(0x80 | (c & 63)), 3)
                        : (b[0] = (uint8_t)(0xF0 | c >> 18), b[1] = (uint8_t)(0x80 | ((c >> 12) & 63)), b[2] = (uint8_t)(0x80 | ((c >> 6) & 63)),
                           b[3] = (uint8_t)(0x80 | (c & 63)), 4);
    if (c > 0x10FFFF || (c >= 0xD800 && c < 0xE000) || i + n > len) {
        if (A(4)) qd_ptr(q, A(4))[0] = 1;
        RET(i);
        return;
    }
    memcpy(qd_ptr(q, s + (uint32_t)i), b, (size_t)n);
    RET(i + n);
}
/* ICU's own callbacks: the converters above recognize them by address; called directly they do nothing */
static void f_UCNV_CALLBACK(qd_t *q) { (void)q; }

#define X(n) { "_" #n, f_##n }
const qd_export_t qd_icu[] = {
    X(UCGetCharProperty),
    X(u_charDirection), X(u_charMirror), X(u_charType), X(u_foldCase), X(u_getCombiningClass), X(u_getIntPropertyValue),
    X(u_hasBinaryProperty), X(u_getPropertyValueEnum), X(u_isUWhiteSpace), X(u_isprint), X(u_ispunct), X(u_isspace),
    X(u_isalpha), X(u_isalnum), X(u_isdigit), X(u_islower), X(u_isupper), X(u_tolower), X(u_toupper), X(u_totitle),
    X(u_charDigitValue), X(ublock_getCode), X(uscript_getScript),
    X(u_strlen), X(u_strToLower), X(u_strToUpper), X(u_strFoldCase), X(u_memcasecmp), X(u_strcasecmp), X(u_strFromUTF8),
    X(u_strToUTF8), X(unorm_normalize), X(unorm_quickCheck), X(uidna_IDNToASCII), X(uidna_IDNToUnicode),
    X(ubrk_open), X(ubrk_openRules), X(ubrk_setText), X(ubrk_close), X(ubrk_first), X(ubrk_last), X(ubrk_next),
    X(ubrk_previous), X(ubrk_current), X(ubrk_following), X(ubrk_preceding), X(ubrk_isBoundary), X(ubrk_getRuleStatus),
    X(ucnv_open), X(ucnv_close), X(ucnv_getName), X(ucnv_countAvailable), X(ucnv_getAvailableName), X(ucnv_countAliases),
    X(ucnv_getAlias), X(ucnv_getStandardName), X(ucnv_setFallback), X(ucnv_setSubstChars), X(ucnv_setToUCallBack),
    X(ucnv_setFromUCallBack), X(ucnv_toUnicode), X(ucnv_fromUnicode), X(ucnv_cbFromUWriteBytes),
    X(ucnv_cbFromUWriteUChars), X(ucnv_reset),
    { "_UCNV_FROM_U_CALLBACK_ESCAPE", f_UCNV_CALLBACK }, { "_UCNV_FROM_U_CALLBACK_SUBSTITUTE", f_UCNV_CALLBACK },
    { "_UCNV_TO_U_CALLBACK_SUBSTITUTE", f_UCNV_CALLBACK }, { "_UCNV_FROM_U_CALLBACK_SKIP", f_UCNV_CALLBACK },
    { "_UCNV_TO_U_CALLBACK_SKIP", f_UCNV_CALLBACK }, { "_UCNV_FROM_U_CALLBACK_STOP", f_UCNV_CALLBACK },
    { "_UCNV_TO_U_CALLBACK_STOP", f_UCNV_CALLBACK },
    X(ucol_open), X(ucol_close), X(ucol_strcoll), X(ucol_setAttribute), X(ucol_getAttribute), X(ucol_setStrength),
    X(ucol_getStrength), X(ucol_getLocaleByType),
    X(usearch_open), X(usearch_openFromCollator), X(usearch_close), X(usearch_setText), X(usearch_setPattern),
    X(usearch_setOffset), X(usearch_first), X(usearch_last), X(usearch_next), X(usearch_previous),
    X(usearch_getMatchedLength), X(usearch_getMatchedStart), X(usearch_reset), X(usearch_getCollator),
    X(usearch_setAttribute),
    X(uregex_open), X(uregex_clone), X(uregex_close), X(uregex_setText), X(uregex_findNext), X(uregex_groupCount),
    X(uregex_start), X(uregex_end), X(uregex_matches), X(uregex_find), X(uregex_lookingAt), X(uregex_reset),
    X(uset_openPattern), X(uset_close), X(uset_contains),
    X(ucsdet_open), X(ucsdet_close), X(ucsdet_setText), X(ucsdet_enableInputFilter), X(ucsdet_detectAll),
    X(ucsdet_detect), X(ucsdet_getName), X(ucsdet_getConfidence),
    X(utf8_appendCharSafeBody),
    { NULL, NULL }
};
