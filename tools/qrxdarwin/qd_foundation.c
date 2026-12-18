/* QRXDarwin: Foundation natively on the host, on top of the Objective-C runtime (qd_objc.c).
 *
 * CoreFoundation objects (qd_cf.c) are Foundation objects at the same time ("toll-free bridging"):
 * their isa is one of the NSCF* classes here, so a CFStringRef is an NSString and an NSArray is a
 * CFArrayRef. The class clusters (NSString, NSArray, NSDictionary, NSNumber, NSData) hand out those
 * objects: +alloc gives an empty object of the CoreFoundation type and -init... fills it in place.
 *
 * Calling convention of the native methods (Darwin PowerPC): self in A(0), _cmd in A(1), the
 * arguments from A(2) on (a struct argument such as NSRange takes one word per member, a double takes
 * an FPR and two words). Methods returning a structure are sent with objc_msgSend_stret: the result
 * address is A(0), self A(1), _cmd A(2), the arguments from A(3) on.
 * See docs/QRXDARWIN.md. */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))
#define SELF A(0)
#define ARG(i) A(2 + (i))
#define NSNotFound 0x7FFFFFFFu

/* ---- the CoreFoundation classes: one class structure per type id, side by side ---- */
#define CF_TIDS 48
static uint32_t cf_lo;         /* class of type id t at cf_lo + 40 * t */
static uint32_t const_str_isa;

static const char *cf_class_name(uint32_t tid, const char **super)
{
    switch (tid) {
    case QD_TID_NULL: *super = "NSNull"; return "NSCFNull";
    case QD_TID_STRING: *super = "NSMutableString"; return "NSCFString";
    case QD_TID_DICT: *super = "NSMutableDictionary"; return "NSCFDictionary";
    case QD_TID_ARRAY: *super = "NSMutableArray"; return "NSCFArray";
    case QD_TID_DATA: *super = "NSMutableData"; return "NSCFData";
    case QD_TID_BOOLEAN: *super = "NSNumber"; return "NSCFBoolean";
    case QD_TID_NUMBER: *super = "NSNumber"; return "NSCFNumber";
    case QD_TID_URL: *super = "NSURL"; return "NSCFURL";
    default: *super = "NSObject"; return NULL;
    }
}

uint32_t qd_objc_cf_isa(qd_t *q, uint32_t tid)
{
    if (!cf_lo) {
        qd_objc_init(q);
        cf_lo = qd_data_alloc(q, 40 * CF_TIDS, 16);
    }
    if (tid >= CF_TIDS) tid = 0;
    uint32_t a = cf_lo + 40 * tid;
    if (!qd_r32(q, a)) {
        const char *super, *n = cf_class_name(tid, &super);
        char b[32];
        if (!n) { snprintf(b, sizeof b, "__NSCFType%u", tid); n = b; }
        uint32_t c = qd_objc_class(q, n);
        if (!c) c = qd_objc_define(q, n, super, 16, NULL);
        memcpy(qd_ptr(q, a), qd_ptr(q, c), 40);   /* same metaclass, superclass, name and size */
        qd_objc_alias_class(q, a, c);             /* and the methods of that class */
    }
    return a;
}
int qd_objc_cf_tid(qd_t *q, uint32_t isa)
{
    (void)q;
    if (isa && isa == const_str_isa) return QD_TID_STRING;
    if (cf_lo && isa >= cf_lo && isa < cf_lo + 40 * CF_TIDS && !((isa - cf_lo) % 40)) return (int)((isa - cf_lo) / 40);
    return -1;
}
void qd_objc_const_string_isa(qd_t *q, uint32_t addr)
{
    const_str_isa = addr;
    uint32_t c = qd_objc_cf_isa(q, QD_TID_STRING);
    memcpy(qd_ptr(q, addr), qd_ptr(q, c), 40);
    qd_objc_alias_class(q, addr, qd_objc_class(q, "NSCFString"));
}

/* ---- helpers ---- */
static int is_cf(qd_t *q, uint32_t o, int tid) { return o && qd_cf_type(q, o) == tid; }
static uint32_t ar(qd_t *q, uint32_t o) { return qd_objc_autorelease(q, o); }
static uint32_t retain(qd_t *q, uint32_t o) { return o ? qd_objc_retain(q, o) : 0; }
static void release(qd_t *q, uint32_t o) { if (o) qd_objc_release(q, o); }
static uint32_t cls_of(qd_t *q, uint32_t o) { return o ? qd_r32(q, o) : 0; }
static uint32_t c_(qd_t *q, const char *n) { uint32_t c = qd_objc_class(q, n); return c ? c : qd_objc_native_class(q, n); }

const char *qd_ns_cstr(qd_t *q, uint32_t o)
{
    if (!o) return NULL;
    const char *s = qd_cf_cstr(q, o);
    if (s) return s;
    if (qd_objc_is_object(q, o) && qd_objc_responds(q, o, "UTF8String"))
        return qd_str(q, qd_objc_send0(q, o, "UTF8String"));
    return NULL;
}
uint32_t qd_ns_string(qd_t *q, const char *s) { return ar(q, qd_cf_string(q, s ? s : "")); }
static uint32_t str_n(qd_t *q, const char *s, size_t n) { return ar(q, qd_cf_string_n(q, s, n)); }
static const char *S(qd_t *q, uint32_t o) { const char *s = qd_ns_cstr(q, o); return s ? s : ""; }

/* UTF-8 <-> UTF-16 (host buffers, malloc'ed) */
static uint16_t *to16(const char *s, size_t n, uint32_t *len)
{
    uint16_t *u = malloc((n + 1) * 2);
    uint32_t k = 0;
    const uint8_t *p = (const uint8_t *)s, *e = p + n;
    while (p < e) {
        uint32_t c = *p++;
        if (c >= 0xF0 && p + 2 < e + 0 + 1 && p + 2 <= e) { c = (c & 7) << 18 | (p[0] & 63u) << 12 | (p[1] & 63u) << 6 | (p[2] & 63u); p += 3; }
        else if (c >= 0xE0 && p + 1 < e + 1 && p + 2 <= e) { c = (c & 15) << 12 | (p[0] & 63u) << 6 | (p[1] & 63u); p += 2; }
        else if (c >= 0xC0 && p < e) { c = (c & 31) << 6 | (p[0] & 63u); p++; }
        if (c >= 0x10000) { c -= 0x10000; u[k++] = (uint16_t)(0xD800 | c >> 10); u[k++] = (uint16_t)(0xDC00 | (c & 0x3FF)); }
        else u[k++] = (uint16_t)c;
    }
    *len = k;
    return u;
}
static char *to8(const uint16_t *u, uint32_t n, size_t *len)
{
    char *b = malloc(n * 3 + 4);
    size_t o = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t c = u[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (u[i + 1] - 0xDC00);
            i++;
        }
        if (c < 0x80) b[o++] = (char)c;
        else if (c < 0x800) { b[o++] = (char)(0xC0 | c >> 6); b[o++] = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { b[o++] = (char)(0xE0 | c >> 12); b[o++] = (char)(0x80 | ((c >> 6) & 63)); b[o++] = (char)(0x80 | (c & 63)); }
        else { b[o++] = (char)(0xF0 | c >> 18); b[o++] = (char)(0x80 | ((c >> 12) & 63)); b[o++] = (char)(0x80 | ((c >> 6) & 63)); b[o++] = (char)(0x80 | (c & 63)); }
    }
    b[o] = 0;
    if (len) *len = o;
    return b;
}
/* a string object as UTF-16 */
static uint16_t *str16(qd_t *q, uint32_t o, uint32_t *len)
{
    const char *s = qd_cf_cstr(q, o);
    if (s) return to16(s, qd_cf_string_len(q, o), len);
    s = qd_ns_cstr(q, o);
    return to16(s ? s : "", s ? strlen(s) : 0, len);
}
static uint32_t str16_obj(qd_t *q, const uint16_t *u, uint32_t n)
{
    size_t l;
    char *b = to8(u, n, &l);
    uint32_t o = qd_cf_string_n(q, b, l);
    free(b);
    return o;
}
static uint32_t ulen(qd_t *q, uint32_t o) { uint32_t n; free(str16(q, o, &n)); return n; }

static void set_str(qd_t *q, uint32_t o, const char *s, size_t n)
{
    if (is_cf(q, o, QD_TID_STRING)) qd_cf_string_set(q, o, s, n);
}
static void set_str16(qd_t *q, uint32_t o, const uint16_t *u, uint32_t n)
{
    size_t l;
    char *b = to8(u, n, &l);
    set_str(q, o, b, l);
    free(b);
}

/* 8-bit encodings: NSMacOSRomanStringEncoding 30, Latin-1 5, Windows-1252 12, ASCII 1, UTF-8 4 */
static const uint16_t roman_hi[128] = {
    0xC4, 0xC5, 0xC7, 0xC9, 0xD1, 0xD6, 0xDC, 0xE1, 0xE0, 0xE2, 0xE4, 0xE3, 0xE5, 0xE7, 0xE9, 0xE8,
    0xEA, 0xEB, 0xED, 0xEC, 0xEE, 0xEF, 0xF1, 0xF3, 0xF2, 0xF4, 0xF6, 0xF5, 0xFA, 0xF9, 0xFB, 0xFC,
    0x2020, 0xB0, 0xA2, 0xA3, 0xA7, 0x2022, 0xB6, 0xDF, 0xAE, 0xA9, 0x2122, 0xB4, 0xA8, 0x2260, 0xC6, 0xD8,
    0x221E, 0xB1, 0x2264, 0x2265, 0xA5, 0xB5, 0x2202, 0x2211, 0x220F, 0x3C0, 0x222B, 0xAA, 0xBA, 0x3A9, 0xE6, 0xF8,
    0xBF, 0xA1, 0xAC, 0x221A, 0x192, 0x2248, 0x2206, 0xAB, 0xBB, 0x2026, 0xA0, 0xC0, 0xC3, 0xD5, 0x152, 0x153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0xF7, 0x25CA, 0xFF, 0x178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0xB7, 0x201A, 0x201E, 0x2030, 0xC2, 0xCA, 0xC1, 0xCB, 0xC8, 0xCD, 0xCE, 0xCF, 0xCC, 0xD3, 0xD4,
    0xF8FF, 0xD2, 0xDA, 0xDB, 0xD9, 0x131, 0x2C6, 0x2DC, 0xAF, 0x2D8, 0x2D9, 0x2DA, 0xB8, 0x2DD, 0x2DB, 0x2C7,
};
static int is_utf16_enc(uint32_t e) { return e == 10 || e == 0x90000100u || e == 0x94000100u || e == 0x100; }
/* bytes in an encoding -> a string object (0 when they are not valid) */
static uint32_t str_from_bytes(qd_t *q, const uint8_t *p, uint32_t n, uint32_t enc)
{
    if (is_utf16_enc(enc)) {
        int le = enc == 0x94000100u;
        if (n >= 2 && enc != 0x90000100u && enc != 0x94000100u) {      /* byte order mark */
            if (p[0] == 0xFF && p[1] == 0xFE) { le = 1; p += 2; n -= 2; }
            else if (p[0] == 0xFE && p[1] == 0xFF) { p += 2; n -= 2; }
        }
        uint16_t *u = malloc(n + 2);
        for (uint32_t i = 0; i + 1 < n; i += 2) u[i / 2] = le ? (uint16_t)(p[i] | p[i + 1] << 8) : (uint16_t)(p[i] << 8 | p[i + 1]);
        uint32_t o = str16_obj(q, u, n / 2);
        free(u);
        return o;
    }
    if (enc == 4 || enc == 1 || enc == 7 || enc == 0x08000100u) {
        if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) { p += 3; n -= 3; }
        return qd_cf_string_n(q, (const char *)p, n);
    }
    uint16_t *u = malloc(2 * n + 2);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t c = p[i];
        if (c >= 0x80 && enc == 30) c = roman_hi[c - 0x80];
        u[i] = (uint16_t)c;
    }
    uint32_t o = str16_obj(q, u, n);
    free(u);
    return o;
}
/* a string in an encoding: host buffer (malloc'ed), NULL when not representable (unless lossy) */
static uint8_t *str_to_bytes(qd_t *q, uint32_t o, uint32_t enc, int lossy, uint32_t *outn)
{
    const char *s = S(q, o);
    size_t sl = strlen(s);
    if (enc == 4 || enc == 7 || enc == 0x08000100u) {
        uint8_t *b = malloc(sl + 1);
        memcpy(b, s, sl + 1);
        *outn = (uint32_t)sl;
        return b;
    }
    uint32_t n;
    uint16_t *u = to16(s, sl, &n);
    if (is_utf16_enc(enc)) {
        int le = enc == 0x94000100u, bom = enc == 10 || enc == 0x100;
        uint8_t *b = malloc(2 * n + 4), *w = b;
        if (bom) { *w++ = 0xFE; *w++ = 0xFF; }
        for (uint32_t i = 0; i < n; i++) {
            if (le) { *w++ = (uint8_t)u[i]; *w++ = (uint8_t)(u[i] >> 8); }
            else { *w++ = (uint8_t)(u[i] >> 8); *w++ = (uint8_t)u[i]; }
        }
        *outn = (uint32_t)(w - b);
        free(u);
        return b;
    }
    uint8_t *b = malloc(n + 1);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t c = u[i], k;
        if (c < 0x80) { b[i] = (uint8_t)c; continue; }
        if (enc == 30) {
            for (k = 0; k < 128 && roman_hi[k] != c; k++) ;
            if (k < 128) { b[i] = (uint8_t)(0x80 + k); continue; }
        } else if ((enc == 5 || enc == 12) && c < 0x100) { b[i] = (uint8_t)c; continue; }
        if (!lossy) { free(b); free(u); return NULL; }
        b[i] = '?';
    }
    b[n] = 0;
    *outn = n;
    free(u);
    return b;
}

/* ---- NSString ---- */
static uint32_t s_cls_is_ours(qd_t *q, uint32_t cls)
{
    const char *n = qd_objc_class_name(q, 0);
    (void)n;
    return cls == c_(q, "NSString") || cls == c_(q, "NSMutableString") || cls == c_(q, "NSCFString") ||
           cls == c_(q, "NSPlaceholderString") || cls == c_(q, "NSPathStore2");
}
static void str_alloc(qd_t *q)
{
    if (s_cls_is_ours(q, SELF)) RET(qd_cf_string(q, ""));
    else RET(qd_objc_alloc(q, SELF, 0));
}
static void str_string(qd_t *q) { RET(ar(q, qd_cf_string(q, ""))); }
static void str_stringWithString(qd_t *q) { RET(ar(q, qd_cf_string(q, S(q, ARG(0))))); }
static void str_stringWithUTF8String(qd_t *q) { const char *s = qd_str(q, ARG(0)); RET(s ? ar(q, qd_cf_string(q, s)) : 0); }
static void str_stringWithCString(qd_t *q)
{
    const char *s = qd_str(q, ARG(0));
    if (!s) { RET(0); return; }
    uint32_t enc = !strcmp(qd_str(q, A(1)), "stringWithCString:") ? 30 : ARG(1);
    RET(ar(q, str_from_bytes(q, (const uint8_t *)s, (uint32_t)strlen(s), enc)));
}
static void str_stringWithCharacters(qd_t *q)
{
    uint32_t p = ARG(0), n = ARG(1);
    uint16_t *u = malloc(2 * n + 2);
    for (uint32_t i = 0; i < n; i++) u[i] = qd_r16(q, p + 2 * i);
    RET(ar(q, str16_obj(q, u, n)));
    free(u);
}
static void str_stringWithFormat(qd_t *q)
{
    char *s = qd_format_objc(q, S(q, ARG(0)), 3, 0);
    RET(ar(q, qd_cf_string(q, s)));
    free(s);
}
static char *read_file(const char *path, size_t *n);
static void str_stringWithContentsOfFile(qd_t *q)
{
    char hb[4096];
    size_t n;
    const char *p = qd_host_path(q, S(q, ARG(0)), hb, sizeof hb);
    char *d = read_file(p, &n);
    if (!d) { if (strstr(qd_str(q, A(1)), "error:")) { uint32_t e = strstr(qd_str(q, A(1)), "encoding:") ? ARG(2) : ARG(2); if (e) qd_w32(q, e, 0); } RET(0); return; }
    uint32_t enc = strstr(qd_str(q, A(1)), "encoding:") ? ARG(1) : 4;
    if (strstr(qd_str(q, A(1)), "usedEncoding:") && ARG(1)) qd_w32(q, ARG(1), 4);
    if (strstr(qd_str(q, A(1)), "usedEncoding:")) enc = 4;
    RET(ar(q, str_from_bytes(q, (const uint8_t *)d, (uint32_t)n, enc)));
    free(d);
}
/* -init...: the object from +alloc is an empty string object; fill it in */
static void stri_init(qd_t *q) { RET(SELF); }
static void stri_initWithString(qd_t *q)
{
    const char *s = S(q, ARG(0));
    set_str(q, SELF, s, strlen(s));
    RET(SELF);
}
static void stri_initWithUTF8String(qd_t *q)
{
    const char *s = qd_str(q, ARG(0));
    if (!s) { RET(0); return; }
    set_str(q, SELF, s, strlen(s));
    RET(SELF);
}
static void stri_initWithCString(qd_t *q)
{
    const char *s = qd_str(q, ARG(0));
    if (!s) { RET(0); return; }
    uint32_t enc = !strcmp(qd_str(q, A(1)), "initWithCString:encoding:") ? ARG(1) : 30;
    uint32_t t = str_from_bytes(q, (const uint8_t *)s, (uint32_t)strlen(s), enc);
    set_str(q, SELF, S(q, t), qd_cf_string_len(q, t));
    RET(SELF);
}
static void stri_initWithBytes(qd_t *q)
{
    /* initWithBytes:length:encoding:, initWithBytesNoCopy:length:encoding:freeWhenDone: */
    uint32_t t = str_from_bytes(q, qd_ptr(q, ARG(0)), ARG(1), ARG(2));
    if (!t) { RET(0); return; }
    set_str(q, SELF, S(q, t), qd_cf_string_len(q, t));
    RET(SELF);
}
static void stri_initWithData(qd_t *q)
{
    uint32_t d = ARG(0), t = str_from_bytes(q, qd_ptr(q, qd_cf_data_ptr(q, d)), qd_cf_data_len(q, d), ARG(1));
    if (!t) { RET(0); return; }
    set_str(q, SELF, S(q, t), qd_cf_string_len(q, t));
    RET(SELF);
}
static void stri_initWithCharacters(qd_t *q)
{
    uint32_t p = ARG(0), n = ARG(1);
    uint16_t *u = malloc(2 * n + 2);
    for (uint32_t i = 0; i < n; i++) u[i] = qd_r16(q, p + 2 * i);
    set_str16(q, SELF, u, n);
    free(u);
    RET(SELF);
}
static void stri_initWithFormat(qd_t *q)
{
    /* initWithFormat:, initWithFormat:locale:, initWithFormat:arguments:, initWithFormat:locale:arguments: */
    const char *sel = qd_str(q, A(1));
    char *s;
    if (!strcmp(sel, "initWithFormat:arguments:")) s = qd_format_objc(q, S(q, ARG(0)), 0, ARG(1));
    else if (!strcmp(sel, "initWithFormat:locale:arguments:")) s = qd_format_objc(q, S(q, ARG(0)), 0, ARG(2));
    else if (!strcmp(sel, "initWithFormat:locale:")) s = qd_format_objc(q, S(q, ARG(0)), 4, 0);
    else s = qd_format_objc(q, S(q, ARG(0)), 3, 0);
    set_str(q, SELF, s, strlen(s));
    free(s);
    RET(SELF);
}
static void stri_initWithContentsOfFile(qd_t *q)
{
    char hb[4096];
    size_t n;
    char *d = read_file(qd_host_path(q, S(q, ARG(0)), hb, sizeof hb), &n);
    if (!d) { RET(0); return; }
    const char *sel = qd_str(q, A(1));
    uint32_t enc = strstr(sel, "encoding:") && !strstr(sel, "usedEncoding:") ? ARG(1) : 4;
    uint32_t t = str_from_bytes(q, (const uint8_t *)d, (uint32_t)n, enc);
    free(d);
    if (!t) { RET(0); return; }
    set_str(q, SELF, S(q, t), qd_cf_string_len(q, t));
    RET(SELF);
}

