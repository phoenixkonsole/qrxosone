#include "../qrxlocale/qrx_syslocale.h"
#include <ctype.h>
/* QRXDarwin: CoreFoundation natively on the host - the object types programs pass around (strings,
 * numbers, booleans, arrays, dictionaries, data, UUIDs, bundles, URLs) as objects in the PowerPC
 * space. Every object starts with an isa word; constant strings compiled into the program
 * (CFSTR, isa = __CFConstantStringClassReference) and our strings share one layout:
 *   isa, info, UTF-8 bytes (address), length.
 * Our objects carry the type id in the info word. Objects are not freed (CFRelease is a no-op):
 * games create few of them. */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

enum { TID_SET = 16, TID_STRING = 7, TID_DICT = 17, TID_ARRAY = 18, TID_DATA = 20, TID_BOOLEAN = 21, TID_NUMBER = 22,
       TID_BUNDLE = 25, TID_URL = 29, TID_UUID = 31, TID_NULL = 1 };

static uint32_t const_isa;      /* address of __CFConstantStringClassReference */
static uint32_t our_isa;
static uint32_t bool_true, bool_false;

static void isa_init(qd_t *q, uint32_t a) { const_isa = a; qd_objc_const_string_isa(q, a); }

static void ensure(qd_t *q)
{
    if (our_isa)
        return;
    our_isa = qd_data_alloc(q, 16, 16);
    qd_w32(q, our_isa, 0x51444346u);          /* "QDCF" */
}

static uint32_t new_obj(qd_t *q, uint32_t tid, uint32_t size)
{
    ensure(q);
    uint32_t o = qd_malloc(q, size);
    memset(qd_ptr(q, o), 0, size);
    qd_w32(q, o, qd_objc_cf_isa(q, tid));      /* toll-free bridged: an Objective-C object too */
    qd_w32(q, o + 4, tid);
    return o;
}

static uint32_t type_of(qd_t *q, uint32_t o)
{
    if (!o)
        return 0;
    uint32_t isa = qd_r32(q, o);
    if (const_isa && isa == const_isa)
        return TID_STRING;
    if (isa == our_isa || qd_objc_cf_tid(q, isa) >= 0)
        return qd_r32(q, o + 4);
    return 0;
}

/* ---- strings ---- */
uint32_t qd_cf_string(qd_t *q, const char *s)
{
    uint32_t o = new_obj(q, TID_STRING, 16);
    qd_w32(q, o + 8, qd_strdup(q, s));
    qd_w32(q, o + 12, (uint32_t)strlen(s));
    return o;
}
static uint32_t cf_string_n(qd_t *q, const char *s, size_t n)
{
    uint32_t o = new_obj(q, TID_STRING, 16), b = qd_malloc(q, (uint32_t)n + 1);
    memcpy(qd_ptr(q, b), s, n);
    *qd_ptr(q, b + n) = 0;
    qd_w32(q, o + 8, b);
    qd_w32(q, o + 12, (uint32_t)n);
    return o;
}
/* the bytes of a string object (NUL-terminated in our objects and in the program's cstring section) */
const char *qd_cf_cstr(qd_t *q, uint32_t s)
{
    if (type_of(q, s) != TID_STRING)
        return NULL;
    return qd_str(q, qd_r32(q, s + 8));
}
static uint32_t str_len(qd_t *q, uint32_t s) { return qd_r32(q, s + 12); }

/* UTF-8 <-> MacRoman for the 8-bit encodings programs ask for */
static const uint16_t macroman_hi[128] = {
    0xC4, 0xC5, 0xC7, 0xC9, 0xD1, 0xD6, 0xDC, 0xE1, 0xE0, 0xE2, 0xE4, 0xE3, 0xE5, 0xE7, 0xE9, 0xE8,
    0xEA, 0xEB, 0xED, 0xEC, 0xEE, 0xEF, 0xF1, 0xF3, 0xF2, 0xF4, 0xF6, 0xF5, 0xFA, 0xF9, 0xFB, 0xFC,
    0x2020, 0xB0, 0xA2, 0xA3, 0xA7, 0x2022, 0xB6, 0xDF, 0xAE, 0xA9, 0x2122, 0xB4, 0xA8, 0x2260, 0xC6, 0xD8,
    0x221E, 0xB1, 0x2264, 0x2265, 0xA5, 0xB5, 0x2202, 0x2211, 0x220F, 0x3C0, 0x222B, 0xAA, 0xBA, 0x3A9, 0xE6, 0xF8,
    0xBF, 0xA1, 0xAC, 0x221A, 0x192, 0x2248, 0x2206, 0xAB, 0xBB, 0x2026, 0xA0, 0xC0, 0xC3, 0xD5, 0x152, 0x153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0xF7, 0x25CA, 0xFF, 0x178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0xB7, 0x201A, 0x201E, 0x2030, 0xC2, 0xCA, 0xC1, 0xCB, 0xC8, 0xCD, 0xCE, 0xCF, 0xCC, 0xD3, 0xD4,
    0xF8FF, 0xD2, 0xDA, 0xDB, 0xD9, 0x131, 0x2C6, 0x2DC, 0xAF, 0x2D8, 0x2D9, 0x2DA, 0xB8, 0x2DD, 0x2DB, 0x2C7,
};
static int utf8_from_8bit(const uint8_t *s, size_t n, char *out, size_t size, int roman)
{
    size_t o = 0;
    for (size_t i = 0; i < n && o + 4 < size; i++) {
        uint32_t c = s[i];
        if (c >= 0x80) c = roman ? macroman_hi[c - 0x80] : c;
        if (c < 0x80) out[o++] = (char)c;
        else if (c < 0x800) { out[o++] = (char)(0xC0 | c >> 6); out[o++] = (char)(0x80 | (c & 63)); }
        else { out[o++] = (char)(0xE0 | c >> 12); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
    }
    out[o] = 0;
    return (int)o;
}
static int utf8_to_8bit(const char *s, char *out, size_t size, int roman)
{
    size_t o = 0;
    const uint8_t *p = (const uint8_t *)s;
    while (*p && o + 1 < size) {
        uint32_t c = *p++;
        if (c >= 0xE0 && p[0] && p[1]) { c = (c & 15) << 12 | (p[0] & 63u) << 6 | (p[1] & 63u); p += 2; }
        else if (c >= 0xC0 && p[0]) { c = (c & 31) << 6 | (p[0] & 63u); p++; }
        if (c >= 0x80) {
            int k = -1;
            if (roman) {
                for (int i = 0; i < 128; i++) if (macroman_hi[i] == c) { k = 0x80 + i; break; }
            } else if (c < 0x100) k = (int)c;
            c = k < 0 ? '?' : (uint32_t)k;
        }
        out[o++] = (char)c;
    }
    out[o] = 0;
    return *p ? -1 : 0;
}
#define ENC_MACROMAN 0
#define ENC_ASCII 0x600
#define ENC_UTF8 0x08000100
#define ENC_LATIN1 0x0201
static int is_roman(uint32_t enc) { return enc == ENC_MACROMAN; }

static void f_CFStringCreateWithCString(qd_t *q)
{
    const char *s = qd_str(q, A(1));
    if (!s) { RET(0); return; }
    if (A(2) == ENC_UTF8 || A(2) == ENC_ASCII) { RET(qd_cf_string(q, s)); return; }
    char b[8192];
    utf8_from_8bit((const uint8_t *)s, strlen(s), b, sizeof b, is_roman(A(2)));
    RET(qd_cf_string(q, b));
}
static void f_CFStringCreateWithPascalString(qd_t *q)
{
    const uint8_t *p = qd_ptr(q, A(1));
    char b[1024];
    utf8_from_8bit(p + 1, p[0], b, sizeof b, is_roman(A(2)));
    RET(qd_cf_string(q, b));
}
static void f_CFStringCreateWithBytes(qd_t *q)
{
    /* alloc, bytes, numBytes, encoding, isExternalRepresentation */
    const uint8_t *p = qd_ptr(q, A(1));
    uint32_t n = A(2), enc = A(3);
    if (enc == 0x100 || enc == 0x10000100 || enc == 0x14000100) {   /* UTF-16 */
        char *b = malloc(n * 2 + 4);
        size_t o = 0;
        for (uint32_t i = 0; i + 1 < n; i += 2) {
            uint32_t c = enc == 0x14000100 ? (uint32_t)(p[i] | p[i + 1] << 8) : (uint32_t)(p[i] << 8 | p[i + 1]);
            if (c < 0x80) b[o++] = (char)c;
            else if (c < 0x800) { b[o++] = (char)(0xC0 | c >> 6); b[o++] = (char)(0x80 | (c & 63)); }
            else { b[o++] = (char)(0xE0 | c >> 12); b[o++] = (char)(0x80 | ((c >> 6) & 63)); b[o++] = (char)(0x80 | (c & 63)); }
        }
        RET(cf_string_n(q, b, o));
        free(b);
        return;
    }
    if (enc == ENC_UTF8 || enc == ENC_ASCII) { RET(cf_string_n(q, (const char *)p, n)); return; }
    char *b = malloc(n * 3 + 4);
    int o = utf8_from_8bit(p, n, b, n * 3 + 4, is_roman(enc));
    RET(cf_string_n(q, b, o));
    free(b);
}
static void f_CFStringCreateWithCharacters(qd_t *q)
{
    uint32_t u = A(1), n = A(2);
    char *b = malloc(n * 3 + 4);
    size_t o = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t c = qd_r16(q, u + 2 * i);
        if (c < 0x80) b[o++] = (char)c;
        else if (c < 0x800) { b[o++] = (char)(0xC0 | c >> 6); b[o++] = (char)(0x80 | (c & 63)); }
        else { b[o++] = (char)(0xE0 | c >> 12); b[o++] = (char)(0x80 | ((c >> 6) & 63)); b[o++] = (char)(0x80 | (c & 63)); }
    }
    RET(cf_string_n(q, b, o));
    free(b);
}
static void f___CFStringMakeConstantString(qd_t *q)
{
    /* one object per distinct text */
    static struct { char *s; uint32_t o; } *tab;
    static int n, cap;
    const char *s = qd_str(q, A(0));
    if (!s) { RET(0); return; }
    for (int i = 0; i < n; i++)
        if (!strcmp(tab[i].s, s)) { RET(tab[i].o); return; }
    if (n == cap) { cap = cap ? 2 * cap : 64; tab = realloc(tab, cap * sizeof *tab); }
    tab[n].s = strdup(s);
    tab[n].o = qd_cf_string(q, s);
    RET(tab[n++].o);
}
static void f_CFStringGetLength(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    uint32_t n = 0;
    if (s) {
        uint32_t l = str_len(q, A(0));
        for (uint32_t i = 0; i < l; i++)
            if (((uint8_t)s[i] & 0xC0) != 0x80) n++;
    }
    RET(n);
}
static void f_CFStringGetCString(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    uint32_t buf = A(1), size = A(2), enc = A(3);
    if (!s || !buf || !size) { RET(0); return; }
    char b[8192];
    if (enc == ENC_UTF8) snprintf(b, sizeof b, "%s", s);
    else if (utf8_to_8bit(s, b, sizeof b, is_roman(enc))) { RET(0); return; }
    size_t n = strlen(b);
    if (n + 1 > size) { RET(0); return; }
    memcpy(qd_ptr(q, buf), b, n + 1);
    RET(1);
}
/* the file system's names are UTF-8 (decomposed on HFS+; the host keeps them as given) */
static void f_CFStringGetFileSystemRepresentation(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    if (!s || !A(1)) { RET(0); return; }
    size_t n = strlen(s);
    if (n + 1 > A(2)) { RET(0); return; }
    memcpy(qd_ptr(q, A(1)), s, n + 1);
    RET(1);
}
static void f_CFStringGetMaximumSizeOfFileSystemRepresentation(qd_t *q) { const char *s = qd_cf_cstr(q, A(0)); RET(s ? strlen(s) * 3 + 1 : 1); }
/* CFStringGetMaximumSizeForEncoding(length, encoding) */
static void f_CFStringGetMaximumSizeForEncoding(qd_t *q) { RET(A(1) == ENC_UTF8 ? A(0) * 3 : (A(1) & 0xFFFF) == 0x100 ? A(0) * 2 : A(0) * 2); }
static void f_CFStringGetCStringPtr(qd_t *q)
{
    /* ASCII text is the same in every 8-bit encoding */
    const char *s = qd_cf_cstr(q, A(0));
    if (!s) { RET(0); return; }
    for (const char *p = s; *p; p++)
        if (*p & 0x80) { RET(0); return; }
    RET(qd_r32(q, A(0) + 8));
}
static void f_CFStringGetPascalString(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    uint32_t buf = A(1), size = A(2);
    char b[1024];
    if (!s || !buf || utf8_to_8bit(s, b, sizeof b, is_roman(A(3)))) { RET(0); return; }
    size_t n = strlen(b);
    if (n > 255 || n + 1 > size) { RET(0); return; }
    *qd_ptr(q, buf) = (uint8_t)n;
    memcpy(qd_ptr(q, buf + 1), b, n);
    RET(1);
}
static void f_CFStringGetCharacters(qd_t *q)
{
    /* string, CFRange (loc, len), UniChar *buffer */
    const char *s = qd_cf_cstr(q, A(0));
    uint32_t loc = A(1), len = A(2), out = A(3), i = 0, k = 0;
    const uint8_t *p = (const uint8_t *)(s ? s : "");
    while (*p && k < loc + len) {
        uint32_t c = *p++;
        if (c >= 0xE0 && p[0] && p[1]) { c = (c & 15) << 12 | (p[0] & 63u) << 6 | (p[1] & 63u); p += 2; }
        else if (c >= 0xC0 && p[0]) { c = (c & 31) << 6 | (p[0] & 63u); p++; }
        if (k++ >= loc) qd_w16(q, out + 2 * i++, (uint16_t)c);
    }
}
static void f_CFStringGetCharacterAtIndex(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    uint32_t idx = A(1), k = 0;
    const uint8_t *p = (const uint8_t *)(s ? s : "");
    while (*p) {
        uint32_t c = *p++;
        if (c >= 0xE0 && p[0] && p[1]) { c = (c & 15) << 12 | (p[0] & 63u) << 6 | (p[1] & 63u); p += 2; }
        else if (c >= 0xC0 && p[0]) { c = (c & 31) << 6 | (p[0] & 63u); p++; }
        if (k++ == idx) { RET(c); return; }
    }
    RET(0);
}
static void f_CFStringGetSystemEncoding(qd_t *q) { RET(ENC_MACROMAN); }
static void f_CFStringCompare(qd_t *q)
{
    const char *a = qd_cf_cstr(q, A(0)), *b = qd_cf_cstr(q, A(1));
    int r = (A(2) & 1) ? strcasecmp(a ? a : "", b ? b : "") : strcmp(a ? a : "", b ? b : "");
    RET(r < 0 ? -1 : r > 0);
}
/* CFStringCompareWithOptions(s1, s2, range (two words), options): the range of s1 against all of s2 */
static void f_CFStringCompareWithOptions(qd_t *q)
{
    const char *a = qd_cf_cstr(q, A(0)), *b = qd_cf_cstr(q, A(1));
    a = a ? a : "";
    b = b ? b : "";
    size_t la = strlen(a), loc = A(2), len = A(3);
    if (loc > la) loc = la;
    if (loc + len > la) len = la - loc;
    size_t lb = strlen(b), n = len < lb ? len : lb;
    int r = (A(4) & 1) ? strncasecmp(a + loc, b, n) : strncmp(a + loc, b, n);
    if (!r) r = len < lb ? -1 : len > lb;
    RET(r < 0 ? -1 : r > 0);
}
/* character index (UTF-16 units, BMP only) <-> byte offset in the UTF-8 copy */
static size_t u8_off(const char *s, size_t idx)
{
    size_t b = 0;
    while (s[b] && idx) { b++; while ((s[b] & 0xC0) == 0x80) b++; idx--; }
    return b;
}
static size_t u8_idx(const char *s, size_t off)
{
    size_t k = 0;
    for (size_t b = 0; b < off && s[b]; b++) if ((s[b] & 0xC0) != 0x80) k++;
    return k;
}
/* search find in s[loc, loc+len) (character units); options: 1 case-insensitive, 4 backwards, 8 anchored */
static int str_find(const char *s, const char *f, size_t loc, size_t len, uint32_t opt, size_t *rloc, size_t *rlen)
{
    s = s ? s : ""; f = f ? f : "";
    size_t b0 = u8_off(s, loc), b1 = u8_off(s, loc + len), lf = strlen(f);
    if (!lf || b1 < b0 || b1 - b0 < lf) return 0;
    size_t first = b0, last = b1 - lf;
    if (opt & 8) { if (opt & 4) first = last; else last = first; }
    for (size_t k = 0; k <= last - first; k++) {
        size_t b = (opt & 4) ? last - k : first + k;
        if ((s[b] & 0xC0) == 0x80) continue;
        if ((opt & 1) ? !strncasecmp(s + b, f, lf) : !strncmp(s + b, f, lf)) {
            *rloc = u8_idx(s, b);
            *rlen = u8_idx(s, b + lf) - *rloc;
            return 1;
        }
    }
    return 0;
}
/* CFStringFindWithOptions(s, find, CFRange (two words), options, CFRange *result) -> Boolean */
static void f_CFStringFindWithOptions(qd_t *q)
{
    size_t l = 0, n = 0;
    int ok = str_find(qd_cf_cstr(q, A(0)), qd_cf_cstr(q, A(1)), A(2), A(3), A(4), &l, &n);
    if (ok && A(5)) { qd_w32(q, A(5), (uint32_t)l); qd_w32(q, A(5) + 4, (uint32_t)n); }
    RET(ok);
}
/* CFStringFind(s, find, options) -> CFRange in r3:r4, {kCFNotFound, 0} when absent */
static void f_CFStringFind(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    size_t l = 0, n = 0, all = s ? u8_idx(s, strlen(s)) : 0;
    int ok = str_find(s, qd_cf_cstr(q, A(1)), 0, all, A(2), &l, &n);
    q->p.cpu.gpr[3] = ok ? (uint32_t)l : 0xFFFFFFFFu;
    q->p.cpu.gpr[4] = ok ? (uint32_t)n : 0;
}
static void f__CFAppVersionCheckLessThan(qd_t *q) { RET(0); }
/* CFStringCreateWithSubstring(alloc, s, CFRange (two words)) */
static void f_CFStringCreateWithSubstring(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(1));
    s = s ? s : "";
    size_t b0 = u8_off(s, A(2)), b1 = u8_off(s, (size_t)A(2) + A(3));
    char *t = malloc(b1 - b0 + 1);
    memcpy(t, s + b0, b1 - b0);
    t[b1 - b0] = 0;
    RET(qd_cf_string(q, t));
    free(t);
}
static void f_CFStringCreateCopy(qd_t *q) { RET(A(1)); }
static void f_CFStringHasPrefix(qd_t *q)
{
    const char *a = qd_cf_cstr(q, A(0)), *b = qd_cf_cstr(q, A(1));
    RET(a && b && !strncmp(a, b, strlen(b)));
}
static void f_CFStringHasSuffix(qd_t *q)
{
    const char *a = qd_cf_cstr(q, A(0)), *b = qd_cf_cstr(q, A(1));
    size_t la = a ? strlen(a) : 0, lb = b ? strlen(b) : 0;
    RET(a && b && la >= lb && !strcmp(a + la - lb, b));
}
static void f_CFStringGetIntValue(qd_t *q) { const char *a = qd_cf_cstr(q, A(0)); RET(a ? atoi(a) : 0); }
static void f_CFStringGetDoubleValue(qd_t *q) { const char *a = qd_cf_cstr(q, A(0)); qd_fret(q, a ? atof(a) : 0); }

