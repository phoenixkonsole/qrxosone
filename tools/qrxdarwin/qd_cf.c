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
#ifdef QD_HAVE_ICU
#include <unicode/uchar.h>
#endif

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
/* CFStringFind(s, find, options) -> CFRange through the hidden result pointer in r3, {kCFNotFound, 0} when absent */
static void f_CFStringFind(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(1));
    size_t l = 0, n = 0, all = s ? u8_idx(s, strlen(s)) : 0;
    int ok = str_find(s, qd_cf_cstr(q, A(2)), 0, all, A(3), &l, &n);
    qd_w32(q, A(0), ok ? (uint32_t)l : 0xFFFFFFFFu);
    qd_w32(q, A(0) + 4, ok ? (uint32_t)n : 0);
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
static uint32_t err_new(qd_t *q, uint32_t domain, int32_t code, uint32_t info);
uint32_t qd_cf_error(qd_t *q, const char *domain, int code) { return err_new(q, qd_cf_string(q, domain), code, 0); }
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
/* CFPropertyListCreateFromXMLData(allocator, data, options, errorString *): XML and binary lists, and the
 * "strings" format that iTunes reads its Localizable.strings with */
static uint32_t strings_parse(qd_t *q, const uint8_t *b, size_t n);
static void f_CFPropertyListCreateFromXMLData(qd_t *q)
{
    uint32_t d = A(1), r = 0;
    if (d && type_of(q, d) == TID_DATA && qd_r32(q, d + 8)) {
        size_t n = qd_r32(q, d + 8);
        uint8_t *b = malloc(n);
        memcpy(b, qd_ptr(q, qd_r32(q, d + 12)), n);
        r = strings_parse(q, b, n);
        free(b);
    }
    if (A(3)) qd_w32(q, A(3), r ? 0 : qd_cf_string(q, "the property list could not be read"));
    RET(r);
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
/* attributed strings: the plain string; the attributes of the whole string are remembered for it (CoreText reads them
   with qd_cf_attributes) */
#define MAX_ATTR 512
static void f_CFRetain(qd_t *q);
static void f_CFRelease(qd_t *q);
static struct { uint32_t s, attrs; } attr_tab[MAX_ATTR];
static int attr_next;
uint32_t qd_cf_attributes(qd_t *q, uint32_t s)
{
    (void)q;
    for (int i = 0; i < MAX_ATTR; i++) if (attr_tab[i].s == s && s) return attr_tab[i].attrs;
    return 0;
}
static void f_CFAttributedStringCreate(qd_t *q)
{
    uint32_t s = A(1), d = A(2);
    if (s && d) {
        int i;
        for (i = 0; i < MAX_ATTR && attr_tab[i].s != s; i++) {}
        if (i == MAX_ATTR) { i = attr_next; attr_next = (attr_next + 1) % MAX_ATTR; }
        if (attr_tab[i].attrs != d) {
            uint32_t old = attr_tab[i].attrs;
            q->p.cpu.gpr[3] = d; f_CFRetain(q);
            if (old) { q->p.cpu.gpr[3] = old; f_CFRelease(q); }
        }
        attr_tab[i].s = s;
        attr_tab[i].attrs = d;
    }
    RET(s);
}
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
int qd_ct_refcount(qd_t *q, uint32_t h, int delta);
static void f_CFRetain(qd_t *q)
{
    if (!type_of(q, A(0)) && qd_objc_is_object(q, A(0))) qd_objc_retain(q, A(0));
    else if (qd_ct_refcount(q, A(0), 1) < 0) qd_cg_refcount(q, A(0), 1);
    RET(A(0));
}
static void f_CFRelease(qd_t *q)
{
    if (!type_of(q, A(0)) && qd_objc_is_object(q, A(0))) qd_objc_release(q, A(0));
    else if (qd_ct_refcount(q, A(0), -1) < 0) qd_cg_refcount(q, A(0), -1);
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
const qrx_syslocale_t *qd_sys_locale(void) { return sys_locale(); }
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
            /* the exported constants' own spellings (kCFLocaleDecimalSeparator and friends) */
            { "kCFLocaleIdentifier", id }, { "kCFLocaleLanguageCode", b }, { "kCFLocaleCountryCode", cc },
            { "kCFLocaleDecimalSeparator", sl->decimal }, { "kCFLocaleGroupingSeparator", sl->group },
            { "kCFLocaleCurrencySymbol", sign }, { "kCFLocaleCurrencyCode", sl->currency },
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
    if (getenv("QRX_DARWIN_TRACE_LOCALE"))
        fprintf(stderr, "qrx-darwin: CFLocaleGetValue %s (lr %08x)\n", k ? k : "?", q->p.cpu.lr);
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
/* the Unicode (ICU) pattern of the formatter's date and time styles */
static void f_CFDateFormatterGetFormat(qd_t *q)
{
    uint32_t f = A(0);
    int ds = f ? (int)qd_r32(q, f + 8) : 2, ts = f ? (int)qd_r32(q, f + 12) : 2;
    static const char *dp[] = { "", "M/d/yy", "MMM d, y", "MMMM d, y", "EEEE, MMMM d, y" };
    static const char *tp[] = { "", "h:mm a", "h:mm:ss a", "h:mm:ss a z", "h:mm:ss a zzzz" };
    if (ds < 0 || ds > 4) ds = 2;
    if (ts < 0 || ts > 4) ts = 2;
    char b[64];
    snprintf(b, sizeof b, "%s%s%s", dp[ds], ds && ts ? " " : "", tp[ts]);
    RET(qd_cf_string(q, b));
}
static void f_CFPreferencesSetAppValue(qd_t *q) { (void)q; }
static void f_CFPreferencesAppSynchronize(qd_t *q) { RET(1); }
static void f_CFPreferencesGetAppBooleanValue(qd_t *q) { if (A(2)) *qd_ptr(q, A(2)) = 0; RET(0); }
static void f_CFPreferencesGetAppIntegerValue(qd_t *q) { if (A(2)) *qd_ptr(q, A(2)) = 0; RET(0); }

/* run loops: the main thread's is the constant 0x51524C50 (CFRunLoopGetMain); every other thread
 * gets its own, so the timers and sources a program adds to it fire when that thread runs it */
#define MAIN_RL 0x51524C50u
static uint32_t thread_rls[256];
uint32_t qd_cf_current_runloop(qd_t *q)
{
    uint32_t slot = ((qd_thread_self(q) - 0x8F3FF000u) >> 4) & 0xFF;
    if (!slot) return MAIN_RL;
    if (!thread_rls[slot]) thread_rls[slot] = qd_data_alloc(q, 16, 8);
    return thread_rls[slot];
}
static void f_CFRunLoopGetCurrent(qd_t *q) { RET(qd_cf_current_runloop(q)); }
static void f_CFRunLoopGetMain(qd_t *q) { RET(MAIN_RL); }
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
typedef struct { uint32_t obj, callout, info, rl; double fire, interval; int added, valid; } cftmr_t;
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
static void f_CFRunLoopAddTimer(qd_t *q) { cftmr_t *t = cftmr_of(A(1)); if (t) { t->added = 1; t->rl = A(0) ? A(0) : MAIN_RL; } }
static void f_CFRunLoopRemoveTimer(qd_t *q) { cftmr_t *t = cftmr_of(A(1)); if (t) t->added = 0; }
static void f_CFRunLoopTimerInvalidate(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); if (t) t->valid = 0; }
static void f_CFRunLoopTimerIsValid(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); RET(t && t->valid); }
static void f_CFRunLoopTimerSetNextFireDate(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); if (t) t->fire = qd_farg(q, 0); }
static void f_CFRunLoopTimerGetNextFireDate(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); qd_fret(q, t ? t->fire : 0); }
static void f_CFRunLoopTimerGetInterval(qd_t *q) { cftmr_t *t = cftmr_of(A(0)); qd_fret(q, t ? t->interval : 0); }
static void f_CFRunLoopTimerGetTypeID(qd_t *q) { RET(TID_TIMER); }
/* fire the CF timers of the current thread's run loop that are due; returns the seconds until
 * the next one (at most max) */
double qd_cf_run_timers(qd_t *q, double max)
{
    static uint8_t busy_tab[256];
    uint32_t rl = qd_cf_current_runloop(q);
    uint8_t *busy = &busy_tab[((qd_thread_self(q) - 0x8F3FF000u) >> 4) & 0xFF];
    double t = cf_now(), next = max;
    if (*busy) return max;
    *busy = 1;
    for (int i = 0; i < ncftmrs; i++) {
        cftmr_t *e = &cftmrs[i];
        if (!e->valid || !e->added || e->rl != rl || e->fire > t) continue;
        if (e->interval > 0) { e->fire += e->interval; if (e->fire < t) e->fire = t + e->interval; }
        else e->added = 0, e->valid = 0;
        uint32_t a[2] = { e->obj, e->info }, fn = e->callout;
        if (fn) qd_call(q, fn, 2, a);
        e = NULL;                       /* the callout may have created timers (realloc) */
    }
    for (int i = 0; i < ncftmrs; i++)
        if (cftmrs[i].valid && cftmrs[i].added && cftmrs[i].rl == rl && cftmrs[i].fire - t < next) next = cftmrs[i].fire - t;
    *busy = 0;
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
    if (qd_cfhttp_dispatch(q, "Open")) return;
    uint32_t o = A(0);
    if (type_of(q, o) != TID_RSTREAM) { RET(0); return; }
    int fd = open(qd_str(q, qd_r32(q, o + 8)), O_RDONLY);
    qd_w32(q, o + 12, (uint32_t)fd);
    qd_w32(q, o + 16, fd < 0 ? 7 : 2);     /* kCFStreamStatusError / Open */
    RET(fd >= 0);
}
static void f_CFReadStreamRead(qd_t *q)
{
    if (qd_cfhttp_dispatch(q, "Read")) return;
    uint32_t o = A(0);
    if (type_of(q, o) != TID_RSTREAM || (int32_t)qd_r32(q, o + 12) < 0) { RET((uint32_t)-1); return; }
    ssize_t n = read((int)qd_r32(q, o + 12), qd_ptr(q, A(1)), A(2));
    if (n == 0) qd_w32(q, o + 16, 5);      /* kCFStreamStatusAtEnd */
    RET((uint32_t)(n < 0 ? -1 : n));
}
static void f_CFReadStreamClose(qd_t *q)
{
    if (qd_cfhttp_dispatch(q, "Close")) return;
    uint32_t o = A(0);
    if (type_of(q, o) != TID_RSTREAM) return;
    if ((int32_t)qd_r32(q, o + 12) >= 0) close((int)qd_r32(q, o + 12));
    qd_w32(q, o + 12, (uint32_t)-1);
    qd_w32(q, o + 16, 6);                  /* kCFStreamStatusClosed */
}
static void f_CFReadStreamGetStatus(qd_t *q) { if (qd_cfhttp_dispatch(q, "GetStatus")) return; RET(type_of(q, A(0)) == TID_RSTREAM ? qd_r32(q, A(0) + 16) : 7); }
static void f_CFReadStreamHasBytesAvailable(qd_t *q) { if (qd_cfhttp_dispatch(q, "HasBytesAvailable")) return; RET(type_of(q, A(0)) == TID_RSTREAM && qd_r32(q, A(0) + 16) == 2); }
static void f_CFReadStreamGetError(qd_t *q) { if (qd_cfhttp_dispatch(q, "GetError")) return; uint32_t r = A(0); qd_w32(q, r, 0); qd_w32(q, r + 4, 0); }
static void f_CFReadStreamSetProperty(qd_t *q) { if (qd_cfhttp_dispatch(q, "SetProperty")) return; RET(1); }
static void f_CFReadStreamCopyProperty(qd_t *q) { if (qd_cfhttp_dispatch(q, "CopyProperty")) return; RET(0); }
static void f_CFReadStreamSetClient(qd_t *q) { if (qd_cfhttp_dispatch(q, "SetClient")) return; RET(0); }
static void f_CFReadStreamScheduleWithRunLoop(qd_t *q) { (void)q; }
static void f_CFReadStreamUnscheduleFromRunLoop(qd_t *q) { (void)q; }
static void f_CFReadStreamGetTypeID(qd_t *q) { RET(TID_RSTREAM); }


/* ---- CFXMLParser's tree: CFXMLTreeCreateFromData(alloc, data, sourceURL, options, version) ----
 * A CFTree (node, children, parent) of CFXMLNodes (type code, string, info). Elements carry a
 * CFXMLElementInfo { attributes, attributeOrder, isEmpty }, the document a CFXMLDocumentInfo
 * { sourceURL, encoding }, processing instructions { dataString }. Entities (&lt; &#38; ...) are replaced. */