static void str_length(qd_t *q) { RET(ulen(q, SELF)); }
static void str_characterAtIndex(qd_t *q)
{
    uint32_t n;
    uint16_t *u = str16(q, SELF, &n);
    RET(ARG(0) < n ? u[ARG(0)] : 0);
    free(u);
}
static void str_getCharacters(qd_t *q)
{
    /* getCharacters:, getCharacters:range: */
    uint32_t n, out = ARG(0), loc = 0, len;
    uint16_t *u = str16(q, SELF, &n);
    len = n;
    if (!strcmp(qd_str(q, A(1)), "getCharacters:range:")) { loc = ARG(1); len = ARG(2); }
    for (uint32_t i = 0; i < len && loc + i < n; i++) qd_w16(q, out + 2 * i, u[loc + i]);
    free(u);
}
static void str_UTF8String(qd_t *q)
{
    if (is_cf(q, SELF, QD_TID_STRING)) { RET(qd_r32(q, SELF + 8)); return; }
    RET(0);
}
static void str_cString(qd_t *q)
{
    /* cString, lossyCString, cStringUsingEncoding:, fileSystemRepresentation */
    const char *sel = qd_str(q, A(1));
    uint32_t enc = !strcmp(sel, "cStringUsingEncoding:") ? ARG(0) : !strcmp(sel, "fileSystemRepresentation") ? 4 : 30;
    uint32_t n;
    uint8_t *b = str_to_bytes(q, SELF, enc, !strcmp(sel, "lossyCString"), &n);
    if (!b) { RET(0); return; }
    uint32_t d = qd_cf_data(q, b, n + 1 + (is_utf16_enc(enc) ? 1 : 0));
    ar(q, d);
    RET(qd_cf_data_ptr(q, d));
    free(b);
}
static void str_getCString(qd_t *q)
{
    /* getCString:maxLength:encoding:, getFileSystemRepresentation:maxLength:, getCString:, getCString:maxLength: */
    const char *sel = qd_str(q, A(1));
    uint32_t buf = ARG(0), max = strstr(sel, "maxLength:") ? ARG(1) : 0x7FFFFFFF;
    uint32_t enc = strstr(sel, "encoding:") ? ARG(2) : strstr(sel, "FileSystem") ? 4 : 30, n;
    uint8_t *b = str_to_bytes(q, SELF, enc, 0, &n);
    if (!b || n + 1 > max) { free(b); RET(0); return; }
    memcpy(qd_ptr(q, buf), b, n);
    *qd_ptr(q, buf + n) = 0;
    free(b);
    RET(1);
}
static void str_dataUsingEncoding(qd_t *q)
{
    uint32_t n, lossy = !strcmp(qd_str(q, A(1)), "dataUsingEncoding:allowLossyConversion:") ? ARG(1) & 0xFF : 0;
    uint8_t *b = str_to_bytes(q, SELF, ARG(0), (int)lossy, &n);
    if (!b) { RET(0); return; }
    RET(ar(q, qd_cf_data(q, b, n)));
    free(b);
}
static void str_canBeConverted(qd_t *q)
{
    uint32_t n;
    uint8_t *b = str_to_bytes(q, SELF, ARG(0), 0, &n);
    RET(b != NULL);
    free(b);
}
static void str_lengthOfBytes(qd_t *q)
{
    uint32_t n;
    uint8_t *b = str_to_bytes(q, SELF, ARG(0), 1, &n);
    RET(b ? n : 0);
    free(b);
}
static void str_maxLengthOfBytes(qd_t *q) { RET(ulen(q, SELF) * (ARG(0) == 4 ? 3 : is_utf16_enc(ARG(0)) ? 2 : 1)); }
static void str_fastestEncoding(qd_t *q) { RET(10); }
static void str_smallestEncoding(qd_t *q)
{
    for (const unsigned char *p = (const unsigned char *)S(q, SELF); *p; p++) if (*p >= 0x80) { RET(4); return; }
    RET(1);
}
static void str_description(qd_t *q) { RET(SELF); }
static void str_copy(qd_t *q) { RET(qd_cf_string(q, S(q, SELF))); }
static void str_hash(qd_t *q)
{
    uint32_t h = 5381;
    for (const unsigned char *p = (const unsigned char *)S(q, SELF); *p; p++) h = h * 33 + *p;
    RET(h);
}
static int is_string(qd_t *q, uint32_t o)
{
    return o && (is_cf(q, o, QD_TID_STRING) || (qd_objc_is_object(q, o) && qd_objc_is_kind(q, o, c_(q, "NSString"))));
}
static void str_isEqual(qd_t *q)
{
    uint32_t o = ARG(0);
    RET(o == SELF || (is_string(q, o) && !strcmp(S(q, SELF), S(q, o))));
}
static void str_isEqualToString(qd_t *q) { RET(ARG(0) == SELF || (ARG(0) && !strcmp(S(q, SELF), S(q, ARG(0))))); }

/* comparison: options NSCaseInsensitiveSearch 1, NSLiteralSearch 2, NSBackwardsSearch 4, NSAnchoredSearch 8,
 * NSNumericSearch 64 */
static int cmp16(const uint16_t *a, uint32_t na, const uint16_t *b, uint32_t nb, uint32_t opt)
{
    uint32_t i = 0, j = 0;
    while (i < na && j < nb) {
        if ((opt & 64) && a[i] < 128 && b[j] < 128 && isdigit(a[i]) && isdigit(b[j])) {
            unsigned long long x = 0, y = 0;
            while (i < na && a[i] < 128 && isdigit(a[i])) x = x * 10 + (a[i++] - '0');
            while (j < nb && b[j] < 128 && isdigit(b[j])) y = y * 10 + (b[j++] - '0');
            if (x != y) return x < y ? -1 : 1;
            continue;
        }
        uint32_t c = a[i++], d = b[j++];
        if (opt & 1) { if (c < 128) c = (uint32_t)tolower((int)c); if (d < 128) d = (uint32_t)tolower((int)d); }
        if (c != d) return c < d ? -1 : 1;
    }
    return i < na ? 1 : j < nb ? -1 : 0;
}
static void str_compare(qd_t *q)
{
    /* compare:, compare:options:, compare:options:range:, caseInsensitiveCompare:, localized... */
    const char *sel = qd_str(q, A(1));
    uint32_t opt = strstr(sel, "options:") ? ARG(1) : 0, na, nb;
    if (strstr(sel, "aseInsensitive")) opt |= 1;
    uint16_t *a = str16(q, SELF, &na), *b = str16(q, ARG(0), &nb);
    uint16_t *as = a;
    if (strstr(sel, "range:")) { uint32_t loc = ARG(2), len = ARG(3); if (loc <= na) { as = a + loc; na = len < na - loc ? len : na - loc; } }
    RET((uint32_t)cmp16(as, na, b, nb, opt));
    free(a);
    free(b);
}
static void str_hasPrefix(qd_t *q) { const char *p = S(q, ARG(0)); RET(!strncmp(S(q, SELF), p, strlen(p))); }
static void str_hasSuffix(qd_t *q)
{
    const char *s = S(q, SELF), *p = S(q, ARG(0));
    size_t a = strlen(s), b = strlen(p);
    RET(a >= b && !strcmp(s + a - b, p));
}
/* NSRange search in UTF-16 units */
static int find16(const uint16_t *h, uint32_t nh, const uint16_t *n, uint32_t nn, uint32_t opt, uint32_t lo, uint32_t hi, uint32_t *at)
{
    if (!nn || hi - lo < nn) return 0;
    for (uint32_t k = 0; k + nn <= hi - lo; k++) {
        uint32_t i = (opt & 4) ? hi - nn - k : lo + k;
        if ((opt & 8) && i != ((opt & 4) ? hi - nn : lo)) return 0;
        if (!cmp16(h + i, nn, n, nn, opt & ~64u)) { *at = i; return 1; }
    }
    (void)nh;
    return 0;
}
static void str_rangeOfString(qd_t *q)       /* stret: A(0) result, A(1) self */
{
    const char *sel = qd_str(q, A(2));
    uint32_t r = A(0), self = A(1), arg = A(3), opt = strstr(sel, "options:") ? A(4) : 0, nh, nn, at = 0;
    uint16_t *h = str16(q, self, &nh), *n = str16(q, arg, &nn);
    uint32_t lo = 0, hi = nh;
    if (strstr(sel, "range:")) { lo = A(5); hi = lo + A(6); if (hi > nh) hi = nh; if (lo > hi) lo = hi; }
    if (find16(h, nh, n, nn, opt, lo, hi, &at)) { qd_w32(q, r, at); qd_w32(q, r + 4, nn); }
    else { qd_w32(q, r, NSNotFound); qd_w32(q, r + 4, 0); }
    free(h);
    free(n);
}
static int cset_has(qd_t *q, uint32_t set, uint32_t c);
static void str_rangeOfCharacterFromSet(qd_t *q)   /* stret */
{
    const char *sel = qd_str(q, A(2));
    uint32_t r = A(0), opt = strstr(sel, "options:") ? A(4) : 0, n;
    uint16_t *h = str16(q, A(1), &n);
    uint32_t lo = 0, hi = n;
    if (strstr(sel, "range:")) { lo = A(5); hi = lo + A(6); if (hi > n) hi = n; if (lo > hi) lo = hi; }
    qd_w32(q, r, NSNotFound);
    qd_w32(q, r + 4, 0);
    for (uint32_t k = lo; k < hi; k++) {
        uint32_t i = (opt & 4) ? hi - 1 - (k - lo) : k;
        if (cset_has(q, A(3), h[i])) { qd_w32(q, r, i); qd_w32(q, r + 4, 1); break; }
        if (opt & 8) break;
    }
    free(h);
}
static void str_substringFromIndex(qd_t *q)
{
    uint32_t n;
    uint16_t *u = str16(q, SELF, &n);
    uint32_t i = ARG(0) < n ? ARG(0) : n;
    RET(ar(q, str16_obj(q, u + i, n - i)));
    free(u);
}
static void str_substringToIndex(qd_t *q)
{
    uint32_t n;
    uint16_t *u = str16(q, SELF, &n);
    RET(ar(q, str16_obj(q, u, ARG(0) < n ? ARG(0) : n)));
    free(u);
}
static void str_substringWithRange(qd_t *q)
{
    uint32_t n, loc = ARG(0), len = ARG(1);
    uint16_t *u = str16(q, SELF, &n);
    if (loc > n) loc = n;
    if (len > n - loc) len = n - loc;
    RET(ar(q, str16_obj(q, u + loc, len)));
    free(u);
}
static void str_stringByAppendingString(qd_t *q)
{
    const char *a = S(q, SELF), *b = S(q, ARG(0));
    size_t la = strlen(a), lb = strlen(b);
    char *t = malloc(la + lb + 1);
    memcpy(t, a, la);
    memcpy(t + la, b, lb + 1);
    RET(str_n(q, t, la + lb));
    free(t);
}
static void str_stringByAppendingFormat(qd_t *q)
{
    char *f = qd_format_objc(q, S(q, ARG(0)), 3, 0), *t;
    if (asprintf(&t, "%s%s", S(q, SELF), f) < 0) t = NULL;
    RET(qd_ns_string(q, t ? t : ""));
    free(f);
    free(t);
}
static void str_case(qd_t *q)
{
    const char *sel = qd_str(q, A(1));
    uint32_t n;
    uint16_t *u = str16(q, SELF, &n);
    int start = 1;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t c = u[i];
        int up = sel[0] == 'u' || (sel[0] == 'c' && start);
        if (c < 128) u[i] = (uint16_t)(up ? toupper((int)c) : tolower((int)c));
        else if (c >= 0xC0 && c <= 0xFE && c != 0xD7 && c != 0xF7) u[i] = (uint16_t)(up ? (c >= 0xE0 && c != 0xDF ? c - 32 : c) : (c < 0xDF ? c + 32 : c));
        start = c < 128 ? !isalnum((int)c) : 0;
    }
    RET(ar(q, str16_obj(q, u, n)));
    free(u);
}
static void str_intValue(qd_t *q) { RET((uint32_t)strtol(S(q, SELF), NULL, 10)); }
static void str_longLongValue(qd_t *q)
{
    long long v = strtoll(S(q, SELF), NULL, 10);
    q->p.cpu.gpr[3] = (uint32_t)((unsigned long long)v >> 32);
    q->p.cpu.gpr[4] = (uint32_t)v;
}
static void str_doubleValue(qd_t *q) { qd_fret(q, strtod(S(q, SELF), NULL)); }
static void str_boolValue(qd_t *q)
{
    const char *s = S(q, SELF);
    while (*s == ' ' || *s == '+' || *s == '-' || *s == '0') s++;
    RET(*s == 'Y' || *s == 'y' || *s == 'T' || *s == 't' || (*s >= '1' && *s <= '9'));
}
static uint32_t new_array(qd_t *q);
static void arr_push(qd_t *q, uint32_t a, uint32_t v);
static void str_componentsSeparatedByString(qd_t *q)
{
    const char *s = S(q, SELF), *sep = S(q, ARG(0));
    size_t ls = strlen(sep);
    uint32_t a = new_array(q);
    if (!ls) { arr_push(q, a, qd_cf_string(q, s)); RET(ar(q, a)); return; }
    for (;;) {
        const char *e = strstr(s, sep);
        if (!e) { arr_push(q, a, qd_cf_string(q, s)); break; }
        arr_push(q, a, qd_cf_string_n(q, s, (size_t)(e - s)));
        s = e + ls;
    }
    RET(ar(q, a));
}
static void str_componentsSeparatedByCharactersInSet(qd_t *q)
{
    uint32_t n, a = new_array(q), st = 0;
    uint16_t *u = str16(q, SELF, &n);
    for (uint32_t i = 0; i <= n; i++)
        if (i == n || cset_has(q, ARG(0), u[i])) { arr_push(q, a, str16_obj(q, u + st, i - st)); st = i + 1; }
    free(u);
    RET(ar(q, a));
}
static void str_trim(qd_t *q)
{
    uint32_t n, a = 0;
    uint16_t *u = str16(q, SELF, &n);
    while (a < n && cset_has(q, ARG(0), u[a])) a++;
    while (n > a && cset_has(q, ARG(0), u[n - 1])) n--;
    RET(ar(q, str16_obj(q, u + a, n - a)));
    free(u);
}
static char *replace_all(const char *s, const char *a, const char *b, int icase)
{
    size_t la = strlen(a), lb = strlen(b), cap = strlen(s) + 64, o = 0;
    char *r = malloc(cap);
    while (*s) {
        if (la && !(icase ? strncasecmp(s, a, la) : strncmp(s, a, la))) {
            while (o + lb + 1 > cap) r = realloc(r, cap *= 2);
            memcpy(r + o, b, lb);
            o += lb;
            s += la;
        } else {
            if (o + 2 > cap) r = realloc(r, cap *= 2);
            r[o++] = *s++;
        }
    }
    r[o] = 0;
    return r;
}
static void str_replacingOccurrences(qd_t *q)
{
    int icase = !strcmp(qd_str(q, A(1)), "stringByReplacingOccurrencesOfString:withString:options:range:") && (ARG(2) & 1);
    char *r = replace_all(S(q, SELF), S(q, ARG(0)), S(q, ARG(1)), icase);
    RET(qd_ns_string(q, r));
    free(r);
}
static void str_stringByPaddingToLength(qd_t *q)
{
    uint32_t n, np, len = ARG(0);
    uint16_t *u = str16(q, SELF, &n), *p = str16(q, ARG(1), &np), *o = malloc(2 * len + 2);
    for (uint32_t i = 0; i < len; i++) o[i] = i < n ? u[i] : np ? p[(i - n + ARG(2)) % np] : ' ';
    RET(ar(q, str16_obj(q, o, len)));
    free(u); free(p); free(o);
}
static void str_commonPrefix(qd_t *q)
{
    uint32_t na, nb, i = 0;
    uint16_t *a = str16(q, SELF, &na), *b = str16(q, ARG(0), &nb);
    while (i < na && i < nb && !cmp16(a + i, 1, b + i, 1, ARG(1))) i++;
    RET(ar(q, str16_obj(q, a, i)));
    free(a); free(b);
}
static void str_lineRange(qd_t *q)    /* lineRangeForRange: stret */
{
    uint32_t n, r = A(0), loc = A(3), len = A(4);
    uint16_t *u = str16(q, A(1), &n);
    uint32_t a = loc < n ? loc : n, b = loc + len < n ? loc + len : n;
    while (a > 0 && u[a - 1] != '\n' && u[a - 1] != '\r') a--;
    while (b < n && u[b] != '\n' && u[b] != '\r') b++;
    if (b < n) b++;
    qd_w32(q, r, a);
    qd_w32(q, r + 4, b - a);
    free(u);
}