/* CFStringCreateWithFormat(alloc, formatOptions, CFStringRef format, ...): %@ takes an object */
int qd_format(qd_t *q, char *out, size_t size, const char *fmt, int first_word, int first_fpr);
static void f_CFStringCreateWithFormat(qd_t *q)
{
    const char *fmt = qd_cf_cstr(q, A(2));
    char b[8192];
    if (!fmt) { RET(0); return; }
    qd_format(q, b, sizeof b, fmt, 3, 0);
    RET(qd_cf_string(q, b));
}

/* ---- numbers and booleans ---- */
uint32_t qd_cf_number(qd_t *q, double v)
{
    uint32_t o = new_obj(q, TID_NUMBER, 24);
    uint64_t b;
    memcpy(&b, &v, 8);
    qd_w32(q, o + 8, (uint32_t)(b >> 32));
    qd_w32(q, o + 12, (uint32_t)b);
    return o;
}
static double num_value(qd_t *q, uint32_t o)
{
    uint64_t b = (uint64_t)qd_r32(q, o + 8) << 32 | qd_r32(q, o + 12);
    double v;
    memcpy(&v, &b, 8);
    return v;
}
static void f_CFNumberCreate(qd_t *q)
{
    uint32_t type = A(1), p = A(2);
    double v = 0;
    switch (type) {
    case 1: case 7: v = (int8_t)*qd_ptr(q, p); break;
    case 2: case 8: v = (int16_t)qd_r16(q, p); break;
    case 3: case 9: case 10: case 14: case 15: v = (int32_t)qd_r32(q, p); break;
    case 4: case 11: v = (double)(int64_t)((uint64_t)qd_r32(q, p) << 32 | qd_r32(q, p + 4)); break;
    case 5: case 12: case 16: { uint32_t b = qd_r32(q, p); float f; memcpy(&f, &b, 4); v = f; break; }
    case 6: case 13: { uint64_t b = (uint64_t)qd_r32(q, p) << 32 | qd_r32(q, p + 4); memcpy(&v, &b, 8); break; }
    }
    RET(qd_cf_number(q, v));
}
static void f_CFNumberGetValue(qd_t *q)
{
    uint32_t o = A(0), type = A(1), p = A(2);
    if (type_of(q, o) != TID_NUMBER || !p) { RET(0); return; }
    double v = num_value(q, o);
    switch (type) {
    case 1: case 7: *qd_ptr(q, p) = (uint8_t)(int8_t)v; break;
    case 2: case 8: qd_w16(q, p, (uint16_t)(int16_t)v); break;
    case 3: case 9: case 10: case 14: case 15: qd_w32(q, p, (uint32_t)(int32_t)v); break;
    case 4: case 11: { int64_t i = (int64_t)v; qd_w32(q, p, (uint32_t)((uint64_t)i >> 32)); qd_w32(q, p + 4, (uint32_t)i); break; }
    case 5: case 12: case 16: { float f = (float)v; uint32_t b; memcpy(&b, &f, 4); qd_w32(q, p, b); break; }
    case 6: case 13: { uint64_t b; memcpy(&b, &v, 8); qd_w32(q, p, (uint32_t)(b >> 32)); qd_w32(q, p + 4, (uint32_t)b); break; }
    }
    RET(1);
}
static void f_CFNumberGetType(qd_t *q) { RET(num_value(q, A(0)) == floor(num_value(q, A(0))) ? 3 : 6); }
static void f_CFNumberIsFloatType(qd_t *q) { RET(num_value(q, A(0)) != floor(num_value(q, A(0)))); }
static void bool_init(qd_t *q, uint32_t a, int v)
{
    if (!bool_true) {
        bool_true = new_obj(q, TID_BOOLEAN, 12);
        qd_w32(q, bool_true + 8, 1);
        bool_false = new_obj(q, TID_BOOLEAN, 12);
    }
    qd_w32(q, a, v ? bool_true : bool_false);
}
static void true_init(qd_t *q, uint32_t a) { bool_init(q, a, 1); }
static void null_init(qd_t *q, uint32_t a) { qd_w32(q, a, new_obj(q, TID_NULL, 8)); }
static void false_init(qd_t *q, uint32_t a) { bool_init(q, a, 0); }
uint32_t qd_cf_bool(qd_t *q, int v)
{
    uint32_t t = qd_data_alloc(q, 4, 4);
    bool_init(q, t, v);
    return qd_r32(q, t);
}
static void f_CFBooleanGetValue(qd_t *q) { RET(type_of(q, A(0)) == TID_BOOLEAN && qd_r32(q, A(0) + 8)); }

/* ---- arrays and dictionaries: count, capacity, keys, values ---- */
uint32_t qd_cf_array(qd_t *q)
{
    uint32_t o = new_obj(q, TID_ARRAY, 24);
    qd_w32(q, o + 12, 16);
    qd_w32(q, o + 16, qd_malloc(q, 64));
    return o;
}
void qd_cf_array_append(qd_t *q, uint32_t a, uint32_t v)
{
    uint32_t n = qd_r32(q, a + 8), cap = qd_r32(q, a + 12), vals = qd_r32(q, a + 16);
    if (n == cap) {
        cap *= 2;
        vals = qd_realloc(q, vals, cap * 4);
        qd_w32(q, a + 12, cap);
        qd_w32(q, a + 16, vals);
    }
    qd_w32(q, vals + 4 * n, v);
    qd_w32(q, a + 8, n + 1);
}
uint32_t qd_cf_dict(qd_t *q)
{
    uint32_t o = new_obj(q, TID_DICT, 24);
    qd_w32(q, o + 12, 16);
    qd_w32(q, o + 16, qd_malloc(q, 64));
    qd_w32(q, o + 20, qd_malloc(q, 64));
    return o;
}
static int cf_equal(qd_t *q, uint32_t a, uint32_t b)
{
    if (a == b) return 1;
    uint32_t ta = type_of(q, a), tb = type_of(q, b);
    if (!ta && !tb && qd_objc_is_object(q, a) && qd_objc_is_object(q, b))
        return qd_objc_send1(q, a, "isEqual:", b) & 0xFF;
    if (ta != tb || !ta) return 0;
    if (ta == TID_STRING) return !strcmp(qd_cf_cstr(q, a), qd_cf_cstr(q, b));
    if (ta == TID_NUMBER) return num_value(q, a) == num_value(q, b);
    if (ta == TID_BOOLEAN) return qd_r32(q, a + 8) == qd_r32(q, b + 8);
    if (ta == TID_UUID) return !memcmp(qd_ptr(q, a + 8), qd_ptr(q, b + 8), 16);
    return 0;
}
static int dict_find(qd_t *q, uint32_t d, uint32_t key)
{
    uint32_t n = qd_r32(q, d + 8), keys = qd_r32(q, d + 16);
    for (uint32_t i = 0; i < n; i++)
        if (cf_equal(q, qd_r32(q, keys + 4 * i), key))
            return (int)i;
    return -1;
}
void qd_cf_dict_set(qd_t *q, uint32_t d, uint32_t key, uint32_t v)
{
    int i = dict_find(q, d, key);
    if (i >= 0) { qd_w32(q, qd_r32(q, d + 20) + 4 * i, v); return; }
    uint32_t n = qd_r32(q, d + 8), cap = qd_r32(q, d + 12);
    if (n == cap) {
        cap *= 2;
        qd_w32(q, d + 16, qd_realloc(q, qd_r32(q, d + 16), cap * 4));
        qd_w32(q, d + 20, qd_realloc(q, qd_r32(q, d + 20), cap * 4));
        qd_w32(q, d + 12, cap);
    }
    qd_w32(q, qd_r32(q, d + 16) + 4 * n, key);
    qd_w32(q, qd_r32(q, d + 20) + 4 * n, v);
    qd_w32(q, d + 8, n + 1);
}
uint32_t qd_cf_dict_get(qd_t *q, uint32_t d, const char *key)
{
    if (type_of(q, d) != TID_DICT) return 0;
    uint32_t n = qd_r32(q, d + 8), keys = qd_r32(q, d + 16);
    for (uint32_t i = 0; i < n; i++) {
        const char *k = qd_cf_cstr(q, qd_r32(q, keys + 4 * i));
        if (k && !strcmp(k, key)) return qd_r32(q, qd_r32(q, d + 20) + 4 * i);
    }
    return 0;
}
double qd_cf_number_value(qd_t *q, uint32_t o) { return type_of(q, o) == TID_NUMBER ? num_value(q, o) : 0; }