enum { TID_TREE = 46, TID_XMLNODE = 47 };
enum { XN_DOCUMENT = 1, XN_ELEMENT = 2, XN_PI = 4, XN_COMMENT = 5, XN_TEXT = 6, XN_CDATA = 7, XN_DOCTYPE = 11, XN_WHITESPACE = 12 };
static uint32_t xml_node(qd_t *q, int type, uint32_t str, uint32_t info)
{
    uint32_t n = new_obj(q, TID_XMLNODE, 20);
    qd_w32(q, n + 8, (uint32_t)type);
    qd_w32(q, n + 12, str);
    qd_w32(q, n + 16, info);
    return n;
}
static uint32_t xml_tree(qd_t *q, uint32_t node, uint32_t parent)
{
    uint32_t t = new_obj(q, TID_TREE, 20);
    qd_w32(q, t + 8, node);
    qd_w32(q, t + 12, qd_cf_array(q));
    qd_w32(q, t + 16, parent);
    if (parent) qd_cf_array_append(q, qd_r32(q, parent + 12), t);
    return t;
}
/* text with the five entities and character references replaced, as UTF-8 */
static uint32_t xml_text(qd_t *q, const char *s, size_t n)
{
    char *o = malloc(n * 4 + 1);
    size_t k = 0;
    for (size_t i = 0; i < n; ) {
        if (s[i] == '&') {
            const char *e = memchr(s + i, ';', n - i);
            if (e && e - (s + i) < 12) {
                size_t l = (size_t)(e - (s + i)) + 1;
                uint32_t c = 0;
                if (s[i + 1] == '#') c = s[i + 2] == 'x' ? (uint32_t)strtoul(s + i + 3, NULL, 16) : (uint32_t)strtoul(s + i + 2, NULL, 10);
                else if (!strncmp(s + i, "&lt;", 4)) c = '<';
                else if (!strncmp(s + i, "&gt;", 4)) c = '>';
                else if (!strncmp(s + i, "&amp;", 5)) c = '&';
                else if (!strncmp(s + i, "&quot;", 6)) c = '"';
                else if (!strncmp(s + i, "&apos;", 6)) c = '\'';
                if (c) {
                    if (c < 0x80) o[k++] = (char)c;
                    else if (c < 0x800) { o[k++] = (char)(0xC0 | c >> 6); o[k++] = (char)(0x80 | (c & 63)); }
                    else if (c < 0x10000) { o[k++] = (char)(0xE0 | c >> 12); o[k++] = (char)(0x80 | (c >> 6 & 63)); o[k++] = (char)(0x80 | (c & 63)); }
                    else { o[k++] = (char)(0xF0 | c >> 18); o[k++] = (char)(0x80 | (c >> 12 & 63)); o[k++] = (char)(0x80 | (c >> 6 & 63)); o[k++] = (char)(0x80 | (c & 63)); }
                    i += l;
                    continue;
                }
            }
        }
        o[k++] = s[i++];
    }
    uint32_t r = qd_cf_string_n(q, o, k);
    free(o);
    return r;
}
static int xml_name_char(char c) { return isalnum((unsigned char)c) || c == '_' || c == ':' || c == '-' || c == '.' || (c & 0x80); }
static void f_CFXMLTreeCreateFromData(qd_t *q)
{
    uint32_t data = A(1), opts = A(3);
    if (!data || type_of(q, data) != TID_DATA) { RET(0); return; }
    uint32_t len = qd_cf_data_len(q, data);
    char *buf = malloc(len + 1);
    memcpy(buf, qd_ptr(q, qd_cf_data_ptr(q, data)), len);
    buf[len] = 0;
    const char *s = buf, *end = buf + len;
    if (len >= 3 && (uint8_t)s[0] == 0xEF && (uint8_t)s[1] == 0xBB && (uint8_t)s[2] == 0xBF) s += 3;
    uint32_t dinfo = qd_malloc(q, 8);
    qd_w32(q, dinfo, A(2));
    qd_w32(q, dinfo + 4, 0x08000100);                  /* kCFStringEncodingUTF8 */
    uint32_t root = xml_tree(q, xml_node(q, XN_DOCUMENT, 0, dinfo), 0), cur = root;
    int depth = 0, bad = 0;
    while (s < end && !bad) {
        if (*s != '<') {
            const char *t = s;
            while (s < end && *s != '<') s++;
            int ws = 1;
            for (const char *p = t; p < s; p++) if (!isspace((unsigned char)*p)) { ws = 0; break; }
            if (ws && (depth == 0 || (opts & 8))) continue;     /* kCFXMLParserSkipWhitespace */
            xml_tree(q, xml_node(q, ws ? XN_WHITESPACE : XN_TEXT, xml_text(q, t, (size_t)(s - t)), 0), cur);
            continue;
        }
        if (!strncmp(s, "<?", 2)) {
            const char *e = strstr(s + 2, "?>");
            if (!e) { bad = 1; break; }
            const char *n = s + 2, *ne = n;
            while (ne < e && xml_name_char(*ne)) ne++;
            if (!(ne - n == 3 && !strncmp(n, "xml", 3))) {       /* the XML declaration is not a node */
                const char *d = ne;
                while (d < e && isspace((unsigned char)*d)) d++;
                uint32_t pi = qd_malloc(q, 4);
                qd_w32(q, pi, qd_cf_string_n(q, d, (size_t)(e - d)));
                xml_tree(q, xml_node(q, XN_PI, qd_cf_string_n(q, n, (size_t)(ne - n)), pi), cur);
            }
            s = e + 2;
        } else if (!strncmp(s, "<!--", 4)) {
            const char *e = strstr(s + 4, "-->");
            if (!e) { bad = 1; break; }
            xml_tree(q, xml_node(q, XN_COMMENT, qd_cf_string_n(q, s + 4, (size_t)(e - s - 4)), 0), cur);
            s = e + 3;
        } else if (!strncmp(s, "<![CDATA[", 9)) {
            const char *e = strstr(s + 9, "]]>");
            if (!e) { bad = 1; break; }
            xml_tree(q, xml_node(q, XN_CDATA, qd_cf_string_n(q, s + 9, (size_t)(e - s - 9)), 0), cur);
            s = e + 3;
        } else if (!strncmp(s, "<!", 2)) {                      /* DOCTYPE and other declarations */
            const char *p = s + 2;
            int br = 0;
            while (p < end && (br || *p != '>')) { if (*p == '[') br++; else if (*p == ']') br--; p++; }
            if (!strncmp(s, "<!DOCTYPE", 9)) {
                const char *n = s + 9;
                while (n < p && isspace((unsigned char)*n)) n++;
                const char *ne = n;
                while (ne < p && xml_name_char(*ne)) ne++;
                uint32_t di = qd_malloc(q, 12);
                memset(qd_ptr(q, di), 0, 12);
                xml_tree(q, xml_node(q, XN_DOCTYPE, qd_cf_string_n(q, n, (size_t)(ne - n)), di), cur);
            }
            s = p < end ? p + 1 : end;
        } else if (s[1] == '/') {
            const char *e = memchr(s, '>', (size_t)(end - s));
            if (!e || !depth) { bad = 1; break; }
            cur = qd_r32(q, cur + 16);
            depth--;
            s = e + 1;
        } else {
            const char *n = s + 1, *ne = n;
            while (ne < end && xml_name_char(*ne)) ne++;
            if (ne == n) { bad = 1; break; }
            uint32_t attrs = qd_cf_dict(q), order = qd_cf_array(q);
            const char *p = ne;
            int empty = 0;
            for (;;) {
                while (p < end && isspace((unsigned char)*p)) p++;
                if (p >= end) { bad = 1; break; }
                if (*p == '>') { p++; break; }
                if (*p == '/' && p + 1 < end && p[1] == '>') { empty = 1; p += 2; break; }
                const char *an = p;
                while (p < end && xml_name_char(*p)) p++;
                if (p == an) { bad = 1; break; }
                uint32_t key = qd_cf_string_n(q, an, (size_t)(p - an));
                while (p < end && isspace((unsigned char)*p)) p++;
                uint32_t val = qd_cf_string(q, "");
                if (p < end && *p == '=') {
                    p++;
                    while (p < end && isspace((unsigned char)*p)) p++;
                    char qc = p < end ? *p : 0;
                    if (qc != '"' && qc != '\'') { bad = 1; break; }
                    const char *v = ++p;
                    while (p < end && *p != qc) p++;
                    val = xml_text(q, v, (size_t)(p - v));
                    if (p < end) p++;
                }
                qd_cf_dict_set(q, attrs, key, val);
                qd_cf_array_append(q, order, key);
            }
            if (bad) break;
            uint32_t ei = qd_malloc(q, 12);
            qd_w32(q, ei, attrs);
            qd_w32(q, ei + 4, order);
            qd_w32(q, ei + 8, empty ? 0x01000000u : 0);        /* Boolean isEmpty, then padding */
            uint32_t t = xml_tree(q, xml_node(q, XN_ELEMENT, qd_cf_string_n(q, n, (size_t)(ne - n)), ei), cur);
            if (!empty) { cur = t; depth++; }
            s = p;
        }
    }
    if (getenv("QRX_DARWIN_TRACE_XML"))
        fprintf(stderr, "qrx-darwin: CFXMLTreeCreateFromData %u bytes%s: %.80s\n", len, bad || depth ? " (malformed)" : "", buf);
    free(buf);
    RET(bad || depth ? 0 : root);
}
static void f_CFXMLTreeCreateWithDataFromURL(qd_t *q) { RET(0); }
static void f_CFXMLTreeGetNode(qd_t *q) { RET(type_of(q, A(0)) == TID_TREE ? qd_r32(q, A(0) + 8) : 0); }
static void f_CFTreeGetChildCount(qd_t *q) { RET(type_of(q, A(0)) == TID_TREE ? qd_cf_array_count(q, qd_r32(q, A(0) + 12)) : 0); }
static void f_CFTreeGetChildAtIndex(qd_t *q)
{
    if (type_of(q, A(0)) != TID_TREE) { RET(0); return; }
    uint32_t a = qd_r32(q, A(0) + 12);
    RET(A(1) < qd_cf_array_count(q, a) ? qd_cf_array_get(q, a, A(1)) : 0);
}
static void f_CFTreeGetParent(qd_t *q) { RET(type_of(q, A(0)) == TID_TREE ? qd_r32(q, A(0) + 16) : 0); }
static void f_CFTreeGetFirstChild(qd_t *q)
{
    if (type_of(q, A(0)) != TID_TREE) { RET(0); return; }
    uint32_t a = qd_r32(q, A(0) + 12);
    RET(qd_cf_array_count(q, a) ? qd_cf_array_get(q, a, 0) : 0);
}
static void f_CFTreeGetNextSibling(qd_t *q)
{
    uint32_t t = A(0), p = type_of(q, t) == TID_TREE ? qd_r32(q, t + 16) : 0;
    if (!p) { RET(0); return; }
    uint32_t a = qd_r32(q, p + 12), n = qd_cf_array_count(q, a);
    for (uint32_t i = 0; i + 1 < n; i++) if (qd_cf_array_get(q, a, i) == t) { RET(qd_cf_array_get(q, a, i + 1)); return; }
    RET(0);
}
static void f_CFTreeFindRoot(qd_t *q)
{
    uint32_t t = A(0);
    while (type_of(q, t) == TID_TREE && qd_r32(q, t + 16)) t = qd_r32(q, t + 16);
    RET(t);
}
static void f_CFXMLNodeGetTypeCode(qd_t *q) { RET(type_of(q, A(0)) == TID_XMLNODE ? qd_r32(q, A(0) + 8) : 0); }
static void f_CFXMLNodeGetString(qd_t *q) { RET(type_of(q, A(0)) == TID_XMLNODE ? qd_r32(q, A(0) + 12) : 0); }
static void f_CFXMLNodeGetInfoPtr(qd_t *q) { RET(type_of(q, A(0)) == TID_XMLNODE ? qd_r32(q, A(0) + 16) : 0); }
static void f_CFXMLNodeGetVersion(qd_t *q) { RET(1); }
/* (alloc, string, entitiesDictionary): & < > " ' as entities */
static void f_CFXMLCreateStringByEscapingEntities(qd_t *q)
{
    const char *t = qd_cf_cstr(q, A(1));
    if (!t) { RET(0); return; }
    size_t n = strlen(t), k = 0;
    char *o = malloc(n * 6 + 1);
    for (size_t i = 0; i < n; i++) {
        const char *r = t[i] == '&' ? "&amp;" : t[i] == '<' ? "&lt;" : t[i] == '>' ? "&gt;" : t[i] == '"' ? "&quot;" : t[i] == '\'' ? "&apos;" : NULL;
        if (r) { memcpy(o + k, r, strlen(r)); k += strlen(r); } else o[k++] = t[i];
    }
    RET(qd_cf_string_n(q, o, k));
    free(o);
}
static void f_CFXMLCreateStringByUnescapingEntities(qd_t *q)
{
    const char *t = qd_cf_cstr(q, A(1));
    RET(t ? xml_text(q, t, strlen(t)) : 0);
}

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
/* CFURLGetByteRangeForComponent(url, component, CFRange *withSeparators) -> CFRange through the hidden result pointer in r3 */
static void f_CFURLGetByteRangeForComponent(qd_t *q)
{
    char *t = url_text(q, A(1));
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
        switch (A(2)) {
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
    if (A(3)) { qd_w32(q, A(3), (uint32_t)sloc); qd_w32(q, A(3) + 4, (uint32_t)slen); }
    qd_w32(q, A(0), (uint32_t)loc);
    qd_w32(q, A(0) + 4, (uint32_t)len);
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
    uint32_t u = url_for(q, s, 0);
    if (getenv("QRX_DARWIN_DEBUG_REQ")) fprintf(stderr, "qrx-darwin: CFURLCreateAbsoluteURLWithBytes '%s' -> %08x\n", s, u);
    RET(u);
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

/* ---- strings, character sets, URLs, collections, dates, errors, notifications, bundles ---- */
/* ================= more CoreFoundation (WebKit, Safari) ================= */
enum { TID_CHARSET = 26, TID_DATE = 32, TID_TIMEZONE = 33, TID_ERROR = 34 };

/* ---- code points: strings are UTF-8 here; CF indices count code points ---- */
static uint32_t *u32_decode(const char *s, size_t *n)
{
    size_t l = s ? strlen(s) : 0, k = 0;
    uint32_t *u = malloc((l + 1) * 4);
    const uint8_t *p = (const uint8_t *)(s ? s : "");
    while (*p) {
        uint32_t c = *p++;
        if (c >= 0xF0 && p[0] && p[1] && p[2]) { c = (c & 7) << 18 | (p[0] & 63u) << 12 | (p[1] & 63u) << 6 | (p[2] & 63u); p += 3; }
        else if (c >= 0xE0 && p[0] && p[1]) { c = (c & 15) << 12 | (p[0] & 63u) << 6 | (p[1] & 63u); p += 2; }
        else if (c >= 0xC0 && p[0]) { c = (c & 31) << 6 | (p[0] & 63u); p++; }
        u[k++] = c;
    }
    *n = k;
    return u;
}
static size_t u8_put(char *b, uint32_t c)
{
    if (c < 0x80) { b[0] = (char)c; return 1; }
    if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | ((c >> 6) & 63)); b[2] = (char)(0x80 | (c & 63)); return 3; }
    b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | ((c >> 12) & 63)); b[2] = (char)(0x80 | ((c >> 6) & 63)); b[3] = (char)(0x80 | (c & 63));
    return 4;
}
static char *u32_encode(const uint32_t *u, size_t n, size_t *len)
{
    char *b = malloc(n * 4 + 1);
    size_t o = 0;
    for (size_t i = 0; i < n; i++) o += u8_put(b + o, u[i]);
    b[o] = 0;
    if (len) *len = o;
    return b;
}
static const char *str_text(qd_t *q, uint32_t s) { const char *t = qd_cf_cstr(q, s); return t ? t : ""; }
static void str_put(qd_t *q, uint32_t o, const char *s, size_t n) { if (type_of(q, o) == TID_STRING) qd_cf_string_set(q, o, s, n); }
static void str_put_u32(qd_t *q, uint32_t o, const uint32_t *u, size_t n)
{
    size_t l;
    char *b = u32_encode(u, n, &l);
    str_put(q, o, b, l);
    free(b);
}
static uint32_t cp_lower(uint32_t c)
{
#ifdef QD_HAVE_ICU
    return (uint32_t)u_tolower((UChar32)c);
#else
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7)) return c + 32;
    return c;
#endif
}
static uint32_t cp_upper(uint32_t c)
{
#ifdef QD_HAVE_ICU
    return (uint32_t)u_toupper((UChar32)c);
#else
    if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) return c - 32;
    return c;
#endif
}
static int cp_alnum(uint32_t c)
{
#ifdef QD_HAVE_ICU
    return u_isalnum((UChar32)c);
#else
    return c < 0x80 ? isalnum((int)c) : c >= 0xC0;
#endif
}