/* paths */
static void path_ret(qd_t *q, const char *s) { RET(qd_ns_string(q, s)); }
static void str_lastPathComponent(qd_t *q)
{
    char b[4096];
    snprintf(b, sizeof b, "%s", S(q, SELF));
    size_t n = strlen(b);
    while (n > 1 && b[n - 1] == '/') b[--n] = 0;
    char *s = strrchr(b, '/');
    path_ret(q, s && s[1] ? s + 1 : b);
}
static void str_deletingLastPathComponent(qd_t *q)
{
    char b[4096];
    snprintf(b, sizeof b, "%s", S(q, SELF));
    size_t n = strlen(b);
    while (n > 1 && b[n - 1] == '/') b[--n] = 0;
    char *s = strrchr(b, '/');
    if (!s) b[0] = 0;
    else if (s == b) b[1] = 0;
    else *s = 0;
    path_ret(q, b);
}
static void str_pathExtension(qd_t *q)
{
    const char *s = S(q, SELF), *sl = strrchr(s, '/'), *d = strrchr(s, '.');
    path_ret(q, d && (!sl || d > sl) && d != (sl ? sl + 1 : s) ? d + 1 : "");
}
static void str_deletingPathExtension(qd_t *q)
{
    char b[4096];
    snprintf(b, sizeof b, "%s", S(q, SELF));
    char *sl = strrchr(b, '/'), *d = strrchr(b, '.');
    if (d && (!sl || d > sl) && d != (sl ? sl + 1 : b)) *d = 0;
    path_ret(q, b);
}
static void str_appendingPathComponent(qd_t *q)
{
    char b[4096];
    const char *a = S(q, SELF), *c = S(q, ARG(0));
    size_t n = strlen(a);
    snprintf(b, sizeof b, "%s%s%s", a, n && a[n - 1] == '/' ? "" : n ? "/" : "", c[0] == '/' && n ? c + 1 : c);
    path_ret(q, b);
}
static void str_appendingPathExtension(qd_t *q)
{
    char b[4096];
    snprintf(b, sizeof b, "%s.%s", S(q, SELF), S(q, ARG(0)));
    path_ret(q, b);
}
static const char *home_dir(qd_t *q)
{
    static char h[1024];
    if (!h[0]) {
        const char *e = getenv("QRX_DARWIN_HOME_MAC");
        snprintf(h, sizeof h, "%s", e ? e : "/Users/qrx");
    }
    (void)q;
    return h;
}
static void str_expandingTilde(qd_t *q)
{
    const char *s = S(q, SELF);
    char b[4096];
    if (s[0] == '~' && (s[1] == '/' || !s[1])) { snprintf(b, sizeof b, "%s%s", home_dir(q), s + 1); path_ret(q, b); }
    else RET(SELF);
}
static void str_abbreviatingTilde(qd_t *q)
{
    const char *s = S(q, SELF), *h = home_dir(q);
    size_t n = strlen(h);
    char b[4096];
    if (!strncmp(s, h, n) && (s[n] == '/' || !s[n])) { snprintf(b, sizeof b, "~%s", s + n); path_ret(q, b); }
    else RET(SELF);
}
static void str_standardizing(qd_t *q)
{
    char b[4096], o[4096];
    snprintf(b, sizeof b, "%s", S(q, SELF));
    if (b[0] == '~') { char t[4096]; snprintf(t, sizeof t, "%s%s", home_dir(q), b + 1); snprintf(b, sizeof b, "%s", t); }
    /* drop "." components, resolve "..", collapse "//", drop the trailing "/" */
    char *parts[512];
    int np = 0, abs = b[0] == '/';
    for (char *t = strtok(b, "/"); t && np < 512; t = strtok(NULL, "/")) {
        if (!strcmp(t, ".")) continue;
        if (!strcmp(t, "..") && np && strcmp(parts[np - 1], "..")) { np--; continue; }
        parts[np++] = t;
    }
    size_t k = 0;
    o[0] = 0;
    if (abs) o[k++] = '/', o[k] = 0;
    for (int i = 0; i < np; i++) k += (size_t)snprintf(o + k, sizeof o - k, "%s%s", i ? "/" : "", parts[i]);
    path_ret(q, o[0] ? o : abs ? "/" : "");
}
static void str_isAbsolutePath(qd_t *q) { const char *s = S(q, SELF); RET(s[0] == '/' || s[0] == '~'); }
static void str_pathComponents(qd_t *q)
{
    char b[4096];
    snprintf(b, sizeof b, "%s", S(q, SELF));
    uint32_t a = new_array(q);
    if (b[0] == '/') arr_push(q, a, qd_cf_string(q, "/"));
    for (char *t = strtok(b, "/"); t; t = strtok(NULL, "/")) arr_push(q, a, qd_cf_string(q, t));
    RET(ar(q, a));
}
static void strc_pathWithComponents(qd_t *q)
{
    char b[4096];
    size_t k = 0;
    b[0] = 0;
    for (uint32_t i = 0, n = qd_cf_array_count(q, ARG(0)); i < n; i++) {
        const char *c = S(q, qd_cf_array_get(q, ARG(0), i));
        if (!strcmp(c, "/") && !i) { k += (size_t)snprintf(b + k, sizeof b - k, "/"); continue; }
        k += (size_t)snprintf(b + k, sizeof b - k, "%s%s", k && b[k - 1] != '/' ? "/" : "", c);
    }
    path_ret(q, b);
}
static void str_addingPercentEscapes(qd_t *q)
{
    const unsigned char *s = (const unsigned char *)S(q, SELF);
    char *b = malloc(strlen((const char *)s) * 3 + 1);
    size_t k = 0;
    for (; *s; s++)
        if (isalnum(*s) || strchr("-._~!$&'()*+,;=:@/?#[]", *s)) b[k++] = (char)*s;
        else k += (size_t)sprintf(b + k, "%%%02X", *s);
    b[k] = 0;
    path_ret(q, b);
    free(b);
}
static void str_replacingPercentEscapes(qd_t *q)
{
    const char *s = S(q, SELF);
    char *b = malloc(strlen(s) + 1);
    size_t k = 0;
    while (*s) {
        if (s[0] == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char h[3] = { s[1], s[2], 0 };
            b[k++] = (char)strtol(h, NULL, 16);
            s += 3;
        } else b[k++] = *s++;
    }
    b[k] = 0;
    path_ret(q, b);
    free(b);
}
static void str_resolvingSymlinks(qd_t *q) { str_standardizing(q); }
static int write_file(qd_t *q, const char *mac, const void *d, size_t n);
static void str_writeToFile(qd_t *q)
{
    const char *sel = qd_str(q, A(1));
    uint32_t enc = strstr(sel, "encoding:") ? ARG(2) : 4, n;
    uint8_t *b = str_to_bytes(q, SELF, enc, 1, &n);
    int ok = b && write_file(q, S(q, ARG(0)), b, n);
    free(b);
    if (!ok && strstr(sel, "error:") && ARG(3)) qd_w32(q, ARG(3), 0);
    RET(ok);
}
static void str_propertyList(qd_t *q)
{
    const char *s = S(q, SELF);
    RET(ar(q, qd_plist_parse(q, (const uint8_t *)s, strlen(s))));
}
static void str_mutableCopy(qd_t *q) { RET(qd_cf_string(q, S(q, SELF))); }

/* NSMutableString */
static void mstr_appendString(qd_t *q)
{
    const char *a = S(q, SELF), *b = S(q, ARG(0));
    size_t la = strlen(a), lb = strlen(b);
    char *t = malloc(la + lb + 1);
    memcpy(t, a, la);
    memcpy(t + la, b, lb + 1);
    set_str(q, SELF, t, la + lb);
    free(t);
}
static void mstr_appendFormat(qd_t *q)
{
    char *f = qd_format_objc(q, S(q, ARG(0)), 3, 0), *t;
    if (asprintf(&t, "%s%s", S(q, SELF), f) >= 0) { set_str(q, SELF, t, strlen(t)); free(t); }
    free(f);
}
static void mstr_setString(qd_t *q) { const char *s = S(q, ARG(0)); char *t = strdup(s); set_str(q, SELF, t, strlen(t)); free(t); }
static void mstr_replaceCharacters(qd_t *q)
{
    /* replaceCharactersInRange:withString:, deleteCharactersInRange:, insertString:atIndex: */
    const char *sel = qd_str(q, A(1));
    uint32_t loc, len, with, n, nw;
    if (!strcmp(sel, "insertString:atIndex:")) { with = ARG(0); loc = ARG(1); len = 0; }
    else if (!strcmp(sel, "deleteCharactersInRange:")) { loc = ARG(0); len = ARG(1); with = 0; }
    else { loc = ARG(0); len = ARG(1); with = ARG(2); }
    uint16_t *u = str16(q, SELF, &n), *w = with ? str16(q, with, &nw) : (nw = 0, NULL);
    if (loc > n) loc = n;
    if (len > n - loc) len = n - loc;
    uint16_t *r = malloc(2 * (n - len + nw) + 2);
    memcpy(r, u, 2 * loc);
    if (nw) memcpy(r + loc, w, 2 * nw);
    memcpy(r + loc + nw, u + loc + len, 2 * (n - loc - len));
    set_str16(q, SELF, r, n - len + nw);
    free(u); free(w); free(r);
}
static void mstr_replaceOccurrences(qd_t *q)
{
    char *r = replace_all(S(q, SELF), S(q, ARG(0)), S(q, ARG(1)), ARG(2) & 1);
    set_str(q, SELF, r, strlen(r));
    free(r);
    RET(1);
}
static void mstrc_stringWithCapacity(qd_t *q) { RET(ar(q, qd_cf_string(q, ""))); }
static void mstri_initWithCapacity(qd_t *q) { RET(SELF); }

/* Foundation's private host helpers that WebKit and Safari use: the domain of a host name ("www." dropped)
   and whether a host lies in a domain */
static void str_webDomainFromHost(qd_t *q)
{
    const char *h = qd_ns_cstr(q, SELF);
    if (!h) { RET(SELF); return; }
    if (!strncasecmp(h, "www.", 4) && strchr(h + 4, '.')) { RET(ar(q, qd_cf_string(q, h + 4))); return; }
    RET(SELF);
}
static void str_webDomainMatches(qd_t *q)
{
    const char *h = qd_ns_cstr(q, SELF), *d = qd_ns_cstr(q, ARG(0));
    if (!h || !d || !*d) { RET(0); return; }
    if (*d == '.') d++;
    size_t lh = strlen(h), ld = strlen(d);
    RET(!strcasecmp(h, d) || (lh > ld && h[lh - ld - 1] == '.' && !strcasecmp(h + lh - ld, d)));
}
static void str_self(qd_t *q) { RET(SELF); }
static const qd_objc_method_t m_NSString[] = {
    { "-_web_domainFromHost", str_webDomainFromHost }, { "-_web_domainMatches:", str_webDomainMatches },
    { "-precomposedStringWithCanonicalMapping", str_self }, { "-decomposedStringWithCanonicalMapping", str_self },
    { "-precomposedStringWithCompatibilityMapping", str_self }, { "-decomposedStringWithCompatibilityMapping", str_self },
    { "+alloc", str_alloc }, { "+allocWithZone:", str_alloc }, { "+string", str_string },
    { "+stringWithString:", str_stringWithString }, { "+stringWithUTF8String:", str_stringWithUTF8String },
    { "+stringWithCString:", str_stringWithCString }, { "+stringWithCString:encoding:", str_stringWithCString },
    { "+stringWithCharacters:length:", str_stringWithCharacters }, { "+stringWithFormat:", str_stringWithFormat },
    { "+localizedStringWithFormat:", str_stringWithFormat },
    { "+stringWithContentsOfFile:", str_stringWithContentsOfFile }, { "+stringWithContentsOfFile:encoding:error:", str_stringWithContentsOfFile },
    { "+stringWithContentsOfFile:usedEncoding:error:", str_stringWithContentsOfFile },
    { "+pathWithComponents:", strc_pathWithComponents },
    { "-init", stri_init }, { "-initWithString:", stri_initWithString }, { "-initWithUTF8String:", stri_initWithUTF8String },
    { "-initWithCString:", stri_initWithCString }, { "-initWithCString:encoding:", stri_initWithCString },
    { "-initWithBytes:length:encoding:", stri_initWithBytes }, { "-initWithBytesNoCopy:length:encoding:freeWhenDone:", stri_initWithBytes },
    { "-initWithData:encoding:", stri_initWithData }, { "-initWithCharacters:length:", stri_initWithCharacters },
    { "-initWithCharactersNoCopy:length:freeWhenDone:", stri_initWithCharacters },
    { "-initWithFormat:", stri_initWithFormat }, { "-initWithFormat:arguments:", stri_initWithFormat },
    { "-initWithFormat:locale:", stri_initWithFormat }, { "-initWithFormat:locale:arguments:", stri_initWithFormat },
    { "-initWithContentsOfFile:", stri_initWithContentsOfFile }, { "-initWithContentsOfFile:encoding:error:", stri_initWithContentsOfFile },
    { "-initWithContentsOfFile:usedEncoding:error:", stri_initWithContentsOfFile },
    { "-length", str_length }, { "-characterAtIndex:", str_characterAtIndex }, { "-getCharacters:", str_getCharacters },
    { "-getCharacters:range:", str_getCharacters }, { "-UTF8String", str_UTF8String }, { "-cString", str_cString },
    { "-lossyCString", str_cString }, { "-cStringUsingEncoding:", str_cString }, { "-fileSystemRepresentation", str_cString },
    { "-getCString:maxLength:encoding:", str_getCString }, { "-getFileSystemRepresentation:maxLength:", str_getCString },
    { "-getCString:", str_getCString }, { "-getCString:maxLength:", str_getCString },
    { "-dataUsingEncoding:", str_dataUsingEncoding }, { "-dataUsingEncoding:allowLossyConversion:", str_dataUsingEncoding },
    { "-canBeConvertedToEncoding:", str_canBeConverted }, { "-lengthOfBytesUsingEncoding:", str_lengthOfBytes },
    { "-maximumLengthOfBytesUsingEncoding:", str_maxLengthOfBytes }, { "-fastestEncoding", str_fastestEncoding },
    { "-smallestEncoding", str_smallestEncoding },
    { "-description", str_description }, { "-copy", str_copy }, { "-copyWithZone:", str_copy },
    { "-mutableCopy", str_mutableCopy }, { "-mutableCopyWithZone:", str_mutableCopy },
    { "-hash", str_hash }, { "-isEqual:", str_isEqual }, { "-isEqualToString:", str_isEqualToString },
    { "-compare:", str_compare }, { "-compare:options:", str_compare }, { "-compare:options:range:", str_compare },
    { "-compare:options:range:locale:", str_compare }, { "-caseInsensitiveCompare:", str_compare },
    { "-localizedCompare:", str_compare }, { "-localizedCaseInsensitiveCompare:", str_compare },
    { "-hasPrefix:", str_hasPrefix }, { "-hasSuffix:", str_hasSuffix },
    { "-rangeOfString:", str_rangeOfString }, { "-rangeOfString:options:", str_rangeOfString },
    { "-rangeOfString:options:range:", str_rangeOfString },
    { "-rangeOfCharacterFromSet:", str_rangeOfCharacterFromSet }, { "-rangeOfCharacterFromSet:options:", str_rangeOfCharacterFromSet },
    { "-rangeOfCharacterFromSet:options:range:", str_rangeOfCharacterFromSet }, { "-lineRangeForRange:", str_lineRange },
    { "-substringFromIndex:", str_substringFromIndex }, { "-substringToIndex:", str_substringToIndex },
    { "-substringWithRange:", str_substringWithRange }, { "-stringByAppendingString:", str_stringByAppendingString },
    { "-stringByAppendingFormat:", str_stringByAppendingFormat },
    { "-lowercaseString", str_case }, { "-uppercaseString", str_case }, { "-capitalizedString", str_case },
    { "-intValue", str_intValue }, { "-integerValue", str_intValue }, { "-longLongValue", str_longLongValue },
    { "-doubleValue", str_doubleValue }, { "-floatValue", str_doubleValue }, { "-boolValue", str_boolValue },
    { "-componentsSeparatedByString:", str_componentsSeparatedByString },
    { "-componentsSeparatedByCharactersInSet:", str_componentsSeparatedByCharactersInSet },
    { "-stringByTrimmingCharactersInSet:", str_trim },
    { "-stringByReplacingOccurrencesOfString:withString:", str_replacingOccurrences },
    { "-stringByReplacingOccurrencesOfString:withString:options:range:", str_replacingOccurrences },
    { "-stringByPaddingToLength:withString:startingAtIndex:", str_stringByPaddingToLength },
    { "-commonPrefixWithString:options:", str_commonPrefix },
    { "-lastPathComponent", str_lastPathComponent }, { "-stringByDeletingLastPathComponent", str_deletingLastPathComponent },
    { "-pathExtension", str_pathExtension }, { "-stringByDeletingPathExtension", str_deletingPathExtension },
    { "-stringByAppendingPathComponent:", str_appendingPathComponent },
    { "-stringByAppendingPathExtension:", str_appendingPathExtension },
    { "-stringByExpandingTildeInPath", str_expandingTilde }, { "-stringByAbbreviatingWithTildeInPath", str_abbreviatingTilde },
    { "-stringByStandardizingPath", str_standardizing }, { "-stringByResolvingSymlinksInPath", str_resolvingSymlinks },
    { "-isAbsolutePath", str_isAbsolutePath }, { "-pathComponents", str_pathComponents },
    { "-stringByAddingPercentEscapesUsingEncoding:", str_addingPercentEscapes },
    { "-stringByReplacingPercentEscapesUsingEncoding:", str_replacingPercentEscapes },
    { "-writeToFile:atomically:", str_writeToFile }, { "-writeToFile:atomically:encoding:error:", str_writeToFile },
    { "-propertyList", str_propertyList },
    { NULL }
};
static const qd_objc_method_t m_NSMutableString[] = {
    { "+stringWithCapacity:", mstrc_stringWithCapacity }, { "-initWithCapacity:", mstri_initWithCapacity },
    { "-appendString:", mstr_appendString }, { "-appendFormat:", mstr_appendFormat }, { "-setString:", mstr_setString },
    { "-replaceCharactersInRange:withString:", mstr_replaceCharacters }, { "-deleteCharactersInRange:", mstr_replaceCharacters },
    { "-insertString:atIndex:", mstr_replaceCharacters },
    { "-replaceOccurrencesOfString:withString:options:range:", mstr_replaceOccurrences },
    { NULL }
};
/* bridged objects live as long as the process (CoreFoundation objects are not freed): no reference counts */
static void cf_self(qd_t *q) { RET(SELF); }
static void cf_noop(qd_t *q) { (void)q; }
static void cf_retainCount(qd_t *q) { RET(0x7FFFFFFF); }
static const qd_objc_method_t m_NSCFType[] = {
    { "-retain", cf_self }, { "-release", cf_noop }, { "-autorelease", cf_self }, { "-retainCount", cf_retainCount },
    { "-dealloc", cf_noop }, { NULL }
};

/* ---- NSCharacterSet: a bitmap for the BMP or a predicate ---- */
enum { CS_BITMAP, CS_WS, CS_WSNL, CS_NL, CS_ALNUM, CS_LETTER, CS_DIGIT, CS_PUNCT, CS_UPPER, CS_LOWER, CS_CONTROL, CS_SYMBOL, CS_ILLEGAL };
/* object: isa, kind, inverted, bitmap (8 KB in the PowerPC space or 0) */
static uint32_t cset_new(qd_t *q, uint32_t kind)
{
    uint32_t o = qd_objc_alloc(q, c_(q, "NSCharacterSet"), 0);
    qd_w32(q, o + 4, kind);
    if (kind == CS_BITMAP) { uint32_t b = qd_malloc(q, 8192); memset(qd_ptr(q, b), 0, 8192); qd_w32(q, o + 12, b); }
    return o;
}
static int cset_has(qd_t *q, uint32_t set, uint32_t c)
{
    if (!set) return 0;
    int r;
    uint32_t inv = qd_r32(q, set + 8);
    switch (qd_r32(q, set + 4)) {
    case CS_BITMAP: { uint32_t b = qd_r32(q, set + 12); r = b && c < 65536 && (*qd_ptr(q, b + (c >> 3)) >> (c & 7) & 1); break; }
    case CS_WS: r = c == ' ' || c == '\t' || c == 0xA0 || (c >= 0x2000 && c <= 0x200B) || c == 0x3000; break;
    case CS_WSNL: r = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x0B || c == 0x0C || c == 0x85 || c == 0xA0 || c == 0x2028 || c == 0x2029 || (c >= 0x2000 && c <= 0x200B) || c == 0x3000; break;
    case CS_NL: r = c == '\n' || c == '\r' || c == 0x0B || c == 0x0C || c == 0x85 || c == 0x2028 || c == 0x2029; break;
    case CS_ALNUM: r = c < 128 ? isalnum((int)c) != 0 : c >= 0xC0 && c != 0xD7 && c != 0xF7; break;
    case CS_LETTER: r = c < 128 ? isalpha((int)c) != 0 : c >= 0xC0 && c != 0xD7 && c != 0xF7; break;
    case CS_DIGIT: r = c >= '0' && c <= '9'; break;
    case CS_PUNCT: r = c < 128 ? ispunct((int)c) && !strchr("$+<=>^`|~", (int)c) : (c >= 0x2010 && c <= 0x2027) || c == 0xA1 || c == 0xBF || c == 0xAB || c == 0xBB; break;
    case CS_UPPER: r = c < 128 ? isupper((int)c) != 0 : c >= 0xC0 && c <= 0xDE && c != 0xD7; break;
    case CS_LOWER: r = c < 128 ? islower((int)c) != 0 : c >= 0xDF && c <= 0xFF && c != 0xF7; break;
    case CS_CONTROL: r = c < 32 || (c >= 127 && c < 160); break;
    case CS_SYMBOL: r = c < 128 && strchr("$+<=>^`|~", (int)c) && c; break;
    default: r = 0;
    }
    return inv ? !r : r;
}
static void cset_add_range(qd_t *q, uint32_t set, uint32_t lo, uint32_t n, int on)
{
    uint32_t b = qd_r32(q, set + 12);
    for (uint32_t c = lo; c < lo + n && c < 65536; c++) {
        uint8_t *p = qd_ptr(q, b + (c >> 3));
        if (on) *p |= (uint8_t)(1 << (c & 7)); else *p &= (uint8_t)~(1 << (c & 7));
    }
}
static uint32_t cset_bitmap_of(qd_t *q, uint32_t src)
{
    uint32_t o = cset_new(q, CS_BITMAP);
    if (src) for (uint32_t c = 0; c < 65536; c++) if (cset_has(q, src, c)) cset_add_range(q, o, c, 1, 1);
    return o;
}
#define CSET(name, kind) static void csc_##name(qd_t *q) { static uint32_t s; if (!s) s = retain(q, cset_new(q, kind)); RET(s); }
CSET(whitespace, CS_WS) CSET(whitespaceAndNewline, CS_WSNL) CSET(newline, CS_NL) CSET(alphanumeric, CS_ALNUM)
CSET(letter, CS_LETTER) CSET(decimalDigit, CS_DIGIT) CSET(punctuation, CS_PUNCT) CSET(uppercase, CS_UPPER)
CSET(lowercase, CS_LOWER) CSET(control, CS_CONTROL) CSET(symbol, CS_SYMBOL) CSET(illegal, CS_ILLEGAL)
static void csc_withCharactersInString(qd_t *q)
{
    uint32_t n, o = cset_new(q, CS_BITMAP);
    uint16_t *u = str16(q, ARG(0), &n);
    for (uint32_t i = 0; i < n; i++) cset_add_range(q, o, u[i], 1, 1);
    free(u);
    RET(ar(q, o));
}
static void csc_withRange(qd_t *q) { uint32_t o = cset_new(q, CS_BITMAP); cset_add_range(q, o, ARG(0), ARG(1), 1); RET(ar(q, o)); }
static void csc_alloc(qd_t *q) { RET(cset_new(q, CS_BITMAP)); }
static void cs_characterIsMember(qd_t *q) { RET(cset_has(q, SELF, ARG(0) & 0xFFFF)); }
static void cs_invertedSet(qd_t *q)
{
    uint32_t o = qd_objc_alloc(q, c_(q, "NSCharacterSet"), 0);
    memcpy(qd_ptr(q, o + 4), qd_ptr(q, SELF + 4), 12);
    qd_w32(q, o + 8, !qd_r32(q, SELF + 8));
    RET(ar(q, o));
}
static void cs_mutableCopy(qd_t *q) { uint32_t o = cset_bitmap_of(q, SELF); qd_w32(q, o, c_(q, "NSMutableCharacterSet")); RET(o); }
static void cs_copy(qd_t *q) { RET(retain(q, SELF)); }
static void mcs_addRange(qd_t *q)
{
    const char *sel = qd_str(q, A(1));
    if (qd_r32(q, SELF + 4) != CS_BITMAP) return;
    int on = sel[0] == 'a';
    if (strstr(sel, "Range:")) cset_add_range(q, SELF, ARG(0), ARG(1), on);
    else if (strstr(sel, "InString:")) {
        uint32_t n;
        uint16_t *u = str16(q, ARG(0), &n);
        for (uint32_t i = 0; i < n; i++) cset_add_range(q, SELF, u[i], 1, on);
        free(u);
    } else if (strstr(sel, "Set:")) {
        for (uint32_t c = 0; c < 65536; c++) if (cset_has(q, ARG(0), c)) cset_add_range(q, SELF, c, 1, on);
    }
}
static void mcs_invert(qd_t *q) { qd_w32(q, SELF + 8, !qd_r32(q, SELF + 8)); }
static const qd_objc_method_t m_NSCharacterSet[] = {
    { "+alloc", csc_alloc }, { "+allocWithZone:", csc_alloc },
    { "+whitespaceCharacterSet", csc_whitespace }, { "+whitespaceAndNewlineCharacterSet", csc_whitespaceAndNewline },
    { "+newlineCharacterSet", csc_newline }, { "+alphanumericCharacterSet", csc_alphanumeric },
    { "+letterCharacterSet", csc_letter }, { "+decimalDigitCharacterSet", csc_decimalDigit },
    { "+punctuationCharacterSet", csc_punctuation }, { "+uppercaseLetterCharacterSet", csc_uppercase },
    { "+lowercaseLetterCharacterSet", csc_lowercase }, { "+controlCharacterSet", csc_control },
    { "+symbolCharacterSet", csc_symbol }, { "+illegalCharacterSet", csc_illegal },
    { "+characterSetWithCharactersInString:", csc_withCharactersInString }, { "+characterSetWithRange:", csc_withRange },
    { "-characterIsMember:", cs_characterIsMember }, { "-invertedSet", cs_invertedSet },
    { "-mutableCopy", cs_mutableCopy }, { "-mutableCopyWithZone:", cs_mutableCopy }, { "-copyWithZone:", cs_copy },
    { NULL }
};
static const qd_objc_method_t m_NSMutableCharacterSet[] = {
    { "-addCharactersInRange:", mcs_addRange }, { "-removeCharactersInRange:", mcs_addRange },
    { "-addCharactersInString:", mcs_addRange }, { "-removeCharactersInString:", mcs_addRange },
    { "-formUnionWithCharacterSet:", mcs_addRange }, { "-invert", mcs_invert }, { NULL }
};