static uint32_t url_for(qd_t *q, const char *path, int dir);
static int dict_find(qd_t *q, uint32_t d, uint32_t key);
/* ---- accessors for Foundation (qd_foundation.c): the same objects as NSString, NSArray, ... ---- */
int qd_cf_type(qd_t *q, uint32_t o) { return (int)type_of(q, o); }
int qd_cf_equal(qd_t *q, uint32_t a, uint32_t b) { return cf_equal(q, a, b); }
uint32_t qd_cf_new(qd_t *q, uint32_t tid, uint32_t size) { return new_obj(q, tid, size); }
uint32_t qd_cf_string_n(qd_t *q, const char *s, size_t n) { return cf_string_n(q, s, n); }
uint32_t qd_cf_string_len(qd_t *q, uint32_t s) { return type_of(q, s) == TID_STRING ? str_len(q, s) : 0; }
/* the text of a string object, replaced in place (NSMutableString, -init... of a string from +alloc) */
void qd_cf_string_set(qd_t *q, uint32_t o, const char *s, size_t n)
{
    uint32_t b = qd_malloc(q, (uint32_t)n + 1);
    memcpy(qd_ptr(q, b), s, n);
    *qd_ptr(q, b + n) = 0;
    if (qd_r32(q, o) == const_isa) return;     /* constant strings stay */
    qd_w32(q, o + 8, b);
    qd_w32(q, o + 12, (uint32_t)n);
}
uint32_t qd_cf_array_count(qd_t *q, uint32_t a) { return type_of(q, a) == TID_ARRAY ? qd_r32(q, a + 8) : 0; }
uint32_t qd_cf_array_get(qd_t *q, uint32_t a, uint32_t i)
{
    return type_of(q, a) == TID_ARRAY && i < qd_r32(q, a + 8) ? qd_r32(q, qd_r32(q, a + 16) + 4 * i) : 0;
}
void qd_cf_array_set(qd_t *q, uint32_t a, uint32_t i, uint32_t v)
{
    if (type_of(q, a) == TID_ARRAY && i < qd_r32(q, a + 8)) qd_w32(q, qd_r32(q, a + 16) + 4 * i, v);
}
void qd_cf_array_insert(qd_t *q, uint32_t a, uint32_t i, uint32_t v)
{
    uint32_t n = qd_r32(q, a + 8);
    if (i > n) i = n;
    qd_cf_array_append(q, a, v);
    uint32_t vals = qd_r32(q, a + 16);
    memmove(qd_ptr(q, vals + 4 * i + 4), qd_ptr(q, vals + 4 * i), 4 * (n - i));
    qd_w32(q, vals + 4 * i, v);
}
void qd_cf_array_remove(qd_t *q, uint32_t a, uint32_t i)
{
    uint32_t n = qd_r32(q, a + 8), v = qd_r32(q, a + 16);
    if (i >= n) return;
    memmove(qd_ptr(q, v + 4 * i), qd_ptr(q, v + 4 * i + 4), 4 * (n - i - 1));
    qd_w32(q, a + 8, n - 1);
}
uint32_t qd_cf_dict_count(qd_t *q, uint32_t d) { return type_of(q, d) == TID_DICT ? qd_r32(q, d + 8) : 0; }
uint32_t qd_cf_dict_key(qd_t *q, uint32_t d, uint32_t i) { return qd_r32(q, qd_r32(q, d + 16) + 4 * i); }
uint32_t qd_cf_dict_value(qd_t *q, uint32_t d, uint32_t i) { return qd_r32(q, qd_r32(q, d + 20) + 4 * i); }
int qd_cf_dict_find(qd_t *q, uint32_t d, uint32_t key) { return type_of(q, d) == TID_DICT ? dict_find(q, d, key) : -1; }
void qd_cf_dict_remove_at(qd_t *q, uint32_t d, uint32_t i)
{
    uint32_t n = qd_r32(q, d + 8), k = qd_r32(q, d + 16), v = qd_r32(q, d + 20);
    if (i >= n) return;
    memmove(qd_ptr(q, k + 4 * i), qd_ptr(q, k + 4 * i + 4), 4 * (n - i - 1));
    memmove(qd_ptr(q, v + 4 * i), qd_ptr(q, v + 4 * i + 4), 4 * (n - i - 1));
    qd_w32(q, d + 8, n - 1);
}
uint32_t qd_cf_data_len(qd_t *q, uint32_t o) { return type_of(q, o) == TID_DATA ? qd_r32(q, o + 8) : 0; }
uint32_t qd_cf_data_ptr(qd_t *q, uint32_t o) { return type_of(q, o) == TID_DATA ? qd_r32(q, o + 12) : 0; }
void qd_cf_data_set(qd_t *q, uint32_t o, uint32_t ptr, uint32_t len) { qd_w32(q, o + 8, len); qd_w32(q, o + 12, ptr); }
uint32_t qd_cf_url(qd_t *q, const char *s, int dir) { return url_for(q, s, dir); }
int qd_cf_bool_value(qd_t *q, uint32_t o) { return type_of(q, o) == TID_BOOLEAN && qd_r32(q, o + 8); }

static void f_CFArrayCreate(qd_t *q)
{
    uint32_t a = qd_cf_array(q);
    for (uint32_t i = 0; i < A(2); i++)
        qd_cf_array_append(q, a, qd_r32(q, A(1) + 4 * i));
    RET(a);
}
static void f_CFArrayCreateMutable(qd_t *q) { RET(qd_cf_array(q)); }
static void f_CFArrayCreateMutableCopy(qd_t *q)
{
    uint32_t a = qd_cf_array(q), src = A(2);
    if (type_of(q, src) == TID_ARRAY)
        for (uint32_t i = 0; i < qd_r32(q, src + 8); i++)
            qd_cf_array_append(q, a, qd_r32(q, qd_r32(q, src + 16) + 4 * i));
    RET(a);
}
static void f_CFArrayGetCount(qd_t *q) { RET(type_of(q, A(0)) == TID_ARRAY ? qd_r32(q, A(0) + 8) : 0); }
static void f_CFArrayGetValueAtIndex(qd_t *q)
{
    uint32_t a = A(0), i = A(1);
    RET(type_of(q, a) == TID_ARRAY && i < qd_r32(q, a + 8) ? qd_r32(q, qd_r32(q, a + 16) + 4 * i) : 0);
}
static void f_CFArrayAppendValue(qd_t *q) { if (type_of(q, A(0)) == TID_ARRAY) qd_cf_array_append(q, A(0), A(1)); }
static void f_CFArrayRemoveValueAtIndex(qd_t *q)
{
    uint32_t a = A(0), i = A(1), n = qd_r32(q, a + 8), v = qd_r32(q, a + 16);
    if (i >= n) return;
    memmove(qd_ptr(q, v + 4 * i), qd_ptr(q, v + 4 * i + 4), 4 * (n - i - 1));
    qd_w32(q, a + 8, n - 1);
}
static void f_CFArrayRemoveAllValues(qd_t *q) { qd_w32(q, A(0) + 8, 0); }
static void f_CFArrayApplyFunction(qd_t *q)
{
    /* array, CFRange {location, length}, applier, context */
    uint32_t a = A(0), loc = A(1), len = A(2), fn = A(3), ctx = A(4);
    for (uint32_t i = loc; i < loc + len && i < qd_r32(q, a + 8); i++) {
        uint32_t args[2] = { qd_r32(q, qd_r32(q, a + 16) + 4 * i), ctx };
        qd_call(q, fn, 2, args);
    }
}
static void f_CFArrayGetFirstIndexOfValue(qd_t *q)
{
    uint32_t a = A(0), loc = A(1), len = A(2), v = A(3);
    for (uint32_t i = loc; i < loc + len && i < qd_r32(q, a + 8); i++)
        if (cf_equal(q, qd_r32(q, qd_r32(q, a + 16) + 4 * i), v)) { RET(i); return; }
    RET(-1);
}
/* ---- CFSet: the array layout under its own type id; values compare like dictionary keys ---- */
static uint32_t set_new(qd_t *q)
{
    uint32_t o = new_obj(q, TID_SET, 24);
    qd_w32(q, o + 12, 16);
    qd_w32(q, o + 16, qd_malloc(q, 64));
    return o;
}
static int set_find(qd_t *q, uint32_t s, uint32_t v)
{
    if (type_of(q, s) != TID_SET) return -1;
    uint32_t n = qd_r32(q, s + 8), vals = qd_r32(q, s + 16);
    for (uint32_t i = 0; i < n; i++)
        if (cf_equal(q, qd_r32(q, vals + 4 * i), v)) return (int)i;
    return -1;
}
static void set_add(qd_t *q, uint32_t s, uint32_t v)
{
    if (type_of(q, s) == TID_SET && set_find(q, s, v) < 0) qd_cf_array_append(q, s, v);
}
static void set_copy_from(qd_t *q, uint32_t s, uint32_t src)
{
    uint32_t t = type_of(q, src);
    if (t == TID_SET || t == TID_ARRAY)
        for (uint32_t i = 0; i < qd_r32(q, src + 8); i++)
            set_add(q, s, qd_r32(q, qd_r32(q, src + 16) + 4 * i));
}
static void f_CFSetCreate(qd_t *q)
{
    uint32_t s = set_new(q);
    for (uint32_t i = 0; i < A(2); i++) set_add(q, s, qd_r32(q, A(1) + 4 * i));
    RET(s);
}
static void f_CFSetCreateMutable(qd_t *q) { RET(set_new(q)); }
static void f_CFSetCreateCopy(qd_t *q) { uint32_t s = set_new(q); set_copy_from(q, s, A(1)); RET(s); }
static void f_CFSetCreateMutableCopy(qd_t *q) { uint32_t s = set_new(q); set_copy_from(q, s, A(2)); RET(s); }
static void f_CFSetGetCount(qd_t *q) { RET(type_of(q, A(0)) == TID_SET ? qd_r32(q, A(0) + 8) : 0); }
static void f_CFSetContainsValue(qd_t *q) { RET(set_find(q, A(0), A(1)) >= 0); }
static void f_CFSetGetCountOfValue(qd_t *q) { RET(set_find(q, A(0), A(1)) >= 0); }
static void f_CFSetGetValue(qd_t *q)
{
    int i = set_find(q, A(0), A(1));
    RET(i >= 0 ? qd_r32(q, qd_r32(q, A(0) + 16) + 4 * (uint32_t)i) : 0);
}
static void f_CFSetGetValueIfPresent(qd_t *q)
{
    int i = set_find(q, A(0), A(1));
    if (i >= 0 && A(2)) qd_w32(q, A(2), qd_r32(q, qd_r32(q, A(0) + 16) + 4 * (uint32_t)i));
    RET(i >= 0);
}
static void f_CFSetGetValues(qd_t *q)
{
    if (type_of(q, A(0)) != TID_SET || !A(1)) return;
    for (uint32_t i = 0; i < qd_r32(q, A(0) + 8); i++)
        qd_w32(q, A(1) + 4 * i, qd_r32(q, qd_r32(q, A(0) + 16) + 4 * i));
}
static void f_CFSetAddValue(qd_t *q) { set_add(q, A(0), A(1)); }
static void f_CFSetSetValue(qd_t *q)
{
    int i = set_find(q, A(0), A(1));
    if (i >= 0) qd_w32(q, qd_r32(q, A(0) + 16) + 4 * (uint32_t)i, A(1));
    else set_add(q, A(0), A(1));
}
static void f_CFSetReplaceValue(qd_t *q)
{
    int i = set_find(q, A(0), A(1));
    if (i >= 0) qd_w32(q, qd_r32(q, A(0) + 16) + 4 * (uint32_t)i, A(1));
}
static void f_CFSetRemoveValue(qd_t *q)
{
    int i = set_find(q, A(0), A(1));
    if (i >= 0) qd_cf_array_remove(q, A(0), (uint32_t)i);
}
static void f_CFSetRemoveAllValues(qd_t *q) { if (type_of(q, A(0)) == TID_SET) qd_w32(q, A(0) + 8, 0); }
static void f_CFSetApplyFunction(qd_t *q)
{
    uint32_t s = A(0), fn = A(1), ctx = A(2);
    if (type_of(q, s) != TID_SET) return;
    for (uint32_t i = 0; i < qd_r32(q, s + 8); i++) {
        uint32_t args[2] = { qd_r32(q, qd_r32(q, s + 16) + 4 * i), ctx };
        qd_call(q, fn, 2, args);
    }
}