/* ---- mutable strings: the same objects, their text replaced ---- */
static void f_CFStringCreateMutable(qd_t *q) { RET(cf_string_n(q, "", 0)); }
static void f_CFStringCreateMutableCopy(qd_t *q) { const char *s = str_text(q, A(2)); RET(cf_string_n(q, s, strlen(s))); }
static void str_append(qd_t *q, uint32_t m, const char *add, size_t an)
{
    const char *s = str_text(q, m);
    size_t n = strlen(s);
    char *b = malloc(n + an + 1);
    memcpy(b, s, n);
    memcpy(b + n, add, an);
    b[n + an] = 0;
    str_put(q, m, b, n + an);
    free(b);
}
static void f_CFStringAppend(qd_t *q) { const char *a = str_text(q, A(1)); str_append(q, A(0), a, strlen(a)); }
static void f_CFStringAppendCString(qd_t *q)
{
    const char *s = qd_str(q, A(1));
    if (!s) return;
    if (A(2) == ENC_UTF8 || A(2) == ENC_ASCII) { str_append(q, A(0), s, strlen(s)); return; }
    size_t n = strlen(s);
    char *b = malloc(n * 3 + 4);
    int o = utf8_from_8bit((const uint8_t *)s, n, b, n * 3 + 4, is_roman(A(2)));
    str_append(q, A(0), b, (size_t)o);
    free(b);
}
static void f_CFStringAppendCharacters(qd_t *q)
{
    uint32_t u = A(1), n = A(2);
    char *b = malloc(n * 3 + 4);
    size_t o = 0;
    for (uint32_t i = 0; i < n; i++) o += u8_put(b + o, qd_r16(q, u + 2 * i));
    str_append(q, A(0), b, o);
    free(b);
}
/* CFStringAppendFormat(m, options, format, ...) and ...AndArguments(m, options, format, va_list) */
static void f_CFStringAppendFormat(qd_t *q)
{
    const char *fmt = qd_cf_cstr(q, A(2));
    if (!fmt) return;
    char *s = qd_format_objc(q, fmt, 3, 0);
    if (s) { str_append(q, A(0), s, strlen(s)); free(s); }
}
static void f_CFStringAppendFormatAndArguments(qd_t *q)
{
    const char *fmt = qd_cf_cstr(q, A(2));
    if (!fmt) return;
    char *s = qd_format_objc(q, fmt, 0, A(3));
    if (s) { str_append(q, A(0), s, strlen(s)); free(s); }
}
/* replace the code points [loc, loc+len) by text */
static void str_splice(qd_t *q, uint32_t m, size_t loc, size_t len, const char *ins)
{
    const char *s = str_text(q, m);
    size_t b0 = u8_off(s, loc), b1 = u8_off(s, loc + len), n = strlen(s), il = strlen(ins);
    if (b1 < b0) b1 = b0;
    char *b = malloc(n - (b1 - b0) + il + 1);
    memcpy(b, s, b0);
    memcpy(b + b0, ins, il);
    memcpy(b + b0 + il, s + b1, n - b1);
    b[n - (b1 - b0) + il] = 0;
    str_put(q, m, b, n - (b1 - b0) + il);
    free(b);
}
static void f_CFStringInsert(qd_t *q) { char *t = strdup(str_text(q, A(2))); str_splice(q, A(0), A(1), 0, t); free(t); }
static void f_CFStringDelete(qd_t *q) { str_splice(q, A(0), A(1), A(2), ""); }
static void f_CFStringReplace(qd_t *q) { char *t = strdup(str_text(q, A(3))); str_splice(q, A(0), A(1), A(2), t); free(t); }
static void f_CFStringReplaceAll(qd_t *q) { char *t = strdup(str_text(q, A(1))); str_put(q, A(0), t, strlen(t)); free(t); }
static void f_CFStringPad(qd_t *q)       /* (string, padString, length, indexIntoPad) */
{
    size_t n, pn;
    uint32_t *u = u32_decode(str_text(q, A(0)), &n), *p = u32_decode(str_text(q, A(1)), &pn);
    size_t want = A(2);
    uint32_t *r = malloc((want + 1) * 4);
    for (size_t i = 0; i < want; i++) r[i] = i < n ? u[i] : pn ? p[(A(3) + i - n) % pn] : ' ';
    str_put_u32(q, A(0), r, want);
    free(u); free(p); free(r);
}
/* CFStringFindAndReplace(string, find, replace, CFRange, options) -> count */
static void f_CFStringFindAndReplace(qd_t *q)
{
    char *s = strdup(str_text(q, A(0)));
    const char *f = str_text(q, A(1)), *r = str_text(q, A(2));
    size_t lf = strlen(f), lr = strlen(r), n = strlen(s), b0 = u8_off(s, A(3)), b1 = u8_off(s, (size_t)A(3) + A(4));
    uint32_t count = 0;
    if (!lf) { free(s); RET(0); return; }
    char *o = malloc(n + 1 + (lr > lf ? (n / lf + 1) * (lr - lf) : 0));
    size_t k = 0, i = 0;
    memcpy(o, s, b0); k = b0; i = b0;
    while (i < b1) {
        if (i + lf <= b1 && ((A(5) & 1) ? !strncasecmp(s + i, f, lf) : !strncmp(s + i, f, lf))) {
            memcpy(o + k, r, lr); k += lr; i += lf; count++;
            if (A(5) & 8) break;              /* anchored: one */
        } else o[k++] = s[i++];
    }
    memcpy(o + k, s + i, n - i); k += n - i;
    o[k] = 0;
    if (count) str_put(q, A(0), o, k);
    free(o); free(s);
    RET(count);
}
static void f_CFStringCreateArrayBySeparatingStrings(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(1)), *sep = str_text(q, A(2));
    uint32_t a = qd_cf_array(q);
    if (!s) { RET(a); return; }
    size_t ls = strlen(sep);
    const char *p = s, *h;
    while (ls && (h = strstr(p, sep))) { qd_cf_array_append(q, a, cf_string_n(q, p, (size_t)(h - p))); p = h + ls; }
    qd_cf_array_append(q, a, qd_cf_string(q, p));
    RET(a);
}
static void f_CFStringCreateByCombiningStrings(qd_t *q)
{
    uint32_t a = A(1), n = qd_cf_array_count(q, a);
    const char *sep = str_text(q, A(2));
    size_t tot = 1, ls = strlen(sep);
    for (uint32_t i = 0; i < n; i++) tot += strlen(str_text(q, qd_cf_array_get(q, a, i))) + ls;
    char *b = malloc(tot);
    size_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        const char *t = str_text(q, qd_cf_array_get(q, a, i));
        if (i) { memcpy(b + k, sep, ls); k += ls; }
        memcpy(b + k, t, strlen(t)); k += strlen(t);
    }
    b[k] = 0;
    RET(cf_string_n(q, b, k));
    free(b);
}
static void str_map(qd_t *q, uint32_t m, int how)       /* 0 lower, 1 upper, 2 capitalize */
{
    size_t n;
    uint32_t *u = u32_decode(str_text(q, m), &n);
    int start = 1;
    for (size_t i = 0; i < n; i++) {
        int an = cp_alnum(u[i]);
        u[i] = how == 0 ? cp_lower(u[i]) : how == 1 ? cp_upper(u[i]) : start ? cp_upper(u[i]) : cp_lower(u[i]);
        start = !an;
    }
    str_put_u32(q, m, u, n);
    free(u);
}
static void f_CFStringLowercase(qd_t *q) { str_map(q, A(0), 0); }
static void f_CFStringUppercase(qd_t *q) { str_map(q, A(0), 1); }
static void f_CFStringCapitalize(qd_t *q) { str_map(q, A(0), 2); }
static void f_CFStringFold(qd_t *q) { if (A(1) & 1) str_map(q, A(0), 0); }      /* kCFCompareCaseInsensitive */
static void f_CFStringNormalize(qd_t *q) { (void)q; }                           /* text stays as given */
static void f_CFStringGetCharactersPtr(qd_t *q) { RET(0); }
static void f_CFStringGetFastestEncoding(qd_t *q) { RET(ENC_UTF8); }
static void f_CFStringGetMostCompatibleMacStringEncoding(qd_t *q) { RET(A(0) < 0x100 ? A(0) : 0); }
static void f_CFStringIsEncodingAvailable(qd_t *q)
{
    uint32_t e = A(0);
    RET(e == ENC_UTF8 || e == ENC_ASCII || e == ENC_MACROMAN || e == ENC_LATIN1 || e == 0x500 || e == 0x100 ||
        e == 0x10000100 || e == 0x14000100 || e == 0x0c000100 || e == 0x18000100 || e == 0x1c000100);
}

/* one code point in an encoding: bytes written to b (up to 4), 0 when it cannot be expressed */
static int enc_one(uint32_t c, uint32_t enc, uint8_t *b)
{
    switch (enc) {
    case ENC_UTF8: return (int)u8_put((char *)b, c);
    case 0x100: case 0x10000100: case 0x14000100: {
        int le = enc == 0x14000100;
        uint16_t w[2];
        int k = 1;
        if (c >= 0x10000) { c -= 0x10000; w[0] = (uint16_t)(0xD800 | c >> 10); w[1] = (uint16_t)(0xDC00 | (c & 0x3FF)); k = 2; }
        else w[0] = (uint16_t)c;
        for (int i = 0; i < k; i++) { b[2 * i + le] = (uint8_t)(w[i] >> 8); b[2 * i + !le] = (uint8_t)w[i]; }
        return 2 * k;
    }
    case 0x0c000100: case 0x18000100: case 0x1c000100:
        if (enc == 0x1c000100) { b[0] = (uint8_t)c; b[1] = (uint8_t)(c >> 8); b[2] = (uint8_t)(c >> 16); b[3] = 0; }
        else { b[0] = 0; b[1] = (uint8_t)(c >> 16); b[2] = (uint8_t)(c >> 8); b[3] = (uint8_t)c; }
        return 4;
    case ENC_ASCII: if (c < 0x80) { b[0] = (uint8_t)c; return 1; } return 0;
    case ENC_MACROMAN:
        if (c < 0x80) { b[0] = (uint8_t)c; return 1; }
        for (int i = 0; i < 128; i++) if (macroman_hi[i] == c) { b[0] = (uint8_t)(0x80 + i); return 1; }
        return 0;
    default:                            /* Latin-1, Windows Latin-1 and the rest: the first 256 code points */
        if (c < 0x100) { b[0] = (uint8_t)c; return 1; }
        return 0;
    }
}
/* code points [loc, loc+len) as bytes: the number of code points converted, the bytes in *out (malloc) */
static size_t enc_bytes(const uint32_t *u, size_t loc, size_t len, uint32_t enc, uint32_t loss, int ext, size_t max,
                        uint8_t **out, size_t *used)
{
    uint8_t *b = malloc(len * 8 + 8);
    size_t k = 0, i;
    if (ext && enc == 0x100) { b[0] = 0xFE; b[1] = 0xFF; k = 2; }
    if (ext && enc == 0x0c000100) { b[0] = 0; b[1] = 0; b[2] = 0xFE; b[3] = 0xFF; k = 4; }
    for (i = 0; i < len; i++) {
        uint8_t t[8];
        int m = enc_one(u[loc + i], enc, t);
        if (!m) { if (!loss) break; t[0] = (uint8_t)loss; m = 1; }
        if (k + (size_t)m > max) break;
        memcpy(b + k, t, (size_t)m);
        k += (size_t)m;
    }
    *out = b;
    *used = k;
    return i;
}
/* CFStringGetBytes(s, CFRange, encoding, lossByte, isExternal, buffer, maxBufLen, usedBufLen*) -> converted */
static void f_CFStringGetBytes(qd_t *q)
{
    size_t n;
    uint32_t *u = u32_decode(str_text(q, A(0)), &n);
    size_t loc = A(1), len = A(2);
    if (loc > n) loc = n;
    if (loc + len > n) len = n - loc;
    uint8_t *b;
    size_t used, conv = enc_bytes(u, loc, len, A(3), A(4) & 0xFF, A(5) & 0xFF, A(6) ? A(7) : (size_t)-1, &b, &used);
    if (A(6) && used) memcpy(qd_ptr(q, A(6)), b, used);
    if (A(8)) qd_w32(q, A(8), (uint32_t)used);
    free(b); free(u);
    RET(conv);
}
static void f_CFStringCreateExternalRepresentation(qd_t *q)
{
    size_t n;
    uint32_t *u = u32_decode(str_text(q, A(1)), &n);
    uint8_t *b;
    size_t used, conv = enc_bytes(u, 0, n, A(2), A(3) & 0xFF, 1, (size_t)-1, &b, &used);
    RET(conv == n ? data_obj(q, b, (uint32_t)used) : 0);
    free(b); free(u);
}
/* CFStringGetLineBounds(s, CFRange, lineBegin*, lineEnd*, contentsEnd*) */
static int is_nl(uint32_t c) { return c == '\n' || c == '\r' || c == 0x85 || c == 0x2028 || c == 0x2029; }
static void f_CFStringGetLineBounds(qd_t *q)
{
    size_t n;
    uint32_t *u = u32_decode(str_text(q, A(0)), &n);
    size_t loc = A(1) < n ? A(1) : n, end = (size_t)A(1) + A(2) < n ? (size_t)A(1) + A(2) : n, b = loc, e, ce;
    while (b > 0 && !is_nl(u[b - 1])) b--;
    ce = end > loc ? end - 1 : loc;
    if (ce > n) ce = n;
    while (ce < n && !is_nl(u[ce])) ce++;
    e = ce;
    if (e < n) e += (u[e] == '\r' && e + 1 < n && u[e + 1] == '\n') ? 2 : 1;
    if (A(3)) qd_w32(q, A(3), (uint32_t)b);
    if (A(4)) qd_w32(q, A(4), (uint32_t)e);
    if (A(5)) qd_w32(q, A(5), (uint32_t)ce);
    free(u);
}

/* ---- CFCharacterSet: a bitmap of the BMP (8 KB in PowerPC memory) and a flag for the rest ---- */
enum { CS_BITS = 8, CS_SUPP = 12, CS_SIZE = 16 };
static int pre_member(int set, uint32_t c)
{
#ifdef QD_HAVE_ICU
    UChar32 x = (UChar32)c;
    int t = u_charType(x);
    switch (set) {
    case 1: return u_iscntrl(x);
    case 2: return c == ' ' || c == '\t' || (t == U_SPACE_SEPARATOR);
    case 3: return u_isUWhiteSpace(x) || c == 0x85;
    case 4: return u_isdigit(x);
    case 5: return u_isalpha(x) || t == U_NON_SPACING_MARK || t == U_COMBINING_SPACING_MARK || t == U_ENCLOSING_MARK;
    case 6: return u_islower(x);
    case 7: return u_isupper(x) || u_istitle(x);
    case 8: return t == U_NON_SPACING_MARK || t == U_COMBINING_SPACING_MARK || t == U_ENCLOSING_MARK;
    case 9: return 0;
    case 10: return u_isalnum(x) || t == U_NON_SPACING_MARK || t == U_COMBINING_SPACING_MARK || t == U_ENCLOSING_MARK;
    case 11: return u_ispunct(x);
    case 12: return t == U_UNASSIGNED || t == U_SURROGATE;
    case 13: return u_istitle(x);
    case 14: return t == U_MATH_SYMBOL || t == U_CURRENCY_SYMBOL || t == U_MODIFIER_SYMBOL || t == U_OTHER_SYMBOL;
    case 15: return is_nl(c) || c == 0x0B || c == 0x0C;
    }
    return 0;
#else
    switch (set) {
    case 1: return c < 0x20 || (c >= 0x7F && c < 0xA0);
    case 2: return c == ' ' || c == '\t' || c == 0xA0 || (c >= 0x2000 && c <= 0x200B) || c == 0x3000;
    case 3: return pre_member(2, c) || pre_member(15, c);
    case 4: return c >= '0' && c <= '9';
    case 5: return c < 0x80 ? isalpha((int)c) : (c >= 0xC0 && c != 0xD7 && c != 0xF7 && !(c >= 0x2000 && c < 0x3040));
    case 6: return c < 0x80 ? islower((int)c) : (c >= 0xDF && c <= 0xFF && c != 0xF7);
    case 7: return c < 0x80 ? isupper((int)c) : (c >= 0xC0 && c <= 0xDE && c != 0xD7);
    case 8: return c >= 0x300 && c < 0x370;
    case 10: return pre_member(5, c) || pre_member(4, c);
    case 11: return c < 0x80 ? ispunct((int)c) && !strchr("$+<=>^`|~", (int)c) : (c >= 0x2010 && c <= 0x2027) || c == 0xA1 || c == 0xBF;
    case 13: return pre_member(7, c);
    case 14: return c < 0x80 && strchr("$+<=>^`|~", (int)c) != NULL;
    case 15: return is_nl(c) || c == 0x0B || c == 0x0C;
    }
    return 0;
#endif
}
static uint32_t cs_new(qd_t *q)
{
    uint32_t o = new_obj(q, TID_CHARSET, CS_SIZE), b = qd_malloc(q, 8192);
    memset(qd_ptr(q, b), 0, 8192);
    qd_w32(q, o + CS_BITS, b);
    return o;
}
static int cs_has(qd_t *q, uint32_t s, uint32_t c)
{
    if (type_of(q, s) != TID_CHARSET) return 0;
    if (c >= 0x10000) return qd_r32(q, s + CS_SUPP) & 1;
    return (*qd_ptr(q, qd_r32(q, s + CS_BITS) + (c >> 3)) >> (c & 7)) & 1;
}
static void cs_set(qd_t *q, uint32_t s, uint32_t c, int on)
{
    if (type_of(q, s) != TID_CHARSET || c >= 0x10000) return;
    uint8_t *p = qd_ptr(q, qd_r32(q, s + CS_BITS) + (c >> 3));
    if (on) *p |= (uint8_t)(1 << (c & 7)); else *p &= (uint8_t)~(1 << (c & 7));
}
static uint32_t cs_copy(qd_t *q, uint32_t s)
{
    uint32_t o = cs_new(q);
    if (type_of(q, s) == TID_CHARSET) {
        memcpy(qd_ptr(q, qd_r32(q, o + CS_BITS)), qd_ptr(q, qd_r32(q, s + CS_BITS)), 8192);
        qd_w32(q, o + CS_SUPP, qd_r32(q, s + CS_SUPP));
    }
    return o;
}
static void f_CFCharacterSetGetPredefined(qd_t *q)
{
    static uint32_t pre[16];
    uint32_t k = A(0);
    if (k < 1 || k > 15) { RET(0); return; }
    if (!pre[k]) {
        pre[k] = cs_new(q);
        uint8_t *b = qd_ptr(q, qd_r32(q, pre[k] + CS_BITS));
        for (uint32_t c = 0; c < 0x10000; c++)
            if (pre_member((int)k, c)) b[c >> 3] |= (uint8_t)(1 << (c & 7));
        qd_w32(q, pre[k] + CS_SUPP, k == 5 || k == 10 || k == 12 || k == 14);
    }
    RET(pre[k]);
}
static void cs_add_string(qd_t *q, uint32_t s, uint32_t str, int on)
{
    size_t n;
    uint32_t *u = u32_decode(str_text(q, str), &n);
    for (size_t i = 0; i < n; i++) cs_set(q, s, u[i], on);
    free(u);
}
static void f_CFCharacterSetCreateWithCharactersInString(qd_t *q) { uint32_t s = cs_new(q); cs_add_string(q, s, A(1), 1); RET(s); }
static void f_CFCharacterSetCreateWithCharactersInRange(qd_t *q)
{
    uint32_t s = cs_new(q);
    for (uint32_t c = A(1); c < A(1) + A(2) && c < 0x10000; c++) cs_set(q, s, c, 1);
    RET(s);
}
static void f_CFCharacterSetCreateMutable(qd_t *q) { RET(cs_new(q)); }
static void f_CFCharacterSetCreateCopy(qd_t *q) { RET(cs_copy(q, A(1))); }
static void cs_invert(qd_t *q, uint32_t s)
{
    if (type_of(q, s) != TID_CHARSET) return;
    uint8_t *b = qd_ptr(q, qd_r32(q, s + CS_BITS));
    for (int i = 0; i < 8192; i++) b[i] = (uint8_t)~b[i];
    qd_w32(q, s + CS_SUPP, !(qd_r32(q, s + CS_SUPP) & 1));
}
static void f_CFCharacterSetCreateInvertedSet(qd_t *q) { uint32_t s = cs_copy(q, A(1)); cs_invert(q, s); RET(s); }
static void f_CFCharacterSetInvert(qd_t *q) { cs_invert(q, A(0)); }
static void f_CFCharacterSetAddCharactersInRange(qd_t *q) { for (uint32_t c = A(1); c < A(1) + A(2) && c < 0x10000; c++) cs_set(q, A(0), c, 1); }
static void f_CFCharacterSetRemoveCharactersInRange(qd_t *q) { for (uint32_t c = A(1); c < A(1) + A(2) && c < 0x10000; c++) cs_set(q, A(0), c, 0); }
static void f_CFCharacterSetAddCharactersInString(qd_t *q) { cs_add_string(q, A(0), A(1), 1); }
static void f_CFCharacterSetRemoveCharactersInString(qd_t *q) { cs_add_string(q, A(0), A(1), 0); }
static void cs_combine(qd_t *q, uint32_t s, uint32_t o, int intersect)
{
    if (type_of(q, s) != TID_CHARSET || type_of(q, o) != TID_CHARSET) return;
    uint8_t *a = qd_ptr(q, qd_r32(q, s + CS_BITS)), *b = qd_ptr(q, qd_r32(q, o + CS_BITS));
    for (int i = 0; i < 8192; i++) a[i] = intersect ? a[i] & b[i] : a[i] | b[i];
    uint32_t sa = qd_r32(q, s + CS_SUPP) & 1, sb = qd_r32(q, o + CS_SUPP) & 1;
    qd_w32(q, s + CS_SUPP, intersect ? sa & sb : sa | sb);
}
static void f_CFCharacterSetUnion(qd_t *q) { cs_combine(q, A(0), A(1), 0); }
static void f_CFCharacterSetIntersect(qd_t *q) { cs_combine(q, A(0), A(1), 1); }
static void f_CFCharacterSetIsCharacterMember(qd_t *q) { RET(cs_has(q, A(0), A(1) & 0xFFFF)); }
static void f_CFCharacterSetIsLongCharacterMember(qd_t *q) { RET(cs_has(q, A(0), A(1))); }
static void f_CFCharacterSetGetTypeID(qd_t *q) { RET(TID_CHARSET); }
/* CFStringFindCharacterFromSet(s, set, CFRange, options, CFRange *result) -> Boolean */
static void f_CFStringFindCharacterFromSet(qd_t *q)
{
    size_t n;
    uint32_t *u = u32_decode(str_text(q, A(0)), &n);
    size_t loc = A(2) < n ? A(2) : n, end = (size_t)A(2) + A(3) < n ? (size_t)A(2) + A(3) : n;
    int back = (A(4) & 4) != 0, anch = (A(4) & 8) != 0, found = -1;
    for (size_t k = 0; loc + k < end; k++) {
        size_t i = back ? end - 1 - k : loc + k;
        if (cs_has(q, A(1), u[i])) { found = (int)i; break; }
        if (anch) break;
    }
    if (found >= 0 && A(5)) { qd_w32(q, A(5), (uint32_t)found); qd_w32(q, A(5) + 4, 1); }
    free(u);
    RET(found >= 0);
}