/* ---- NSArray ---- */
static uint32_t new_array(qd_t *q) { return qd_cf_array(q); }
static void arr_push(qd_t *q, uint32_t a, uint32_t v) { qd_cf_array_append(q, a, retain(q, v)); }
static uint32_t acount(qd_t *q, uint32_t a)
{
    if (is_cf(q, a, QD_TID_ARRAY)) return qd_cf_array_count(q, a);
    return a && qd_objc_is_object(q, a) && qd_objc_responds(q, a, "count") ? qd_objc_send0(q, a, "count") : 0;
}
static uint32_t aget(qd_t *q, uint32_t a, uint32_t i)
{
    if (is_cf(q, a, QD_TID_ARRAY)) return qd_cf_array_get(q, a, i);
    return qd_objc_send1(q, a, "objectAtIndex:", i);
}
static int arr_ours(qd_t *q, uint32_t cls)
{
    return cls == c_(q, "NSArray") || cls == c_(q, "NSMutableArray") || cls == c_(q, "NSCFArray");
}
static void arrc_alloc(qd_t *q) { RET(arr_ours(q, SELF) ? new_array(q) : qd_objc_alloc(q, SELF, 0)); }
static void arrc_array(qd_t *q) { RET(ar(q, new_array(q))); }
static void arrc_arrayWithObject(qd_t *q) { uint32_t a = new_array(q); arr_push(q, a, ARG(0)); RET(ar(q, a)); }
static void arr_fill_varargs(qd_t *q, uint32_t a, int first)
{
    for (int i = first; i < 4096; i++) { uint32_t v = A(i); if (!v) break; arr_push(q, a, v); }
}
static void arrc_arrayWithObjects(qd_t *q) { uint32_t a = new_array(q); arr_fill_varargs(q, a, 2); RET(ar(q, a)); }
static void arrc_arrayWithObjectsCount(qd_t *q)
{
    uint32_t a = new_array(q);
    for (uint32_t i = 0; i < ARG(1); i++) arr_push(q, a, qd_r32(q, ARG(0) + 4 * i));
    RET(ar(q, a));
}
static void arrc_arrayWithArray(qd_t *q)
{
    uint32_t a = new_array(q), s = ARG(0);
    for (uint32_t i = 0, n = acount(q, s); i < n; i++) arr_push(q, a, aget(q, s, i));
    RET(ar(q, a));
}
static void arrc_arrayWithContentsOfFile(qd_t *q)
{
    char hb[4096];
    size_t n;
    char *d = read_file(qd_host_path(q, S(q, ARG(0)), hb, sizeof hb), &n);
    uint32_t o = d ? qd_plist_parse(q, (const uint8_t *)d, n) : 0;
    free(d);
    RET(is_cf(q, o, QD_TID_ARRAY) ? ar(q, o) : 0);
}
static void arri_init(qd_t *q) { RET(SELF); }
static void arri_initWithObjects(qd_t *q) { arr_fill_varargs(q, SELF, 2); RET(SELF); }
static void arri_initWithObjectsCount(qd_t *q)
{
    for (uint32_t i = 0; i < ARG(1); i++) arr_push(q, SELF, qd_r32(q, ARG(0) + 4 * i));
    RET(SELF);
}
static void arri_initWithArray(qd_t *q)
{
    uint32_t s = ARG(0);
    for (uint32_t i = 0, n = acount(q, s); i < n; i++) arr_push(q, SELF, aget(q, s, i));
    RET(SELF);
}
static void arri_initWithContentsOfFile(qd_t *q)
{
    char hb[4096];
    size_t n;
    char *d = read_file(qd_host_path(q, S(q, ARG(0)), hb, sizeof hb), &n);
    uint32_t o = d ? qd_plist_parse(q, (const uint8_t *)d, n) : 0;
    free(d);
    if (!is_cf(q, o, QD_TID_ARRAY)) { RET(0); return; }
    for (uint32_t i = 0, k = qd_cf_array_count(q, o); i < k; i++) arr_push(q, SELF, qd_cf_array_get(q, o, i));
    RET(SELF);
}
static void arr_count(qd_t *q) { RET(qd_cf_array_count(q, SELF)); }
static void arr_objectAtIndex(qd_t *q)
{
    if (ARG(0) >= qd_cf_array_count(q, SELF)) {
        fprintf(stderr, "qrx-darwin: objc: -[NSArray objectAtIndex:]: index %u beyond bounds %u (lr %08x)\n", ARG(0),
                qd_cf_array_count(q, SELF), q->p.cpu.lr);
        RET(0);
        return;
    }
    RET(qd_cf_array_get(q, SELF, ARG(0)));
}
static void arr_lastObject(qd_t *q) { uint32_t n = qd_cf_array_count(q, SELF); RET(n ? qd_cf_array_get(q, SELF, n - 1) : 0); }
static void arr_firstObject(qd_t *q) { RET(qd_cf_array_count(q, SELF) ? qd_cf_array_get(q, SELF, 0) : 0); }
static uint32_t arr_index(qd_t *q, uint32_t a, uint32_t v, int ident, uint32_t lo, uint32_t len)
{
    for (uint32_t i = lo, n = qd_cf_array_count(q, a); i < n && i - lo < len; i++) {
        uint32_t e = qd_cf_array_get(q, a, i);
        if (e == v || (!ident && v && qd_cf_equal(q, e, v))) return i;
    }
    return NSNotFound;
}
static void arr_indexOfObject(qd_t *q)
{
    const char *sel = qd_str(q, A(1));
    int r = strstr(sel, "inRange:") != NULL;
    RET(arr_index(q, SELF, ARG(0), strstr(sel, "Identical") != NULL, r ? ARG(1) : 0, r ? ARG(2) : 0xFFFFFFFF));
}
static void arr_containsObject(qd_t *q) { RET(arr_index(q, SELF, ARG(0), 0, 0, 0xFFFFFFFF) != NSNotFound); }
static void arr_getObjects(qd_t *q)
{
    uint32_t lo = 0, n = qd_cf_array_count(q, SELF);
    if (!strcmp(qd_str(q, A(1)), "getObjects:range:")) { lo = ARG(1); n = ARG(2); }
    for (uint32_t i = 0; i < n; i++) qd_w32(q, ARG(0) + 4 * i, qd_cf_array_get(q, SELF, lo + i));
}
static uint32_t enumerator(qd_t *q, uint32_t coll, int reverse);
static void arr_objectEnumerator(qd_t *q) { RET(ar(q, enumerator(q, SELF, 0))); }
static void arr_reverseObjectEnumerator(qd_t *q) { RET(ar(q, enumerator(q, SELF, 1))); }
static void arr_makeObjectsPerform(qd_t *q)
{
    uint32_t sel = ARG(0), arg = ARG(1), n = qd_cf_array_count(q, SELF);
    uint32_t *copy = malloc(4 * (n + 1));
    for (uint32_t i = 0; i < n; i++) copy[i] = qd_cf_array_get(q, SELF, i);
    for (uint32_t i = 0; i < n; i++) qd_objc_send1(q, copy[i], qd_str(q, sel), arg);
    free(copy);
}
static void arr_arrayByAdding(qd_t *q)
{
    uint32_t a = new_array(q);
    for (uint32_t i = 0, n = qd_cf_array_count(q, SELF); i < n; i++) arr_push(q, a, qd_cf_array_get(q, SELF, i));
    if (!strcmp(qd_str(q, A(1)), "arrayByAddingObject:")) arr_push(q, a, ARG(0));
    else for (uint32_t i = 0, n = acount(q, ARG(0)); i < n; i++) arr_push(q, a, aget(q, ARG(0), i));
    RET(ar(q, a));
}
static void arr_componentsJoined(qd_t *q)
{
    const char *sep = S(q, ARG(0));
    size_t cap = 256, len = 0;
    char *b = malloc(cap);
    b[0] = 0;
    for (uint32_t i = 0, n = qd_cf_array_count(q, SELF); i < n; i++) {
        uint32_t e = qd_cf_array_get(q, SELF, i);
        const char *s = is_string(q, e) ? S(q, e) : S(q, qd_objc_send0(q, e, "description"));
        size_t need = len + strlen(s) + strlen(sep) + 1;
        while (need > cap) b = realloc(b, cap *= 2);
        len += (size_t)sprintf(b + len, "%s%s", i ? sep : "", s);
    }
    RET(qd_ns_string(q, b));
    free(b);
}
static void arr_subarray(qd_t *q)
{
    uint32_t a = new_array(q), n = qd_cf_array_count(q, SELF);
    for (uint32_t i = ARG(0); i < ARG(0) + ARG(1) && i < n; i++) arr_push(q, a, qd_cf_array_get(q, SELF, i));
    RET(ar(q, a));
}
/* sorting: a stable merge sort through a comparison callback */
typedef struct { qd_t *q; uint32_t fn, ctx, sel; } sortctx_t;
static int sort_cmp(sortctx_t *c, uint32_t a, uint32_t b)
{
    qd_t *q = c->q;
    if (c->fn) { uint32_t args[3] = { a, b, c->ctx }; return (int)qd_call(q, c->fn, 3, args); }
    return (int)qd_objc_send1(q, a, qd_str(q, c->sel), b);
}
static void msort(sortctx_t *c, uint32_t *v, uint32_t *t, uint32_t n)
{
    if (n < 2) return;
    uint32_t m = n / 2, i = 0, j = m, k = 0;
    msort(c, v, t, m);
    msort(c, v + m, t, n - m);
    while (i < m && j < n) t[k++] = sort_cmp(c, v[i], v[j]) <= 0 ? v[i++] : v[j++];
    while (i < m) t[k++] = v[i++];
    while (j < n) t[k++] = v[j++];
    memcpy(v, t, 4 * n);
}
static void sort_array(qd_t *q, uint32_t a, uint32_t fn, uint32_t ctx, uint32_t sel)
{
    uint32_t n = qd_cf_array_count(q, a), *v = malloc(4 * (n + 1)), *t = malloc(4 * (n + 1));
    for (uint32_t i = 0; i < n; i++) v[i] = qd_cf_array_get(q, a, i);
    sortctx_t c = { q, fn, ctx, sel };
    msort(&c, v, t, n);
    for (uint32_t i = 0; i < n; i++) qd_cf_array_set(q, a, i, v[i]);
    free(v);
    free(t);
}
static uint32_t arr_copy_of(qd_t *q, uint32_t s)
{
    uint32_t a = new_array(q);
    for (uint32_t i = 0, n = acount(q, s); i < n; i++) arr_push(q, a, aget(q, s, i));
    return a;
}
static void arr_sortedUsingSelector(qd_t *q) { uint32_t a = arr_copy_of(q, SELF); sort_array(q, a, 0, 0, ARG(0)); RET(ar(q, a)); }
static void arr_sortedUsingFunction(qd_t *q) { uint32_t a = arr_copy_of(q, SELF); sort_array(q, a, ARG(0), ARG(1), 0); RET(ar(q, a)); }
static void marr_sortUsingSelector(qd_t *q) { sort_array(q, SELF, 0, 0, ARG(0)); }
static void marr_sortUsingFunction(qd_t *q) { sort_array(q, SELF, ARG(0), ARG(1), 0); }
static void arr_isEqualToArray(qd_t *q)
{
    uint32_t n = qd_cf_array_count(q, SELF), o = ARG(0);
    if (!o || acount(q, o) != n) { RET(0); return; }
    for (uint32_t i = 0; i < n; i++) if (!qd_cf_equal(q, qd_cf_array_get(q, SELF, i), aget(q, o, i))) { RET(0); return; }
    RET(1);
}
static void arr_isEqual(qd_t *q)
{
    if (ARG(0) == SELF) { RET(1); return; }
    if (!is_cf(q, ARG(0), QD_TID_ARRAY)) { RET(0); return; }
    arr_isEqualToArray(q);
}
static void arr_copy(qd_t *q) { RET(arr_copy_of(q, SELF)); }
static void arr_description(qd_t *q)
{
    char *x = qd_plist_xml(q, SELF);
    RET(qd_ns_string(q, x ? x : "()"));
    free(x);
}
static void arr_writeToFile(qd_t *q)
{
    char *x = qd_plist_xml(q, SELF);
    RET(x && write_file(q, S(q, ARG(0)), x, strlen(x)));
    free(x);
}
/* fast enumeration: countByEnumeratingWithState:objects:count: -- the items are the array's own storage */
static uint32_t mutations_word;
static void fast_enum(qd_t *q, uint32_t st, uint32_t items, uint32_t n)
{
    if (qd_r32(q, st)) { RET(0); return; }
    if (!mutations_word) mutations_word = qd_data_alloc(q, 4, 4);
    qd_w32(q, st, 1);
    qd_w32(q, st + 4, items);
    qd_w32(q, st + 8, mutations_word);
    RET(n);
}
static void arr_countByEnumerating(qd_t *q)
{
    uint32_t n = qd_cf_array_count(q, SELF);
    fast_enum(q, ARG(0), n ? qd_r32(q, SELF + 16) : ARG(1), n);
}
static void arr_valueForKey(qd_t *q)
{
    uint32_t a = new_array(q);
    for (uint32_t i = 0, n = qd_cf_array_count(q, SELF); i < n; i++) {
        uint32_t v = qd_objc_send1(q, qd_cf_array_get(q, SELF, i), "valueForKey:", ARG(0));
        arr_push(q, a, v ? v : qd_r32(q, qd_system_symbol(q, "_kCFNull")));
    }
    RET(ar(q, a));
}
static void arr_hash(qd_t *q) { RET(qd_cf_array_count(q, SELF)); }
/* mutable */
static void marr_addObject(qd_t *q)
{
    if (!ARG(0)) { fprintf(stderr, "qrx-darwin: objc: -[NSMutableArray addObject:] nil (lr %08x)\n", q->p.cpu.lr); return; }
    arr_push(q, SELF, ARG(0));
}
static void marr_insertObject(qd_t *q) { if (ARG(0)) qd_cf_array_insert(q, SELF, ARG(1), retain(q, ARG(0))); }
static void marr_removeObjectAtIndex(qd_t *q)
{
    uint32_t o = qd_cf_array_get(q, SELF, ARG(0));
    qd_cf_array_remove(q, SELF, ARG(0));
    release(q, o);
}
static void marr_removeLastObject(qd_t *q)
{
    uint32_t n = qd_cf_array_count(q, SELF);
    if (n) { uint32_t o = qd_cf_array_get(q, SELF, n - 1); qd_cf_array_remove(q, SELF, n - 1); release(q, o); }
}
static void marr_removeObject(qd_t *q)
{
    int ident = strstr(qd_str(q, A(1)), "Identical") != NULL;
    for (uint32_t i = qd_cf_array_count(q, SELF); i-- > 0;) {
        uint32_t e = qd_cf_array_get(q, SELF, i);
        if (e == ARG(0) || (!ident && qd_cf_equal(q, e, ARG(0)))) { qd_cf_array_remove(q, SELF, i); release(q, e); }
    }
}
static void marr_removeAllObjects(qd_t *q)
{
    while (qd_cf_array_count(q, SELF)) {
        uint32_t n = qd_cf_array_count(q, SELF), e = qd_cf_array_get(q, SELF, n - 1);
        qd_cf_array_remove(q, SELF, n - 1);
        release(q, e);
    }
}
static void marr_replaceObjectAtIndex(qd_t *q)
{
    uint32_t old = qd_cf_array_get(q, SELF, ARG(0));
    qd_cf_array_set(q, SELF, ARG(0), retain(q, ARG(1)));
    release(q, old);
}
static void marr_addObjectsFromArray(qd_t *q)
{
    uint32_t s = ARG(0);
    for (uint32_t i = 0, n = acount(q, s); i < n; i++) arr_push(q, SELF, aget(q, s, i));
}
static void marr_removeObjectsInArray(qd_t *q)
{
    uint32_t s = ARG(0);
    for (uint32_t i = qd_cf_array_count(q, SELF); i-- > 0;) {
        uint32_t e = qd_cf_array_get(q, SELF, i);
        for (uint32_t k = 0, n = acount(q, s); k < n; k++)
            if (qd_cf_equal(q, e, aget(q, s, k))) { qd_cf_array_remove(q, SELF, i); release(q, e); break; }
    }
}
static void marr_removeObjectsInRange(qd_t *q)
{
    for (uint32_t k = 0; k < ARG(1); k++) {
        uint32_t e = qd_cf_array_get(q, SELF, ARG(0));
        qd_cf_array_remove(q, SELF, ARG(0));
        release(q, e);
    }
}
static void marr_setArray(qd_t *q)
{
    uint32_t s = ARG(0), n = acount(q, s), *v = malloc(4 * (n + 1));
    for (uint32_t i = 0; i < n; i++) v[i] = retain(q, aget(q, s, i));
    marr_removeAllObjects(q);
    for (uint32_t i = 0; i < n; i++) qd_cf_array_append(q, SELF, v[i]);
    free(v);
}
static void marr_exchange(qd_t *q)
{
    uint32_t a = qd_cf_array_get(q, SELF, ARG(0)), b = qd_cf_array_get(q, SELF, ARG(1));
    qd_cf_array_set(q, SELF, ARG(0), b);
    qd_cf_array_set(q, SELF, ARG(1), a);
}
static void marrc_arrayWithCapacity(qd_t *q) { RET(ar(q, new_array(q))); }
static void marri_initWithCapacity(qd_t *q) { RET(SELF); }
static void marr_copy(qd_t *q) { RET(arr_copy_of(q, SELF)); }