static void f_CFDictionaryCreate(qd_t *q)
{
    uint32_t d = qd_cf_dict(q);
    for (uint32_t i = 0; i < A(3); i++)
        qd_cf_dict_set(q, d, qd_r32(q, A(1) + 4 * i), qd_r32(q, A(2) + 4 * i));
    RET(d);
}
static void f_CFDictionaryCreateMutable(qd_t *q) { RET(qd_cf_dict(q)); }
static void f_CFDictionaryCreateMutableCopy(qd_t *q)
{
    uint32_t d = qd_cf_dict(q), s = A(2);
    if (type_of(q, s) == TID_DICT)
        for (uint32_t i = 0; i < qd_r32(q, s + 8); i++)
            qd_cf_dict_set(q, d, qd_r32(q, qd_r32(q, s + 16) + 4 * i), qd_r32(q, qd_r32(q, s + 20) + 4 * i));
    RET(d);
}
static void f_CFDictionaryGetValue(qd_t *q)
{
    if (type_of(q, A(0)) != TID_DICT) { RET(0); return; }
    int i = dict_find(q, A(0), A(1));
    RET(i < 0 ? 0 : qd_r32(q, qd_r32(q, A(0) + 20) + 4 * i));
}
static void f_CFDictionaryGetValueIfPresent(qd_t *q)
{
    if (type_of(q, A(0)) != TID_DICT) { RET(0); return; }
    int i = dict_find(q, A(0), A(1));
    if (i >= 0 && A(2)) qd_w32(q, A(2), qd_r32(q, qd_r32(q, A(0) + 20) + 4 * i));
    RET(i >= 0);
}
static void f_CFDictionaryContainsKey(qd_t *q) { RET(type_of(q, A(0)) == TID_DICT && dict_find(q, A(0), A(1)) >= 0); }
static void f_CFDictionaryGetCount(qd_t *q) { RET(type_of(q, A(0)) == TID_DICT ? qd_r32(q, A(0) + 8) : 0); }
static void f_CFDictionarySetValue(qd_t *q) { if (type_of(q, A(0)) == TID_DICT) qd_cf_dict_set(q, A(0), A(1), A(2)); }
static void f_CFDictionaryRemoveValue(qd_t *q)
{
    uint32_t d = A(0);
    int i = type_of(q, d) == TID_DICT ? dict_find(q, d, A(1)) : -1;
    if (i < 0) return;
    uint32_t n = qd_r32(q, d + 8), k = qd_r32(q, d + 16), v = qd_r32(q, d + 20);
    memmove(qd_ptr(q, k + 4 * i), qd_ptr(q, k + 4 * i + 4), 4 * (n - i - 1));
    memmove(qd_ptr(q, v + 4 * i), qd_ptr(q, v + 4 * i + 4), 4 * (n - i - 1));
    qd_w32(q, d + 8, n - 1);
}
static void f_CFDictionaryGetKeysAndValues(qd_t *q)
{
    uint32_t d = A(0), n = qd_r32(q, d + 8);
    for (uint32_t i = 0; i < n; i++) {
        if (A(1)) qd_w32(q, A(1) + 4 * i, qd_r32(q, qd_r32(q, d + 16) + 4 * i));
        if (A(2)) qd_w32(q, A(2) + 4 * i, qd_r32(q, qd_r32(q, d + 20) + 4 * i));
    }
}
static void f_CFDictionaryApplyFunction(qd_t *q)
{
    uint32_t d = A(0);
    for (uint32_t i = 0; i < qd_r32(q, d + 8); i++) {
        uint32_t args[3] = { qd_r32(q, qd_r32(q, d + 16) + 4 * i), qd_r32(q, qd_r32(q, d + 20) + 4 * i), A(2) };
        qd_call(q, A(1), 3, args);
    }
}

/* ---- data ---- */
static void f_CFDataCreate(qd_t *q)
{
    uint32_t o = new_obj(q, TID_DATA, 16), n = A(2), b = qd_malloc(q, n ? n : 4);
    if (n) memcpy(qd_ptr(q, b), qd_ptr(q, A(1)), n);
    qd_w32(q, o + 8, n);
    qd_w32(q, o + 12, b);
    RET(o);
}
static uint32_t data_obj(qd_t *q, const void *bytes, uint32_t n)
{
    uint32_t o = new_obj(q, TID_DATA, 16), b = qd_malloc(q, n ? n : 4);
    if (n) memcpy(qd_ptr(q, b), bytes, n);
    qd_w32(q, o + 8, n);
    qd_w32(q, o + 12, b);
    return o;
}
uint32_t qd_cf_data(qd_t *q, const void *bytes, uint32_t n) { return data_obj(q, bytes, n); }
/* (alloc, url, CFDataRef *data, CFDictionaryRef *properties, CFArrayRef desired, SInt32 *error): files only */
static void f_CFURLCreateDataAndPropertiesFromResource(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(1));
    FILE *f = p ? fopen(p, "rb") : NULL;
    if (A(3)) qd_w32(q, A(3), 0);
    if (!f) { if (A(5)) qd_w32(q, A(5), (uint32_t)-10); RET(0); return; }   /* kCFURLResourceNotFoundError */
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(n > 0 ? n : 1);
    n = b ? (long)fread(b, 1, n, f) : 0;
    fclose(f);
    if (A(2)) qd_w32(q, A(2), data_obj(q, b, (uint32_t)n));
    free(b);
    if (A(5)) qd_w32(q, A(5), 0);
    RET(1);
}
/* XML property lists are not parsed yet: callers get no list and handle it as a damaged file */
static void f_CFPropertyListCreateFromXMLData(qd_t *q)
{
    if (A(3)) qd_w32(q, A(3), qd_cf_string(q, "property lists are not supported"));
    RET(0);
}
static void f_CFDataGetLength(qd_t *q) { RET(type_of(q, A(0)) == TID_DATA ? qd_r32(q, A(0) + 8) : 0); }
static void f_CFDataGetBytePtr(qd_t *q) { RET(type_of(q, A(0)) == TID_DATA ? qd_r32(q, A(0) + 12) : 0); }
/* mutable data: the same object with the allocated size at +16 */
static void data_reserve(qd_t *q, uint32_t d, uint32_t need)
{
    uint32_t cap = qd_r32(q, d + 16);
    if (need <= cap) return;
    uint32_t ncap = cap * 2 > need ? cap * 2 : need + 64, nb = qd_malloc(q, ncap);
    memset(qd_ptr(q, nb), 0, ncap);
    if (qd_r32(q, d + 8)) memcpy(qd_ptr(q, nb), qd_ptr(q, qd_r32(q, d + 12)), qd_r32(q, d + 8));
    qd_w32(q, d + 12, nb);
    qd_w32(q, d + 16, ncap);
}
static void f_CFDataCreateMutable(qd_t *q)
{
    uint32_t o = new_obj(q, TID_DATA, 20);
    qd_w32(q, o + 8, 0); qd_w32(q, o + 12, 0); qd_w32(q, o + 16, 0);
    data_reserve(q, o, A(1) ? A(1) : 64);
    RET(o);
}
static void f_CFDataCreateMutableCopy(qd_t *q)
{
    uint32_t o = new_obj(q, TID_DATA, 20), n = type_of(q, A(2)) == TID_DATA ? qd_r32(q, A(2) + 8) : 0;
    qd_w32(q, o + 8, 0); qd_w32(q, o + 12, 0); qd_w32(q, o + 16, 0);
    data_reserve(q, o, n > A(1) ? n : A(1) ? A(1) : 64);
    if (n) memcpy(qd_ptr(q, qd_r32(q, o + 12)), qd_ptr(q, qd_r32(q, A(2) + 12)), n);
    qd_w32(q, o + 8, n);
    RET(o);
}
static void f_CFDataGetMutableBytePtr(qd_t *q) { f_CFDataGetBytePtr(q); }
static void f_CFDataSetLength(qd_t *q)
{
    if (type_of(q, A(0)) != TID_DATA) return;
    data_reserve(q, A(0), A(1));
    uint32_t old = qd_r32(q, A(0) + 8);
    if (A(1) > old) memset(qd_ptr(q, qd_r32(q, A(0) + 12) + old), 0, A(1) - old);
    qd_w32(q, A(0) + 8, A(1));
}
static void f_CFDataIncreaseLength(qd_t *q)
{
    if (type_of(q, A(0)) != TID_DATA) return;
    uint32_t n = qd_r32(q, A(0) + 8);
    q->p.cpu.gpr[4] = n + A(1);
    f_CFDataSetLength(q);
}
static void f_CFDataAppendBytes(qd_t *q)
{
    if (type_of(q, A(0)) != TID_DATA || !A(2)) return;
    uint32_t n = qd_r32(q, A(0) + 8);
    data_reserve(q, A(0), n + A(2));
    memmove(qd_ptr(q, qd_r32(q, A(0) + 12) + n), qd_ptr(q, A(1)), A(2));
    qd_w32(q, A(0) + 8, n + A(2));
}

/* ---- UUIDs ---- */
static uint32_t uuid_obj(qd_t *q, const uint8_t b[16])
{
    static uint32_t tab[64];
    static int n;
    for (int i = 0; i < n; i++)
        if (!memcmp(qd_ptr(q, tab[i] + 8), b, 16)) return tab[i];
    uint32_t o = new_obj(q, TID_UUID, 24);
    memcpy(qd_ptr(q, o + 8), b, 16);
    if (n < 64) tab[n++] = o;
    return o;
}
static void f_CFUUIDGetConstantUUIDWithBytes(qd_t *q)
{
    uint8_t b[16];
    for (int i = 0; i < 16; i++) b[i] = (uint8_t)A(1 + i);
    RET(uuid_obj(q, b));
}
static void f_CFUUIDGetUUIDBytes(qd_t *q)
{
    /* struct result: r3 points at the 16 bytes */
    uint32_t out = A(0), u = A(1);
    if (type_of(q, u) == TID_UUID) memcpy(qd_ptr(q, out), qd_ptr(q, u + 8), 16);
    else memset(qd_ptr(q, out), 0, 16);
}
/* attributed strings: the plain string (attributes are not kept) */
static void f_CFAttributedStringCreate(qd_t *q) { RET(A(1)); }
static void f_CFAttributedStringGetString(qd_t *q) { RET(A(0)); }
static void f_CFAttributedStringGetLength(qd_t *q) { const char *s = qd_cf_cstr(q, A(0)); RET(s ? (uint32_t)strlen(s) : 0); }
static void f_CFUUIDCreate(qd_t *q)     /* a random (version 4) UUID */
{
    uint8_t b[16];
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(b, 1, 16, f) != 16)
        for (int i = 0; i < 16; i++) b[i] = (uint8_t)rand();
    if (f) fclose(f);
    b[6] = (uint8_t)((b[6] & 0x0F) | 0x40);
    b[8] = (uint8_t)((b[8] & 0x3F) | 0x80);
    uint32_t o = new_obj(q, TID_UUID, 24);
    memcpy(qd_ptr(q, o + 8), b, 16);
    RET(o);
}
static void f_CFUUIDCreateString(qd_t *q)
{
    if (type_of(q, A(1)) != TID_UUID) { RET(0); return; }
    const uint8_t *b = qd_ptr(q, A(1) + 8);
    char s[40];
    snprintf(s, sizeof s, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", b[0], b[1], b[2], b[3],
             b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    RET(qd_cf_string(q, s));
}
static void f_CFUUIDCreateFromUUIDBytes(qd_t *q)
{
    /* CFUUIDBytes by value: 16 bytes in r4..r7 */
    uint8_t b[16];
    for (int i = 0; i < 4; i++) {
        uint32_t w = A(1 + i);
        b[4 * i] = (uint8_t)(w >> 24); b[4 * i + 1] = (uint8_t)(w >> 16); b[4 * i + 2] = (uint8_t)(w >> 8); b[4 * i + 3] = (uint8_t)w;
    }
    RET(uuid_obj(q, b));
}

/* ---- URLs and bundles: a path string ---- */
static uint32_t url_for(qd_t *q, const char *path, int dir)
{
    uint32_t o = new_obj(q, TID_URL, 16);
    qd_w32(q, o + 8, qd_strdup(q, path));
    qd_w32(q, o + 12, (uint32_t)dir);
    return o;
}
const char *qd_cf_url_path(qd_t *q, uint32_t url)
{
    uint32_t t = type_of(q, url);
    return t == TID_URL || t == TID_BUNDLE ? qd_str(q, qd_r32(q, url + 8)) : NULL;
}
static uint32_t main_bundle;
static char bundle_root[4096];
const char *qd_bundle_root(qd_t *q)
{
    if (!bundle_root[0]) {
        char b[4096];
        snprintf(b, sizeof b, "%s", q->exe_path ? q->exe_path : ".");
        char *m = strstr(b, ".app/Contents/MacOS/");
        if (m) m[4] = 0;
        else { char *s = strrchr(b, '/'); if (s) *s = 0; }
        snprintf(bundle_root, sizeof bundle_root, "%s", b);
    }
    return bundle_root;
}
static void f_CFBundleGetMainBundle(qd_t *q)
{
    if (!main_bundle) {
        main_bundle = new_obj(q, TID_BUNDLE, 16);
        qd_w32(q, main_bundle + 8, qd_strdup(q, qd_bundle_root(q)));
    }
    RET(main_bundle);
}
static void f_CFBundleGetBundleWithIdentifier(qd_t *q)
{
    /* system frameworks: a bundle object whose functions are our exports */
    const char *id = qd_cf_cstr(q, A(0));
    uint32_t o = new_obj(q, TID_BUNDLE, 16);
    char b[512];
    snprintf(b, sizeof b, "/System/Library/Frameworks/%s", id ? id : "?");
    qd_w32(q, o + 8, qd_strdup(q, b));
    RET(o);
}
static void f_CFBundleCreate(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(1));
    uint32_t o = new_obj(q, TID_BUNDLE, 16);
    qd_w32(q, o + 8, qd_strdup(q, p ? p : "/"));
    RET(o);
}
static void f_CFBundleCopyBundleURL(qd_t *q) { const char *p = qd_cf_url_path(q, A(0)); RET(p ? url_for(q, p, 1) : 0); }
static void f_CFBundleCopyResourcesDirectoryURL(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(0));
    char b[4096];
    snprintf(b, sizeof b, "%s/Contents/Resources", p ? p : ".");
    RET(url_for(q, b, 1));
}
static void f_CFBundleCopyPrivateFrameworksURL(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(0));
    char b[4096];
    snprintf(b, sizeof b, "%s/Contents/Frameworks", p ? p : ".");
    RET(url_for(q, b, 1));
}
static void f_CFBundleCopyBuiltInPlugInsURL(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(0));
    char b[4096];
    snprintf(b, sizeof b, "%s/Contents/PlugIns", p ? p : ".");
    RET(url_for(q, b, 1));
}
static void f_CFBundleCopyExecutableURL(qd_t *q) { RET(url_for(q, q->exe_path ? q->exe_path : "", 0)); }
static const char *user_lang(char *b, size_t n);
/* one resource directory: name.type, or with no name the first file of that type */
static int resource_in(const char *dir, const char *n, const char *t, char *out, size_t size)
{
    struct stat st;
    if (n && *n) {
        snprintf(out, size, "%s/%s%s%s", dir, n, t && *t ? "." : "", t ? t : "");
        return stat(out, &st) ? -1 : 0;
    }
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e;
    size_t tl = t ? strlen(t) : 0;
    int r = -1;
    while (r && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.' || (tl && (l <= tl + 1 || e->d_name[l - tl - 1] != '.' || strcmp(e->d_name + l - tl, t))))
            continue;
        snprintf(out, size, "%s/%s", dir, e->d_name);
        r = 0;
    }
    closedir(d);
    return r;
}
/* Resources (Contents/Resources, or Resources in a framework), then the user's, English and en localizations */
static int find_resource(const char *bundle, const char *n, const char *t, const char *sub, char *out, size_t size)
{
    char res[4096], dir[4096], lang[64];
    struct stat st;
    snprintf(res, sizeof res, "%s/Contents/Resources", bundle);
    if (stat(res, &st)) snprintf(res, sizeof res, "%s/Resources", bundle);
    if (stat(res, &st)) snprintf(res, sizeof res, "%s", bundle);     /* a flat bundle */
    const char *locs[] = { "", user_lang(lang, sizeof lang), "English", "en", "Base" };
    for (int i = 0; i < 5; i++) {
        if (i && !*locs[i]) continue;
        snprintf(dir, sizeof dir, "%s%s%s%s%s%s", res, i ? "/" : "", locs[i], i ? ".lproj" : "", sub && *sub ? "/" : "", sub ? sub : "");
        if (!resource_in(dir, n, t, out, size)) return 0;
    }
    return -1;
}
static void f_CFBundleCopyResourceURL(qd_t *q)
{
    /* bundle, name, type, subdir */
    const char *p = qd_cf_url_path(q, A(0)), *n = qd_cf_cstr(q, A(1)), *t = qd_cf_cstr(q, A(2)), *s = qd_cf_cstr(q, A(3));
    char b[4096];
    struct stat st;
    int r = find_resource(p ? p : ".", n, t, s, b, sizeof b);
    if (getenv("QRX_DARWIN_TRACE_FILES"))
        fprintf(stderr, "qrx-darwin: bundle resource %s: %s.%s in %s -> %s\n", p ? p : "?", n ? n : "", t ? t : "", s ? s : "", r ? "none" : b);
    RET(!r && !stat(b, &st) ? url_for(q, b, S_ISDIR(st.st_mode)) : 0);
}
static void f_CFBundleGetIdentifier(qd_t *q) { RET(qd_cf_string(q, "com.qrx.darwin.app")); }
/* a string value of a bundle's Info.plist (plain text search: the few keys programs read) */
static int info_string(const char *bundle, const char *key, char *out, size_t size)
{
    char path[4096], line[4096], want[300];
    snprintf(path, sizeof path, "%s/Contents/Info.plist", bundle);
    snprintf(want, sizeof want, "<key>%s</key>", key);
    FILE *f = fopen(path, "r");
    if (!f) {                           /* a framework: Resources/Info.plist at the top */
        snprintf(path, sizeof path, "%s/Resources/Info.plist", bundle);
        f = fopen(path, "r");
    }
    if (!f) return -1;
    int found = 0, r = -1;
    while (fgets(line, sizeof line, f)) {
        if (found) {
            char *a = strstr(line, "<string>"), *e = a ? strstr(a, "</string>") : NULL;
            if (a && e) { *e = 0; snprintf(out, size, "%s", a + 8); r = 0; }
            break;
        }
        if (strstr(line, want)) found = 1;
    }
    fclose(f);
    return r;
}
static void f_CFBundleGetValueForInfoDictionaryKey(qd_t *q)
{
    const char *k = qd_cf_cstr(q, A(1)), *p = qd_cf_url_path(q, A(0));
    char v[4096];
    RET(k && p && !info_string(p, k, v, sizeof v) ? qd_cf_string(q, v) : 0);
}
/* the PowerPC image of a bundle that ships its own code (Contents/MacOS/<CFBundleExecutable>),
 * loaded on first use; -1 for system frameworks (their functions are our exports) and the program */