/* ---- URL parts (of the URL text: file URLs as file://localhost/path) ---- */
typedef struct { long sch, hs, he, us, ue, hos, hoe, po, poe, ps, pe, qs, fs, n; } uparts_t;
static void url_split(const char *t, uparts_t *u)
{
    long n = (long)strlen(t);
    memset(u, 0xFF, sizeof *u);
    u->n = n;
    const char *colon = strchr(t, ':');
    long sl = (long)strcspn(t, "/?#");
    u->sch = colon && colon != t && colon - t < sl ? colon - t : -1;
    u->ps = u->sch >= 0 ? u->sch + 1 : 0;
    if (t[u->ps] == '/' && t[u->ps + 1] == '/') {
        u->hs = u->ps + 2;
        u->he = u->hs;
        while (t[u->he] && t[u->he] != '/' && t[u->he] != '?' && t[u->he] != '#') u->he++;
        u->ps = u->he;
        u->hos = u->hs; u->hoe = u->he;
        for (long k = u->hs; k < u->he; k++) if (t[k] == '@') { u->us = u->hs; u->ue = k; u->hos = k + 1; }
        for (long k = u->hoe - 1; k >= u->hos && t[k] != ']'; k--)
            if (t[k] == ':') { u->po = k + 1; u->poe = u->hoe; u->hoe = k; break; }
    }
    const char *hash = strchr(t + u->ps, '#'), *qm = strchr(t + u->ps, '?');
    if (hash) u->fs = hash - t + 1;
    if (qm && (!hash || qm < hash)) u->qs = qm - t + 1;
    u->pe = u->qs >= 0 ? u->qs - 1 : u->fs >= 0 ? u->fs - 1 : n;
}
static char *pct_decode(const char *s, size_t n, const char *keep)
{
    char *b = malloc(n + 1);
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '%' && i + 2 < n + 0 && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            char h[3] = { s[i + 1], s[i + 2], 0 };
            int c = (int)strtol(h, NULL, 16);
            if (!keep || !strchr(keep, c) || !c) { b[k++] = (char)c; i += 2; continue; }
        }
        b[k++] = s[i];
    }
    b[k] = 0;
    return b;
}
/* a piece of the URL text as a string (decode: percent escapes resolved), or 0 when absent */
static uint32_t url_piece(qd_t *q, uint32_t url, int which, int decode)
{
    char *t = url_text(q, url);
    if (!t) return 0;
    uparts_t u;
    url_split(t, &u);
    long a = -1, b = -1;
    switch (which) {
    case 1: if (u.sch >= 0) { a = 0; b = u.sch; } break;
    case 2: a = u.hs; b = u.he; break;
    case 3: a = u.ps; b = u.pe; break;
    case 5: if (u.us >= 0) { a = u.us; b = u.ue; char *c = memchr(t + a, ':', (size_t)(b - a)); if (c) b = c - t; } break;
    case 6: if (u.us >= 0) { char *c = memchr(t + u.us, ':', (size_t)(u.ue - u.us)); if (c) { a = c - t + 1; b = u.ue; } } break;
    case 8: a = u.hos; b = u.hoe; if (a >= 0 && t[a] == '[' && b > a + 1 && t[b - 1] == ']') { a++; b--; } break;
    case 11: if (u.qs >= 0) { a = u.qs; b = u.fs >= 0 ? u.fs - 1 : u.n; } break;
    case 12: if (u.fs >= 0) { a = u.fs; b = u.n; } break;
    }
    uint32_t r = 0;
    if (a >= 0 && b >= a) {
        if (decode) { char *d = pct_decode(t + a, (size_t)(b - a), NULL); r = qd_cf_string(q, d); free(d); }
        else r = cf_string_n(q, t + a, (size_t)(b - a));
    }
    free(t);
    return r;
}
static void f_CFURLCopyScheme(qd_t *q) { RET(url_piece(q, A(0), 1, 0)); }
static void f_CFURLCopyNetLocation(qd_t *q) { RET(url_piece(q, A(0), 2, 0)); }
static void f_CFURLCopyHostName(qd_t *q) { RET(url_piece(q, A(0), 8, 1)); }
static void f_CFURLCopyUserName(qd_t *q) { RET(url_piece(q, A(0), 5, 1)); }
static void f_CFURLCopyPassword(qd_t *q) { RET(url_piece(q, A(0), 6, 1)); }
static void f_CFURLCopyQueryString(qd_t *q) { RET(url_piece(q, A(0), 11, 0)); }
static void f_CFURLCopyFragment(qd_t *q) { RET(url_piece(q, A(0), 12, 0)); }
static void f_CFURLCopyStrictPath(qd_t *q)
{
    uint32_t s = url_piece(q, A(0), 3, 0);
    const char *p = s ? qd_cf_cstr(q, s) : NULL;
    if (A(1)) qd_w32(q, A(1), p && p[0] == '/');
    RET(p && p[0] == '/' ? qd_cf_string(q, p + 1) : s);
}
static void f_CFURLCopyParameterString(qd_t *q)
{
    uint32_t s = url_piece(q, A(0), 3, 0);
    const char *p = s ? qd_cf_cstr(q, s) : NULL, *semi = p ? strchr(p, ';') : NULL;
    RET(semi ? qd_cf_string(q, semi + 1) : 0);
}
static void f_CFURLGetPortNumber(qd_t *q)
{
    char *t = url_text(q, A(0));
    uparts_t u;
    if (!t) { RET(0xFFFFFFFFu); return; }
    url_split(t, &u);
    RET(u.po >= 0 && u.poe > u.po ? (uint32_t)atoi(t + u.po) : 0xFFFFFFFFu);
    free(t);
}
/* everything after the path (hierarchical URLs, with separators), else everything after "scheme:" */
static void f_CFURLCopyResourceSpecifier(qd_t *q)
{
    char *t = url_text(q, A(0));
    uparts_t u;
    if (!t) { RET(0); return; }
    url_split(t, &u);
    if (u.hs >= 0 || (u.sch >= 0 && t[u.sch + 1] == '/')) {
        const char *semi = memchr(t + u.ps, ';', (size_t)(u.pe - u.ps));
        long a = semi ? semi - t : u.pe;
        RET(a < u.n ? qd_cf_string(q, t + a) : 0);
    } else RET(u.sch >= 0 ? qd_cf_string(q, t + u.sch + 1) : 0);
    free(t);
}
static void f_CFURLHasDirectoryPath(qd_t *q)
{
    uint32_t s = url_piece(q, A(0), 3, 0);
    const char *p = s ? qd_cf_cstr(q, s) : NULL;
    RET((p && *p && p[strlen(p) - 1] == '/') || (type_of(q, A(0)) == TID_URL && (qd_r32(q, A(0) + 12) & 1)));
}
static void f_CFURLGetBaseURL(qd_t *q) { RET(0); }                /* URLs are made absolute when created */
static void f_CFURLCopyAbsoluteURL(qd_t *q) { RET(A(0)); }
static void f_CFURLCopyLastPathComponent(qd_t *q)
{
    uint32_t s = url_piece(q, A(0), 3, 1);
    char *p = strdup(s ? qd_cf_cstr(q, s) : "");
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') p[--n] = 0;
    char *sl = strrchr(p, '/');
    RET(qd_cf_string(q, sl && sl[1] ? sl + 1 : p));
    free(p);
}
static void f_CFURLCopyPathExtension(qd_t *q)
{
    uint32_t s = url_piece(q, A(0), 3, 1);
    const char *p = s ? qd_cf_cstr(q, s) : "";
    const char *sl = strrchr(p, '/'), *dot = strrchr(sl ? sl : p, '.');
    RET(dot && dot[1] && dot != (sl ? sl + 1 : p) ? qd_cf_string(q, dot + 1) : 0);
}
/* the stored text with its path part replaced */
static uint32_t url_with_path(qd_t *q, uint32_t url, const char *ext, int del)
{
    const char *st = qd_cf_url_path(q, url);
    if (!st) return 0;
    long ps = 0, pe = (long)strlen(st);
    if (st[0] != '/') { uparts_t u; url_split(st, &u); ps = u.ps; pe = u.pe; }
    char *b = malloc(strlen(st) + (ext ? strlen(ext) : 0) + 4);
    long e = pe, trail = 0;
    while (e > ps && st[e - 1] == '/') { e--; trail++; }
    long last = e;
    while (last > ps && st[last - 1] != '/') last--;
    long cut = e;
    if (del) { for (long k = e - 1; k > last; k--) if (st[k] == '.') { cut = k; break; } }
    memcpy(b, st, (size_t)cut);
    size_t k = (size_t)cut;
    if (ext) { b[k++] = '.'; strcpy(b + k, ext); k += strlen(ext); }
    memcpy(b + k, st + e, strlen(st) - (size_t)e + 1);
    uint32_t r = url_for(q, b, type_of(q, url) == TID_URL ? (int)(qd_r32(q, url + 12) & 1) : 0);
    (void)trail;
    free(b);
    return r;
}
static void f_CFURLCreateCopyAppendingPathExtension(qd_t *q) { RET(url_with_path(q, A(1), str_text(q, A(2)), 0)); }
static void f_CFURLCreateCopyDeletingPathExtension(qd_t *q) { RET(url_with_path(q, A(1), NULL, 1)); }
/* CFURLCreateStringByAddingPercentEscapes(alloc, s, leaveUnescaped, toEscape, encoding) */
static void f_CFURLCreateStringByAddingPercentEscapes(qd_t *q)
{
    const char *s = str_text(q, A(1)), *leave = A(2) ? str_text(q, A(2)) : "", *esc = A(3) ? str_text(q, A(3)) : "";
    size_t n = strlen(s), k = 0;
    char *b = malloc(n * 3 + 1);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        int bad = c <= 0x20 || c >= 0x7F || strchr("\"<>\\^`{|}%", c) || (c && strchr(esc, c));
        if (c == '%' && i + 2 < n && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) bad = 0;
        if (bad && c < 0x80 && strchr(leave, c) && c) bad = 0;
        if (bad) k += (size_t)sprintf(b + k, "%%%02X", c); else b[k++] = (char)c;
    }
    b[k] = 0;
    RET(cf_string_n(q, b, k));
    free(b);
}
/* ...ByReplacingPercentEscapes(alloc, s, leaveEscaped): NULL leaves the string as it is */
static void f_CFURLCreateStringByReplacingPercentEscapes(qd_t *q)
{
    const char *s = str_text(q, A(1));
    if (!A(2)) { RET(qd_cf_string(q, s)); return; }
    char *d = pct_decode(s, strlen(s), str_text(q, A(2)));
    RET(qd_cf_string(q, d));
    free(d);
}
static void f_CFURLCreateFromComponents(qd_t *q) { RET(0); }
/* relative URL text against a base URL text (RFC 3986, enough for the web) */
static char *url_resolve(const char *base, const char *rel)
{
    uparts_t b;
    size_t rl = strlen(rel), bl = strlen(base);
    const char *c = strchr(rel, ':');
    if (c && c != rel && (size_t)(c - rel) < strcspn(rel, "/?#")) return strdup(rel);
    url_split(base, &b);
    char *o = malloc(bl + rl + 8);
    if (rel[0] == '/' && rel[1] == '/') { sprintf(o, "%.*s:%s", (int)(b.sch >= 0 ? b.sch : 0), base, rel); return o; }
    long keep;
    if (rel[0] == '/') keep = b.ps;
    else if (rel[0] == '?') keep = b.pe;
    else if (rel[0] == '#' || !rel[0]) keep = b.fs >= 0 ? b.fs - 1 : b.n;
    else {
        keep = b.pe;
        while (keep > b.ps && base[keep - 1] != '/') keep--;
        if (keep == b.ps && b.hs >= 0) { memcpy(o, base, (size_t)keep); o[keep] = '/'; strcpy(o + keep + 1, rel); goto dots; }
    }
    memcpy(o, base, (size_t)keep);
    strcpy(o + keep, rel);
dots:;
    /* remove "./" and "seg/../" in the path */
    uparts_t u;
    url_split(o, &u);
    char *p = strndup(o + u.ps, (size_t)(u.pe - u.ps)), *out = malloc(strlen(p) + 2);
    size_t k = 0;
    for (char *s = p; *s;) {
        if (!strncmp(s, "/./", 3)) { s += 2; continue; }
        if (!strcmp(s, "/.")) { out[k++] = '/'; break; }
        if (!strncmp(s, "/../", 4) || !strcmp(s, "/..")) {
            while (k > 0 && out[k - 1] != '/') k--;
            if (k > 0) k--;
            if (!s[3]) { out[k++] = '/'; break; }
            s += 3;
            continue;
        }
        out[k++] = *s++;
    }
    out[k] = 0;
    char *r = malloc(strlen(o) + 2);
    sprintf(r, "%.*s%s%s", (int)u.ps, o, out, o + u.pe);
    free(p); free(out); free(o);
    return r;
}
/* text -> URL object: file URLs keep their path (that is how this file stores them) */
static uint32_t url_from_text(qd_t *q, const char *s)
{
    if (!strncmp(s, "file://", 7)) {
        const char *p = s + 7;
        if (!strncmp(p, "localhost", 9)) p += 9;
        if (*p == '/') {
            char *d = pct_decode(p, strcspn(p, "?#"), NULL);
            size_t l = strlen(d);
            uint32_t r = url_for(q, d, l > 1 && d[l - 1] == '/');
            free(d);
            return r;
        }
    }
    return url_for(q, s, 0);
}
/* CFURLCreateWithString(alloc, string, baseURL) */
static void f_CFURLCreateWithString2(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(1));
    if (!s) { RET(0); return; }
    char *base = A(2) ? url_text(q, A(2)) : NULL;
    if (base) {
        char *r = url_resolve(base, s);
        RET(url_from_text(q, r));
        free(r); free(base);
        return;
    }
    RET(url_from_text(q, s));
}