static const qd_objc_method_t m_NSArray[] = {
    { "+alloc", arrc_alloc }, { "+allocWithZone:", arrc_alloc }, { "+array", arrc_array },
    { "+arrayWithObject:", arrc_arrayWithObject }, { "+arrayWithObjects:", arrc_arrayWithObjects },
    { "+arrayWithObjects:count:", arrc_arrayWithObjectsCount }, { "+arrayWithArray:", arrc_arrayWithArray },
    { "+arrayWithContentsOfFile:", arrc_arrayWithContentsOfFile },
    { "-init", arri_init }, { "-initWithObjects:", arri_initWithObjects }, { "-initWithObjects:count:", arri_initWithObjectsCount },
    { "-initWithArray:", arri_initWithArray }, { "-initWithArray:copyItems:", arri_initWithArray },
    { "-initWithContentsOfFile:", arri_initWithContentsOfFile },
    { "-count", arr_count }, { "-objectAtIndex:", arr_objectAtIndex }, { "-lastObject", arr_lastObject },
    { "-firstObject", arr_firstObject }, { "-indexOfObject:", arr_indexOfObject }, { "-indexOfObjectIdenticalTo:", arr_indexOfObject },
    { "-indexOfObject:inRange:", arr_indexOfObject }, { "-containsObject:", arr_containsObject },
    { "-getObjects:", arr_getObjects }, { "-getObjects:range:", arr_getObjects },
    { "-objectEnumerator", arr_objectEnumerator }, { "-reverseObjectEnumerator", arr_reverseObjectEnumerator },
    { "-makeObjectsPerformSelector:", arr_makeObjectsPerform }, { "-makeObjectsPerformSelector:withObject:", arr_makeObjectsPerform },
    { "-arrayByAddingObject:", arr_arrayByAdding }, { "-arrayByAddingObjectsFromArray:", arr_arrayByAdding },
    { "-componentsJoinedByString:", arr_componentsJoined }, { "-subarrayWithRange:", arr_subarray },
    { "-sortedArrayUsingSelector:", arr_sortedUsingSelector }, { "-sortedArrayUsingFunction:context:", arr_sortedUsingFunction },
    { "-isEqualToArray:", arr_isEqualToArray }, { "-isEqual:", arr_isEqual }, { "-hash", arr_hash },
    { "-copy", arr_copy }, { "-copyWithZone:", arr_copy }, { "-mutableCopy", arr_copy }, { "-mutableCopyWithZone:", arr_copy },
    { "-description", arr_description }, { "-writeToFile:atomically:", arr_writeToFile },
    { "-countByEnumeratingWithState:objects:count:", arr_countByEnumerating }, { "-valueForKey:", arr_valueForKey },
    { NULL }
};
static const qd_objc_method_t m_NSMutableArray[] = {
    { "+arrayWithCapacity:", marrc_arrayWithCapacity }, { "-initWithCapacity:", marri_initWithCapacity },
    { "-addObject:", marr_addObject }, { "-insertObject:atIndex:", marr_insertObject },
    { "-removeObjectAtIndex:", marr_removeObjectAtIndex }, { "-removeLastObject", marr_removeLastObject },
    { "-removeObject:", marr_removeObject }, { "-removeObjectIdenticalTo:", marr_removeObject },
    { "-removeAllObjects", marr_removeAllObjects }, { "-replaceObjectAtIndex:withObject:", marr_replaceObjectAtIndex },
    { "-addObjectsFromArray:", marr_addObjectsFromArray }, { "-removeObjectsInArray:", marr_removeObjectsInArray },
    { "-removeObjectsInRange:", marr_removeObjectsInRange }, { "-setArray:", marr_setArray },
    { "-exchangeObjectAtIndex:withObjectAtIndex:", marr_exchange },
    { "-sortUsingSelector:", marr_sortUsingSelector }, { "-sortUsingFunction:context:", marr_sortUsingFunction },
    { "-copy", marr_copy }, { "-copyWithZone:", marr_copy },
    { NULL }
};

/* ---- NSEnumerator over a snapshot: isa, array, index, reverse ---- */
static uint32_t enumerator(qd_t *q, uint32_t coll, int reverse)
{
    uint32_t e = qd_objc_alloc(q, c_(q, "NSEnumerator"), 12);
    uint32_t snap = new_array(q);
    if (is_cf(q, coll, QD_TID_DICT))
        for (uint32_t i = 0, n = qd_cf_dict_count(q, coll); i < n; i++) qd_cf_array_append(q, snap, qd_cf_dict_key(q, coll, i));
    else
        for (uint32_t i = 0, n = acount(q, coll); i < n; i++) qd_cf_array_append(q, snap, aget(q, coll, i));
    qd_w32(q, e + 4, snap);
    qd_w32(q, e + 8, 0);
    qd_w32(q, e + 12, reverse);
    return e;
}
static void en_nextObject(qd_t *q)
{
    uint32_t a = qd_r32(q, SELF + 4), i = qd_r32(q, SELF + 8), n = qd_cf_array_count(q, a);
    if (i >= n) { RET(0); return; }
    qd_w32(q, SELF + 8, i + 1);
    RET(qd_cf_array_get(q, a, qd_r32(q, SELF + 12) ? n - 1 - i : i));
}
static void en_allObjects(qd_t *q)
{
    uint32_t a = new_array(q), v;
    q->p.cpu.gpr[3] = SELF;
    for (;;) {
        uint32_t s = qd_r32(q, SELF + 4), i = qd_r32(q, SELF + 8), n = qd_cf_array_count(q, s);
        if (i >= n) break;
        qd_w32(q, SELF + 8, i + 1);
        v = qd_cf_array_get(q, s, qd_r32(q, SELF + 12) ? n - 1 - i : i);
        arr_push(q, a, v);
    }
    RET(ar(q, a));
}
static void en_countByEnumerating(qd_t *q)
{
    uint32_t st = ARG(0), buf = ARG(1), max = ARG(2), k = 0;
    if (!mutations_word) mutations_word = qd_data_alloc(q, 4, 4);
    qd_w32(q, st + 4, buf);
    qd_w32(q, st + 8, mutations_word);
    qd_w32(q, st, 1);
    while (k < max) {
        uint32_t a = qd_r32(q, SELF + 4), i = qd_r32(q, SELF + 8), n = qd_cf_array_count(q, a);
        if (i >= n) break;
        qd_w32(q, SELF + 8, i + 1);
        qd_w32(q, buf + 4 * k++, qd_cf_array_get(q, a, qd_r32(q, SELF + 12) ? n - 1 - i : i));
    }
    RET(k);
}
static const qd_objc_method_t m_NSEnumerator[] = {
    { "-nextObject", en_nextObject }, { "-allObjects", en_allObjects },
    { "-countByEnumeratingWithState:objects:count:", en_countByEnumerating }, { NULL }
};

/* ---- NSDictionary ---- */
static int dict_ours(qd_t *q, uint32_t cls)
{
    return cls == c_(q, "NSDictionary") || cls == c_(q, "NSMutableDictionary") || cls == c_(q, "NSCFDictionary");
}
static uint32_t dcount(qd_t *q, uint32_t d)
{
    if (is_cf(q, d, QD_TID_DICT)) return qd_cf_dict_count(q, d);
    return d && qd_objc_is_object(q, d) ? qd_objc_send0(q, d, "count") : 0;
}
static void dict_put(qd_t *q, uint32_t d, uint32_t k, uint32_t v)
{
    if (!k || !v) {
        fprintf(stderr, "qrx-darwin: objc: dictionary %s nil (key %08x value %08x, lr %08x)\n", k ? "value" : "key", k, v, q->p.cpu.lr);
        return;
    }
    int i = qd_cf_dict_find(q, d, k);
    retain(q, v);
    if (i >= 0) {
        uint32_t old = qd_cf_dict_value(q, d, (uint32_t)i);
        qd_cf_dict_set(q, d, qd_cf_dict_key(q, d, (uint32_t)i), v);
        release(q, old);
        return;
    }
    /* keys are copied (NSCopying): strings that change later do not move the entry */
    uint32_t key = is_cf(q, k, QD_TID_STRING) ? qd_cf_string(q, S(q, k)) : retain(q, k);
    qd_cf_dict_set(q, d, key, v);
}
static uint32_t dict_get(qd_t *q, uint32_t d, uint32_t k)
{
    if (!is_cf(q, d, QD_TID_DICT)) return d && qd_objc_is_object(q, d) ? qd_objc_send1(q, d, "objectForKey:", k) : 0;
    int i = k ? qd_cf_dict_find(q, d, k) : -1;
    return i >= 0 ? qd_cf_dict_value(q, d, (uint32_t)i) : 0;
}
static void dict_fill_from(qd_t *q, uint32_t d, uint32_t s)
{
    if (is_cf(q, s, QD_TID_DICT)) {
        for (uint32_t i = 0, n = qd_cf_dict_count(q, s); i < n; i++) dict_put(q, d, qd_cf_dict_key(q, s, i), qd_cf_dict_value(q, s, i));
        return;
    }
    if (!s) return;
    uint32_t keys = qd_objc_send0(q, s, "allKeys");
    for (uint32_t i = 0, n = acount(q, keys); i < n; i++) {
        uint32_t k = aget(q, keys, i);
        dict_put(q, d, k, qd_objc_send1(q, s, "objectForKey:", k));
    }
}
static void dictc_alloc(qd_t *q) { RET(dict_ours(q, SELF) ? qd_cf_dict(q) : qd_objc_alloc(q, SELF, 0)); }
static void dictc_dictionary(qd_t *q) { RET(ar(q, qd_cf_dict(q))); }
static void dictc_withObjectForKey(qd_t *q) { uint32_t d = qd_cf_dict(q); dict_put(q, d, ARG(1), ARG(0)); RET(ar(q, d)); }
static void dict_fill_varargs(qd_t *q, uint32_t d, int first)
{
    for (int i = first; i < 4096; i += 2) {
        uint32_t v = A(i);
        if (!v) break;
        if (getenv("QRX_DARWIN_DEBUG_DICT")) {
            const char *k = qd_cf_cstr(q, A(i + 1));
            fprintf(stderr, "qrx-darwin: varargs dict %s = %08x(%s) %g\n", k ? k : "?", v, qd_objc_class_name(q, v), qd_cf_number_value(q, v));
        }
        dict_put(q, d, A(i + 1), v);
    }
}
static void dictc_withObjectsAndKeys(qd_t *q) { uint32_t d = qd_cf_dict(q); dict_fill_varargs(q, d, 2); RET(ar(q, d)); }
static void dictc_withObjectsForKeys(qd_t *q)
{
    uint32_t d = qd_cf_dict(q), vs = ARG(0), ks = ARG(1);
    if (!strcmp(qd_str(q, A(1)), "dictionaryWithObjects:forKeys:count:"))
        for (uint32_t i = 0; i < ARG(2); i++) dict_put(q, d, qd_r32(q, ks + 4 * i), qd_r32(q, vs + 4 * i));
    else
        for (uint32_t i = 0, n = acount(q, ks); i < n; i++) dict_put(q, d, aget(q, ks, i), aget(q, vs, i));
    RET(ar(q, d));
}
static void dictc_withDictionary(qd_t *q) { uint32_t d = qd_cf_dict(q); dict_fill_from(q, d, ARG(0)); RET(ar(q, d)); }
static uint32_t plist_file(qd_t *q, uint32_t path)
{
    char hb[4096];
    size_t n;
    char *d = read_file(qd_host_path(q, S(q, path), hb, sizeof hb), &n);
    uint32_t o = d ? qd_plist_parse(q, (const uint8_t *)d, n) : 0;
    free(d);
    return o;
}
static void dictc_withContentsOfFile(qd_t *q)
{
    uint32_t o = plist_file(q, ARG(0));
    RET(is_cf(q, o, QD_TID_DICT) ? ar(q, o) : 0);
}
static void dicti_init(qd_t *q) { RET(SELF); }
static void dicti_initWithObjectsAndKeys(qd_t *q) { dict_fill_varargs(q, SELF, 2); RET(SELF); }
static void dicti_initWithObjectsForKeys(qd_t *q)
{
    uint32_t vs = ARG(0), ks = ARG(1);
    if (!strcmp(qd_str(q, A(1)), "initWithObjects:forKeys:count:"))
        for (uint32_t i = 0; i < ARG(2); i++) dict_put(q, SELF, qd_r32(q, ks + 4 * i), qd_r32(q, vs + 4 * i));
    else
        for (uint32_t i = 0, n = acount(q, ks); i < n; i++) dict_put(q, SELF, aget(q, ks, i), aget(q, vs, i));
    RET(SELF);
}
static void dicti_initWithDictionary(qd_t *q) { dict_fill_from(q, SELF, ARG(0)); RET(SELF); }
static void dicti_initWithContentsOfFile(qd_t *q)
{
    uint32_t o = plist_file(q, ARG(0));
    if (!is_cf(q, o, QD_TID_DICT)) { RET(0); return; }
    dict_fill_from(q, SELF, o);
    RET(SELF);
}
static void dict_count(qd_t *q) { RET(qd_cf_dict_count(q, SELF)); }
static void dict_objectForKey(qd_t *q) { RET(dict_get(q, SELF, ARG(0))); }
static void dict_allKeys(qd_t *q)
{
    uint32_t a = new_array(q);
    for (uint32_t i = 0, n = qd_cf_dict_count(q, SELF); i < n; i++) arr_push(q, a, qd_cf_dict_key(q, SELF, i));
    RET(ar(q, a));
}
static void dict_allValues(qd_t *q)
{
    uint32_t a = new_array(q);
    for (uint32_t i = 0, n = qd_cf_dict_count(q, SELF); i < n; i++) arr_push(q, a, qd_cf_dict_value(q, SELF, i));
    RET(ar(q, a));
}
static void dict_allKeysForObject(qd_t *q)
{
    uint32_t a = new_array(q);
    for (uint32_t i = 0, n = qd_cf_dict_count(q, SELF); i < n; i++)
        if (qd_cf_equal(q, qd_cf_dict_value(q, SELF, i), ARG(0))) arr_push(q, a, qd_cf_dict_key(q, SELF, i));
    RET(ar(q, a));
}
static void dict_keyEnumerator(qd_t *q) { RET(ar(q, enumerator(q, SELF, 0))); }
static void dict_objectEnumerator(qd_t *q)
{
    uint32_t vals = new_array(q);
    for (uint32_t i = 0, n = qd_cf_dict_count(q, SELF); i < n; i++) qd_cf_array_append(q, vals, qd_cf_dict_value(q, SELF, i));
    RET(ar(q, enumerator(q, vals, 0)));
}
static void dict_objectsForKeys(qd_t *q)
{
    uint32_t a = new_array(q), ks = ARG(0);
    for (uint32_t i = 0, n = acount(q, ks); i < n; i++) {
        uint32_t v = dict_get(q, SELF, aget(q, ks, i));
        arr_push(q, a, v ? v : ARG(1));
    }
    RET(ar(q, a));
}
static void dict_isEqualToDictionary(qd_t *q)
{
    uint32_t o = ARG(0), n = qd_cf_dict_count(q, SELF);
    if (o == SELF) { RET(1); return; }
    if (!is_cf(q, o, QD_TID_DICT) || qd_cf_dict_count(q, o) != n) { RET(0); return; }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = dict_get(q, o, qd_cf_dict_key(q, SELF, i));
        if (!v || !qd_cf_equal(q, v, qd_cf_dict_value(q, SELF, i))) { RET(0); return; }
    }
    RET(1);
}
static void dict_copy(qd_t *q) { uint32_t d = qd_cf_dict(q); dict_fill_from(q, d, SELF); RET(d); }
static void dict_description(qd_t *q)
{
    char *x = qd_plist_xml(q, SELF);
    RET(qd_ns_string(q, x ? x : "{}"));
    free(x);
}
static void dict_writeToFile(qd_t *q)
{
    char *x = qd_plist_xml(q, SELF);
    RET(x && write_file(q, S(q, ARG(0)), x, strlen(x)));
    free(x);
}
static void dict_countByEnumerating(qd_t *q)
{
    uint32_t n = qd_cf_dict_count(q, SELF);
    fast_enum(q, ARG(0), n ? qd_r32(q, SELF + 16) : ARG(1), n);
}
static void dict_valueForKey(qd_t *q)
{
    const char *k = S(q, ARG(0));
    if (k[0] == '@') { RET(qd_objc_send1(q, SELF, "valueForKey:", qd_ns_string(q, k + 1))); return; }
    RET(dict_get(q, SELF, ARG(0)));
}
static void dict_keysSortedByValue(qd_t *q)
{
    /* the keys in the order of their values (compare: through the selector) */
    uint32_t n = qd_cf_dict_count(q, SELF), keys = new_array(q), vals = new_array(q);
    for (uint32_t i = 0; i < n; i++) qd_cf_array_append(q, vals, qd_cf_dict_value(q, SELF, i));
    sort_array(q, vals, 0, 0, ARG(0));
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t k = 0; k < n; k++)
            if (qd_cf_dict_value(q, SELF, k) == qd_cf_array_get(q, vals, i) && arr_index(q, keys, qd_cf_dict_key(q, SELF, k), 1, 0, 0xFFFFFFFF) == NSNotFound) {
                arr_push(q, keys, qd_cf_dict_key(q, SELF, k));
                break;
            }
    RET(ar(q, keys));
}
/* Cocoa raises NSInvalidArgumentException for a nil key or object: report it and leave the dictionary as it is */
static void mdict_setObject(qd_t *q)
{
    if (!ARG(0) || !ARG(1)) {
        fprintf(stderr, "qrx-darwin: -[NSMutableDictionary setObject:forKey:]: attempt to insert nil %s (lr %08x)\n",
                ARG(1) ? "object" : "key", q->p.cpu.lr);
        return;
    }
    if (getenv("QRX_DARWIN_DEBUG_DICT")) fprintf(stderr, "qrx-darwin: setObject %08x(%s) forKey %08x(%s) on %08x(%s)\n", ARG(0), qd_objc_class_name(q, ARG(0)), ARG(1), qd_objc_class_name(q, ARG(1)), SELF, qd_objc_class_name(q, SELF));
    dict_put(q, SELF, ARG(1), ARG(0));
}
static void mdict_setValue(qd_t *q)
{
    if (ARG(0)) dict_put(q, SELF, ARG(1), ARG(0));
    else { int i = qd_cf_dict_find(q, SELF, ARG(1)); if (i >= 0) qd_cf_dict_remove_at(q, SELF, (uint32_t)i); }
}
static void mdict_removeObjectForKey(qd_t *q)
{
    int i = ARG(0) ? qd_cf_dict_find(q, SELF, ARG(0)) : -1;
    if (i < 0) return;
    uint32_t v = qd_cf_dict_value(q, SELF, (uint32_t)i);
    qd_cf_dict_remove_at(q, SELF, (uint32_t)i);
    release(q, v);
}
static void mdict_removeAllObjects(qd_t *q) { while (qd_cf_dict_count(q, SELF)) qd_cf_dict_remove_at(q, SELF, 0); }
static void mdict_addEntries(qd_t *q) { dict_fill_from(q, SELF, ARG(0)); }
static void mdict_setDictionary(qd_t *q) { uint32_t s = ARG(0); mdict_removeAllObjects(q); dict_fill_from(q, SELF, s); }
static void mdict_removeObjectsForKeys(qd_t *q)
{
    uint32_t ks = ARG(0);
    for (uint32_t i = 0, n = acount(q, ks); i < n; i++) {
        int k = qd_cf_dict_find(q, SELF, aget(q, ks, i));
        if (k >= 0) qd_cf_dict_remove_at(q, SELF, (uint32_t)k);
    }
}
static void mdictc_withCapacity(qd_t *q) { RET(ar(q, qd_cf_dict(q))); }
static void mdicti_initWithCapacity(qd_t *q) { RET(SELF); }
/* NSMapTable (10.5): the instances are CF dictionaries, like the other bridged collections; the key options
   (strong, weak, pointer personality) are not told apart */