static int bundle_image(qd_t *q, uint32_t bundle)
{
    if (type_of(q, bundle) != TID_BUNDLE || bundle == main_bundle) return -1;
    uint32_t slot = qd_r32(q, bundle + 12);
    if (slot) return (int)slot - 1 - 1;            /* 1: none, 2 + image otherwise */
    const char *p = qd_cf_url_path(q, bundle);
    char exe[512], path[4096];
    int idx = -1;
    char pb[4096];
    if (p) { snprintf(pb, sizeof pb, "%s", p); size_t l = strlen(pb); while (l > 1 && pb[l - 1] == '/') pb[--l] = 0; p = pb; }
    size_t pl = p ? strlen(p) : 0;
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: bundle code for %s\n", p ? p : "?");
    int have_exe = p && !info_string(p, "CFBundleExecutable", exe, sizeof exe);
    if (p && !have_exe && pl > 10 && !strcmp(p + pl - 10, ".framework")) {   /* no Info.plist: named after the framework */
        const char *b = strrchr(p, '/');
        snprintf(exe, sizeof exe, "%.*s", (int)(p + pl - 10 - (b ? b + 1 : p)), b ? b + 1 : p);
        have_exe = 1;
    }
    if (p && strncmp(p, "/System/", 8) && !strstr(p, "/System.framework") && have_exe) {
        snprintf(path, sizeof path, "%s/Contents/MacOS/%s", p, exe);
        if (access(path, R_OK))         /* a framework: the executable at the top */
            snprintf(path, sizeof path, "%s/%s", p, exe);
        idx = qd_load_bundle(q, path);
    }
    qd_w32(q, bundle + 12, (uint32_t)(idx + 2));
    return idx;
}
static void f_CFBundleGetFunctionPointerForName(qd_t *q)
{
    /* the bundle's own code, else OpenGL extension functions etc.: our exports */
    const char *n = qd_cf_cstr(q, A(1));
    char b[512];
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: function %s in bundle %x\n", n ? n : "?", A(0));
    if (!n) { RET(0); return; }
    snprintf(b, sizeof b, "_%s", n);
    int img = bundle_image(q, A(0));
    uint32_t own = img >= 0 ? qd_bundle_symbol(q, img, b) : 0;
    if (own) {
        if (!q->tv_lo[1]) { RET(own); return; }
        /* a CFM caller calls through a transition vector; Mach-O code does not use the TOC */
        uint32_t tv = qd_data_alloc(q, 8, 8);
        qd_w32(q, tv, own);
        qd_w32(q, tv + 4, 0);
        RET(tv);
        return;
    }
    char found[512];
    const qd_export_t *e = qd_lookup_gl(b, found, sizeof found);
    if (getenv("QRX_DARWIN_TRACE_FILES") || (!e && getenv("QRX_DARWIN_MISSING")))
        fprintf(stderr, "qrx-darwin: CFBundleGetFunctionPointerForName(%s, %s)%s\n", qd_cf_url_path(q, A(0)) ? qd_cf_url_path(q, A(0)) : "?", n, e ? "" : ": missing");
    /* a CFM program uses the pointer as a transition vector, as it does every function pointer */
    if (e && q->tv_lo[1]) { RET(qd_pef_symbol(q, b)); return; }
    RET(e && e->fn ? qd_stub_for(q, e->name, e->fn) : 0);
    (void)found;
}
static void f_CFBundleLoadExecutable(qd_t *q) { bundle_image(q, A(0)); RET(1); }

static void f_CFURLCreateWithFileSystemPath(qd_t *q)
{
    const char *p = qd_cf_cstr(q, A(1));
    RET(p ? url_for(q, p, (int)(A(3) & 0xFF)) : 0);
}
static void f_CFURLCreateFromFileSystemRepresentation(qd_t *q)
{
    char b[4096];
    uint32_t n = A(2) < sizeof b - 1 ? A(2) : sizeof b - 1;
    memcpy(b, qd_ptr(q, A(1)), n);
    b[n] = 0;
    RET(url_for(q, b, (int)(A(3) & 0xFF)));
}
static void f_CFURLGetFileSystemRepresentation(qd_t *q)
{
    /* url, resolveAgainstBase, buffer, maxBufLen */
    const char *p = qd_cf_url_path(q, A(0));
    if (!p || strlen(p) + 1 > A(3)) { RET(0); return; }
    strcpy((char *)qd_ptr(q, A(2)), p);
    RET(1);
}
/* CFURLCopyPath: the path, percent-escaped */
static void f_CFURLCopyPath(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(0));
    if (!p) { RET(0); return; }
    char b[4096 * 3];
    size_t k = 0;
    for (const unsigned char *c = (const unsigned char *)p; *c && k < sizeof b - 4; c++)
        if (isalnum(*c) || strchr("/-._~!$&'()*+,;=:@", *c)) b[k++] = (char)*c;
        else k += (size_t)snprintf(b + k, 4, "%%%02X", *c);
    b[k] = 0;
    RET(qd_cf_string(q, b));
}
static void f_CFURLCopyFileSystemPath(qd_t *q) { const char *p = qd_cf_url_path(q, A(0)); RET(p ? qd_cf_string(q, p) : 0); }
/* the URL as a string: file URLs get their scheme (a "Get": the string lives on with the URL) */
static void f_CFURLGetString(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(0));
    if (!p) { RET(0); return; }
    if (strstr(p, "://") || !strncmp(p, "about:", 6) || !strncmp(p, "mailto:", 7)) { RET(qd_cf_string(q, p)); return; }
    char *b = malloc(strlen(p) + 32);
    sprintf(b, "file://localhost%s%s", p[0] == '/' ? "" : "/", p);
    RET(qd_cf_string(q, b));
    free(b);
}
static void f_CFURLCreateCopyAppendingPathComponent(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(1)), *c = qd_cf_cstr(q, A(2));
    char b[4096];
    snprintf(b, sizeof b, "%s/%s", p ? p : "", c ? c : "");
    RET(url_for(q, b, (int)(A(3) & 0xFF)));
}
static void f_CFURLCreateCopyDeletingLastPathComponent(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(1));
    char b[4096];
    snprintf(b, sizeof b, "%s", p ? p : "/");
    size_t n = strlen(b);
    while (n > 1 && b[n - 1] == '/') b[--n] = 0;     /* "a/b/" -> "a" like "a/b" */
    char *s = strrchr(b, '/');
    if (s && s != b) *s = 0; else if (s) s[1] = 0;
    RET(url_for(q, b, 1));
}
int qd_fsref_from_path(qd_t *q, uint32_t ref, const char *path);   /* qd_carbon.c */
const char *qd_fsref_path(qd_t *q, uint32_t ref);
static void f_CFURLGetFSRef(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(0));
    RET(p && !qd_fsref_from_path(q, A(1), p));
}
static void f_CFURLCreateFromFSRef(qd_t *q)
{
    const char *p = qd_fsref_path(q, A(1));
    RET(p ? url_for(q, p, 0) : 0);
}

/* ---- generic ---- */
static void f_CFGetTypeID(qd_t *q) { RET(type_of(q, A(0))); }
#define TYPEID(name, id) static void f_##name(qd_t *q) { RET(id); }
TYPEID(CFStringGetTypeID, TID_STRING)
TYPEID(CFArrayGetTypeID, TID_ARRAY)
TYPEID(CFSetGetTypeID, TID_SET)
TYPEID(CFDictionaryGetTypeID, TID_DICT)
TYPEID(CFNumberGetTypeID, TID_NUMBER)
TYPEID(CFBooleanGetTypeID, TID_BOOLEAN)
TYPEID(CFDataGetTypeID, TID_DATA)
TYPEID(CFBundleGetTypeID, TID_BUNDLE)
TYPEID(CFURLGetTypeID, TID_URL)
TYPEID(CFUUIDGetTypeID, TID_UUID)
/* Quartz objects (qd_cg.c) count their references; our CF objects live for the process */
int qd_cg_refcount(qd_t *q, uint32_t h, int delta);
static void f_CFRetain(qd_t *q)
{
    if (!type_of(q, A(0)) && qd_objc_is_object(q, A(0))) qd_objc_retain(q, A(0));
    else qd_cg_refcount(q, A(0), 1);
    RET(A(0));
}
static void f_CFRelease(qd_t *q)
{
    if (!type_of(q, A(0)) && qd_objc_is_object(q, A(0))) qd_objc_release(q, A(0));
    else qd_cg_refcount(q, A(0), -1);
}
static void f_CFEqual(qd_t *q) { RET(cf_equal(q, A(0), A(1))); }
static void f_CFHash(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    uint32_t h = 5381;
    if (!s) { RET(A(0)); return; }
    while (*s) h = h * 33 + (uint8_t)*s++;
    RET(h);
}
static void f_CFShow(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    fprintf(stderr, "%s\n", s ? s : "<CFType>");
}
static void f_CFCopyDescription(qd_t *q) { const char *s = qd_cf_cstr(q, A(0)); RET(qd_cf_string(q, s ? s : "<CFType>")); }
static void f_CFAbsoluteTimeGetCurrent(qd_t *q)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    qd_fret(q, (double)ts.tv_sec - 978307200.0 + ts.tv_nsec / 1e9);
}