/* ---- arrays, data, dictionaries ---- */
static void f_CFArrayAppendArray(qd_t *q)
{
    uint32_t a = A(0), o = A(1);
    for (uint32_t i = A(2); i < A(2) + A(3) && i < qd_cf_array_count(q, o); i++) qd_cf_array_append(q, a, qd_cf_array_get(q, o, i));
}
static void f_CFArrayContainsValue(qd_t *q)
{
    for (uint32_t i = A(1); i < A(1) + A(2) && i < qd_cf_array_count(q, A(0)); i++)
        if (cf_equal(q, qd_cf_array_get(q, A(0), i), A(3))) { RET(1); return; }
    RET(0);
}
static void f_CFArrayGetCountOfValue(qd_t *q)
{
    uint32_t c = 0;
    for (uint32_t i = A(1); i < A(1) + A(2) && i < qd_cf_array_count(q, A(0)); i++)
        if (cf_equal(q, qd_cf_array_get(q, A(0), i), A(3))) c++;
    RET(c);
}
static void f_CFArrayCreateCopy(qd_t *q)
{
    uint32_t a = qd_cf_array(q);
    for (uint32_t i = 0; i < qd_cf_array_count(q, A(1)); i++) qd_cf_array_append(q, a, qd_cf_array_get(q, A(1), i));
    RET(a);
}
static void f_CFArrayGetLastIndexOfValue(qd_t *q)
{
    uint32_t n = qd_cf_array_count(q, A(0));
    for (uint32_t k = 0; k < A(2); k++) {
        uint32_t i = A(1) + A(2) - 1 - k;
        if (i < n && cf_equal(q, qd_cf_array_get(q, A(0), i), A(3))) { RET(i); return; }
    }
    RET(0xFFFFFFFFu);
}
static void f_CFArrayGetValues(qd_t *q)
{
    for (uint32_t k = 0; k < A(2); k++) qd_w32(q, A(3) + 4 * k, qd_cf_array_get(q, A(0), A(1) + k));
}
static void f_CFArrayInsertValueAtIndex(qd_t *q) { if (type_of(q, A(0)) == TID_ARRAY) qd_cf_array_insert(q, A(0), A(1), A(2)); }
static void f_CFArraySetValueAtIndex(qd_t *q)
{
    if (type_of(q, A(0)) != TID_ARRAY) return;
    if (A(1) == qd_cf_array_count(q, A(0))) qd_cf_array_append(q, A(0), A(2)); else qd_cf_array_set(q, A(0), A(1), A(2));
}
static void f_CFArrayExchangeValuesAtIndices(qd_t *q)
{
    uint32_t a = qd_cf_array_get(q, A(0), A(1)), b = qd_cf_array_get(q, A(0), A(2));
    qd_cf_array_set(q, A(0), A(1), b);
    qd_cf_array_set(q, A(0), A(2), a);
}
/* CFArrayReplaceValues(array, CFRange, newValues*, newCount) */
static void f_CFArrayReplaceValues(qd_t *q)
{
    uint32_t a = A(0), loc = A(1), len = A(2), nv = A(3), nn = A(4);
    if (type_of(q, a) != TID_ARRAY) return;
    for (uint32_t k = 0; k < len && loc < qd_cf_array_count(q, a); k++) qd_cf_array_remove(q, a, loc);
    for (uint32_t k = 0; k < nn; k++) qd_cf_array_insert(q, a, loc + k, qd_r32(q, nv + 4 * k));
}
/* CFArraySortValues(array, CFRange, comparator, context): a stable merge sort, the comparator in PowerPC code */
static uint32_t sort_fn, sort_ctx;
static int sort_cmp(qd_t *q, uint32_t x, uint32_t y)
{
    uint32_t a[3] = { x, y, sort_ctx };
    return (int32_t)qd_call(q, sort_fn, 3, a);
}
static void merge_sort(qd_t *q, uint32_t *v, uint32_t *t, size_t n)
{
    if (n < 2) return;
    size_t h = n / 2;
    merge_sort(q, v, t, h);
    merge_sort(q, v + h, t, n - h);
    size_t i = 0, j = h, k = 0;
    while (i < h && j < n) t[k++] = sort_cmp(q, v[j], v[i]) < 0 ? v[j++] : v[i++];
    while (i < h) t[k++] = v[i++];
    while (j < n) t[k++] = v[j++];
    memcpy(v, t, n * 4);
}
static void f_CFArraySortValues(qd_t *q)
{
    uint32_t a = A(0), loc = A(1), len = A(2), n = qd_cf_array_count(q, a);
    if (!A(3) || loc >= n) return;
    if (loc + len > n) len = n - loc;
    uint32_t *v = malloc(len * 4 + 4), *t = malloc(len * 4 + 4);
    for (uint32_t i = 0; i < len; i++) v[i] = qd_cf_array_get(q, a, loc + i);
    uint32_t of = sort_fn, oc = sort_ctx;
    sort_fn = A(3); sort_ctx = A(4);
    merge_sort(q, v, t, len);
    sort_fn = of; sort_ctx = oc;
    for (uint32_t i = 0; i < len; i++) qd_cf_array_set(q, a, loc + i, v[i]);
    free(v); free(t);
}
/* CFArrayBSearchValues(array, CFRange, value, comparator, context) */
static void f_CFArrayBSearchValues(qd_t *q)
{
    uint32_t a = A(0), lo = A(1), hi = A(1) + A(2);
    uint32_t of = sort_fn, oc = sort_ctx;
    sort_fn = A(4); sort_ctx = A(5);
    while (lo < hi) {
        uint32_t m = lo + (hi - lo) / 2;
        if (sort_cmp(q, qd_cf_array_get(q, a, m), A(3)) < 0) lo = m + 1; else hi = m;
    }
    sort_fn = of; sort_ctx = oc;
    RET(lo);
}
static void f_CFDataCreateWithBytesNoCopy(qd_t *q) { RET(data_obj(q, qd_ptr(q, A(1)), A(2))); }
static void f_CFDataCreateCopy(qd_t *q) { RET(data_obj(q, qd_ptr(q, qd_cf_data_ptr(q, A(1))), qd_cf_data_len(q, A(1)))); }
static void f_CFDataGetBytes(qd_t *q)
{
    uint32_t n = qd_cf_data_len(q, A(0)), loc = A(1), len = A(2);
    if (loc > n) return;
    if (loc + len > n) len = n - loc;
    if (len) memcpy(qd_ptr(q, A(3)), qd_ptr(q, qd_cf_data_ptr(q, A(0)) + loc), len);
}
/* CFDataReplaceBytes(data, CFRange, newBytes, newLength) */
static void data_replace(qd_t *q, uint32_t d, uint32_t loc, uint32_t len, const uint8_t *nb, uint32_t nn)
{
    if (type_of(q, d) != TID_DATA) return;
    uint32_t n = qd_r32(q, d + 8);
    if (loc > n) loc = n;
    if (loc + len > n) len = n - loc;
    uint8_t *tmp = malloc(n + nn + 1);
    memcpy(tmp, qd_ptr(q, qd_r32(q, d + 12)), loc);
    if (nn) memcpy(tmp + loc, nb, nn);
    memcpy(tmp + loc + nn, qd_ptr(q, qd_r32(q, d + 12) + loc + len), n - loc - len);
    uint32_t m = n - len + nn;
    data_reserve(q, d, m);
    memcpy(qd_ptr(q, qd_r32(q, d + 12)), tmp, m);
    qd_w32(q, d + 8, m);
    free(tmp);
}
static void f_CFDataReplaceBytes(qd_t *q)
{
    uint32_t nn = A(4);
    uint8_t *nb = nn ? malloc(nn) : NULL;
    if (nn) memcpy(nb, qd_ptr(q, A(3)), nn);
    data_replace(q, A(0), A(1), A(2), nb, nn);
    free(nb);
}
static void f_CFDataDeleteBytes(qd_t *q) { data_replace(q, A(0), A(1), A(2), NULL, 0); }
static void f_CFDictionaryRemoveAllValues(qd_t *q) { if (type_of(q, A(0)) == TID_DICT) qd_w32(q, A(0) + 8, 0); }
static void f_CFDictionaryCreateCopy(qd_t *q)
{
    uint32_t d = qd_cf_dict(q), s = A(1);
    for (uint32_t i = 0; i < qd_cf_dict_count(q, s); i++) qd_cf_dict_set(q, d, qd_cf_dict_key(q, s, i), qd_cf_dict_value(q, s, i));
    RET(d);
}

/* ---- CFDate: an absolute time (seconds since 2001-01-01 GMT) at +8 ---- */
static double dget(qd_t *q, uint32_t a) { uint64_t v = ((uint64_t)qd_r32(q, a) << 32) | qd_r32(q, a + 4); double d; memcpy(&d, &v, 8); return d; }
static void dput(qd_t *q, uint32_t a, double d) { uint64_t v; memcpy(&v, &d, 8); qd_w32(q, a, (uint32_t)(v >> 32)); qd_w32(q, a + 4, (uint32_t)v); }
static void set_farg(qd_t *q, int i, double d) { memcpy(&q->p.cpu.fpr[1 + i], &d, 8); }
static uint32_t date_new(qd_t *q, double at) { uint32_t o = new_obj(q, TID_DATE, 16); dput(q, o + 8, at); return o; }
static double date_at(qd_t *q, uint32_t d) { return type_of(q, d) == TID_DATE ? dget(q, d + 8) : 0; }
static void f_CFDateCreate(qd_t *q) { RET(date_new(q, qd_farg(q, 0))); }      /* (alloc, at in f1) */
static void f_CFDateGetAbsoluteTime(qd_t *q) { qd_fret(q, date_at(q, A(0))); }
static void f_CFDateGetTimeIntervalSinceDate(qd_t *q) { qd_fret(q, date_at(q, A(0)) - date_at(q, A(1))); }
static void f_CFDateCompare(qd_t *q)
{
    double a = date_at(q, A(0)), b = date_at(q, A(1));
    RET(a < b ? (uint32_t)-1 : a > b);
}
static void f_CFDateGetTypeID(qd_t *q) { RET(TID_DATE); }
static void f_CFDateFormatterCreateStringWithDate(qd_t *q)      /* (alloc, formatter, date) */
{
    set_farg(q, 0, date_at(q, A(2)));
    f_CFDateFormatterCreateStringWithAbsoluteTime(q);
}
static void f_CFDateFormatterSetProperty(qd_t *q) { (void)q; }

/* ---- CFTimeZone: name at +8, seconds east of GMT at +12, fixed (no daylight saving) at +16 ---- */
static long zone_offset(const char *name, time_t t)
{
    struct tm tm;
    if (!name || !*name) { localtime_r(&t, &tm); return tm.tm_gmtoff; }
    char *old = getenv("TZ") ? strdup(getenv("TZ")) : NULL;
    setenv("TZ", name, 1);
    tzset();
    localtime_r(&t, &tm);
    if (old) { setenv("TZ", old, 1); free(old); } else unsetenv("TZ");
    tzset();
    return tm.tm_gmtoff;
}
static uint32_t tz_new(qd_t *q, const char *name, int32_t off, int fixed)
{
    uint32_t o = new_obj(q, TID_TIMEZONE, 20);
    qd_w32(q, o + 8, qd_cf_string(q, name));
    qd_w32(q, o + 12, (uint32_t)off);
    qd_w32(q, o + 16, (uint32_t)fixed);
    return o;
}
static uint32_t sys_tz;
static void f_CFTimeZoneCopySystem(qd_t *q)
{
    if (!sys_tz) {
        char name[256] = "GMT";
        const char *e = getenv("TZ");
        ssize_t n;
        if (e && *e) snprintf(name, sizeof name, "%s", *e == ':' ? e + 1 : e);
        else if ((n = readlink("/etc/localtime", name, sizeof name - 1)) > 0) {
            name[n] = 0;
            char *z = strstr(name, "zoneinfo/");
            if (z) memmove(name, z + 9, strlen(z + 9) + 1);
        }
        sys_tz = tz_new(q, name, 0, 0);
    }
    RET(sys_tz);
}
static void f_CFTimeZoneCreateWithName(qd_t *q)   /* (alloc, name, tryAbbrev) */
{
    const char *n = qd_cf_cstr(q, A(1));
    if (!n || !*n) { RET(0); return; }
    if (!strcmp(n, "GMT") || !strcmp(n, "UTC")) { RET(tz_new(q, n, 0, 1)); return; }
    char p[512];
    struct stat st;
    snprintf(p, sizeof p, "/usr/share/zoneinfo/%s", n);
    RET(stat(p, &st) ? 0 : tz_new(q, n, 0, 0));
}
static void f_CFTimeZoneCreate(qd_t *q) { f_CFTimeZoneCreateWithName(q); }   /* (alloc, name, data): the data is not read */
static void f_CFTimeZoneCreateWithTimeIntervalFromGMT(qd_t *q)
{
    int32_t off = (int32_t)qd_farg(q, 0);
    char n[32];
    snprintf(n, sizeof n, "GMT%c%02d%02d", off < 0 ? '-' : '+', abs(off) / 3600, abs(off) / 60 % 60);
    RET(tz_new(q, off ? n : "GMT", off, 1));
}
static long tz_offset(qd_t *q, uint32_t tz, double at)
{
    if (!tz) tz = (f_CFTimeZoneCopySystem(q), sys_tz);
    if (type_of(q, tz) != TID_TIMEZONE) return 0;
    if (qd_r32(q, tz + 16)) return (int32_t)qd_r32(q, tz + 12);
    return zone_offset(tz == sys_tz ? NULL : qd_cf_cstr(q, qd_r32(q, tz + 8)), (time_t)(at + 978307200.0));
}
static void f_CFTimeZoneGetSecondsFromGMT(qd_t *q) { qd_fret(q, (double)tz_offset(q, A(0), qd_farg(q, 0))); }
static void f_CFTimeZoneGetName(qd_t *q) { RET(type_of(q, A(0)) == TID_TIMEZONE ? qd_r32(q, A(0) + 8) : 0); }
static void f_CFTimeZoneGetTypeID(qd_t *q) { RET(TID_TIMEZONE); }