static void mapc_alloc(qd_t *q) { RET(qd_cf_dict(q)); }
static void mapc_table(qd_t *q) { RET(ar(q, qd_cf_dict(q))); }
static const qd_objc_method_t m_NSMapTable[] = {
    { "+alloc", mapc_alloc }, { "+allocWithZone:", mapc_alloc }, { "+new", mapc_alloc },
    { "+mapTableWithKeyOptions:valueOptions:", mapc_table }, { "+mapTableWithStrongToStrongObjects", mapc_table },
    { "+mapTableWithStrongToWeakObjects", mapc_table }, { "+mapTableWithWeakToStrongObjects", mapc_table },
    { "+mapTableWithWeakToWeakObjects", mapc_table }, { NULL }
};

static const qd_objc_method_t m_NSDictionary[] = {
    { "+alloc", dictc_alloc }, { "+allocWithZone:", dictc_alloc }, { "+dictionary", dictc_dictionary },
    { "+dictionaryWithObject:forKey:", dictc_withObjectForKey }, { "+dictionaryWithObjectsAndKeys:", dictc_withObjectsAndKeys },
    { "+dictionaryWithObjects:forKeys:", dictc_withObjectsForKeys }, { "+dictionaryWithObjects:forKeys:count:", dictc_withObjectsForKeys },
    { "+dictionaryWithDictionary:", dictc_withDictionary }, { "+dictionaryWithContentsOfFile:", dictc_withContentsOfFile },
    { "-init", dicti_init }, { "-initWithObjectsAndKeys:", dicti_initWithObjectsAndKeys },
    { "-initWithObjects:forKeys:", dicti_initWithObjectsForKeys }, { "-initWithObjects:forKeys:count:", dicti_initWithObjectsForKeys },
    { "-initWithDictionary:", dicti_initWithDictionary }, { "-initWithDictionary:copyItems:", dicti_initWithDictionary },
    { "-initWithContentsOfFile:", dicti_initWithContentsOfFile },
    { "-count", dict_count }, { "-objectForKey:", dict_objectForKey }, { "-valueForKey:", dict_valueForKey },
    { "-allKeys", dict_allKeys }, { "-allValues", dict_allValues }, { "-allKeysForObject:", dict_allKeysForObject },
    { "-keyEnumerator", dict_keyEnumerator }, { "-objectEnumerator", dict_objectEnumerator },
    { "-objectsForKeys:notFoundMarker:", dict_objectsForKeys }, { "-isEqualToDictionary:", dict_isEqualToDictionary },
    { "-isEqual:", dict_isEqualToDictionary }, { "-keysSortedByValueUsingSelector:", dict_keysSortedByValue },
    { "-copy", dict_copy }, { "-copyWithZone:", dict_copy }, { "-mutableCopy", dict_copy }, { "-mutableCopyWithZone:", dict_copy },
    { "-description", dict_description }, { "-writeToFile:atomically:", dict_writeToFile },
    { "-countByEnumeratingWithState:objects:count:", dict_countByEnumerating },
    { NULL }
};
static const qd_objc_method_t m_NSMutableDictionary[] = {
    { "+dictionaryWithCapacity:", mdictc_withCapacity }, { "-initWithCapacity:", mdicti_initWithCapacity },
    { "-initWithKeyOptions:valueOptions:capacity:", mdicti_initWithCapacity },
    { "-initWithKeyPointerFunctions:valuePointerFunctions:capacity:", mdicti_initWithCapacity },
    { "-setObject:forKey:", mdict_setObject }, { "-setValue:forKey:", mdict_setValue },
    { "-removeObjectForKey:", mdict_removeObjectForKey }, { "-removeAllObjects", mdict_removeAllObjects },
    { "-addEntriesFromDictionary:", mdict_addEntries }, { "-setDictionary:", mdict_setDictionary },
    { "-removeObjectsForKeys:", mdict_removeObjectsForKeys },
    { NULL }
};

/* ---- NSSet, NSMutableSet, NSCountedSet: an array without duplicates (and counts) ---- */
/* object: isa, items (array), counts (array of numbers or 0) */
static uint32_t set_new(qd_t *q, uint32_t cls)
{
    uint32_t o = qd_objc_alloc(q, cls, 8);
    qd_w32(q, o + 4, new_array(q));
    return o;
}
static uint32_t set_items(qd_t *q, uint32_t s) { return qd_r32(q, s + 4); }
static int set_find(qd_t *q, uint32_t s, uint32_t v)
{
    uint32_t a = set_items(q, s);
    for (uint32_t i = 0, n = qd_cf_array_count(q, a); i < n; i++) {
        uint32_t e = qd_cf_array_get(q, a, i);
        if (e == v || qd_cf_equal(q, e, v)) return (int)i;
    }
    return -1;
}
static void set_add(qd_t *q, uint32_t s, uint32_t v)
{
    if (!v) return;
    int i = set_find(q, s, v);
    if (i < 0) arr_push(q, set_items(q, s), v);
    if (qd_objc_is_kind(q, s, c_(q, "NSCountedSet"))) {
        uint32_t c = qd_r32(q, s + 8);
        if (!c) { c = new_array(q); qd_w32(q, s + 8, c); }
        if (i < 0) qd_cf_array_append(q, c, qd_cf_number(q, 1));
        else qd_cf_array_set(q, c, (uint32_t)i, qd_cf_number(q, qd_cf_number_value(q, qd_cf_array_get(q, c, (uint32_t)i)) + 1));
    }
}
static void set_fill(qd_t *q, uint32_t s, uint32_t from)
{
    if (!from) return;
    uint32_t a = is_cf(q, from, QD_TID_ARRAY) ? from : qd_objc_send0(q, from, "allObjects");
    for (uint32_t i = 0, n = acount(q, a); i < n; i++) set_add(q, s, aget(q, a, i));
}
static void setc_alloc(qd_t *q) { RET(set_new(q, SELF)); }
static void setc_set(qd_t *q) { RET(ar(q, set_new(q, SELF))); }
static void setc_withObject(qd_t *q) { uint32_t s = set_new(q, SELF); set_add(q, s, ARG(0)); RET(ar(q, s)); }
static void setc_withObjects(qd_t *q)
{
    uint32_t s = set_new(q, SELF);
    for (int i = 2; i < 4096 && A(i); i++) set_add(q, s, A(i));
    RET(ar(q, s));
}
static void setc_withArray(qd_t *q) { uint32_t s = set_new(q, SELF); set_fill(q, s, ARG(0)); RET(ar(q, s)); }
static void seti_init(qd_t *q) { RET(SELF); }
static void seti_initWithArray(qd_t *q) { set_fill(q, SELF, ARG(0)); RET(SELF); }
static void seti_initWithObjects(qd_t *q) { for (int i = 2; i < 4096 && A(i); i++) set_add(q, SELF, A(i)); RET(SELF); }
static void seti_initWithObjectsCount(qd_t *q) { for (uint32_t i = 0; i < ARG(1); i++) set_add(q, SELF, qd_r32(q, ARG(0) + 4 * i)); RET(SELF); }
static void set_count(qd_t *q) { RET(qd_cf_array_count(q, set_items(q, SELF))); }
static void set_member(qd_t *q) { int i = set_find(q, SELF, ARG(0)); RET(i < 0 ? 0 : qd_cf_array_get(q, set_items(q, SELF), (uint32_t)i)); }
static void set_containsObject(qd_t *q) { RET(set_find(q, SELF, ARG(0)) >= 0); }
static void set_allObjects(qd_t *q) { RET(ar(q, arr_copy_of(q, set_items(q, SELF)))); }
static void set_anyObject(qd_t *q) { RET(qd_cf_array_count(q, set_items(q, SELF)) ? qd_cf_array_get(q, set_items(q, SELF), 0) : 0); }
static void set_objectEnumerator(qd_t *q) { RET(ar(q, enumerator(q, set_items(q, SELF), 0))); }
static void set_countByEnumerating(qd_t *q)
{
    uint32_t a = set_items(q, SELF), n = qd_cf_array_count(q, a);
    fast_enum(q, ARG(0), n ? qd_r32(q, a + 16) : ARG(1), n);
}
static void set_copy(qd_t *q) { uint32_t s = set_new(q, cls_of(q, SELF)); set_fill(q, s, set_items(q, SELF)); RET(s); }
static void set_isEqualToSet(qd_t *q)
{
    uint32_t o = ARG(0), a = set_items(q, SELF), n = qd_cf_array_count(q, a);
    if (!o || qd_objc_send0(q, o, "count") != n) { RET(0); return; }
    for (uint32_t i = 0; i < n; i++) if (!qd_objc_send1(q, o, "containsObject:", qd_cf_array_get(q, a, i))) { RET(0); return; }
    RET(1);
}
static void set_intersectsSet(qd_t *q)
{
    uint32_t a = set_items(q, SELF);
    for (uint32_t i = 0, n = qd_cf_array_count(q, a); i < n; i++)
        if (qd_objc_send1(q, ARG(0), "containsObject:", qd_cf_array_get(q, a, i))) { RET(1); return; }
    RET(0);
}
static void set_isSubsetOfSet(qd_t *q)
{
    uint32_t a = set_items(q, SELF);
    for (uint32_t i = 0, n = qd_cf_array_count(q, a); i < n; i++)
        if (!qd_objc_send1(q, ARG(0), "containsObject:", qd_cf_array_get(q, a, i))) { RET(0); return; }
    RET(1);
}
static void set_setByAdding(qd_t *q)
{
    uint32_t s = set_new(q, cls_of(q, SELF));
    set_fill(q, s, set_items(q, SELF));
    if (!strcmp(qd_str(q, A(1)), "setByAddingObject:")) set_add(q, s, ARG(0)); else set_fill(q, s, ARG(0));
    RET(ar(q, s));
}
static void set_makeObjectsPerform(qd_t *q)
{
    uint32_t a = arr_copy_of(q, set_items(q, SELF));
    for (uint32_t i = 0, n = qd_cf_array_count(q, a); i < n; i++) qd_objc_send1(q, qd_cf_array_get(q, a, i), qd_str(q, ARG(0)), ARG(1));
}
static void mset_addObject(qd_t *q) { set_add(q, SELF, ARG(0)); }
static void mset_addObjectsFromArray(qd_t *q) { set_fill(q, SELF, ARG(0)); }
static void mset_removeObject(qd_t *q)
{
    int i = set_find(q, SELF, ARG(0));
    if (i < 0) return;
    uint32_t c = qd_r32(q, SELF + 8);
    if (c) {
        double n = qd_cf_number_value(q, qd_cf_array_get(q, c, (uint32_t)i)) - 1;
        if (n > 0) { qd_cf_array_set(q, c, (uint32_t)i, qd_cf_number(q, n)); return; }
        qd_cf_array_remove(q, c, (uint32_t)i);
    }
    uint32_t e = qd_cf_array_get(q, set_items(q, SELF), (uint32_t)i);
    qd_cf_array_remove(q, set_items(q, SELF), (uint32_t)i);
    release(q, e);
}
static void mset_removeAllObjects(qd_t *q) { qd_w32(q, SELF + 4, new_array(q)); qd_w32(q, SELF + 8, 0); }
static void mset_unionSet(qd_t *q) { set_fill(q, SELF, ARG(0)); }
static void mset_minusSet(qd_t *q)
{
    uint32_t o = ARG(0), a = o ? qd_objc_send0(q, o, "allObjects") : 0;
    for (uint32_t i = 0, n = acount(q, a); i < n; i++) {
        int k = set_find(q, SELF, aget(q, a, i));
        if (k >= 0) qd_cf_array_remove(q, set_items(q, SELF), (uint32_t)k);
    }
}
static void mset_intersectSet(qd_t *q)
{
    uint32_t a = set_items(q, SELF);
    for (uint32_t i = qd_cf_array_count(q, a); i-- > 0;)
        if (!qd_objc_send1(q, ARG(0), "containsObject:", qd_cf_array_get(q, a, i))) qd_cf_array_remove(q, a, i);
}
static void mset_setSet(qd_t *q) { mset_removeAllObjects(q); set_fill(q, SELF, ARG(0)); }
static void cset_countForObject(qd_t *q)
{
    int i = set_find(q, SELF, ARG(0));
    uint32_t c = qd_r32(q, SELF + 8);
    RET(i < 0 ? 0 : c ? (uint32_t)qd_cf_number_value(q, qd_cf_array_get(q, c, (uint32_t)i)) : 1);
}
static const qd_objc_method_t m_NSSet[] = {
    { "+alloc", setc_alloc }, { "+allocWithZone:", setc_alloc }, { "+set", setc_set }, { "+setWithObject:", setc_withObject },
    { "+setWithObjects:", setc_withObjects }, { "+setWithArray:", setc_withArray }, { "+setWithSet:", setc_withArray },
    { "-init", seti_init }, { "-initWithArray:", seti_initWithArray }, { "-initWithSet:", seti_initWithArray },
    { "-initWithObjects:", seti_initWithObjects }, { "-initWithObjects:count:", seti_initWithObjectsCount },
    { "-count", set_count }, { "-member:", set_member }, { "-containsObject:", set_containsObject },
    { "-allObjects", set_allObjects }, { "-anyObject", set_anyObject }, { "-objectEnumerator", set_objectEnumerator },
    { "-countByEnumeratingWithState:objects:count:", set_countByEnumerating },
    { "-copy", set_copy }, { "-copyWithZone:", set_copy }, { "-mutableCopy", set_copy }, { "-mutableCopyWithZone:", set_copy },
    { "-isEqualToSet:", set_isEqualToSet }, { "-intersectsSet:", set_intersectsSet }, { "-isSubsetOfSet:", set_isSubsetOfSet },
    { "-setByAddingObject:", set_setByAdding }, { "-setByAddingObjectsFromSet:", set_setByAdding },
    { "-setByAddingObjectsFromArray:", set_setByAdding },
    { "-makeObjectsPerformSelector:", set_makeObjectsPerform }, { "-makeObjectsPerformSelector:withObject:", set_makeObjectsPerform },
    { NULL }
};
static const qd_objc_method_t m_NSMutableSet[] = {
    { "+setWithCapacity:", setc_set }, { "-initWithCapacity:", seti_init },
    { "-addObject:", mset_addObject }, { "-addObjectsFromArray:", mset_addObjectsFromArray }, { "-removeObject:", mset_removeObject },
    { "-removeAllObjects", mset_removeAllObjects }, { "-unionSet:", mset_unionSet }, { "-minusSet:", mset_minusSet },
    { "-intersectSet:", mset_intersectSet }, { "-setSet:", mset_setSet }, { NULL }
};
static const qd_objc_method_t m_NSCountedSet[] = { { "-countForObject:", cset_countForObject }, { NULL } };