/* preferences: a flat file per application under the user's Library/Preferences is later work;
 * programs fall back to their defaults */
/* the user's language: QRX_DARWIN_LANG ("de", "fr", ...), else the host's LANG, else English */
/* The language and region of QRX OS One (QRX Settings, Language & Region: the guest's
 * Prefs/Env-Archive/Sys/locale.prefs under QRX_SYSROOT, else LANG; tools/qrxlocale), the same as
 * Windows, Linux and Amiga programs get. QRX_DARWIN_LANG ("fr") overrides the language. */
static const qrx_syslocale_t *sys_locale(void)
{
    static qrx_syslocale_t l;
    static int done;
    if (!done) {
        const char *o = getenv("QRX_DARWIN_LANG");
        qrx_syslocale_get(&l);
        if (o && *o) {
            qrx_syslocale_t x;
            memset(&x, 0, sizeof x);
            x.metric = x.monday_first = -1;
            if (qrx_syslocale_from_posix(&x, o)) l = x;
        }
        done = 1;
    }
    return &l;
}
static const char *user_lang(char *b, size_t n)
{
    snprintf(b, n, "%s", sys_locale()->iso);
    return b;
}
static void f_CFPreferencesCopyAppValue(qd_t *q)
{
    const char *k = qd_cf_cstr(q, A(0));
    if (k && !strcmp(k, "AppleLanguages")) {
        char b[16];
        uint32_t a = qd_cf_array(q);
        qd_cf_array_append(q, a, qd_cf_string(q, user_lang(b, sizeof b)));
        if (strcmp(b, "en")) qd_cf_array_append(q, a, qd_cf_string(q, "en"));
        RET(a); return;
    }
    if (k && !strcmp(k, "AppleLocale")) {
        char id[32];
        snprintf(id, sizeof id, "%s_%s", sys_locale()->iso, sys_locale()->country);
        RET(qd_cf_string(q, id)); return;
    }
    RET(0);
}
/* CFLocale: the current locale as a dictionary of its standard keys (keys in either the
 * "locale:..." spelling CF uses or the kCFLocale... name) */
static uint32_t cur_locale;
static void f_CFLocaleCopyCurrent(qd_t *q)
{
    if (!cur_locale) {
        const qrx_syslocale_t *sl = sys_locale();
        const char *b = sl->iso, *cc = sl->country;
        char id[32], sign[8];
        snprintf(id, sizeof id, "%s_%s", b, cc);
        snprintf(sign, sizeof sign, "%s", !strcmp(sl->currency, "EUR") ? "\xe2\x82\xac" : !strcmp(sl->currency_sign, "\xa3") ? "\xc2\xa3" : sl->currency_sign);   /* UTF-8 */
        uint32_t d = qd_cf_dict(q);
        const char *kv[][2] = {
            { "locale:id", id }, { "kCFLocaleIdentifierKey", id },
            { "locale:language code", b }, { "kCFLocaleLanguageCodeKey", b },
            { "locale:country code", cc }, { "kCFLocaleCountryCodeKey", cc },
            { "locale:decimal separator", sl->decimal }, { "kCFLocaleDecimalSeparatorKey", sl->decimal },
            { "locale:grouping separator", sl->group }, { "kCFLocaleGroupingSeparatorKey", sl->group },
            { "locale:currency symbol", sign }, { "kCFLocaleCurrencySymbolKey", sign },
            { "locale:currency code", sl->currency }, { "kCFLocaleCurrencyCodeKey", sl->currency },
        };
        for (size_t i = 0; i < sizeof kv / sizeof kv[0]; i++)
            qd_cf_dict_set(q, d, qd_cf_string(q, kv[i][0]), qd_cf_string(q, kv[i][1]));
        qd_cf_dict_set(q, d, qd_cf_string(q, "locale:uses metric system"), qd_cf_bool(q, sl->metric));
        cur_locale = d;
    }
    RET(cur_locale);
}
static void f_CFLocaleGetValue(qd_t *q)
{
    const char *k = qd_cf_cstr(q, A(1));
    RET(A(0) && k ? qd_cf_dict_get(q, A(0), k) : 0);
}
static void f_CFLocaleGetIdentifier(qd_t *q) { RET(A(0) ? qd_cf_dict_get(q, A(0), "locale:id") : 0); }
static void f_CFLocaleCreate(qd_t *q) { f_CFLocaleCopyCurrent(q); }
/* CFDateFormatter: the date and time styles (none 0, short 1, medium 2, long 3, full 4) through strftime */
#define TID_DATEFMT 0x44464D54u
static void f_CFDateFormatterCreate(qd_t *q)   /* (alloc, locale, dateStyle, timeStyle) */
{
    uint32_t o = new_obj(q, TID_DATEFMT, 16);
    qd_w32(q, o + 8, A(2));
    qd_w32(q, o + 12, A(3));
    RET(o);
}
static void f_CFDateFormatterCreateStringWithAbsoluteTime(qd_t *q)   /* (alloc, formatter, CFAbsoluteTime in f1) */
{
    uint32_t f = A(1);
    int ds = f ? (int)qd_r32(q, f + 8) : 2, ts = f ? (int)qd_r32(q, f + 12) : 2;
    time_t t = (time_t)(qd_farg(q, 0) + 978307200.0);
    struct tm tm;
    localtime_r(&t, &tm);
    char fmt[64] = "", out[128];
    static const char *dfmt[] = { "", "%m/%d/%y", "%b %e, %Y", "%B %e, %Y", "%A, %B %e, %Y" };
    static const char *tfmt[] = { "", "%l:%M %p", "%l:%M:%S %p", "%l:%M:%S %p %Z", "%l:%M:%S %p %Z" };
    if (ds < 0 || ds > 4) ds = 2;
    if (ts < 0 || ts > 4) ts = 2;
    snprintf(fmt, sizeof fmt, "%s%s%s", dfmt[ds], ds && ts ? " " : "", tfmt[ts]);
    strftime(out, sizeof out, fmt, &tm);
    RET(qd_cf_string(q, out));
}
static void f_CFDateFormatterSetFormat(qd_t *q) { (void)q; }
static void f_CFPreferencesSetAppValue(qd_t *q) { (void)q; }
static void f_CFPreferencesAppSynchronize(qd_t *q) { RET(1); }
static void f_CFPreferencesGetAppBooleanValue(qd_t *q) { if (A(2)) *qd_ptr(q, A(2)) = 0; RET(0); }
static void f_CFPreferencesGetAppIntegerValue(qd_t *q) { if (A(2)) *qd_ptr(q, A(2)) = 0; RET(0); }

/* run loop: nothing runs in it yet */
static void f_CFRunLoopGetCurrent(qd_t *q) { RET(0x51524C50); }
/* CFRunLoopRunInMode(mode, seconds in f1, returnAfterSourceHandled): one pass of timers and events */
static void f_CFRunLoopRunInMode(qd_t *q)
{
    double secs = qd_farg(q, 0);
    qd_ns_run_once(q, secs > 0 ? secs : 0);
    RET(3);                                 /* kCFRunLoopRunTimedOut */
}
/* run loop sources: kept nowhere (the sources programs add here never fire) */
static void f_CFRunLoopAddSource(qd_t *q) { (void)q; }
static void f_CFRunLoopRemoveSource(qd_t *q) { (void)q; }
static void f_CFRunLoopContainsSource(qd_t *q) { RET(0); }


/* ---- run loop timers: CFRunLoopTimerCreate(alloc, fireDate, interval, flags, order, callout, context) ----
 * the doubles take GPR words too: fireDate A(1..2), interval A(3..4), flags A(5), order A(6), callout A(7), context A(8) */
enum { TID_TIMER = 42, TID_RSTREAM = 38 };
typedef struct { uint32_t obj, callout, info; double fire, interval; int added, valid; } cftmr_t;
static cftmr_t *cftmrs;
static int ncftmrs, capcftmrs;
static double cf_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec - 978307200.0 + ts.tv_nsec / 1e9;
}
static cftmr_t *cftmr_of(uint32_t o)
{
    for (int i = 0; i < ncftmrs; i++) if (cftmrs[i].obj == o) return &cftmrs[i];
    return NULL;
}
static void f_CFRunLoopTimerCreate(qd_t *q)
{
    if (ncftmrs == capcftmrs) { capcftmrs = capcftmrs ? 2 * capcftmrs : 32; cftmrs = realloc(cftmrs, capcftmrs * sizeof *cftmrs); }
    cftmr_t *t = &cftmrs[ncftmrs++];
    memset(t, 0, sizeof *t);
    t->obj = new_obj(q, TID_TIMER, 12);
    t->fire = qd_farg(q, 0);
    t->interval = qd_farg(q, 1);
    t->callout = A(7);
    t->info = A(8) ? qd_r32(q, A(8) + 4) : 0;
    t->valid = 1;
    RET(t->obj);
}
static void f_CFRunLoopAddTimer(qd_t *q) { cftmr_t *t = cftmr_of(A(1)); if (t) t->added = 1; }
static void f_CFRunLoopRemoveTimer(qd_t *q) { cftmr_t *t = cftmr_of(A(1)); if (t) t->added = 0; }
static void f_CFRunLoopTimerInvalidate(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); if (t) t->valid = 0; }
static void f_CFRunLoopTimerIsValid(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); RET(t && t->valid); }
static void f_CFRunLoopTimerSetNextFireDate(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); if (t) t->fire = qd_farg(q, 0); }
static void f_CFRunLoopTimerGetNextFireDate(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); qd_fret(q, t ? t->fire : 0); }
static void f_CFRunLoopTimerGetInterval(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); qd_fret(q, t ? t->interval : 0); }
static void f_CFRunLoopTimerGetTypeID(qd_t *q) { RET(TID_TIMER); }
/* fire the CF timers that are due; returns the seconds until the next one (at most max) */
double qd_cf_run_timers(qd_t *q, double max)
{
    static int busy;
    double t = cf_now(), next = max;
    if (busy) return max;
    busy = 1;
    for (int i = 0; i < ncftmrs; i++) {
        cftmr_t *e = &cftmrs[i];
        if (!e->valid || !e->added || e->fire > t) continue;
        if (e->interval > 0) { e->fire += e->interval; if (e->fire < t) e->fire = t + e->interval; }
        else e->added = 0, e->valid = 0;
        uint32_t a[2] = { e->obj, e->info }, fn = e->callout;
        if (fn) qd_call(q, fn, 2, a);
        e = NULL;                       /* the callout may have created timers (realloc) */
    }
    for (int i = 0; i < ncftmrs; i++)
        if (cftmrs[i].valid && cftmrs[i].added && cftmrs[i].fire - t < next) next = cftmrs[i].fire - t;
    busy = 0;
    return next < 0 ? 0 : next;
}


/* ---- run loop observers: CFRunLoopObserverCreate(alloc, activities, repeats, order, callout, context) ----
 * they hear kCFRunLoopBeforeTimers (2), kCFRunLoopBeforeWaiting (0x20) and kCFRunLoopAfterWaiting (0x40)
 * from each pass of the run loop (qd_ns_run_once) */
enum { TID_OBSERVER = 43 };
typedef struct { uint32_t obj, activities, callout, info; int repeats, added, valid; } cfobs_t;
static cfobs_t *cfobs;
static int ncfobs, capcfobs;
static cfobs_t *obs_of(uint32_t o) { for (int i = 0; i < ncfobs; i++) if (cfobs[i].obj == o) return &cfobs[i]; return NULL; }
static void f_CFRunLoopObserverCreate(qd_t *q)
{
    if (ncfobs == capcfobs) { capcfobs = capcfobs ? 2 * capcfobs : 16; cfobs = realloc(cfobs, capcfobs * sizeof *cfobs); }
    cfobs_t *o = &cfobs[ncfobs++];
    memset(o, 0, sizeof *o);
    o->obj = new_obj(q, TID_OBSERVER, 12);
    o->activities = A(1);
    o->repeats = A(2) & 0xFF;
    o->callout = A(4);
    o->info = A(5) ? qd_r32(q, A(5) + 4) : 0;
    o->valid = 1;
    RET(o->obj);
}
static void f_CFRunLoopAddObserver(qd_t *q) { cfobs_t *o = obs_of(A(1)); if (o) o->added = 1; }
static void f_CFRunLoopRemoveObserver(qd_t *q) { cfobs_t *o = obs_of(A(1)); if (o) o->added = 0; }
static void f_CFRunLoopObserverInvalidate(qd_t *q) { cfobs_t *o = obs_of(A(0)); if (o) o->valid = 0; }
static void f_CFRunLoopObserverIsValid(qd_t *q) { cfobs_t *o = obs_of(A(0)); RET(o && o->valid); }
static void f_CFRunLoopObserverGetActivities(qd_t *q) { cfobs_t *o = obs_of(A(0)); RET(o ? o->activities : 0); }
static void f_CFRunLoopObserverGetTypeID(qd_t *q) { RET(TID_OBSERVER); }
void qd_cf_run_observers(qd_t *q, uint32_t activity)
{
    static int busy;
    if (busy || !ncfobs) return;
    busy = 1;
    for (int i = 0; i < ncfobs; i++) {
        if (!cfobs[i].valid || !cfobs[i].added || !(cfobs[i].activities & activity) || !cfobs[i].callout) continue;
        uint32_t a[3] = { cfobs[i].obj, activity, cfobs[i].info }, fn = cfobs[i].callout;
        if (!cfobs[i].repeats) cfobs[i].valid = 0;
        qd_call(q, fn, 3, a);
    }
    busy = 0;
}