/* Gregorian dates: { SInt32 year; SInt8 month, day, hour, minute; double second } (16 bytes) */
static void abs_to_tm(qd_t *q, double at, uint32_t tz, struct tm *tm, double *sec)
{
    double l = at + (double)tz_offset(q, tz, at) + 978307200.0, w = floor(l);
    time_t t = (time_t)w;
    gmtime_r(&t, tm);
    if (sec) *sec = tm->tm_sec + (l - w);
}
static void f_CFAbsoluteTimeGetGregorianDate(qd_t *q)     /* hidden result in r3; at in f1; tz after it */
{
    struct tm tm;
    double s;
    abs_to_tm(q, qd_farg(q, 0), A(3), &tm, &s);
    uint32_t r = A(0);
    qd_w32(q, r, (uint32_t)(tm.tm_year + 1900));
    qd_ptr(q, r)[4] = (uint8_t)(tm.tm_mon + 1);
    qd_ptr(q, r)[5] = (uint8_t)tm.tm_mday;
    qd_ptr(q, r)[6] = (uint8_t)tm.tm_hour;
    qd_ptr(q, r)[7] = (uint8_t)tm.tm_min;
    dput(q, r + 8, s);
}
static void f_CFGregorianDateGetAbsoluteTime(qd_t *q)     /* the date in r3..r6, tz in r7 */
{
    uint32_t w1 = A(1);
    struct tm tm = { 0 };
    tm.tm_year = (int32_t)A(0) - 1900;
    tm.tm_mon = (int8_t)(w1 >> 24) - 1;
    tm.tm_mday = (int8_t)(w1 >> 16);
    tm.tm_hour = (int8_t)(w1 >> 8);
    tm.tm_min = (int8_t)w1;
    uint64_t v = ((uint64_t)A(2) << 32) | A(3);
    double sec;
    memcpy(&sec, &v, 8);
    double l = (double)timegm(&tm) + sec - 978307200.0;
    qd_fret(q, l - (double)tz_offset(q, A(4), l));
}
static void f_CFAbsoluteTimeGetDayOfYear(qd_t *q) { struct tm tm; abs_to_tm(q, qd_farg(q, 0), A(2), &tm, NULL); RET(tm.tm_yday + 1); }
static void f_CFAbsoluteTimeGetDayOfWeek(qd_t *q) { struct tm tm; abs_to_tm(q, qd_farg(q, 0), A(2), &tm, NULL); RET(tm.tm_wday ? tm.tm_wday : 7); }

/* ---- CFError: domain at +8, code at +12, userInfo at +16 ---- */
static uint32_t err_new(qd_t *q, uint32_t domain, int32_t code, uint32_t info)
{
    uint32_t o = new_obj(q, TID_ERROR, 20);
    qd_w32(q, o + 8, domain);
    qd_w32(q, o + 12, (uint32_t)code);
    qd_w32(q, o + 16, info);
    return o;
}
static void f_CFErrorCreate(qd_t *q) { RET(err_new(q, A(1), (int32_t)A(2), A(3))); }
static void f_CFErrorGetDomain(qd_t *q) { RET(type_of(q, A(0)) == TID_ERROR ? qd_r32(q, A(0) + 8) : 0); }
static void f_CFErrorGetCode(qd_t *q) { RET(type_of(q, A(0)) == TID_ERROR ? qd_r32(q, A(0) + 12) : 0); }
static void f_CFErrorCopyUserInfo(qd_t *q)
{
    uint32_t i = type_of(q, A(0)) == TID_ERROR ? qd_r32(q, A(0) + 16) : 0;
    RET(i ? i : qd_cf_dict(q));
}
static void f_CFErrorCopyDescription(qd_t *q)
{
    uint32_t e = A(0);
    if (type_of(q, e) != TID_ERROR) { RET(0); return; }
    uint32_t info = qd_r32(q, e + 16), d = info ? qd_cf_dict_get(q, info, "NSLocalizedDescription") : 0;
    if (d) { RET(d); return; }
    const char *dom = qd_cf_cstr(q, qd_r32(q, e + 8));
    int32_t code = (int32_t)qd_r32(q, e + 12);
    char b[512];
    if (dom && !strcmp(dom, "NSPOSIXErrorDomain") && code > 0)
        snprintf(b, sizeof b, "The operation couldn\xe2\x80\x99t be completed. %s", strerror(code));
    else
        snprintf(b, sizeof b, "The operation couldn\xe2\x80\x99t be completed. (%s error %d.)", dom ? dom : "?", code);
    RET(qd_cf_string(q, b));
}
static void f_CFErrorGetTypeID(qd_t *q) { RET(TID_ERROR); }
/* CFStreamErrorFromCFError(err): a CFStreamError { CFIndex domain; SInt32 error } through the hidden pointer */
static void f_CFStreamErrorFromCFError(qd_t *q)
{
    uint32_t r = A(0), e = A(1);
    int32_t dom = 0, code = 0;
    if (type_of(q, e) == TID_ERROR) {
        const char *d = qd_cf_cstr(q, qd_r32(q, e + 8));
        code = (int32_t)qd_r32(q, e + 12);
        dom = d && !strcmp(d, "NSPOSIXErrorDomain") ? 1 : d && !strcmp(d, "NSOSStatusErrorDomain") ? 2 : -1;
    }
    qd_w32(q, r, (uint32_t)dom);
    qd_w32(q, r + 4, (uint32_t)code);
}

/* ---- allocators: all of them are the default (malloc) one ---- */
static void f_CFAllocatorAllocate(qd_t *q) { RET(A(1) ? qd_malloc(q, A(1)) : 0); }
static void f_CFAllocatorDeallocate(qd_t *q) { if (A(1)) qd_free(q, A(1)); }
static void f_CFAllocatorReallocate(qd_t *q) { RET(qd_realloc(q, A(1), A(2))); }
static void f_CFAllocatorGetDefault(qd_t *q) { RET(0); }
static void f_CFAllocatorGetPreferredSizeForSize(qd_t *q) { RET(A(1)); }

/* CFLog(level, format, ...): on stderr when QRX_DARWIN_ASL is set */
static void f_CFLog(qd_t *q)
{
    const char *fmt = qd_cf_cstr(q, A(1));
    if (!fmt || !getenv("QRX_DARWIN_ASL")) return;
    char *s = qd_format_objc(q, fmt, 2, 0);
    fprintf(stderr, "qrx-darwin: CFLog(%d): %.2000s\n", (int)A(0), s ? s : fmt);
    free(s);
}

/* ---- CFNotificationCenter: one list of observers; the distributed and Darwin centers are local too ---- */
typedef struct { uint32_t center, observer, cb, name, object; } cfnob_t;
static cfnob_t *cfnobs;
static int ncfnobs, capcfnobs;
static void f_CFNotificationCenterGetLocalCenter(qd_t *q) { RET(0x514E4C43); }
static void f_CFNotificationCenterGetDistributedCenter(qd_t *q) { RET(0x514E4443); }
static void f_CFNotificationCenterGetDarwinNotifyCenter(qd_t *q) { RET(0x514E5743); }
/* (center, observer, callBack, name, object, suspensionBehavior) */
static void f_CFNotificationCenterAddObserver(qd_t *q)
{
    if (!A(2)) return;
    if (ncfnobs == capcfnobs) cfnobs = realloc(cfnobs, sizeof *cfnobs * (capcfnobs = capcfnobs ? capcfnobs * 2 : 16));
    cfnobs[ncfnobs++] = (cfnob_t){ A(0), A(1), A(2), A(3), A(4) };
}
static void nob_remove(uint32_t center, uint32_t observer, qd_t *q, uint32_t name, uint32_t object, int every)
{
    for (int i = 0; i < ncfnobs; )
        if (cfnobs[i].center == center && cfnobs[i].observer == observer &&
            (every || ((!name || (cfnobs[i].name && cf_equal(q, cfnobs[i].name, name))) && (!object || cfnobs[i].object == object))))
            cfnobs[i] = cfnobs[--ncfnobs];
        else
            i++;
}
static void f_CFNotificationCenterRemoveObserver(qd_t *q) { nob_remove(A(0), A(1), q, A(2), A(3), 0); }
static void f_CFNotificationCenterRemoveEveryObserver(qd_t *q) { nob_remove(A(0), A(1), q, 0, 0, 1); }
/* (center, name, object, userInfo, deliverImmediately or options): callBack(center, observer, name, object, userInfo) */
static void f_CFNotificationCenterPostNotification(qd_t *q)
{
    uint32_t c = A(0), name = A(1), obj = A(2), info = A(3);
    int n = ncfnobs;
    cfnob_t *l = malloc(sizeof *l * (n ? n : 1));
    memcpy(l, cfnobs, sizeof *l * n);           /* callbacks may add or remove observers */
    for (int i = 0; i < n; i++) {
        if (l[i].center != c || (l[i].name && !cf_equal(q, l[i].name, name)) || (l[i].object && l[i].object != obj)) continue;
        uint32_t a[5] = { c, l[i].observer, name, obj, info };
        qd_call(q, l[i].cb, 5, a);
    }
    free(l);
}
static void f_CFNotificationCenterPostNotificationWithOptions(qd_t *q) { f_CFNotificationCenterPostNotification(q); }
static void f_CFNotificationCenterGetTypeID(qd_t *q) { RET(44); }

/* ---- preferences beyond the application's ---- */
static void f_CFPreferencesCopyValue(qd_t *q) { f_CFPreferencesCopyAppValue(q); }     /* (key, app, user, host) */
static void f_CFPreferencesAppValueIsForced(qd_t *q) { RET(0); }
static void f_CFPreferencesSetValue(qd_t *q) { (void)q; }
static void f_CFPreferencesSynchronize(qd_t *q) { RET(1); }
static void f_CFPreferencesCopyKeyList(qd_t *q) { RET(0); }
static void f_CFPreferencesCopyMultiple(qd_t *q) { RET(qd_cf_dict(q)); }

/* ---- run loop: CFRunLoopRun runs the current thread's run loop until CFRunLoopStop on it;
 * other threads yield meanwhile ---- */
static uint32_t rl_stopped[64];
static int rl_take_stop(uint32_t rl)
{
    for (int i = 0; i < 64; i++) if (rl_stopped[i] == rl) { rl_stopped[i] = 0; return 1; }
    return 0;
}
static void f_CFRunLoopRun(qd_t *q)
{
    uint32_t rl = qd_cf_current_runloop(q);
    while (!rl_take_stop(rl) && !q->exited)
        qd_ns_run_once(q, 0.05);           /* on another thread: its timers, sources and performs */
}
static void f_CFRunLoopStop(qd_t *q)
{
    uint32_t rl = A(0) ? A(0) : MAIN_RL;
    for (int i = 0; i < 64; i++) if (rl_stopped[i] == rl) return;
    for (int i = 0; i < 64; i++) if (!rl_stopped[i]) { rl_stopped[i] = rl; return; }
}
static void f_CFRunLoopCopyCurrentMode(qd_t *q) { RET(qd_cf_string(q, "kCFRunLoopDefaultMode")); }
static void f_CFRunLoopIsWaiting(qd_t *q) { RET(0); }
static void f_CFRunLoopSourceGetContext(qd_t *q) { if (A(1)) memset(qd_ptr(q, A(1)), 0, 40); }

/* ---- streams ---- */
/* read streams on memory: the bytes in an unlinked file */
static uint32_t rs_from_bytes(qd_t *q, uint32_t ptr, uint32_t len)
{
    char t[64] = "/tmp/qrx-darwin-rs-XXXXXX";
    int fd = mkstemp(t);
    if (fd < 0) return 0;
    unlink(t);
    const uint8_t *b = ptr ? qd_ptr(q, ptr) : NULL;
    for (uint32_t off = 0; b && len > off; ) {
        ssize_t k = write(fd, b + off, len - off);
        if (k <= 0) break;
        off += (uint32_t)k;
    }
    char p[64];
    snprintf(p, sizeof p, "/proc/self/fd/%d", fd);
    uint32_t o = new_obj(q, TID_RSTREAM, 24);
    qd_w32(q, o + 8, qd_strdup(q, p));
    qd_w32(q, o + 12, (uint32_t)-1);
    return o;
}
/* (alloc, bytes, length, bytesDeallocator) */
static void f_CFReadStreamCreateWithBytesNoCopy(qd_t *q) { RET(rs_from_bytes(q, A(1), A(2))); }
static void f_CFReadStreamCreateWithData(qd_t *q) { RET(rs_from_bytes(q, qd_cf_data_ptr(q, A(1)), qd_cf_data_len(q, A(1)))); }
static void f_CFReadStreamCreate(qd_t *q) { RET(0); }     /* streams with custom callbacks are not offered */
static void f_CFReadStreamCopyError(qd_t *q)
{
    if (qd_cfhttp_dispatch(q, "CopyError")) return;
    uint32_t o = A(0);
    RET(type_of(q, o) == TID_RSTREAM && qd_r32(q, o + 16) == 7 ? err_new(q, qd_cf_string(q, "NSPOSIXErrorDomain"), 2, 0) : 0);
}
static void f_CFReadStreamGetBuffer(qd_t *q) { if (A(2)) qd_w32(q, A(2), 0); RET(0); }
static void f_CFReadStreamSignalEvent(qd_t *q) { (void)q; }
static void f_CFWriteStreamCopyError(qd_t *q) { RET(0); }
static void f_CFWriteStreamGetError(qd_t *q) { qd_w32(q, A(0), 0); qd_w32(q, A(0) + 4, 0); }   /* hidden result */
static void f_CFWriteStreamSetClient(qd_t *q) { RET(0); }
static void f_CFWriteStreamScheduleWithRunLoop(qd_t *q) { (void)q; }
static void f_CFWriteStreamUnscheduleFromRunLoop(qd_t *q) { (void)q; }
/* CFPropertyListWriteToStream(plist, stream, format, errorString*): XML into a memory write stream */
static void f_CFPropertyListWriteToStream(qd_t *q)
{
    uint32_t o = A(1);
    char *x = type_of(q, o) == TID_WSTREAM ? qd_plist_xml(q, A(0)) : NULL;
    if (!x) { if (A(3)) qd_w32(q, A(3), qd_cf_string(q, "cannot write the property list")); RET(0); return; }
    uint32_t d = qd_r32(q, o + 8), len = qd_cf_data_len(q, d), n = (uint32_t)strlen(x), p = qd_malloc(q, len + n + 1);
    if (len) memcpy(qd_ptr(q, p), qd_ptr(q, qd_cf_data_ptr(q, d)), len);
    memcpy(qd_ptr(q, p + len), x, n);
    qd_cf_data_set(q, d, p, len + n);
    free(x);
    RET(n);
}
static void f_CFPropertyListCreateXMLData(qd_t *q)        /* (alloc, plist) */
{
    char *x = qd_plist_xml(q, A(1));
    RET(x ? data_obj(q, x, (uint32_t)strlen(x)) : 0);
    free(x);
}
static void f_CFPropertyListCreateDeepCopy(qd_t *q)       /* (alloc, plist, options): through XML */
{
    char *x = qd_plist_xml(q, A(1));
    RET(x ? qd_plist_parse(q, (const uint8_t *)x, strlen(x)) : A(1));
    free(x);
}