/* ---- NSNumber, NSValue ---- */
static uint32_t num(qd_t *q, double v) { return qd_cf_number(q, v); }
static double numv(qd_t *q, uint32_t o)
{
    if (is_cf(q, o, QD_TID_BOOLEAN)) return qd_cf_bool_value(q, o);
    if (is_cf(q, o, QD_TID_NUMBER)) return qd_cf_number_value(q, o);
    return 0;
}
static uint32_t u64arg(qd_t *q, int i) { return A(i); }
static void numc_alloc(qd_t *q) { RET(num(q, 0)); }
static void numc_withInt(qd_t *q) { RET(ar(q, num(q, (int32_t)ARG(0)))); }
static void numc_withUnsigned(qd_t *q) { RET(ar(q, num(q, ARG(0)))); }
static void numc_withChar(qd_t *q) { RET(ar(q, num(q, (int8_t)ARG(0)))); }
static void numc_withShort(qd_t *q) { RET(ar(q, num(q, (int16_t)ARG(0)))); }
static void numc_withBool(qd_t *q) { RET(qd_cf_bool(q, (ARG(0) & 0xFF) != 0)); }
static void numc_withLongLong(qd_t *q) { RET(ar(q, num(q, (double)(int64_t)((uint64_t)u64arg(q, 2) << 32 | A(3))))); }
static void numc_withDouble(qd_t *q) { RET(ar(q, num(q, qd_farg(q, 0)))); }
static void numi_initWithInt(qd_t *q) { RET(num(q, (int32_t)ARG(0))); }
static void numi_initWithUnsigned(qd_t *q) { RET(num(q, ARG(0))); }
static void numi_initWithBool(qd_t *q) { RET(qd_cf_bool(q, (ARG(0) & 0xFF) != 0)); }
static void numi_initWithDouble(qd_t *q) { RET(num(q, qd_farg(q, 0))); }
static void numi_initWithLongLong(qd_t *q) { RET(num(q, (double)(int64_t)((uint64_t)A(2) << 32 | A(3)))); }
static void num_intValue(qd_t *q) { RET((uint32_t)(int32_t)numv(q, SELF)); }
static void num_unsignedValue(qd_t *q) { double v = numv(q, SELF); RET(v < 0 ? (uint32_t)(int32_t)v : (uint32_t)v); }
static void num_boolValue(qd_t *q) { RET(numv(q, SELF) != 0); }
static void num_doubleValue(qd_t *q) { qd_fret(q, numv(q, SELF)); }
static void num_longLongValue(qd_t *q)
{
    int64_t v = (int64_t)numv(q, SELF);
    q->p.cpu.gpr[3] = (uint32_t)((uint64_t)v >> 32);
    q->p.cpu.gpr[4] = (uint32_t)v;
}
static void num_stringValue(qd_t *q)
{
    char b[64];
    double v = numv(q, SELF);
    if (v == floor(v) && fabs(v) < 1e15) snprintf(b, sizeof b, "%lld", (long long)v);
    else snprintf(b, sizeof b, "%.15g", v);
    RET(qd_ns_string(q, b));
}
static void num_compare(qd_t *q) { double a = numv(q, SELF), b = numv(q, ARG(0)); RET(a < b ? (uint32_t)-1 : a > b); }
static void num_isEqual(qd_t *q)
{
    uint32_t o = ARG(0);
    RET(o == SELF || ((is_cf(q, o, QD_TID_NUMBER) || is_cf(q, o, QD_TID_BOOLEAN)) && numv(q, o) == numv(q, SELF)));
}
static void num_hash(qd_t *q) { RET((uint32_t)(int64_t)numv(q, SELF)); }
static void num_objCType(qd_t *q)
{
    static uint32_t ti, td, tc;
    if (!ti) { ti = qd_strdup(q, "i"); td = qd_strdup(q, "d"); tc = qd_strdup(q, "c"); }
    double v = numv(q, SELF);
    RET(is_cf(q, SELF, QD_TID_BOOLEAN) ? tc : v == floor(v) && fabs(v) < 2147483648.0 ? ti : td);
}
static void num_getValue(qd_t *q)
{
    double v = numv(q, SELF);
    if (v == floor(v) && fabs(v) < 2147483648.0) qd_w32(q, ARG(0), (uint32_t)(int32_t)v);
    else { uint64_t b; memcpy(&b, &v, 8); qd_w32(q, ARG(0), (uint32_t)(b >> 32)); qd_w32(q, ARG(0) + 4, (uint32_t)b); }
}
static const qd_objc_method_t m_NSNumber[] = {
    { "+alloc", numc_alloc }, { "+allocWithZone:", numc_alloc },
    { "+numberWithInt:", numc_withInt }, { "+numberWithInteger:", numc_withInt }, { "+numberWithLong:", numc_withInt },
    { "+numberWithUnsignedInt:", numc_withUnsigned }, { "+numberWithUnsignedInteger:", numc_withUnsigned },
    { "+numberWithUnsignedLong:", numc_withUnsigned }, { "+numberWithChar:", numc_withChar },
    { "+numberWithUnsignedChar:", numc_withUnsigned }, { "+numberWithShort:", numc_withShort },
    { "+numberWithUnsignedShort:", numc_withUnsigned }, { "+numberWithBool:", numc_withBool },
    { "+numberWithLongLong:", numc_withLongLong }, { "+numberWithUnsignedLongLong:", numc_withLongLong },
    { "+numberWithDouble:", numc_withDouble }, { "+numberWithFloat:", numc_withDouble },
    { "-initWithInt:", numi_initWithInt }, { "-initWithInteger:", numi_initWithInt }, { "-initWithLong:", numi_initWithInt },
    { "-initWithUnsignedInt:", numi_initWithUnsigned }, { "-initWithUnsignedInteger:", numi_initWithUnsigned },
    { "-initWithBool:", numi_initWithBool }, { "-initWithDouble:", numi_initWithDouble }, { "-initWithFloat:", numi_initWithDouble },
    { "-initWithLongLong:", numi_initWithLongLong }, { "-initWithUnsignedLongLong:", numi_initWithLongLong },
    { "-intValue", num_intValue }, { "-integerValue", num_intValue }, { "-longValue", num_intValue },
    { "-shortValue", num_intValue }, { "-charValue", num_intValue },
    { "-unsignedIntValue", num_unsignedValue }, { "-unsignedIntegerValue", num_unsignedValue },
    { "-unsignedLongValue", num_unsignedValue }, { "-unsignedShortValue", num_unsignedValue },
    { "-unsignedCharValue", num_unsignedValue }, { "-boolValue", num_boolValue },
    { "-doubleValue", num_doubleValue }, { "-floatValue", num_doubleValue },
    { "-longLongValue", num_longLongValue }, { "-unsignedLongLongValue", num_longLongValue },
    { "-stringValue", num_stringValue }, { "-description", num_stringValue }, { "-descriptionWithLocale:", num_stringValue },
    { "-compare:", num_compare }, { "-isEqual:", num_isEqual }, { "-isEqualToNumber:", num_isEqual }, { "-hash", num_hash },
    { "-objCType", num_objCType }, { "-getValue:", num_getValue },
    { "-copy", cf_self }, { "-copyWithZone:", cf_self },
    { NULL }
};
/* NSValue: isa, type string, size, bytes... */
static uint32_t value_new(qd_t *q, const char *type, uint32_t bytes, uint32_t size)
{
    uint32_t o = qd_objc_alloc(q, c_(q, "NSConcreteValue"), 12 + size);
    qd_w32(q, o + 4, qd_strdup(q, type));
    qd_w32(q, o + 8, size);
    if (bytes) memcpy(qd_ptr(q, o + 12), qd_ptr(q, bytes), size);
    return o;
}
static uint32_t value_words(qd_t *q, const char *type, int first, int n)
{
    uint32_t o = value_new(q, type, 0, 4 * n);
    for (int i = 0; i < n; i++) qd_w32(q, o + 12 + 4 * i, A(first + i));
    return ar(q, o);
}
static uint32_t type_size(const char *t)
{
    switch (*t) {
    case 'c': case 'C': case 'B': return 1;
    case 's': case 'S': return 2;
    case 'q': case 'Q': case 'd': return 8;
    case '{': {      /* {name=ffff}: the members */
        const char *e = strchr(t, '=');
        uint32_t n = 0;
        for (e = e ? e + 1 : t; *e && *e != '}'; e++) n += type_size(e);
        return n;
    }
    default: return 4;
    }
}
static void valc_valueWithBytes(qd_t *q) { const char *t = qd_str(q, ARG(1)); RET(ar(q, value_new(q, t ? t : "?", ARG(0), type_size(t ? t : "?")))); }
static void valc_valueWithPointer(qd_t *q) { RET(value_words(q, "^v", 2, 1)); }
static void valc_valueWithNonretainedObject(qd_t *q) { RET(value_words(q, "@", 2, 1)); }
static void valc_valueWithRange(qd_t *q) { RET(value_words(q, "{_NSRange=II}", 2, 2)); }
static void valc_valueWithPoint(qd_t *q) { RET(value_words(q, "{_NSPoint=ff}", 2, 2)); }
static void valc_valueWithSize(qd_t *q) { RET(value_words(q, "{_NSSize=ff}", 2, 2)); }
static void valc_valueWithRect(qd_t *q) { RET(value_words(q, "{_NSRect={_NSPoint=ff}{_NSSize=ff}}", 2, 4)); }
static void val_word0(qd_t *q) { RET(qd_r32(q, SELF + 12)); }
static void val_stret(qd_t *q)     /* rangeValue, pointValue, sizeValue, rectValue: stret */
{
    uint32_t r = A(0), self = A(1), n = qd_r32(q, self + 8);
    memcpy(qd_ptr(q, r), qd_ptr(q, self + 12), n);
}
static void val_getValue(qd_t *q) { memcpy(qd_ptr(q, ARG(0)), qd_ptr(q, SELF + 12), qd_r32(q, SELF + 8)); }
static void val_objCType(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void val_isEqual(qd_t *q)
{
    uint32_t o = ARG(0);
    RET(o == SELF || (o && cls_of(q, o) == cls_of(q, SELF) && qd_r32(q, o + 8) == qd_r32(q, SELF + 8) &&
                      !memcmp(qd_ptr(q, o + 12), qd_ptr(q, SELF + 12), qd_r32(q, SELF + 8))));
}
static void val_copy(qd_t *q) { RET(retain(q, SELF)); }
static const qd_objc_method_t m_NSValue[] = {
    { "+valueWithBytes:objCType:", valc_valueWithBytes }, { "+value:withObjCType:", valc_valueWithBytes },
    { "+valueWithPointer:", valc_valueWithPointer }, { "+valueWithNonretainedObject:", valc_valueWithNonretainedObject },
    { "+valueWithRange:", valc_valueWithRange }, { "+valueWithPoint:", valc_valueWithPoint },
    { "+valueWithSize:", valc_valueWithSize }, { "+valueWithRect:", valc_valueWithRect },
    { "-pointerValue", val_word0 }, { "-nonretainedObjectValue", val_word0 },
    { "-rangeValue", val_stret }, { "-pointValue", val_stret }, { "-sizeValue", val_stret }, { "-rectValue", val_stret },
    { "-getValue:", val_getValue }, { "-objCType", val_objCType }, { "-isEqual:", val_isEqual },
    { "-isEqualToValue:", val_isEqual }, { "-copyWithZone:", val_copy }, { NULL }
};

/* ---- NSNull ---- */
static void nullc_null(qd_t *q) { RET(qd_r32(q, qd_system_symbol(q, "_kCFNull"))); }
static void null_description(qd_t *q) { RET(qd_ns_string(q, "<null>")); }
static const qd_objc_method_t m_NSNull[] = {
    { "+null", nullc_null }, { "+alloc", nullc_null }, { "-description", null_description }, { NULL }
};

/* ---- NSData, NSMutableData ---- */
static int data_ours(qd_t *q, uint32_t cls)
{
    return cls == c_(q, "NSData") || cls == c_(q, "NSMutableData") || cls == c_(q, "NSCFData");
}
static uint32_t dlen(qd_t *q, uint32_t d) { return is_cf(q, d, QD_TID_DATA) ? qd_cf_data_len(q, d) : d ? qd_objc_send0(q, d, "length") : 0; }
static uint32_t dptr(qd_t *q, uint32_t d) { return is_cf(q, d, QD_TID_DATA) ? qd_cf_data_ptr(q, d) : d ? qd_objc_send0(q, d, "bytes") : 0; }
static void data_set(qd_t *q, uint32_t o, const void *b, uint32_t n)
{
    uint32_t p = qd_malloc(q, n ? n : 4);
    if (n && b) memcpy(qd_ptr(q, p), b, n); else if (n) memset(qd_ptr(q, p), 0, n);
    qd_cf_data_set(q, o, p, n);
}
static void datac_alloc(qd_t *q) { RET(data_ours(q, SELF) ? qd_cf_data(q, "", 0) : qd_objc_alloc(q, SELF, 0)); }
static void datac_data(qd_t *q) { RET(ar(q, qd_cf_data(q, "", 0))); }
static void datac_withBytes(qd_t *q) { RET(ar(q, qd_cf_data(q, qd_ptr(q, ARG(0)), ARG(1)))); }
static void datac_withData(qd_t *q) { RET(ar(q, qd_cf_data(q, qd_ptr(q, dptr(q, ARG(0))), dlen(q, ARG(0))))); }
static void datac_withContentsOfFile(qd_t *q)
{
    char hb[4096];
    size_t n;
    const char *path = qd_ns_cstr(q, ARG(0));
    if (!path && ARG(0)) path = qd_cf_url_path(q, ARG(0));       /* dataWithContentsOfURL: (file URLs) */
    char *d = path ? read_file(qd_host_path(q, path, hb, sizeof hb), &n) : NULL;
    if (!d) { RET(0); return; }
    RET(ar(q, qd_cf_data(q, d, (uint32_t)n)));
    free(d);
}
static void datai_initWithBytes(qd_t *q) { data_set(q, SELF, qd_ptr(q, ARG(0)), ARG(1)); RET(SELF); }
static void datai_initWithData(qd_t *q) { data_set(q, SELF, qd_ptr(q, dptr(q, ARG(0))), dlen(q, ARG(0))); RET(SELF); }
static void datai_initWithContentsOfFile(qd_t *q)
{
    char hb[4096];
    size_t n;
    const char *path = qd_ns_cstr(q, ARG(0));
    if (!path && ARG(0)) path = qd_cf_url_path(q, ARG(0));
    char *d = path ? read_file(qd_host_path(q, path, hb, sizeof hb), &n) : NULL;
    if (!d) { RET(0); return; }
    data_set(q, SELF, d, (uint32_t)n);
    free(d);
    RET(SELF);
}
static void datai_init(qd_t *q) { RET(SELF); }
static void datai_initWithLength(qd_t *q) { data_set(q, SELF, NULL, ARG(0)); RET(SELF); }
static void data_length(qd_t *q) { RET(qd_cf_data_len(q, SELF)); }
static void data_bytes(qd_t *q) { RET(qd_cf_data_ptr(q, SELF)); }
static void data_getBytes(qd_t *q)
{
    /* getBytes:, getBytes:length:, getBytes:range: */
    const char *sel = qd_str(q, A(1));
    uint32_t n = qd_cf_data_len(q, SELF), off = 0, len = n;
    if (!strcmp(sel, "getBytes:length:")) len = ARG(1) < n ? ARG(1) : n;
    if (!strcmp(sel, "getBytes:range:")) { off = ARG(1); len = ARG(2); if (off > n) off = n; if (len > n - off) len = n - off; }
    memcpy(qd_ptr(q, ARG(0)), qd_ptr(q, qd_cf_data_ptr(q, SELF) + off), len);
}
static void data_subdata(qd_t *q)
{
    uint32_t n = qd_cf_data_len(q, SELF), off = ARG(0) < n ? ARG(0) : n, len = ARG(1) < n - off ? ARG(1) : n - off;
    RET(ar(q, qd_cf_data(q, qd_ptr(q, qd_cf_data_ptr(q, SELF) + off), len)));
}
static void data_isEqual(qd_t *q)
{
    uint32_t o = ARG(0), n = qd_cf_data_len(q, SELF);
    RET(o == SELF || (is_cf(q, o, QD_TID_DATA) && qd_cf_data_len(q, o) == n &&
                      !memcmp(qd_ptr(q, qd_cf_data_ptr(q, o)), qd_ptr(q, qd_cf_data_ptr(q, SELF)), n)));
}
static void data_copy(qd_t *q) { RET(qd_cf_data(q, qd_ptr(q, qd_cf_data_ptr(q, SELF)), qd_cf_data_len(q, SELF))); }
static void data_writeToFile(qd_t *q)
{
    const char *path = qd_ns_cstr(q, ARG(0));
    if (!path) path = qd_cf_url_path(q, ARG(0));
    RET(path && write_file(q, path, qd_ptr(q, qd_cf_data_ptr(q, SELF)), qd_cf_data_len(q, SELF)));
}
static void data_description(qd_t *q)
{
    uint32_t n = qd_cf_data_len(q, SELF), p = qd_cf_data_ptr(q, SELF);
    char *b = malloc(2 * n + n / 4 + 4);
    size_t k = 0;
    b[k++] = '<';
    for (uint32_t i = 0; i < n; i++) k += (size_t)sprintf(b + k, "%s%02x", i && !(i % 4) ? " " : "", *qd_ptr(q, p + i));
    b[k++] = '>';
    b[k] = 0;
    RET(qd_ns_string(q, b));
    free(b);
}
static void data_hash(qd_t *q) { RET(qd_cf_data_len(q, SELF)); }
static void mdata_setLength(qd_t *q)
{
    uint32_t n = qd_cf_data_len(q, SELF), p = qd_cf_data_ptr(q, SELF), m = ARG(0);
    if (!strcmp(qd_str(q, A(1)), "increaseLengthBy:")) m = n + ARG(0);
    uint32_t np = qd_malloc(q, m ? m : 4);
    memcpy(qd_ptr(q, np), qd_ptr(q, p), n < m ? n : m);
    if (m > n) memset(qd_ptr(q, np + n), 0, m - n);
    qd_cf_data_set(q, SELF, np, m);
}
static void mdata_appendBytes(qd_t *q)
{
    uint32_t src = ARG(0), add = ARG(1);
    if (!strcmp(qd_str(q, A(1)), "appendData:")) { add = dlen(q, ARG(0)); src = dptr(q, ARG(0)); }
    uint32_t n = qd_cf_data_len(q, SELF), p = qd_cf_data_ptr(q, SELF), np = qd_malloc(q, n + add + 4);
    memcpy(qd_ptr(q, np), qd_ptr(q, p), n);
    if (add) memcpy(qd_ptr(q, np + n), qd_ptr(q, src), add);
    qd_cf_data_set(q, SELF, np, n + add);
}
static void mdata_replaceBytes(qd_t *q)
{
    /* replaceBytesInRange:withBytes: */
    uint32_t loc = ARG(0), len = ARG(1), n = qd_cf_data_len(q, SELF);
    if (loc + len > n) { q->p.cpu.gpr[5] = loc + len; uint32_t s = q->p.cpu.gpr[4]; (void)s; }
    if (loc + len > n) {
        uint32_t np = qd_malloc(q, loc + len);
        memcpy(qd_ptr(q, np), qd_ptr(q, qd_cf_data_ptr(q, SELF)), n);
        qd_cf_data_set(q, SELF, np, loc + len);
    }
    memmove(qd_ptr(q, qd_cf_data_ptr(q, SELF) + loc), qd_ptr(q, ARG(2)), len);
}
static void mdata_setData(qd_t *q) { data_set(q, SELF, qd_ptr(q, dptr(q, ARG(0))), dlen(q, ARG(0))); }
static void mdatac_withCapacity(qd_t *q) { RET(ar(q, qd_cf_data(q, "", 0))); }
static void mdatac_withLength(qd_t *q) { uint32_t d = qd_cf_data(q, "", 0); data_set(q, d, NULL, ARG(0)); RET(ar(q, d)); }
static const qd_objc_method_t m_NSData[] = {
    { "+alloc", datac_alloc }, { "+allocWithZone:", datac_alloc }, { "+data", datac_data },
    { "+dataWithBytes:length:", datac_withBytes }, { "+dataWithBytesNoCopy:length:", datac_withBytes },
    { "+dataWithBytesNoCopy:length:freeWhenDone:", datac_withBytes }, { "+dataWithData:", datac_withData },
    { "+dataWithContentsOfFile:", datac_withContentsOfFile }, { "+dataWithContentsOfMappedFile:", datac_withContentsOfFile },
    { "+dataWithContentsOfFile:options:error:", datac_withContentsOfFile }, { "+dataWithContentsOfURL:", datac_withContentsOfFile },
    { "-init", datai_init }, { "-initWithBytes:length:", datai_initWithBytes }, { "-initWithBytesNoCopy:length:", datai_initWithBytes },
    { "-initWithBytesNoCopy:length:freeWhenDone:", datai_initWithBytes }, { "-initWithData:", datai_initWithData },
    { "-initWithContentsOfFile:", datai_initWithContentsOfFile }, { "-initWithContentsOfMappedFile:", datai_initWithContentsOfFile },
    { "-initWithContentsOfFile:options:error:", datai_initWithContentsOfFile }, { "-initWithContentsOfURL:", datai_initWithContentsOfFile },
    { "-length", data_length }, { "-bytes", data_bytes }, { "-getBytes:", data_getBytes }, { "-getBytes:length:", data_getBytes },
    { "-getBytes:range:", data_getBytes }, { "-subdataWithRange:", data_subdata }, { "-isEqual:", data_isEqual },
    { "-isEqualToData:", data_isEqual }, { "-hash", data_hash },
    { "-copy", data_copy }, { "-copyWithZone:", data_copy }, { "-mutableCopy", data_copy }, { "-mutableCopyWithZone:", data_copy },
    { "-writeToFile:atomically:", data_writeToFile }, { "-writeToURL:atomically:", data_writeToFile },
    { "-writeToFile:options:error:", data_writeToFile }, { "-description", data_description },
    { NULL }
};
static const qd_objc_method_t m_NSMutableData[] = {
    { "+dataWithCapacity:", mdatac_withCapacity }, { "+dataWithLength:", mdatac_withLength },
    { "-initWithCapacity:", datai_init }, { "-initWithLength:", datai_initWithLength },
    { "-mutableBytes", data_bytes }, { "-setLength:", mdata_setLength }, { "-increaseLengthBy:", mdata_setLength },
    { "-appendBytes:length:", mdata_appendBytes }, { "-appendData:", mdata_appendBytes },
    { "-replaceBytesInRange:withBytes:", mdata_replaceBytes }, { "-setData:", mdata_setData },
    { NULL }
};

/* ---- files ---- */
static char *read_file(const char *path, size_t *n)
{
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) return NULL;
    struct stat st;
    if (fstat(fileno(f), &st) || !S_ISREG(st.st_mode)) { fclose(f); return NULL; }
    char *b = malloc((size_t)st.st_size + 1);
    *n = fread(b, 1, (size_t)st.st_size, f);
    b[*n] = 0;
    fclose(f);
    return b;
}
static int write_file(qd_t *q, const char *mac, const void *d, size_t n)
{
    char hb[4096], tmp[4200];
    const char *p = qd_host_path(q, mac, hb, sizeof hb);
    snprintf(tmp, sizeof tmp, "%s.qrxtmp", p);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    int ok = fwrite(d, 1, n, f) == n;
    ok = !fclose(f) && ok;
    if (ok && rename(tmp, p)) ok = 0;
    if (!ok) unlink(tmp);
    return ok;
}