/* ---- read streams on files: CFReadStreamCreateWithFile(alloc, url) ---- */
static void f_CFReadStreamCreateWithFile(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(1));
    if (!p) { RET(0); return; }
    if (!strncmp(p, "file://localhost", 16)) p += 16;
    else if (!strncmp(p, "file://", 7)) p += 7;
    uint32_t o = new_obj(q, TID_RSTREAM, 24);
    char hb[4096];
    qd_w32(q, o + 8, qd_strdup(q, qd_host_path(q, p, hb, sizeof hb)));
    qd_w32(q, o + 12, (uint32_t)-1);
    RET(o);
}
static void f_CFReadStreamOpen(qd_t *q)
{
    uint32_t o = A(0);
    if (type_of(q, o) != TID_RSTREAM) { RET(0); return; }
    int fd = open(qd_str(q, qd_r32(q, o + 8)), O_RDONLY);
    qd_w32(q, o + 12, (uint32_t)fd);
    qd_w32(q, o + 16, fd < 0 ? 7 : 2);     /* kCFStreamStatusError / Open */
    RET(fd >= 0);
}
static void f_CFReadStreamRead(qd_t *q)
{
    uint32_t o = A(0);
    if (type_of(q, o) != TID_RSTREAM || (int32_t)qd_r32(q, o + 12) < 0) { RET((uint32_t)-1); return; }
    ssize_t n = read((int)qd_r32(q, o + 12), qd_ptr(q, A(1)), A(2));
    if (n == 0) qd_w32(q, o + 16, 5);      /* kCFStreamStatusAtEnd */
    RET((uint32_t)(n < 0 ? -1 : n));
}
static void f_CFReadStreamClose(qd_t *q)
{
    uint32_t o = A(0);
    if (type_of(q, o) != TID_RSTREAM) return;
    if ((int32_t)qd_r32(q, o + 12) >= 0) close((int)qd_r32(q, o + 12));
    qd_w32(q, o + 12, (uint32_t)-1);
    qd_w32(q, o + 16, 6);                  /* kCFStreamStatusClosed */
}
static void f_CFReadStreamGetStatus(qd_t *q) { RET(type_of(q, A(0)) == TID_RSTREAM ? qd_r32(q, A(0) + 16) : 7); }
static void f_CFReadStreamHasBytesAvailable(qd_t *q) { RET(type_of(q, A(0)) == TID_RSTREAM && qd_r32(q, A(0) + 16) == 2); }
static void f_CFReadStreamGetError(qd_t *q) { uint32_t r = A(0); qd_w32(q, r, 0); qd_w32(q, r + 4, 0); }
static void f_CFReadStreamSetProperty(qd_t *q) { RET(1); }
static void f_CFReadStreamCopyProperty(qd_t *q) { RET(0); }
static void f_CFReadStreamSetClient(qd_t *q) { RET(0); }
static void f_CFReadStreamScheduleWithRunLoop(qd_t *q) { (void)q; }
static void f_CFReadStreamUnscheduleFromRunLoop(qd_t *q) { (void)q; }
static void f_CFReadStreamGetTypeID(qd_t *q) { RET(TID_RSTREAM); }

/* ---- more strings and URLs ---- */
static void f_CFStringCreateWithFormatAndArguments(qd_t *q)
{
    const char *fmt = qd_cf_cstr(q, A(2));
    if (!fmt) { RET(0); return; }
    char *s = qd_format_objc(q, fmt, 0, A(3));
    RET(qd_cf_string(q, s ? s : ""));
    free(s);
}
static void f_CFStringTrimWhitespace(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    if (!s) return;
    size_t n = strlen(s), a = 0;
    while (a < n && isspace((unsigned char)s[a])) a++;
    while (n > a && isspace((unsigned char)s[n - 1])) n--;
    char *c = strndup(s + a, n - a);
    qd_cf_string_set(q, A(0), c, n - a);
    free(c);
}
static const struct { uint32_t enc, ns; const char *iana; } enc_tab[] = {
    { 0x08000100, 4, "utf-8" }, { 0, 30, "macintosh" }, { 0x0201, 5, "iso-8859-1" }, { 0x0500, 12, "windows-1252" },
    { 0x0600, 1, "us-ascii" }, { 0x0100, 10, "utf-16" }, { 0x10000100, 0x90000100, "utf-16be" },
    { 0x14000100, 0x94000100, "utf-16le" }, { 0x0A01, 8, "shift_jis" }, { 0x0921, 3, "euc-jp" },
    { 0x0820, 21, "iso-2022-jp" }, { 0x0631, 0x80000631, "gb2312" }, { 0x0632, 0x80000632, "gbk" },
    { 0x0A03, 0x80000A03, "big5" }, { 0x0940, 0x80000940, "euc-kr" }, { 0x0A02, 0x80000A02, "koi8-r" },
    { 0x0202, 9, "iso-8859-2" }, { 0x020F, 0x8000020F, "iso-8859-15" }, { 0x0501, 15, "windows-1250" },
    { 0x0502, 11, "windows-1251" }, { 0x0503, 13, "windows-1253" }, { 0x0504, 14, "windows-1254" },
    { 0x0205, 0x80000205, "iso-8859-5" }, { 0x0207, 0x80000207, "iso-8859-7" },
};
#define ENC_N (sizeof enc_tab / sizeof enc_tab[0])
static void f_CFStringConvertEncodingToIANACharSetName(qd_t *q)
{
    for (unsigned i = 0; i < ENC_N; i++)
        if (enc_tab[i].enc == A(0)) { RET(qd_cf_string(q, enc_tab[i].iana)); return; }
    RET(0);
}
static void f_CFStringConvertIANACharSetNameToEncoding(qd_t *q)
{
    const char *n = qd_cf_cstr(q, A(0));
    if (n) {
        if (!strcasecmp(n, "latin1") || !strcasecmp(n, "iso_8859-1")) { RET(0x0201); return; }
        if (!strcasecmp(n, "utf8")) { RET(0x08000100); return; }
        if (!strcasecmp(n, "x-mac-roman")) { RET(0); return; }
        if (!strcasecmp(n, "sjis") || !strcasecmp(n, "x-sjis")) { RET(0x0A01); return; }
        for (unsigned i = 0; i < ENC_N; i++)
            if (!strcasecmp(enc_tab[i].iana, n)) { RET(enc_tab[i].enc); return; }
    }
    RET(0xFFFFFFFFu);    /* kCFStringEncodingInvalidId */
}
static void f_CFStringConvertEncodingToNSStringEncoding(qd_t *q)
{
    for (unsigned i = 0; i < ENC_N; i++)
        if (enc_tab[i].enc == A(0)) { RET(enc_tab[i].ns); return; }
    RET(A(0) == 0xFFFFFFFFu ? 0 : 0x80000000u | A(0));
}
static void f_CFStringConvertNSStringEncodingToEncoding(qd_t *q)
{
    for (unsigned i = 0; i < ENC_N; i++)
        if (enc_tab[i].ns == A(0)) { RET(enc_tab[i].enc); return; }
    RET(A(0) & 0x80000000u ? A(0) & 0x7FFFFFFFu : 0xFFFFFFFFu);
}
/* the URL text as CFURLGetString gives it, malloc'd */
static char *url_text(qd_t *q, uint32_t u)
{
    const char *p = qd_cf_url_path(q, u);
    if (!p) return NULL;
    if (strstr(p, "://") || (strchr(p, ':') && p[0] != '/')) return strdup(p);
    char *b = malloc(strlen(p) + 32);
    sprintf(b, "file://localhost%s%s", p[0] == '/' ? "" : "/", p);
    return b;
}
/* CFURLGetBytes(url, buffer, length): bytes needed when buffer is NULL, -1 when it is too small */
static void f_CFURLGetBytes(qd_t *q)
{
    char *t = url_text(q, A(0));
    uint32_t n = t ? (uint32_t)strlen(t) : 0;
    if (!A(1)) RET(n);
    else if (A(2) < n) RET(0xFFFFFFFFu);
    else { memcpy(qd_ptr(q, A(1)), t, n); RET(n); }
    free(t);
}
/* CFURLGetByteRangeForComponent(url, component, CFRange *withSeparators) -> CFRange in r3:r4 */
static void f_CFURLGetByteRangeForComponent(qd_t *q)
{
    char *t = url_text(q, A(0));
    long loc = -1, len = 0, sloc = -1, slen = 0;
    if (t) {
        size_t n = strlen(t);
        const char *colon = strchr(t, ':');
        long sch = colon && colon != t ? colon - t : -1;                  /* scheme end */
        long hs = -1, he = -1;                                            /* authority */
        long ps = sch >= 0 ? sch + 1 : 0;
        if (sch >= 0 && t[sch + 1] == '/' && t[sch + 2] == '/') {
            hs = sch + 3;
            he = hs;
            while (t[he] && t[he] != '/' && t[he] != '?' && t[he] != '#') he++;
            ps = he;
        }
        long qs = -1, fs = -1, pe;
        const char *hash = strchr(t + ps, '#');
        if (hash) fs = hash - t + 1;
        const char *qm = strchr(t + ps, '?');
        if (qm && (!hash || qm < hash)) qs = qm - t + 1;
        pe = qs >= 0 ? qs - 1 : fs >= 0 ? fs - 1 : (long)n;
        long us = -1, ue = -1, hos = hs, hoe = he, po = -1, poe = -1;
        if (hs >= 0) {
            for (long k = hs; k < he; k++) if (t[k] == '@') { us = hs; ue = k; hos = k + 1; }
            for (long k = hoe - 1; k >= hos && t[k] != ']'; k--) if (t[k] == ':') { po = k + 1; poe = hoe; hoe = k; break; }
        }
        switch (A(1)) {
        case 1: if (sch >= 0) { loc = 0; len = sch; sloc = 0; slen = sch + 1; } break;                       /* scheme */
        case 2: if (hs >= 0) { loc = hs; len = he - hs; sloc = hs - 2; slen = len + 2; } break;              /* net location */
        case 3: loc = ps; len = pe - ps; sloc = loc; slen = len; break;                                       /* path */
        case 4: if (sch >= 0) { loc = sch + 1; len = (long)n - loc; sloc = loc - 1; slen = len + 1; } break;  /* resource specifier */
        case 5: case 7: if (us >= 0) { loc = us; len = ue - us; sloc = loc; slen = len + 1; } break;          /* user (info) */
        case 8: if (hos >= 0) { loc = hos; len = hoe - hos; sloc = loc - (us >= 0 ? 1 : 2); slen = len + (loc - sloc); } break;
        case 9: if (po >= 0) { loc = po; len = poe - po; sloc = loc - 1; slen = len + 1; } break;             /* port */
        case 11: if (qs >= 0) { loc = qs; len = (fs >= 0 ? fs - 1 : (long)n) - qs; sloc = loc - 1; slen = len + 1; } break;
        case 12: if (fs >= 0) { loc = fs; len = (long)n - fs; sloc = loc - 1; slen = len + 1; } break;
        default: break;
        }
        free(t);
    }
    if (A(2)) { qd_w32(q, A(2), (uint32_t)sloc); qd_w32(q, A(2) + 4, (uint32_t)slen); }
    q->p.cpu.gpr[3] = (uint32_t)loc;
    q->p.cpu.gpr[4] = (uint32_t)len;
}
/* CFURLCreateAbsoluteURLWithBytes(alloc, bytes, length, encoding, baseURL, useCompatibilityMode) */
static void f_CFURLCreateAbsoluteURLWithBytes(qd_t *q)
{
    size_t n = A(2);
    char *s = malloc(n + 1);
    memcpy(s, qd_ptr(q, A(1)), n);
    s[n] = 0;
    const char *base = A(4) ? qd_cf_url_path(q, A(4)) : NULL;
    if (!strstr(s, ":") && base) {
        char *b = malloc(strlen(base) + n + 2);
        strcpy(b, base);
        if (s[0] == '/') { char *h = strstr(b, "://"); char *sl = h ? strchr(h + 3, '/') : NULL; if (sl) *sl = 0; else if (!h) b[0] = 0; }
        else { char *sl = strrchr(b, '/'); if (sl) sl[1] = 0; }
        strcat(b, s);
        free(s);
        s = b;
    }
    RET(url_for(q, s, 0));
    free(s);
}
static void f_CFURLCreateWithBytes(qd_t *q)
{
    size_t n = A(2);
    char *s = strndup((const char *)qd_ptr(q, A(1)), n);
    RET(url_for(q, s, 0));
    free(s);
}
static void f_CFURLCreateWithString(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(1));
    RET(s ? url_for(q, s, 0) : 0);
}
/* CFCopySearchPathForDirectoriesInDomains(directory, domainMask, expandTilde): the user's folders */
static void f_CFCopySearchPathForDirectoriesInDomains(qd_t *q)
{
    uint32_t arr = qd_cf_array(q);
    const char *sub = NULL;
    switch (A(0)) {
    case 5: sub = "Library"; break;
    case 12: sub = "Desktop"; break;
    case 13: sub = "Library/Caches"; break;
    case 14: sub = "Library/Application Support"; break;
    case 9: sub = "Documents"; break;
    case 15: sub = "Downloads"; break;
    case 17: sub = "Movies"; break;
    case 18: sub = "Music"; break;
    case 19: sub = "Pictures"; break;
    }
    if (sub && (A(1) & 1)) {
        char b[4096];
        snprintf(b, sizeof b, "%s/%s", A(2) ? qd_ns_home() : "~", sub);
        qd_cf_array_append(q, arr, url_for(q, b, 1));
    }
    RET(arr);
}
static void f_CFURLProtocolRegisterImplementation(qd_t *q) { RET(1); }