/* ---- bundles ---- */
static const char *bundle_path(qd_t *q, uint32_t b, char *out, size_t n)
{
    const char *p = qd_cf_url_path(q, b);
    if (!p) return NULL;
    snprintf(out, n, "%s", p);
    size_t l = strlen(out);
    while (l > 1 && out[l - 1] == '/') out[--l] = 0;
    return out;
}
static uint8_t *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096, k;
    uint8_t *b = malloc(cap);
    *n = 0;
    while ((k = fread(b + *n, 1, cap - *n, f)) > 0)
        if ((*n += k) == cap) b = realloc(b, cap *= 2);
    fclose(f);
    return b;
}
typedef struct { uint32_t bundle, dict; } infocache_t;
static infocache_t infocache[64];
static int ninfocache;
static void f_CFBundleGetInfoDictionary(qd_t *q)
{
    uint32_t b = A(0);
    for (int i = 0; i < ninfocache; i++) if (infocache[i].bundle == b) { RET(infocache[i].dict); return; }
    char bp[4096], path[4200];
    uint32_t d = 0;
    if (bundle_path(q, b, bp, sizeof bp)) {
        size_t n;
        snprintf(path, sizeof path, "%s/Contents/Info.plist", bp);
        uint8_t *x = read_file(path, &n);
        if (!x) { snprintf(path, sizeof path, "%s/Resources/Info.plist", bp); x = read_file(path, &n); }
        if (x) { d = qd_plist_parse(q, x, n); free(x); }
    }
    if (type_of(q, d) != TID_DICT) d = qd_cf_dict(q);
    if (ninfocache < 64) infocache[ninfocache++] = (infocache_t){ b, d };
    RET(d);
}
static void f_CFBundleGetLocalInfoDictionary(qd_t *q) { RET(0); }
static void f_CFBundleCopyInfoDictionaryForURL(qd_t *q) { f_CFBundleGetInfoDictionary(q); }
static const char *res_dir(const char *bundle, char *out, size_t n)
{
    struct stat st;
    snprintf(out, n, "%s/Contents/Resources", bundle);
    if (stat(out, &st)) snprintf(out, n, "%s/Resources", bundle);
    return out;
}
static void f_CFBundleCopyBundleLocalizations(qd_t *q)
{
    char bp[4096], rd[4200];
    uint32_t a = qd_cf_array(q);
    DIR *d = bundle_path(q, A(0), bp, sizeof bp) ? opendir(res_dir(bp, rd, sizeof rd)) : NULL;
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l > 6 && !strcmp(e->d_name + l - 6, ".lproj"))
            qd_cf_array_append(q, a, cf_string_n(q, e->d_name, l - 6));
    }
    if (d) closedir(d);
    RET(a);
}
static const char *const lang_names[][2] = {
    { "en", "English" }, { "de", "German" }, { "fr", "French" }, { "it", "Italian" }, { "es", "Spanish" },
    { "nl", "Dutch" }, { "ja", "Japanese" }, { "sv", "Swedish" }, { "da", "Danish" }, { "pt", "Portuguese" },
    { "no", "Norwegian" }, { "fi", "Finnish" }, { "ko", "Korean" }, { "zh", "Chinese" }, { "pl", "Polish" }, { "ru", "Russian" },
};
#define NLANG (sizeof lang_names / sizeof lang_names[0])
static const char *lang_iso(const char *s)
{
    for (size_t i = 0; i < NLANG; i++) if (!strcasecmp(s, lang_names[i][1])) return lang_names[i][0];
    return s;
}
/* (locArray): the user's language if offered, else English, else the first */
static void f_CFBundleCopyPreferredLocalizationsFromArray(qd_t *q)
{
    uint32_t in = A(0), out = qd_cf_array(q), n = qd_cf_array_count(q, in), pick = 0;
    char ul[16];
    user_lang(ul, sizeof ul);
    const char *want[] = { ul, "en" };
    for (int w = 0; w < 2 && !pick; w++)
        for (uint32_t i = 0; i < n && !pick; i++) {
            const char *s = qd_cf_cstr(q, qd_cf_array_get(q, in, i));
            if (!s) continue;
            const char *iso = lang_iso(s);
            if (!strncasecmp(iso, want[w], 2) && (!iso[2] || iso[2] == '_' || iso[2] == '-')) pick = qd_cf_array_get(q, in, i);
        }
    if (!pick && n) pick = qd_cf_array_get(q, in, 0);
    if (pick) qd_cf_array_append(q, out, pick);
    RET(out);
}
static void f_CFBundleCopyLocalizationForLocalizationInfo(qd_t *q) { char b[16]; RET(qd_cf_string(q, user_lang(b, sizeof b))); }
/* (localization, SInt16 *language, SInt16 *region, SInt16 *script, CFStringEncoding *encoding): Script Manager codes */
static void f_CFBundleGetLocalizationInfoForLocalization(qd_t *q)
{
    static const char *iso[] = { "en", "fr", "de", "it", "nl", "sv", "es", "da", "pt", "no", "he", "ja" };
    static const int16_t region[] = { 0, 1, 3, 4, 5, 7, 8, 9, 10, 12, 13, 14 };
    char b[16];
    const char *l = qd_cf_cstr(q, A(0));
    if (!l) l = user_lang(b, sizeof b);
    l = lang_iso(l);
    int16_t lang = 0;
    for (int i = 0; i < 12; i++) if (!strncmp(l, iso[i], 2)) lang = (int16_t)i;
    if (A(1)) qd_w16(q, A(1), (uint16_t)lang);
    if (A(2)) qd_w16(q, A(2), (uint16_t)region[lang]);
    if (A(3)) qd_w16(q, A(3), lang == 11 ? 1 : 0);
    if (A(4)) qd_w32(q, A(4), lang == 11 ? 1 : 0);
    RET(1);
}
/* .strings files: "key" = "value"; in UTF-16 or UTF-8, or a property list */
static char *strings_utf8(const uint8_t *b, size_t n)
{
    int be = -1;
    if (n >= 2 && b[0] == 0xFE && b[1] == 0xFF) { be = 1; b += 2; n -= 2; }
    else if (n >= 2 && b[0] == 0xFF && b[1] == 0xFE) { be = 0; b += 2; n -= 2; }
    else if (n >= 2 && (!b[0] || !b[1])) be = !b[0];
    if (be < 0) {
        if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) { b += 3; n -= 3; }
        char *s = malloc(n + 1);
        memcpy(s, b, n);
        s[n] = 0;
        return s;
    }
    char *s = malloc(n * 2 + 4), *o = s;
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint32_t c = be ? (uint32_t)(b[i] << 8 | b[i + 1]) : (uint32_t)(b[i + 1] << 8 | b[i]);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            uint32_t d = be ? (uint32_t)(b[i + 2] << 8 | b[i + 3]) : (uint32_t)(b[i + 3] << 8 | b[i + 2]);
            if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i += 2; }
        }
        o += u8_put(o, c);
    }
    *o = 0;
    return s;
}
static const char *str_skip(const char *p)
{
    for (;;) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (p[0] == '/' && p[1] == '*') { const char *e = strstr(p + 2, "*/"); p = e ? e + 2 : p + strlen(p); }
        else if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; }
        else return p;
    }
}
static char *str_token(const char **pp)
{
    const char *p = *pp;
    char *o, *s;
    if (*p == '"') {
        s = o = malloc(strlen(p) * 4 + 1);
        for (p++; *p && *p != '"'; p++) {
            if (*p != '\\' || !p[1]) { *o++ = *p; continue; }
            p++;
            switch (*p) {
            case 'n': *o++ = '\n'; break;
            case 't': *o++ = '\t'; break;
            case 'r': *o++ = '\r'; break;
            case 'U': case 'u': { unsigned c = 0; int k = 0; while (k < 4 && isxdigit((unsigned char)p[1])) { c = c * 16 + (unsigned)(isdigit((unsigned char)p[1]) ? p[1] - '0' : (tolower((unsigned char)p[1]) - 'a' + 10)); p++; k++; } o += u8_put(o, c); break; }
            default: *o++ = *p;
            }
        }
        if (*p) p++;
    } else {
        const char *a = p;
        while (*p && (isalnum((unsigned char)*p) || strchr("_$:./-", *p))) p++;
        if (p == a) return NULL;
        s = o = malloc((size_t)(p - a) + 1);
        memcpy(o, a, (size_t)(p - a));
        o += p - a;
    }
    *o = 0;
    *pp = p;
    return s;
}
static uint32_t strings_parse(qd_t *q, const uint8_t *b, size_t n)
{
    if ((n > 6 && !memcmp(b, "bplist", 6)) || (n > 5 && !memcmp(b, "<?xml", 5))) return qd_plist_parse(q, b, n);
    char *s = strings_utf8(b, n);
    uint32_t d = qd_cf_dict(q);
    const char *p = s;
    for (;;) {
        p = str_skip(p);
        char *k = str_token(&p);
        if (!k) break;
        p = str_skip(p);
        char *v = NULL;
        if (*p == '=') { p = str_skip(p + 1); v = str_token(&p); p = str_skip(p); }
        qd_cf_dict_set(q, d, qd_cf_string(q, k), qd_cf_string(q, v ? v : k));
        free(k);
        free(v);
        if (*p == ';') p++;
        else if (*p) break;
    }
    free(s);
    return d;
}
typedef struct { char *path; uint32_t dict; } strcache_t;
static strcache_t strcache[64];
static int nstrcache;
static uint32_t strings_table(qd_t *q, const char *bundle, const char *table)
{
    char path[4096];
    if (find_resource(bundle, table, "strings", NULL, path, sizeof path)) return 0;
    for (int i = 0; i < nstrcache; i++) if (!strcmp(strcache[i].path, path)) return strcache[i].dict;
    size_t n;
    uint8_t *b = read_file(path, &n);
    uint32_t d = b ? strings_parse(q, b, n) : 0;
    free(b);
    if (nstrcache < 64) strcache[nstrcache++] = (strcache_t){ strdup(path), d };
    return d;
}
/* (bundle, key, value, tableName) */
static void f_CFBundleCopyLocalizedString(qd_t *q)
{
    char bp[4096];
    uint32_t key = A(1), val = A(2);
    const char *t = qd_cf_cstr(q, A(3));
    uint32_t d = bundle_path(q, A(0), bp, sizeof bp) ? strings_table(q, bp, t && *t ? t : "Localizable") : 0;
    int i = d && key ? qd_cf_dict_find(q, d, key) : -1;
    const char *want = getenv("QRX_DARWIN_TRACE_LOCKEY");   /* debug: who asks for this string */
    if (want && key && !strcmp(qd_cf_cstr(q, key) ? qd_cf_cstr(q, key) : "", want)) {
        uint32_t sp = q->p.cpu.gpr[1];
        fprintf(stderr, "qrx-darwin: localized string %s asked from %x:", want, q->p.cpu.lr);
        for (int k = 0; k < 16 && sp && sp < QD_SPACE; k++) { sp = qd_r32(q, sp); if (!sp || sp >= QD_SPACE) break; fprintf(stderr, " %x", qd_r32(q, sp + 8)); }
        fputc('\n', stderr);
    }
    if (i >= 0) { RET(qd_cf_dict_value(q, d, (uint32_t)i)); return; }
    const char *v = qd_cf_cstr(q, val);
    RET(v && *v ? val : key);
}
/* (bundle, UInt32 *packageType, UInt32 *packageCreator) from Contents/PkgInfo */
static void f_CFBundleGetPackageInfo(qd_t *q)
{
    char bp[4096], path[4200];
    uint8_t b[8] = { 'B', 'N', 'D', 'L', '?', '?', '?', '?' };
    if (bundle_path(q, A(0), bp, sizeof bp)) {
        snprintf(path, sizeof path, "%s/Contents/PkgInfo", bp);
        FILE *f = fopen(path, "rb");
        if (f) { if (fread(b, 1, 8, f) != 8) memcpy(b, "BNDL????", 8); fclose(f); }
    }
    if (A(1)) memcpy(qd_ptr(q, A(1)), b, 4);
    if (A(2)) memcpy(qd_ptr(q, A(2)), b + 4, 4);
}
/* CFBundleVersion as "1.2.3" -> 0x01238000 (NumVersion: major, minor.bugfix, final stage) */
static void f_CFBundleGetVersionNumber(qd_t *q)
{
    char bp[4096], v[256];
    unsigned a = 0, b = 0, c = 0;
    if (!bundle_path(q, A(0), bp, sizeof bp) || info_string(bp, "CFBundleVersion", v, sizeof v) || sscanf(v, "%u.%u.%u", &a, &b, &c) < 1) { RET(0); return; }
    RET(((a % 100 / 10) << 28) | ((a % 10) << 24) | ((b & 15) << 20) | ((c & 15) << 16) | 0x8000);
}
/* (bundle, name, type, subdir, localizationName) */
static void f_CFBundleCopyResourceURLForLocalization(qd_t *q)
{
    char bp[4096], sub[512], b[4096];
    const char *n = qd_cf_cstr(q, A(1)), *t = qd_cf_cstr(q, A(2)), *s = qd_cf_cstr(q, A(3)), *l = qd_cf_cstr(q, A(4));
    struct stat st;
    if (!bundle_path(q, A(0), bp, sizeof bp)) { RET(0); return; }
    snprintf(sub, sizeof sub, "%s.lproj%s%s", l ? l : "en", s && *s ? "/" : "", s ? s : "");
    int r = find_resource(bp, n, t, sub, b, sizeof b);
    if (r) r = find_resource(bp, n, t, s, b, sizeof b);
    RET(!r && !stat(b, &st) ? url_for(q, b, S_ISDIR(st.st_mode)) : 0);
}
static void f_CFBundleGetDataPointerForName(qd_t *q)
{
    const char *n = qd_cf_cstr(q, A(1));
    char b[512];
    if (!n) { RET(0); return; }
    snprintf(b, sizeof b, "_%s", n);
    int img = bundle_image(q, A(0));
    RET(img >= 0 ? qd_bundle_symbol(q, img, b) : 0);
}
static void f_CFBundleOpenBundleResourceMap(qd_t *q) { RET((uint32_t)-1); }
static void f_CFBundleCloseBundleResourceMap(qd_t *q) { (void)q; }
static void f_CFBundleCopyExecutableArchitectures(qd_t *q) { uint32_t a = qd_cf_array(q); qd_cf_array_append(q, a, qd_cf_number(q, 18)); RET(a); }   /* kCFBundleExecutableArchitecturePPC */

/* ---- CFLocale identifiers ---- */
/* "German" -> "de", "en-US" -> "en_US" (locale) or "en-US" (language) */
static uint32_t canon_id(qd_t *q, uint32_t s, int lang)
{
    const char *in = qd_cf_cstr(q, s);
    if (!in) return 0;
    char b[64];
    snprintf(b, sizeof b, "%s", lang_iso(in));
    for (char *p = b; *p; p++) {
        if (*p == '-' || *p == '_') *p = lang ? '-' : '_';
    }
    char *sep = strpbrk(b, "-_");
    for (char *p = b; *p && p != sep; p++) *p = (char)tolower((unsigned char)*p);
    if (sep && strlen(sep + 1) == 2) for (char *p = sep + 1; *p; p++) *p = (char)toupper((unsigned char)*p);
    return qd_cf_string(q, b);
}
static void f_CFLocaleCreateCanonicalLanguageIdentifierFromString(qd_t *q) { RET(canon_id(q, A(1), 1)); }
static void f_CFLocaleCreateCanonicalLocaleIdentifierFromString(qd_t *q) { RET(canon_id(q, A(1), 0)); }
/* (alloc, LangCode, RegionCode) */
static void f_CFLocaleCreateCanonicalLocaleIdentifierFromScriptManagerCodes(qd_t *q)
{
    static const char *iso[] = { "en", "fr", "de", "it", "nl", "sv", "es", "da", "pt", "nb", "he", "ja" };
    int16_t l = (int16_t)A(1);
    RET(qd_cf_string(q, l >= 0 && l < 12 ? iso[l] : "en"));
}
static void f_CFLocaleCreateComponentsFromLocaleIdentifier(qd_t *q)
{
    const char *in = qd_cf_cstr(q, A(1));
    uint32_t d = qd_cf_dict(q);
    if (in) {
        char b[64];
        snprintf(b, sizeof b, "%s", in);
        char *sep = strpbrk(b, "-_"), *rest = sep ? sep + 1 : NULL;
        if (sep) *sep = 0;
        qd_cf_dict_set(q, d, qd_cf_string(q, "kCFLocaleLanguageCodeKey"), qd_cf_string(q, b));
        if (rest && *rest) {
            char *e = strpbrk(rest, "-_@");
            if (e) *e = 0;
            qd_cf_dict_set(q, d, qd_cf_string(q, strlen(rest) == 4 ? "kCFLocaleScriptCodeKey" : "kCFLocaleCountryCodeKey"), qd_cf_string(q, rest));
        }
    }
    RET(d);
}
static void f_CFLocaleCopyPreferredLanguages(qd_t *q)
{
    char b[16];
    uint32_t a = qd_cf_array(q);
    qd_cf_array_append(q, a, qd_cf_string(q, user_lang(b, sizeof b)));
    if (strcmp(b, "en")) qd_cf_array_append(q, a, qd_cf_string(q, "en"));
    RET(a);
}