/* ---- property lists: XML and binary (bplist00) ---- */
static uint32_t pl_string_n(qd_t *q, const char *s, size_t n) { return qd_cf_string_n(q, s, n); }
/* XML entities */
static char *xml_unescape(const char *s, size_t n, size_t *out)
{
    char *b = malloc(n + 1);
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        if (s[i] == '&') {
            const char *e = memchr(s + i, ';', n - i);
            if (e) {
                size_t l = (size_t)(e - (s + i));
                if (!strncmp(s + i, "&lt;", 4)) b[k++] = '<';
                else if (!strncmp(s + i, "&gt;", 4)) b[k++] = '>';
                else if (!strncmp(s + i, "&amp;", 5)) b[k++] = '&';
                else if (!strncmp(s + i, "&quot;", 6)) b[k++] = '"';
                else if (!strncmp(s + i, "&apos;", 6)) b[k++] = '\'';
                else if (s[i + 1] == '#') {
                    uint32_t c = s[i + 2] == 'x' ? (uint32_t)strtoul(s + i + 3, NULL, 16) : (uint32_t)strtoul(s + i + 2, NULL, 10);
                    if (c < 0x80) b[k++] = (char)c;
                    else if (c < 0x800) { b[k++] = (char)(0xC0 | c >> 6); b[k++] = (char)(0x80 | (c & 63)); }
                    else if (c < 0x10000) { b[k++] = (char)(0xE0 | c >> 12); b[k++] = (char)(0x80 | ((c >> 6) & 63)); b[k++] = (char)(0x80 | (c & 63)); }
                } else { memcpy(b + k, s + i, l + 1); k += l + 1; }
                i += l + 1;
                continue;
            }
        }
        b[k++] = s[i++];
    }
    b[k] = 0;
    *out = k;
    return b;
}
static const char *xml_skip(const char *p, const char *e)
{
    for (;;) {
        while (p < e && isspace((unsigned char)*p)) p++;
        if (p + 4 <= e && !strncmp(p, "<!--", 4)) { const char *c = strstr(p, "-->"); p = c ? c + 3 : e; continue; }
        if (p + 2 <= e && (!strncmp(p, "<?", 2) || !strncmp(p, "<!", 2))) { const char *c = memchr(p, '>', (size_t)(e - p)); p = c ? c + 1 : e; continue; }
        return p;
    }
}
static int b64v(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
static uint32_t xml_value(qd_t *q, const char **pp, const char *e, int depth)
{
    const char *p = xml_skip(*pp, e);
    if (p >= e || *p != '<' || depth > 64) { *pp = e; return 0; }
    const char *te = memchr(p, '>', (size_t)(e - p));
    if (!te) { *pp = e; return 0; }
    char tag[32];
    size_t tl = 0;
    for (const char *t = p + 1; t < te && !isspace((unsigned char)*t) && *t != '/' && tl < 31; t++) tag[tl++] = *t;
    tag[tl] = 0;
    int empty = te[-1] == '/';
    p = te + 1;
    if (!strcmp(tag, "true") || !strcmp(tag, "false")) {
        if (!empty) { const char *c = strstr(p, ">"); p = c ? c + 1 : e; }
        *pp = p;
        return qd_cf_bool(q, tag[0] == 't');
    }
    char close[40];
    snprintf(close, sizeof close, "</%s>", tag);
    if (!strcmp(tag, "dict")) {
        uint32_t d = qd_cf_dict(q);
        if (empty) { *pp = p; return d; }
        for (;;) {
            p = xml_skip(p, e);
            if (p >= e || !strncmp(p, "</dict>", 7)) { p = p < e ? p + 7 : e; break; }
            uint32_t k = xml_value(q, &p, e, depth + 1), v = xml_value(q, &p, e, depth + 1);
            if (!k) break;
            if (v) qd_cf_dict_set(q, d, k, v);
        }
        *pp = p;
        return d;
    }
    if (!strcmp(tag, "array")) {
        uint32_t a = new_array(q);
        if (empty) { *pp = p; return a; }
        for (;;) {
            p = xml_skip(p, e);
            if (p >= e || !strncmp(p, "</array>", 8)) { p = p < e ? p + 8 : e; break; }
            uint32_t v = xml_value(q, &p, e, depth + 1);
            if (!v) break;
            qd_cf_array_append(q, a, v);
        }
        *pp = p;
        return a;
    }
    if (!strcmp(tag, "plist")) {
        uint32_t v = xml_value(q, &p, e, depth + 1);
        *pp = e;
        return v;
    }
    const char *ce = empty ? p : strstr(p, close);
    if (!ce) ce = e;
    size_t n;
    char *text = xml_unescape(p, (size_t)(ce - p), &n);
    *pp = empty ? p : ce + strlen(close);
    uint32_t r = 0;
    if (!strcmp(tag, "string") || !strcmp(tag, "key")) r = pl_string_n(q, text, n);
    else if (!strcmp(tag, "integer")) r = num(q, (double)strtoll(text, NULL, 10));
    else if (!strcmp(tag, "real")) r = num(q, strtod(text, NULL));
    else if (!strcmp(tag, "date")) {
        struct tm tm;
        memset(&tm, 0, sizeof tm);
        if (sscanf(text, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) >= 3) { tm.tm_year -= 1900; tm.tm_mon--; }
        uint32_t dc = c_(q, "NSDate"), o = qd_objc_alloc(q, dc, 8);
        double t = (double)timegm(&tm) - 978307200.0;
        uint64_t b;
        memcpy(&b, &t, 8);
        qd_w32(q, o + 4, (uint32_t)(b >> 32));
        qd_w32(q, o + 8, (uint32_t)b);
        r = o;
    } else if (!strcmp(tag, "data")) {
        uint8_t *b = malloc(n + 1);
        uint32_t k = 0, acc = 0;
        int bits = 0;
        for (size_t i = 0; i < n; i++) {
            int v = b64v((unsigned char)text[i]);
            if (v < 0) continue;
            acc = acc << 6 | (uint32_t)v;
            bits += 6;
            if (bits >= 8) { bits -= 8; b[k++] = (uint8_t)(acc >> bits); }
        }
        r = qd_cf_data(q, b, k);
        free(b);
    }
    free(text);
    return r;
}
/* binary: trailer = offset size, ref size, object count, top object, offset table offset */
typedef struct { const uint8_t *b; size_t n; int osz, rsz; uint64_t count, table; uint32_t *done; } bpl_t;
static uint64_t be_n(const uint8_t *p, int n) { uint64_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | p[i]; return v; }
static uint32_t bpl_obj(qd_t *q, bpl_t *p, uint64_t ref, int depth);
static uint64_t bpl_len(bpl_t *p, const uint8_t **o, uint32_t low)
{
    if (low != 15) return low;
    uint8_t m = **o;
    int n = 1 << (m & 15);
    uint64_t v = be_n(*o + 1, n);
    *o += 1 + n;
    return v;
}
static uint32_t bpl_obj(qd_t *q, bpl_t *p, uint64_t ref, int depth)
{
    if (ref >= p->count || depth > 128) return 0;
    if (p->done[ref]) return p->done[ref];
    uint64_t off = be_n(p->b + p->table + ref * p->osz, p->osz);
    if (off >= p->n) return 0;
    const uint8_t *o = p->b + off;
    uint8_t m = *o++;
    uint32_t hi = m >> 4, low = m & 15, r = 0;
    switch (hi) {
    case 0: r = low == 8 ? qd_cf_bool(q, 0) : low == 9 ? qd_cf_bool(q, 1) : qd_r32(q, qd_system_symbol(q, "_kCFNull")); break;
    case 1: { int n = 1 << low; uint64_t v = be_n(o, n); r = num(q, n == 8 ? (double)(int64_t)v : (double)v); break; }
    case 2: {
        int n = 1 << low;
        double d;
        if (n == 4) { uint32_t w = (uint32_t)be_n(o, 4); float f; memcpy(&f, &w, 4); d = f; }
        else { uint64_t w = be_n(o, 8); memcpy(&d, &w, 8); }
        r = num(q, d);
        break;
    }
    case 3: {
        uint64_t w = be_n(o, 8);
        double d;
        memcpy(&d, &w, 8);
        uint32_t dc = c_(q, "NSDate");
        r = qd_objc_alloc(q, dc, 8);
        qd_w32(q, r + 4, (uint32_t)(w >> 32));
        qd_w32(q, r + 8, (uint32_t)w);
        break;
    }
    case 4: { uint64_t n = bpl_len(p, &o, low); r = qd_cf_data(q, o, (uint32_t)n); break; }
    case 5: { uint64_t n = bpl_len(p, &o, low); r = qd_cf_string_n(q, (const char *)o, (size_t)n); break; }
    case 6: {
        uint64_t n = bpl_len(p, &o, low);
        uint16_t *u = malloc(2 * n + 2);
        for (uint64_t i = 0; i < n; i++) u[i] = (uint16_t)(o[2 * i] << 8 | o[2 * i + 1]);
        r = str16_obj(q, u, (uint32_t)n);
        free(u);
        break;
    }
    case 8: {         /* UID: NSKeyedArchiver's references, a dictionary {CF$UID: n} */
        r = qd_cf_dict(q);
        qd_cf_dict_set(q, r, qd_cf_string(q, "CF$UID"), num(q, (double)be_n(o, low + 1)));
        break;
    }
    case 10: case 12: {
        uint64_t n = bpl_len(p, &o, low);
        r = new_array(q);
        p->done[ref] = r;
        for (uint64_t i = 0; i < n; i++) {
            uint32_t v = bpl_obj(q, p, be_n(o + i * p->rsz, p->rsz), depth + 1);
            if (v) qd_cf_array_append(q, r, v);
        }
        if (hi == 12) {        /* a set */
            uint32_t s = set_new(q, c_(q, "NSSet"));
            set_fill(q, s, r);
            r = s;
        }
        break;
    }
    case 13: {
        uint64_t n = bpl_len(p, &o, low);
        r = qd_cf_dict(q);
        p->done[ref] = r;
        for (uint64_t i = 0; i < n; i++) {
            uint32_t k = bpl_obj(q, p, be_n(o + i * p->rsz, p->rsz), depth + 1);
            uint32_t v = bpl_obj(q, p, be_n(o + (n + i) * p->rsz, p->rsz), depth + 1);
            if (k && v) qd_cf_dict_set(q, r, k, v);
        }
        break;
    }
    }
    p->done[ref] = r;
    return r;
}
uint32_t qd_plist_parse(qd_t *q, const uint8_t *b, size_t n)
{
    if (n >= 40 && !memcmp(b, "bplist00", 8)) {
        const uint8_t *t = b + n - 32;
        bpl_t p = { b, n, t[6], t[7], be_n(t + 8, 8), be_n(t + 24, 8), NULL };
        uint64_t top = be_n(t + 16, 8);
        if (!p.osz || !p.rsz || p.count > n || p.table >= n) return 0;
        p.done = calloc((size_t)p.count + 1, 4);
        uint32_t r = bpl_obj(q, &p, top, 0);
        free(p.done);
        return r;
    }
    const char *s = (const char *)b, *e = s + n;
    if (n >= 2 && ((b[0] == 0xFE && b[1] == 0xFF) || (b[0] == 0xFF && b[1] == 0xFE))) {   /* UTF-16 text */
        uint32_t t = str_from_bytes(q, b, (uint32_t)n, 10);
        const char *u = S(q, t);
        return qd_plist_parse(q, (const uint8_t *)u, strlen(u));
    }
    const char *p = xml_skip(s, e);
    if (p < e && *p == '<') return xml_value(q, &p, e, 0);
    /* old-style ASCII property lists ("strings" files): "key" = "value"; */
    uint32_t d = qd_cf_dict(q);
    while (p < e) {
        p = xml_skip(p, e);
        if (p + 1 < e && p[0] == '/' && p[1] == '*') { const char *c = strstr(p, "*/"); p = c ? c + 2 : e; continue; }
        if (p + 1 < e && p[0] == '/' && p[1] == '/') { const char *c = memchr(p, '\n', (size_t)(e - p)); p = c ? c + 1 : e; continue; }
        if (p >= e || *p != '"') { if (p < e) p++; continue; }
        char *kv[2] = { NULL, NULL };
        for (int k = 0; k < 2; k++) {
            while (p < e && *p != '"') p++;
            if (p >= e) break;
            p++;
            size_t cap = 64, l = 0;
            char *t = malloc(cap);
            while (p < e && *p != '"') {
                char c = *p++;
                if (c == '\\' && p < e) {
                    c = *p++;
                    if (c == 'n') c = '\n'; else if (c == 't') c = '\t'; else if (c == 'r') c = '\r';
                    else if (c == 'U' && p + 4 <= e) {
                        char h[5] = { p[0], p[1], p[2], p[3], 0 };
                        uint32_t u = (uint32_t)strtoul(h, NULL, 16);
                        p += 4;
                        while (l + 4 > cap) t = realloc(t, cap *= 2);
                        if (u < 0x80) t[l++] = (char)u;
                        else if (u < 0x800) { t[l++] = (char)(0xC0 | u >> 6); t[l++] = (char)(0x80 | (u & 63)); }
                        else { t[l++] = (char)(0xE0 | u >> 12); t[l++] = (char)(0x80 | ((u >> 6) & 63)); t[l++] = (char)(0x80 | (u & 63)); }
                        continue;
                    }
                }
                if (l + 2 > cap) t = realloc(t, cap *= 2);
                t[l++] = c;
            }
            t[l] = 0;
            kv[k] = t;
            if (p < e) p++;
            if (!k) { while (p < e && *p != '=' && *p != ';') p++; if (p < e && *p == ';') break; }
        }
        if (kv[0]) qd_cf_dict_set(q, d, qd_cf_string(q, kv[0]), qd_cf_string(q, kv[1] ? kv[1] : kv[0]));
        free(kv[0]);
        free(kv[1]);
        while (p < e && *p != ';') p++;
        if (p < e) p++;
    }
    return d;
}
/* writer */
typedef struct { char *b; size_t n, cap; } sbuf_t;
static void sb_put(sbuf_t *s, const char *t, size_t n)
{
    while (s->n + n + 1 > s->cap) s->b = realloc(s->b, s->cap = s->cap ? s->cap * 2 : 1024);
    memcpy(s->b + s->n, t, n);
    s->n += n;
    s->b[s->n] = 0;
}
static void sb_str(sbuf_t *s, const char *t) { sb_put(s, t, strlen(t)); }
static void sb_esc(sbuf_t *s, const char *t)
{
    for (; *t; t++)
        if (*t == '<') sb_str(s, "&lt;"); else if (*t == '>') sb_str(s, "&gt;"); else if (*t == '&') sb_str(s, "&amp;");
        else sb_put(s, t, 1);
}
static void sb_indent(sbuf_t *s, int d) { for (int i = 0; i < d; i++) sb_put(s, "\t", 1); }
static void xml_write(qd_t *q, sbuf_t *s, uint32_t o, int d)
{
    char b[64];
    sb_indent(s, d);
    int t = o ? qd_cf_type(q, o) : 0;
    if (t == QD_TID_STRING) { sb_str(s, "<string>"); sb_esc(s, S(q, o)); sb_str(s, "</string>\n"); }
    else if (t == QD_TID_BOOLEAN) sb_str(s, qd_cf_bool_value(q, o) ? "<true/>\n" : "<false/>\n");
    else if (t == QD_TID_NUMBER) {
        double v = numv(q, o);
        if (v == floor(v) && fabs(v) < 1e18) snprintf(b, sizeof b, "<integer>%lld</integer>\n", (long long)v);
        else snprintf(b, sizeof b, "<real>%.17g</real>\n", v);
        sb_str(s, b);
    } else if (t == QD_TID_DATA) {
        static const char *tab = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        uint32_t n = qd_cf_data_len(q, o), p = qd_cf_data_ptr(q, o);
        sb_str(s, "<data>");
        for (uint32_t i = 0; i < n; i += 3) {
            uint32_t v = (uint32_t)*qd_ptr(q, p + i) << 16 | (i + 1 < n ? (uint32_t)*qd_ptr(q, p + i + 1) << 8 : 0) | (i + 2 < n ? *qd_ptr(q, p + i + 2) : 0);
            char c[4] = { tab[v >> 18], tab[(v >> 12) & 63], i + 1 < n ? tab[(v >> 6) & 63] : '=', i + 2 < n ? tab[v & 63] : '=' };
            sb_put(s, c, 4);
        }
        sb_str(s, "</data>\n");
    } else if (t == QD_TID_ARRAY) {
        sb_str(s, "<array>\n");
        for (uint32_t i = 0, n = qd_cf_array_count(q, o); i < n; i++) xml_write(q, s, qd_cf_array_get(q, o, i), d + 1);
        sb_indent(s, d);
        sb_str(s, "</array>\n");
    } else if (t == QD_TID_DICT) {
        sb_str(s, "<dict>\n");
        for (uint32_t i = 0, n = qd_cf_dict_count(q, o); i < n; i++) {
            sb_indent(s, d + 1);
            sb_str(s, "<key>");
            sb_esc(s, S(q, qd_cf_dict_key(q, o, i)));
            sb_str(s, "</key>\n");
            xml_write(q, s, qd_cf_dict_value(q, o, i), d + 1);
        }
        sb_indent(s, d);
        sb_str(s, "</dict>\n");
    } else if (o && qd_objc_is_kind(q, o, c_(q, "NSDate"))) {
        uint64_t w = (uint64_t)qd_r32(q, o + 4) << 32 | qd_r32(q, o + 8);
        double v;
        memcpy(&v, &w, 8);
        time_t tt = (time_t)(v + 978307200.0);
        struct tm tm;
        gmtime_r(&tt, &tm);
        strftime(b, sizeof b, "<date>%Y-%m-%dT%H:%M:%SZ</date>\n", &tm);
        sb_str(s, b);
    } else {
        sb_str(s, "<string>");
        sb_esc(s, o ? qd_objc_class_name(q, o) : "(null)");
        sb_str(s, "</string>\n");
    }
}
char *qd_plist_xml(qd_t *q, uint32_t o)
{
    sbuf_t s = { NULL, 0, 0 };
    sb_str(&s, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
               "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n");
    xml_write(q, &s, o, 0);
    sb_str(&s, "</plist>\n");
    return s.b;
}

/* ---- set-up ---- */
static const qd_objc_ncls_t classes[] = {
    { "NSString", "NSObject", 4, m_NSString },
    { "NSMutableString", "NSString", 4, m_NSMutableString },
    { "NSCharacterSet", "NSObject", 16, m_NSCharacterSet },
    { "NSMutableCharacterSet", "NSCharacterSet", 16, m_NSMutableCharacterSet },
    { "NSArray", "NSObject", 4, m_NSArray },
    { "NSMutableArray", "NSArray", 4, m_NSMutableArray },
    { "NSEnumerator", "NSObject", 4, m_NSEnumerator },
    { "NSDictionary", "NSObject", 4, m_NSDictionary },
    { "NSMutableDictionary", "NSDictionary", 4, m_NSMutableDictionary },
    { "NSMapTable", "NSObject", 4, m_NSMapTable },
    { "NSSet", "NSObject", 12, m_NSSet },
    { "NSMutableSet", "NSSet", 12, m_NSMutableSet },
    { "NSCountedSet", "NSMutableSet", 12, m_NSCountedSet },
    { "NSValue", "NSObject", 4, m_NSValue },
    { "NSConcreteValue", "NSValue", 12, NULL },
    { "NSNumber", "NSValue", 4, m_NSNumber },
    { "NSNull", "NSObject", 4, m_NSNull },
    { "NSData", "NSObject", 4, m_NSData },
    { "NSMutableData", "NSData", 4, m_NSMutableData },
    { NULL }
};
extern const qd_objc_ncls_t qd_foundation_classes2[];
extern const qd_objc_ncls_t qd_appkit_classes[], qd_coder_classes[], qd_nsurl_classes[];

static const qd_objc_ncls_t *find_ncls(const char *name)
{
    static const qd_objc_ncls_t *const tabs[] = { classes, qd_foundation_classes2, qd_coder_classes, qd_appkit_classes, qd_nsurl_classes };
    for (size_t t = 0; t < sizeof tabs / sizeof *tabs; t++)
        for (const qd_objc_ncls_t *c = tabs[t]; c->name; c++)
            if (!strcmp(c->name, name)) return c;
    return NULL;
}
/* Foundation and AppKit classes are defined on first use (with their superclasses) */
uint32_t qd_objc_native_class(qd_t *q, const char *name)
{
    uint32_t c = qd_objc_class(q, name);
    if (c) return c;
    const qd_objc_ncls_t *n = find_ncls(name);
    if (!n) return 0;
    if (n->super && !qd_objc_class(q, n->super)) qd_objc_native_class(q, n->super);
    return qd_objc_define(q, n->name, n->super, n->isize, n->m);
}

void qd_objc_foundation_init(qd_t *q)
{
    qd_nsservices_init(q);
    qd_appkit_init(q);
    /* the CoreFoundation classes answer -retain/-release themselves */
    for (const char **n = (const char *[]){ "NSCFString", "NSCFArray", "NSCFDictionary", "NSCFData", "NSCFNumber",
                                            "NSCFBoolean", "NSCFURL", "NSCFNull", NULL }; *n; n++) {
        const char *super;
        uint32_t tid = 0;
        for (uint32_t t = 0; t < CF_TIDS; t++) { const char *cn = cf_class_name(t, &super); if (cn && !strcmp(cn, *n)) { tid = t; break; } }
        cf_class_name(tid, &super);
        qd_objc_native_class(q, super);
        uint32_t c = qd_objc_define(q, *n, super, 16, m_NSCFType);
        (void)c;
    }
}

const qd_export_t qd_foundation[] = {
    { NULL }
};