/* ---- write streams into memory: CFWriteStreamCreateWithAllocatedBuffers(alloc, bufferAllocator) ---- */
enum { TID_WSTREAM = 39 };
static void f_CFWriteStreamCreateWithAllocatedBuffers(qd_t *q)
{
    uint32_t o = new_obj(q, TID_WSTREAM, 20);
    qd_w32(q, o + 8, qd_cf_data(q, "", 0));
    RET(o);
}
static void f_CFWriteStreamOpen(qd_t *q) { if (type_of(q, A(0)) == TID_WSTREAM) qd_w32(q, A(0) + 12, 2); RET(type_of(q, A(0)) == TID_WSTREAM); }
static void f_CFWriteStreamWrite(qd_t *q)
{
    uint32_t o = A(0), n = A(2);
    if (type_of(q, o) != TID_WSTREAM) { RET((uint32_t)-1); return; }
    uint32_t d = qd_r32(q, o + 8), len = qd_cf_data_len(q, d), p = qd_malloc(q, len + n + 1);
    if (len) memcpy(qd_ptr(q, p), qd_ptr(q, qd_cf_data_ptr(q, d)), len);
    memcpy(qd_ptr(q, p + len), qd_ptr(q, A(1)), n);
    qd_cf_data_set(q, d, p, len + n);
    RET(n);
}
static void f_CFWriteStreamClose(qd_t *q) { if (type_of(q, A(0)) == TID_WSTREAM) qd_w32(q, A(0) + 12, 6); }
static void f_CFWriteStreamGetStatus(qd_t *q) { RET(type_of(q, A(0)) == TID_WSTREAM ? qd_r32(q, A(0) + 12) : 7); }
static void f_CFWriteStreamCanAcceptBytes(qd_t *q) { RET(type_of(q, A(0)) == TID_WSTREAM); }
/* the only property: kCFStreamPropertyDataWritten */
static void f_CFWriteStreamCopyProperty(qd_t *q)
{
    if (type_of(q, A(0)) != TID_WSTREAM) { RET(0); return; }
    uint32_t d = qd_r32(q, A(0) + 8);
    RET(qd_cf_data(q, qd_ptr(q, qd_cf_data_ptr(q, d)), qd_cf_data_len(q, d)));
}
static void f_CFWriteStreamSetProperty(qd_t *q) { RET(0); }
static void f_CFWriteStreamGetTypeID(qd_t *q) { RET(TID_WSTREAM); }
/* CFPropertyListCreateFromStream(alloc, stream, length, options, format*, errorString*): reads it all */
static void f_CFPropertyListCreateFromStream(qd_t *q)
{
    uint32_t o = A(1), want = A(2);
    if (type_of(q, o) != TID_RSTREAM || (int32_t)qd_r32(q, o + 12) < 0) { if (A(5)) qd_w32(q, A(5), qd_cf_string(q, "stream not open")); RET(0); return; }
    size_t n = 0, cap = 65536;
    uint8_t *b = malloc(cap);
    ssize_t k;
    while ((!want || n < want) && (k = read((int)qd_r32(q, o + 12), b + n, cap - n)) > 0) {
        n += (size_t)k;
        if (n == cap) b = realloc(b, cap *= 2);
    }
    uint32_t r = n ? qd_plist_parse(q, b, n) : 0;
    free(b);
    if (A(4)) qd_w32(q, A(4), 100);          /* kCFPropertyListXMLFormat_v1_0 */
    if (!r && A(5)) qd_w32(q, A(5), qd_cf_string(q, "cannot parse the property list"));
    RET(r);
}
/* CFURLCreatePropertyFromResource(alloc, url, property, errorCode*): file properties are not offered */
static void f_CFURLCreatePropertyFromResource(qd_t *q) { if (A(3)) qd_w32(q, A(3), (uint32_t)-15); RET(0); }   /* kCFURLPropertyKeyUnavailableError */

/* no garbage collector: objects stay retained */
static void f_CFMakeCollectable(qd_t *q) { RET(A(0)); }
/* custom allocators: the default one does */
static void f_CFAllocatorCreate(qd_t *q) { RET(0); }

#define X(n) { "_" #n, f_##n }
const qd_export_t qd_corefoundation[] = {
    X(CFMakeCollectable), X(CFAllocatorCreate), X(CFStringCompareWithOptions), X(CFStringGetFileSystemRepresentation),
    X(CFStringGetMaximumSizeOfFileSystemRepresentation), X(CFStringGetMaximumSizeForEncoding),
    { "_CFStringCreateWithCStringNoCopy", f_CFStringCreateWithCString },
    { "___CFConstantStringClassReference", NULL, 64, isa_init },
    { "_kCFAllocatorDefault", NULL, 4 }, { "_kCFAllocatorSystemDefault", NULL, 4 }, { "_kCFAllocatorMalloc", NULL, 4 },
    { "_kCFAllocatorNull", NULL, 4 }, { "_kCFBooleanTrue", NULL, 4, true_init }, { "_kCFBooleanFalse", NULL, 4, false_init }, { "_kCFNull", NULL, 4, null_init },
    { "_kCFTypeArrayCallBacks", NULL, 32 }, { "_kCFTypeDictionaryKeyCallBacks", NULL, 32 },
    { "_kCFTypeDictionaryValueCallBacks", NULL, 32 }, { "_kCFCopyStringDictionaryKeyCallBacks", NULL, 32 },
    { "_kCFRunLoopDefaultMode", NULL, 4 }, { "_kCFRunLoopCommonModes", NULL, 4 },
    { "_kCFPreferencesCurrentApplication", NULL, 4 }, { "_kCFPreferencesCurrentUser", NULL, 4 },
    { "_kCFPreferencesAnyHost", NULL, 4 }, { "_kCFPreferencesCurrentHost", NULL, 4 },
    X(CFStringCreateWithCString), X(CFStringCreateWithPascalString), X(CFStringCreateWithBytes),
    X(CFStringCreateWithCharacters), { "_CFStringCreateWithCharactersNoCopy", f_CFStringCreateWithCharacters }, X(CFBundleCopyPrivateFrameworksURL), X(__CFStringMakeConstantString), X(CFStringGetLength), X(CFStringGetCString),
    X(CFStringGetCStringPtr), X(CFStringGetPascalString), X(CFStringGetCharacters), X(CFStringGetCharacterAtIndex),
    X(CFStringGetSystemEncoding), X(CFStringCompare), X(CFStringCreateCopy), X(CFStringHasPrefix), X(CFStringHasSuffix),
    X(CFStringGetIntValue), X(CFStringGetDoubleValue), X(CFStringCreateWithFormat),
    X(CFNumberCreate), X(CFNumberGetValue), X(CFNumberGetType), X(CFNumberIsFloatType), X(CFBooleanGetValue),
    X(CFArrayCreate), X(CFArrayCreateMutable), X(CFArrayCreateMutableCopy), X(CFArrayGetCount), X(CFArrayGetValueAtIndex),
    X(CFArrayAppendValue), X(CFArrayRemoveValueAtIndex), X(CFArrayRemoveAllValues), X(CFArrayApplyFunction),
    X(CFArrayGetFirstIndexOfValue),
    X(CFSetCreate), X(CFSetCreateMutable), X(CFSetCreateCopy), X(CFSetCreateMutableCopy), X(CFSetGetCount),
    X(CFSetContainsValue), X(CFSetGetCountOfValue), X(CFSetGetValue), X(CFSetGetValueIfPresent), X(CFSetGetValues),
    X(CFSetAddValue), X(CFSetSetValue), X(CFSetReplaceValue), X(CFSetRemoveValue), X(CFSetRemoveAllValues),
    X(CFSetApplyFunction), X(CFSetGetTypeID), X(CFStringFindWithOptions), X(CFStringFind),
    X(_CFAppVersionCheckLessThan), X(CFStringConvertIANACharSetNameToEncoding), X(CFStringConvertEncodingToNSStringEncoding),
    X(CFStringConvertNSStringEncodingToEncoding), X(CFURLGetBytes), X(CFURLGetByteRangeForComponent), X(CFStringCreateWithSubstring),
    X(CFDictionaryCreate), X(CFDictionaryCreateMutable), X(CFDictionaryCreateMutableCopy), X(CFDictionaryGetValue),
    X(CFDictionaryGetValueIfPresent), X(CFDictionaryContainsKey), X(CFDictionaryGetCount), X(CFDictionarySetValue),
    { "_CFDictionaryAddValue", f_CFDictionarySetValue }, { "_CFDictionaryReplaceValue", f_CFDictionarySetValue },
    X(CFDictionaryRemoveValue), X(CFDictionaryGetKeysAndValues), X(CFDictionaryApplyFunction),
    X(CFDataCreate), X(CFDataGetLength), X(CFDataGetBytePtr), X(CFDataCreateMutable), X(CFDataCreateMutableCopy), X(CFDataGetMutableBytePtr),
    X(CFDataSetLength), X(CFDataIncreaseLength), X(CFDataAppendBytes),
    X(CFUUIDGetConstantUUIDWithBytes), X(CFUUIDGetUUIDBytes), X(CFUUIDCreateFromUUIDBytes),
    X(CFBundleGetMainBundle), X(CFBundleGetBundleWithIdentifier), X(CFBundleCreate), X(CFBundleCopyBundleURL),
    X(CFBundleCopyResourcesDirectoryURL), X(CFBundleCopyExecutableURL), X(CFBundleCopyResourceURL),
    X(CFBundleGetIdentifier), X(CFBundleGetValueForInfoDictionaryKey), X(CFBundleGetFunctionPointerForName),
    X(CFBundleLoadExecutable),
    X(CFURLCreateWithFileSystemPath), X(CFURLCreateFromFileSystemRepresentation), X(CFURLGetFileSystemRepresentation),
    X(CFDateFormatterCreate), X(CFDateFormatterCreateStringWithAbsoluteTime), X(CFDateFormatterSetFormat),
    X(CFLocaleCopyCurrent), X(CFLocaleGetValue), X(CFLocaleGetIdentifier), X(CFLocaleCreate),
    { "_CFLocaleGetSystem", f_CFLocaleCopyCurrent },
    X(CFAttributedStringCreate), X(CFAttributedStringGetString), X(CFAttributedStringGetLength), X(CFURLCopyPath), X(CFUUIDCreate), X(CFUUIDCreateString), X(CFBundleCopyBuiltInPlugInsURL), X(CFURLCopyFileSystemPath), X(CFURLGetString), X(CFURLCreateCopyAppendingPathComponent), X(CFURLCreateCopyDeletingLastPathComponent),
    X(CFURLGetFSRef), X(CFURLCreateFromFSRef),
    X(CFGetTypeID), X(CFStringGetTypeID), X(CFArrayGetTypeID), X(CFDictionaryGetTypeID), X(CFNumberGetTypeID),
    X(CFBooleanGetTypeID), X(CFDataGetTypeID), X(CFBundleGetTypeID), X(CFURLGetTypeID), X(CFUUIDGetTypeID),
    X(CFRetain), X(CFRelease), X(CFEqual), X(CFHash), X(CFShow), X(CFCopyDescription), X(CFAbsoluteTimeGetCurrent),
    X(CFPreferencesCopyAppValue), X(CFPreferencesSetAppValue), X(CFPreferencesAppSynchronize),
    X(CFPreferencesGetAppBooleanValue), X(CFPreferencesGetAppIntegerValue),
    X(CFRunLoopGetCurrent), { "_CFRunLoopGetMain", f_CFRunLoopGetCurrent }, X(CFRunLoopRunInMode), X(CFRunLoopAddSource), X(CFRunLoopRemoveSource),
    X(CFRunLoopObserverCreate), X(CFRunLoopAddObserver), X(CFRunLoopRemoveObserver), X(CFRunLoopObserverInvalidate),
    X(CFRunLoopObserverIsValid), X(CFRunLoopObserverGetActivities), X(CFRunLoopObserverGetTypeID),
    X(CFRunLoopTimerCreate), X(CFRunLoopAddTimer), X(CFRunLoopRemoveTimer), X(CFRunLoopTimerInvalidate), X(CFRunLoopTimerIsValid),
    X(CFRunLoopTimerSetNextFireDate), X(CFRunLoopTimerGetNextFireDate), X(CFRunLoopTimerGetInterval), X(CFRunLoopTimerGetTypeID),
    X(CFReadStreamCreateWithFile), X(CFReadStreamOpen), X(CFReadStreamRead), X(CFReadStreamClose), X(CFReadStreamGetStatus),
    X(CFReadStreamHasBytesAvailable), X(CFReadStreamGetError), X(CFReadStreamSetProperty), X(CFReadStreamCopyProperty),
    X(CFReadStreamSetClient), X(CFReadStreamScheduleWithRunLoop), X(CFReadStreamUnscheduleFromRunLoop), X(CFReadStreamGetTypeID),
    X(CFStringCreateWithFormatAndArguments), X(CFStringTrimWhitespace), X(CFStringConvertEncodingToIANACharSetName),
    X(CFURLCreateAbsoluteURLWithBytes), X(CFURLCreateWithBytes), X(CFURLCreateWithString), X(CFCopySearchPathForDirectoriesInDomains),
    X(CFURLProtocolRegisterImplementation), X(CFWriteStreamCreateWithAllocatedBuffers), X(CFWriteStreamOpen), X(CFWriteStreamWrite),
    X(CFWriteStreamClose), X(CFWriteStreamGetStatus), X(CFWriteStreamCanAcceptBytes), X(CFWriteStreamCopyProperty),
    X(CFWriteStreamSetProperty), X(CFWriteStreamGetTypeID), X(CFPropertyListCreateFromStream), X(CFURLCreatePropertyFromResource),
    X(CFRunLoopContainsSource), X(CFURLCreateDataAndPropertiesFromResource), X(CFPropertyListCreateFromXMLData),
    { NULL, NULL },
};