/* ---- constants that are not strings carrying their own name ---- */
#define CSTR(fn, s) static void fn(qd_t *q, uint32_t a) { qd_w32(q, a, qd_cf_string(q, s)); }
#define CINT(fn, v) static void fn(qd_t *q, uint32_t a) { qd_w32(q, a, (uint32_t)(v)); }
CSTR(k_bundle_version, "CFBundleVersion")
CSTR(k_bundle_short_version, "CFBundleShortVersionString")
CSTR(k_bundle_identifier, "CFBundleIdentifier")
CSTR(k_bundle_name, "CFBundleName")
CSTR(k_bundle_executable, "CFBundleExecutable")
CSTR(k_bundle_info_version, "CFBundleInfoDictionaryVersion")
CSTR(k_bundle_localizations, "CFBundleLocalizations")
CSTR(k_bundle_dev_region, "CFBundleDevelopmentRegion")
CSTR(k_err_posix, "NSPOSIXErrorDomain")
CSTR(k_rl_default, "kCFRunLoopDefaultMode")
CSTR(k_rl_common, "kCFRunLoopCommonModes")
CSTR(k_err_osstatus, "NSOSStatusErrorDomain")
CSTR(k_err_mach, "NSMachErrorDomain")
CSTR(k_err_cocoa, "NSCocoaErrorDomain")
CSTR(k_err_desc, "NSLocalizedDescription")
CSTR(k_err_underlying, "NSUnderlyingError")
CSTR(k_locale_lang, "kCFLocaleLanguageCodeKey")
CSTR(k_locale_country, "kCFLocaleCountryCodeKey")
CSTR(k_locale_script, "kCFLocaleScriptCodeKey")
CSTR(k_locale_id, "kCFLocaleIdentifierKey")
CINT(k_sed_ssl, 3)
CINT(k_sed_http, 4)
CINT(k_sed_ftp, 5)
CINT(k_sed_socks, 6)
CINT(k_sed_netservices, 10)
CINT(k_sed_mach, 11)
CINT(k_sed_netdb, 12)
CINT(k_sed_sysconfig, 13)
static void k_since1970(qd_t *q, uint32_t a) { dput(q, a, 978307200.0); }
static void k_since1904(qd_t *q, uint32_t a) { dput(q, a, 3061152000.0); }

/* CFURLWriteDataAndPropertiesToResource(url, data, properties, errorCode*): the data into a file */
static void f_CFURLWriteDataAndPropertiesToResource(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(0));
    char hb[4096];
    int ok = 0;
    if (p && *p == '/') {
        FILE *f = fopen(qd_host_path(q, p, hb, sizeof hb), "wb");
        uint32_t n = qd_cf_data_len(q, A(1));
        if (f) { ok = !n || fwrite(qd_ptr(q, qd_cf_data_ptr(q, A(1))), 1, n, f) == n; ok &= !fclose(f); }
    }
    if (A(3)) qd_w32(q, A(3), ok ? 0 : (uint32_t)-10);      /* kCFURLUnknownError */
    RET(ok);
}
/* CFURLDestroyResource(url, errorCode*): removes the file or empty directory */
static void f_CFURLDestroyResource(qd_t *q)
{
    const char *p = qd_cf_url_path(q, A(0));
    char hb[4096];
    int ok = p && *p == '/' && !remove(qd_host_path(q, p, hb, sizeof hb));
    if (A(1)) qd_w32(q, A(1), ok ? 0 : (uint32_t)-12);      /* kCFURLResourceNotFoundError */
    RET(ok);
}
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
    { "_kCFRunLoopDefaultMode", NULL, 4, k_rl_default }, { "_kCFRunLoopCommonModes", NULL, 4, k_rl_common },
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
    X(CFRunLoopGetCurrent), X(CFRunLoopGetMain), X(CFRunLoopRunInMode), X(CFRunLoopAddSource), X(CFRunLoopRemoveSource),
    X(CFRunLoopObserverCreate), X(CFRunLoopAddObserver), X(CFRunLoopRemoveObserver), X(CFRunLoopObserverInvalidate),
    X(CFRunLoopObserverIsValid), X(CFRunLoopObserverGetActivities), X(CFRunLoopObserverGetTypeID),
    X(CFRunLoopTimerCreate), X(CFRunLoopAddTimer), X(CFRunLoopRemoveTimer), X(CFRunLoopTimerInvalidate), X(CFRunLoopTimerIsValid),
    X(CFRunLoopTimerSetNextFireDate), X(CFRunLoopTimerGetNextFireDate), X(CFRunLoopTimerGetInterval), X(CFRunLoopTimerGetTypeID),
    X(CFReadStreamCreateWithFile), X(CFReadStreamOpen), X(CFReadStreamRead), X(CFReadStreamClose), X(CFReadStreamGetStatus),
    X(CFReadStreamHasBytesAvailable), X(CFReadStreamGetError), X(CFReadStreamSetProperty), X(CFReadStreamCopyProperty),
    X(CFReadStreamSetClient), X(CFReadStreamScheduleWithRunLoop), X(CFReadStreamUnscheduleFromRunLoop), X(CFReadStreamGetTypeID),
    X(CFStringCreateWithFormatAndArguments), X(CFStringTrimWhitespace), X(CFStringConvertEncodingToIANACharSetName),
    X(CFURLCreateAbsoluteURLWithBytes), X(CFURLCreateWithBytes), { "_CFURLCreateWithString", f_CFURLCreateWithString2 }, X(CFCopySearchPathForDirectoriesInDomains),
    X(CFURLProtocolRegisterImplementation), X(CFWriteStreamCreateWithAllocatedBuffers), X(CFWriteStreamOpen), X(CFWriteStreamWrite),
    X(CFWriteStreamClose), X(CFWriteStreamGetStatus), X(CFWriteStreamCanAcceptBytes), X(CFWriteStreamCopyProperty),
    X(CFWriteStreamSetProperty), X(CFWriteStreamGetTypeID), X(CFPropertyListCreateFromStream), X(CFURLCreatePropertyFromResource),
    X(CFRunLoopContainsSource), X(CFURLCreateDataAndPropertiesFromResource), X(CFPropertyListCreateFromXMLData),
    X(CFStringCreateMutable), X(CFStringCreateMutableCopy), X(CFStringAppend), X(CFStringAppendCString), X(CFStringAppendCharacters),
    X(CFStringAppendFormat), X(CFStringAppendFormatAndArguments), X(CFStringInsert), X(CFStringDelete), X(CFStringReplace),
    X(CFStringReplaceAll), X(CFStringPad), X(CFStringFindAndReplace), X(CFStringCreateArrayBySeparatingStrings), X(CFStringCreateByCombiningStrings),
    X(CFStringLowercase), X(CFStringUppercase), X(CFStringCapitalize), X(CFStringFold), X(CFStringNormalize),
    X(CFStringGetCharactersPtr), X(CFStringGetFastestEncoding), X(CFStringGetMostCompatibleMacStringEncoding), X(CFStringIsEncodingAvailable), X(CFStringGetBytes),
    X(CFStringCreateExternalRepresentation), X(CFStringGetLineBounds), X(CFCharacterSetGetPredefined), X(CFCharacterSetCreateWithCharactersInString), X(CFCharacterSetCreateWithCharactersInRange),
    X(CFCharacterSetCreateMutable), X(CFCharacterSetCreateCopy), X(CFCharacterSetCreateInvertedSet), X(CFCharacterSetInvert), X(CFCharacterSetAddCharactersInRange),
    X(CFCharacterSetRemoveCharactersInRange), X(CFCharacterSetAddCharactersInString), X(CFCharacterSetRemoveCharactersInString), X(CFCharacterSetUnion), X(CFCharacterSetIntersect),
    X(CFCharacterSetIsCharacterMember), X(CFCharacterSetIsLongCharacterMember), X(CFCharacterSetGetTypeID), X(CFStringFindCharacterFromSet), X(CFURLCopyScheme),
    X(CFURLCopyNetLocation), X(CFURLCopyHostName), X(CFURLCopyUserName), X(CFURLCopyPassword), X(CFURLCopyQueryString),
    X(CFURLCopyFragment), X(CFURLCopyStrictPath), X(CFURLCopyParameterString), X(CFURLGetPortNumber), X(CFURLCopyResourceSpecifier),
    X(CFURLHasDirectoryPath), X(CFURLGetBaseURL), X(CFURLCopyAbsoluteURL), X(CFURLCopyLastPathComponent), X(CFURLCopyPathExtension),
    X(CFURLCreateCopyAppendingPathExtension), X(CFURLCreateCopyDeletingPathExtension), X(CFURLCreateStringByAddingPercentEscapes), X(CFURLCreateStringByReplacingPercentEscapes), X(CFURLCreateFromComponents),
    X(CFArrayAppendArray), X(CFArrayContainsValue), X(CFArrayGetCountOfValue), X(CFArrayCreateCopy), X(CFArrayGetLastIndexOfValue),
    X(CFArrayGetValues), X(CFArrayInsertValueAtIndex), X(CFArraySetValueAtIndex), X(CFArrayExchangeValuesAtIndices), X(CFArrayReplaceValues),
    X(CFArraySortValues), X(CFArrayBSearchValues), X(CFDataCreateWithBytesNoCopy), X(CFDataCreateCopy), X(CFDataGetBytes),
    X(CFDataReplaceBytes), X(CFDataDeleteBytes), X(CFDictionaryRemoveAllValues), X(CFDictionaryCreateCopy), X(CFDateCreate),
    X(CFDateGetAbsoluteTime), X(CFDateGetTimeIntervalSinceDate), X(CFDateCompare), X(CFDateGetTypeID), X(CFDateFormatterCreateStringWithDate),
    X(CFDateFormatterSetProperty), X(CFTimeZoneCopySystem), X(CFTimeZoneCreateWithName), X(CFTimeZoneCreate), X(CFTimeZoneCreateWithTimeIntervalFromGMT),
    X(CFTimeZoneGetSecondsFromGMT), X(CFTimeZoneGetName), X(CFTimeZoneGetTypeID), X(CFAbsoluteTimeGetGregorianDate), X(CFGregorianDateGetAbsoluteTime),
    X(CFAbsoluteTimeGetDayOfYear), X(CFAbsoluteTimeGetDayOfWeek), X(CFErrorCreate), X(CFErrorGetDomain), X(CFErrorGetCode),
    X(CFErrorCopyUserInfo), X(CFErrorCopyDescription), X(CFErrorGetTypeID), X(CFStreamErrorFromCFError), X(CFAllocatorAllocate),
    X(CFAllocatorDeallocate), X(CFAllocatorReallocate), X(CFAllocatorGetDefault), X(CFAllocatorGetPreferredSizeForSize), X(CFLog),
    X(CFNotificationCenterGetLocalCenter), X(CFNotificationCenterGetDistributedCenter), X(CFNotificationCenterGetDarwinNotifyCenter), X(CFNotificationCenterAddObserver), X(CFNotificationCenterRemoveObserver),
    X(CFNotificationCenterRemoveEveryObserver), X(CFNotificationCenterPostNotification), X(CFNotificationCenterPostNotificationWithOptions), X(CFNotificationCenterGetTypeID), X(CFPreferencesCopyValue),
    X(CFPreferencesAppValueIsForced), X(CFPreferencesSetValue), X(CFPreferencesSynchronize), X(CFPreferencesCopyKeyList), X(CFPreferencesCopyMultiple),
    X(CFRunLoopRun), X(CFRunLoopStop), X(CFRunLoopCopyCurrentMode), X(CFRunLoopIsWaiting), X(CFRunLoopSourceGetContext),
    X(CFDateFormatterGetFormat), X(CFXMLTreeCreateFromData), X(CFXMLTreeCreateWithDataFromURL), X(CFXMLTreeGetNode), X(CFTreeGetChildCount),
    X(CFTreeGetChildAtIndex), X(CFTreeGetParent), X(CFTreeGetFirstChild), X(CFTreeGetNextSibling), X(CFTreeFindRoot),
    X(CFXMLNodeGetTypeCode), X(CFXMLNodeGetString), X(CFXMLNodeGetInfoPtr), X(CFXMLNodeGetVersion),
    X(CFXMLCreateStringByEscapingEntities), X(CFXMLCreateStringByUnescapingEntities),
    X(CFReadStreamCreateWithBytesNoCopy), X(CFReadStreamCreateWithData), X(CFReadStreamCreate), X(CFReadStreamCopyError), X(CFReadStreamGetBuffer),
    X(CFReadStreamSignalEvent), X(CFWriteStreamCopyError), X(CFWriteStreamGetError), X(CFWriteStreamSetClient), X(CFWriteStreamScheduleWithRunLoop),
    X(CFWriteStreamUnscheduleFromRunLoop), X(CFPropertyListWriteToStream), X(CFPropertyListCreateXMLData), X(CFPropertyListCreateDeepCopy), X(CFBundleGetInfoDictionary),
    X(CFBundleGetLocalInfoDictionary), X(CFBundleCopyInfoDictionaryForURL), X(CFBundleCopyBundleLocalizations), X(CFBundleCopyPreferredLocalizationsFromArray), X(CFBundleCopyLocalizationForLocalizationInfo),
    X(CFBundleGetLocalizationInfoForLocalization), X(CFBundleCopyLocalizedString), X(CFBundleGetPackageInfo), X(CFBundleGetVersionNumber), X(CFBundleCopyResourceURLForLocalization),
    X(CFBundleGetDataPointerForName), X(CFBundleOpenBundleResourceMap), X(CFBundleCloseBundleResourceMap), X(CFBundleCopyExecutableArchitectures), X(CFLocaleCreateCanonicalLanguageIdentifierFromString),
    X(CFLocaleCreateCanonicalLocaleIdentifierFromString), X(CFLocaleCreateCanonicalLocaleIdentifierFromScriptManagerCodes), X(CFLocaleCreateComponentsFromLocaleIdentifier), X(CFLocaleCopyPreferredLanguages),
    X(CFURLWriteDataAndPropertiesToResource), X(CFURLDestroyResource),
    { "_CFTimeZoneCopyDefault", f_CFTimeZoneCopySystem }, { "_CFTimeZoneResetSystem", f_CFDateFormatterSetProperty },
    { "__CFStreamErrorFromCFError", f_CFStreamErrorFromCFError }, { "__CFURLCreateFromComponents", f_CFURLCreateFromComponents },
    { "__kCFBundleShortVersionStringKey", NULL, 4, k_bundle_short_version },
    { "_kCFTypeSetCallBacks", NULL, 32 }, { "_kCFCopyStringSetCallBacks", NULL, 32 },
    { "_kCFAbsoluteTimeIntervalSince1970", NULL, 8, k_since1970 }, { "_kCFAbsoluteTimeIntervalSince1904", NULL, 8, k_since1904 },
    { "_kCFBundleVersionKey", NULL, 4, k_bundle_version }, { "_kCFBundleShortVersionStringKey", NULL, 4, k_bundle_short_version },
    { "_kCFBundleIdentifierKey", NULL, 4, k_bundle_identifier }, { "_kCFBundleNameKey", NULL, 4, k_bundle_name },
    { "_kCFBundleExecutableKey", NULL, 4, k_bundle_executable }, { "_kCFBundleInfoDictionaryVersionKey", NULL, 4, k_bundle_info_version },
    { "_kCFBundleLocalizationsKey", NULL, 4, k_bundle_localizations }, { "_kCFBundleDevelopmentRegionKey", NULL, 4, k_bundle_dev_region },
    { "_kCFErrorDomainPOSIX", NULL, 4, k_err_posix }, { "_kCFErrorDomainOSStatus", NULL, 4, k_err_osstatus },
    { "_kCFErrorDomainMach", NULL, 4, k_err_mach }, { "_kCFErrorDomainCocoa", NULL, 4, k_err_cocoa },
    { "_kCFErrorLocalizedDescriptionKey", NULL, 4, k_err_desc }, { "_kCFErrorUnderlyingErrorKey", NULL, 4, k_err_underlying },
    { "_kCFLocaleLanguageCode", NULL, 4, k_locale_lang }, { "_kCFLocaleCountryCode", NULL, 4, k_locale_country },
    { "_kCFLocaleScriptCode", NULL, 4, k_locale_script }, { "_kCFLocaleIdentifier", NULL, 4, k_locale_id },
    { "_kCFStreamErrorDomainSSL", NULL, 4, k_sed_ssl }, { "_kCFStreamErrorDomainHTTP", NULL, 4, k_sed_http },
    { "_kCFStreamErrorDomainFTP", NULL, 4, k_sed_ftp }, { "_kCFStreamErrorDomainSOCKS", NULL, 4, k_sed_socks },
    { "_kCFStreamErrorDomainNetServices", NULL, 4, k_sed_netservices }, { "_kCFStreamErrorDomainMach", NULL, 4, k_sed_mach },
    { "_kCFStreamErrorDomainNetDB", NULL, 4, k_sed_netdb }, { "_kCFStreamErrorDomainSystemConfiguration", NULL, 4, k_sed_sysconfig },
    { NULL, NULL },
};
