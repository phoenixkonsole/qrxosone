/* qd_coretext.c - QRXDarwin: a small CoreText on the FreeType text of qd_text.c.
 *
 * CTFont (name, size, bold), CTParagraphStyle (accepted), CTLine from an attributed string or a UniChar provider
 * (one font and colour per line: those of its first run), drawn at the context's text position, measured and
 * truncated; CTFramesetter/CTFrame lay an attributed string out in the bounding box of a path, wrapped at words.
 * NSFont and NSColor are accepted where CTFont and CGColor are expected (toll-free bridged on the Mac).
 * The objects are guest words (the handle) with the data on the host. Lines and paragraph styles are freed
 * by their last CFRelease (iTunes makes tens of thousands); fonts, framesetters and frames are kept. */
#include "qd.h"
#include "qd_objc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

int qd_cg_color_rgba(qd_t *q, uint32_t h, float rgba[4]);
int qd_cg_path_bounds(qd_t *q, uint32_t h, double r[4]);
int qd_ns_font_info(qd_t *q, uint32_t f, const char **family, double *size, int *bold);
int qd_ns_color_rgba(qd_t *q, uint32_t c, float rgba[4]);
uint32_t qd_cf_attributes(qd_t *q, uint32_t s);

enum { K_FONT = 1, K_PARA, K_LINE, K_SETTER, K_FRAME };
typedef struct {
    int kind, rc;
    /* font */
    char family[64], psname[96]; double size; int bold, italic;
    /* line */
    char *text; uint32_t font; float rgba[4]; int has_color;
    /* framesetter: the attributed string; frame: its lines (a CFArray) and their origins */
    uint32_t str, lines; int nlines; double *ox, *oy, rx, ry;
} ct_t;

/* handle -> object */
#define HBITS 14
static struct { uint32_t h; ct_t *o; } htab[1 << HBITS];
static ct_t *ct_get(uint32_t h, int kind)
{
    if (!h) return NULL;
    for (uint32_t i = (h >> 3) & ((1 << HBITS) - 1), n = 0; n < (1u << HBITS); i = (i + 1) & ((1 << HBITS) - 1), n++) {
        if (!htab[i].h) return NULL;
        if (htab[i].h == h) return htab[i].o && (!kind || htab[i].o->kind == kind) ? htab[i].o : NULL;
    }
    return NULL;
}
#define TOMB 1u                               /* a freed slot (handles are 8-byte aligned) */
static uint32_t ct_new(qd_t *q, int kind, ct_t **out)
{
    uint32_t h = qd_malloc(q, 16);
    qd_w32(q, h, 0x43544F42u);                /* 'CTOB' */
    ct_t *o = calloc(1, sizeof *o);
    o->kind = kind;
    o->rc = 1;
    for (uint32_t i = (h >> 3) & ((1 << HBITS) - 1), n = 0; n < (1u << HBITS); i = (i + 1) & ((1 << HBITS) - 1), n++)
        if (!htab[i].h || htab[i].h == TOMB || htab[i].h == h) { htab[i].h = h; htab[i].o = o; break; }
    *out = o;
    return h;
}
/* CFRetain/CFRelease of our objects (qd_cf.c); -1: not a CoreText object */
int qd_ct_refcount(qd_t *q, uint32_t h, int delta)
{
    if (!h || (h & 7) || h >= QD_SPACE - 16 || qd_r32(q, h) != 0x43544F42u) return -1;
    for (uint32_t i = (h >> 3) & ((1 << HBITS) - 1), n = 0; n < (1u << HBITS); i = (i + 1) & ((1 << HBITS) - 1), n++) {
        if (!htab[i].h) return -1;
        if (htab[i].h != h || !htab[i].o) continue;
        ct_t *o = htab[i].o;
        o->rc += delta;
        if (o->rc > 0 || (o->kind != K_LINE && o->kind != K_PARA)) { if (o->rc < 1) o->rc = 1; return o->rc; }
        free(o->text); free(o->ox); free(o->oy); free(o);
        htab[i].h = TOMB; htab[i].o = NULL;
        qd_w32(q, h, 0);
        qd_free(q, h);
        return 0;
    }
    return -1;
}

/* ---- fonts ---- */
static void font_from_name(ct_t *f, const char *name, double size)
{
    snprintf(f->psname, sizeof f->psname, "%s", name && *name ? name : "Helvetica");
    const char *n = f->psname;
    while (*n == '.') n++;                     /* ".LucidaGrandeUI" */
    f->bold = strstr(n, "Bold") || strstr(n, "Black") || strstr(n, "Heavy");
    f->italic = strstr(n, "Italic") || strstr(n, "Oblique");
    static const struct { const char *p, *fam; } map[] = {
        { "LucidaGrande", "Lucida Grande" }, { "Lucida Grande", "Lucida Grande" }, { "HelveticaNeue", "Helvetica Neue" },
        { "Helvetica", "Helvetica" }, { "Times", "Times" }, { "Courier", "Courier" }, { "Geneva", "Geneva" },
        { "Monaco", "Monaco" }, { "Menlo", "Menlo" }, { "Arial", "Arial" }, { "Verdana", "Verdana" }, { "Georgia", "Georgia" },
    };
    snprintf(f->family, sizeof f->family, "%s", n);
    char *dash = strchr(f->family, '-');
    if (dash) *dash = 0;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (!strncmp(n, map[i].p, strlen(map[i].p))) { snprintf(f->family, sizeof f->family, "%s", map[i].fam); break; }
    f->size = size > 0 && size < 1000 ? size : 12;
}
/* family, size, bold of a CTFont or NSFont (0: Helvetica 12) */
static void font_info(qd_t *q, uint32_t h, const char **fam, double *size, int *bold)
{
    ct_t *f = ct_get(h, K_FONT);
    if (f) { *fam = f->family; *size = f->size; *bold = f->bold; return; }
    if (qd_ns_font_info(q, h, fam, size, bold)) return;
    *fam = "Helvetica"; *size = 12; *bold = 0;
}
static uint32_t font_new(qd_t *q, const char *name, double size)
{
    ct_t *f;
    uint32_t h = ct_new(q, K_FONT, &f);
    font_from_name(f, name, size);
    return h;
}
/* CTFontCreateWithName(CFString name, CGFloat size (f1), const CGAffineTransform *) */
static void f_CTFontCreateWithName(qd_t *q) { RET(font_new(q, qd_cf_cstr(q, A(0)), qd_farg(q, 0))); }
/* CTFontCreateWithQuickdrawInstance(ConstStr255Param name, FMFontFamily, Style, CGFloat size) */
static void f_CTFontCreateWithQuickdrawInstance(qd_t *q)
{
    char name[256] = "Lucida Grande";
    if (A(0)) { uint8_t n = *qd_ptr(q, A(0)); memcpy(name, qd_ptr(q, A(0) + 1), n); name[n] = 0; }
    uint32_t h = font_new(q, name, qd_farg(q, 0));
    ct_t *f = ct_get(h, K_FONT);
    if (A(2) & 1) f->bold = 1;
    if (A(2) & 2) f->italic = 1;
    RET(h);
}
static uint32_t font_copy(qd_t *q, uint32_t from, double size)
{
    const char *fam; double sz; int bold;
    font_info(q, from, &fam, &sz, &bold);
    ct_t *f;
    uint32_t h = ct_new(q, K_FONT, &f);
    ct_t *src = ct_get(from, K_FONT);
    if (src) *f = *src;
    else { font_from_name(f, fam, sz); f->bold = bold; }
    f->kind = K_FONT;
    if (size > 0 && size < 1000) f->size = size;
    return h;
}
/* CTFontCreateCopyWithAttributes(font, CGFloat size, const CGAffineTransform *, CTFontDescriptorRef) */
static void f_CTFontCreateCopyWithAttributes(qd_t *q) { RET(font_copy(q, A(0), qd_farg(q, 0))); }
/* CTFontCreateCopyWithSymbolicTraits(font, CGFloat size, matrix *, traitValue, traitMask): bold (2), italic (1) */
static void f_CTFontCreateCopyWithSymbolicTraits(qd_t *q)
{
    uint32_t h = font_copy(q, A(0), qd_farg(q, 0));
    ct_t *f = ct_get(h, K_FONT);
    uint32_t v = A(2), m = A(3);
    if (m & 2) f->bold = (v & 2) != 0;
    if (m & 1) f->italic = (v & 1) != 0;
    RET(h);
}
static void f_CTFontCopyPostScriptName(qd_t *q)
{
    ct_t *f = ct_get(A(0), K_FONT);
    RET(qd_cf_string(q, f ? f->psname : "Helvetica"));
}
static void f_CTFontCopyFamilyName(qd_t *q)
{
    const char *fam; double sz; int b;
    font_info(q, A(0), &fam, &sz, &b);
    RET(qd_cf_string(q, fam));
}
static void metrics(qd_t *q, uint32_t font, double *asc, double *desc)
{
    const char *fam; double sz; int b;
    font_info(q, font, &fam, &sz, &b);
    *asc = sz * 0.8; *desc = sz * 0.2;
    qd_text_draw(q, 0, 0, 0, "", fam, sz, b, NULL, asc, desc);
    if (*asc <= 0) *asc = sz * 0.8;
    if (*desc < 0) *desc = -*desc;
}
static void f_CTFontGetAscent(qd_t *q) { double a, d; metrics(q, A(0), &a, &d); qd_fret(q, a); }
static void f_CTFontGetDescent(qd_t *q) { double a, d; metrics(q, A(0), &a, &d); qd_fret(q, d); }
static void f_CTFontGetLeading(qd_t *q) { qd_fret(q, 0); }
static void f_CTFontGetSize(qd_t *q) { const char *fam; double sz; int b; font_info(q, A(0), &fam, &sz, &b); qd_fret(q, sz); }
static void put_f(qd_t *q, uint32_t a, double v) { float f = (float)v; uint32_t w; memcpy(&w, &f, 4); qd_w32(q, a, w); }
/* CTFontGetBoundingBox(font): a CGRect, returned through r3 */
static void f_CTFontGetBoundingBox(qd_t *q)
{
    double a, d, sz;
    const char *fam; int b;
    font_info(q, A(1), &fam, &sz, &b);
    metrics(q, A(1), &a, &d);
    if (A(0)) { put_f(q, A(0), -sz * 0.1); put_f(q, A(0) + 4, -d); put_f(q, A(0) + 8, sz * 1.2); put_f(q, A(0) + 12, a + d); }
}

/* ---- paragraph styles: accepted, not applied ---- */
static void f_CTParagraphStyleCreate(qd_t *q) { ct_t *p; RET(ct_new(q, K_PARA, &p)); }

/* ---- lines ---- */
static void utf16_append(char **o, size_t *n, size_t *cap, const uint8_t *u16, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        uint32_t c = (uint32_t)u16[2 * i] << 8 | u16[2 * i + 1];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < count) {
            uint32_t lo = (uint32_t)u16[2 * i + 2] << 8 | u16[2 * i + 3];
            if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); i++; }
        }
        if (*n + 5 >= *cap) { *cap = *cap ? *cap * 2 : 64; *o = realloc(*o, *cap); }
        char *p = *o + *n;
        if (c < 0x80) { p[0] = (char)c; *n += 1; }
        else if (c < 0x800) { p[0] = (char)(0xC0 | c >> 6); p[1] = (char)(0x80 | (c & 63)); *n += 2; }
        else if (c < 0x10000) { p[0] = (char)(0xE0 | c >> 12); p[1] = (char)(0x80 | (c >> 6 & 63)); p[2] = (char)(0x80 | (c & 63)); *n += 3; }
        else { p[0] = (char)(0xF0 | c >> 18); p[1] = (char)(0x80 | (c >> 12 & 63)); p[2] = (char)(0x80 | (c >> 6 & 63)); p[3] = (char)(0x80 | (c & 63)); *n += 4; }
    }
}
/* font and colour from an attribute dictionary */
static void apply_attrs(qd_t *q, ct_t *l, uint32_t attrs)
{
    if (!attrs) return;
    uint32_t f = qd_cf_dict_get(q, attrs, "NSFont");
    if (f) l->font = f;
    uint32_t c = qd_cf_dict_get(q, attrs, "CTForegroundColor");
    if (!c) c = qd_cf_dict_get(q, attrs, "NSColor");
    if (c && (qd_cg_color_rgba(q, c, l->rgba) || qd_ns_color_rgba(q, c, l->rgba))) l->has_color = 1;
}
static uint32_t line_new(qd_t *q, const char *text, uint32_t attrs, ct_t **out)
{
    ct_t *l;
    uint32_t h = ct_new(q, K_LINE, &l);
    l->text = strdup(text ? text : "");
    for (char *p = l->text; *p; p++) if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    apply_attrs(q, l, attrs);
    if (out) *out = l;
    return h;
}
/* the string and attributes of an attributed string: an NSAttributedString or a CFAttributedString */
static const char *attr_string(qd_t *q, uint32_t as, uint32_t *attrs)
{
    *attrs = qd_cf_attributes(q, as);
    if (as && qd_objc_is_object(q, as) && qd_objc_responds(q, as, "string") && !qd_objc_responds(q, as, "characterAtIndex:")) {
        uint32_t s = qd_objc_send0(q, as, "string");
        if (!*attrs && qd_objc_responds(q, as, "attributesAtIndex:effectiveRange:")) {
            uint32_t len = qd_objc_send0(q, s, "length");
            if (len) { uint32_t a2[2] = { 0, 0 }; *attrs = qd_objc_send(q, as, "attributesAtIndex:effectiveRange:", 2, a2); }
        }
        return qd_cf_cstr(q, s);
    }
    return qd_cf_cstr(q, as);
}
static void f_CTLineCreateWithAttributedString(qd_t *q)
{
    uint32_t attrs;
    const char *s = attr_string(q, A(0), &attrs);
    RET(line_new(q, s, attrs, NULL));
}
/* CTLineCreateWithUniCharProvider(provider, dispose, refCon): provider(index, CFIndex *count, CFDictionaryRef *attrs,
   refCon) gives runs of characters until it gives none; dispose(chars, refCon) after each run */
static void f_CTLineCreateWithUniCharProvider(qd_t *q)
{
    uint32_t prov = A(0), disp = A(1), ref = A(2);
    uint32_t tmp = qd_malloc(q, 8);
    char *o = NULL; size_t n = 0, cap = 0;
    uint32_t attrs0 = 0;
    uint32_t idx = 0;
    for (int runs = 0; prov && runs < 4096; runs++) {
        qd_w32(q, tmp, 0); qd_w32(q, tmp + 4, 0);
        uint32_t args[4] = { idx, tmp, tmp + 4, ref };
        uint32_t chars = qd_call(q, prov, 4, args), count = qd_r32(q, tmp);
        if (!chars || !count || count > (1u << 20)) break;
        if (!attrs0) attrs0 = qd_r32(q, tmp + 4);
        utf16_append(&o, &n, &cap, qd_ptr(q, chars), count);
        if (disp) { uint32_t a2[2] = { chars, ref }; qd_call(q, disp, 2, a2); }
        idx += count;
    }
    qd_free(q, tmp);
    if (!o) { o = malloc(1); }
    o[n] = 0;
    RET(line_new(q, o, attrs0, NULL));
    free(o);
}
static double line_width(qd_t *q, ct_t *l)
{
    const char *fam; double sz; int b;
    font_info(q, l->font, &fam, &sz, &b);
    return qd_text_draw(q, 0, 0, 0, l->text, fam, sz, b, NULL, NULL, NULL);
}
/* CTLineGetTypographicBounds(line, CGFloat *ascent, *descent, *leading) -> double width */
static void f_CTLineGetTypographicBounds(qd_t *q)
{
    ct_t *l = ct_get(A(0), K_LINE);
    if (!l) { qd_fret(q, 0); return; }
    double a, d;
    metrics(q, l->font, &a, &d);
    if (A(1)) put_f(q, A(1), a);
    if (A(2)) put_f(q, A(2), d);
    if (A(3)) put_f(q, A(3), 0);
    qd_fret(q, line_width(q, l));
}
/* CTLineGetPenOffsetForFlush(line, CGFloat flushFactor, double flushWidth) */
static void f_CTLineGetPenOffsetForFlush(qd_t *q)
{
    ct_t *l = ct_get(A(0), K_LINE);
    double f = qd_farg(q, 0), w = qd_farg(q, 1), lw = l ? line_width(q, l) : 0;
    qd_fret(q, w > lw ? (w - lw) * (f < 0 ? 0 : f > 1 ? 1 : f) : 0);
}
static void f_CTLineGetGlyphCount(qd_t *q) { ct_t *l = ct_get(A(0), K_LINE); RET(l ? strlen(l->text) : 0); }
static void f_CTLineGetStringRange(qd_t *q) { ct_t *l = ct_get(A(0), K_LINE); RET(0); q->p.cpu.gpr[4] = l ? (uint32_t)strlen(l->text) : 0; }
/* CTLineDraw(line, context): at the text position */
static void draw_line(qd_t *q, ct_t *l, uint32_t ctx, double x, double y)
{
    const char *fam; double sz; int b;
    font_info(q, l->font, &fam, &sz, &b);
    float black[4] = { 0, 0, 0, 1 };
    qd_text_draw(q, ctx, x, y, l->text, fam, sz, b, l->has_color ? l->rgba : black, NULL, NULL);
}
static void f_CTLineDraw(qd_t *q)
{
    ct_t *l = ct_get(A(0), K_LINE);
    uint32_t ctx = A(1), font;
    double size, tm[6], tx, ty, sp;
    if (!l || !ctx || !qd_cg_text_state(q, ctx, &font, &size, tm, &tx, &ty, &sp)) return;
    draw_line(q, l, ctx, tx + tm[4], ty + tm[5]);
}
/* CTLineCreateTruncatedLine(line, double width, CTLineTruncationType (0 start, 1 end, 2 middle), CTLineRef token) */
static void f_CTLineCreateTruncatedLine(qd_t *q)
{
    ct_t *l = ct_get(A(0), K_LINE);
    double w = qd_farg(q, 0);
    if (!l) { RET(0); return; }
    ct_t *n;
    uint32_t h = line_new(q, l->text, 0, &n);
    n->font = l->font; n->has_color = l->has_color; memcpy(n->rgba, l->rgba, sizeof n->rgba);
    if (w <= 0 || line_width(q, n) <= w) { RET(h); return; }
    /* drop UTF-8 characters at the end, the start or the middle and add an ellipsis until it fits */
    int type = (int)A(3);                  /* the double width takes A(1) and A(2) */
    char *t = l->text;
    size_t len = strlen(t), keep = len;
    char *buf = malloc(len + 8);
    while (keep > 0) {
        keep--;
        while (keep > 0 && (t[keep] & 0xC0) == 0x80) keep--;
        if (type == 0) { size_t s = len - keep; while (s < len && (t[s] & 0xC0) == 0x80) s++; snprintf(buf, len + 8, "\xE2\x80\xA6%s", t + s); }
        else if (type == 2) {
            size_t a = keep / 2, b = len - (keep - a);
            while (a > 0 && (t[a] & 0xC0) == 0x80) a--;
            while (b < len && (t[b] & 0xC0) == 0x80) b++;
            memcpy(buf, t, a); memcpy(buf + a, "\xE2\x80\xA6", 3); strcpy(buf + a + 3, t + b);
        } else { memcpy(buf, t, keep); strcpy(buf + keep, "\xE2\x80\xA6"); }
        free(n->text);
        n->text = strdup(buf);
        if (line_width(q, n) <= w) break;
    }
    free(buf);
    RET(h);
}
static void f_CTLineCreateTruncatedLineWithTokenCallback(qd_t *q) { f_CTLineCreateTruncatedLine(q); }
static void f_CTLineGetImageBounds(qd_t *q)
{
    ct_t *l = ct_get(A(1), K_LINE);
    double a = 0, d = 0, w = l ? line_width(q, l) : 0;
    if (l) metrics(q, l->font, &a, &d);
    if (A(0)) { put_f(q, A(0), 0); put_f(q, A(0) + 4, -d); put_f(q, A(0) + 8, w); put_f(q, A(0) + 12, a + d); }
}

/* ---- frames: lines wrapped at words to the width of the path's bounding box, from its top ---- */
static void f_CTFramesetterCreateWithAttributedString(qd_t *q)
{
    ct_t *s;
    uint32_t h = ct_new(q, K_SETTER, &s);
    s->str = A(0);
    if (A(0) && qd_objc_is_object(q, A(0))) qd_objc_retain(q, A(0));
    RET(h);
}
/* CTFramesetterCreateFrame(setter, CFRange (2 words), CGPathRef, CFDictionaryRef) */
static void f_CTFramesetterCreateFrame(qd_t *q)
{
    ct_t *s = ct_get(A(0), K_SETTER), *fr;
    uint32_t h = ct_new(q, K_FRAME, &fr);
    fr->lines = qd_cf_array(q);
    double r[4] = { 0, 0, 1e9, 1e9 };
    qd_cg_path_bounds(q, A(3), r);
    fr->rx = r[0]; fr->ry = r[1];
    if (!s) { RET(h); return; }
    uint32_t attrs;
    const char *str = attr_string(q, s->str, &attrs);
    ct_t proto = { 0 };
    apply_attrs(q, &proto, attrs);
    double a, d;
    metrics(q, proto.font, &a, &d);
    double lh = a + d + 1, y = r[1] + r[3] - a;
    const char *fam; double sz; int b;
    font_info(q, proto.font, &fam, &sz, &b);
    size_t tl = str ? strlen(str) : 0, p = 0;
    char *line = malloc(tl + 1);
    int cap = 0;
    while (str && p <= tl && y >= r[1] - d) {
        size_t e = p;
        while (e < tl && str[e] != '\n') e++;
        size_t ls = p;
        do {
            size_t best = ls, k = ls;
            while (k < e) {
                size_t nx = k;
                while (nx < e && str[nx] == ' ') nx++;
                while (nx < e && str[nx] != ' ') nx++;
                memcpy(line, str + ls, nx - ls); line[nx - ls] = 0;
                if (best > ls && qd_text_draw(q, 0, 0, 0, line, fam, sz, b, NULL, NULL, NULL) > r[2]) break;
                best = k = nx;
            }
            if (best == ls) best = e;
            memcpy(line, str + ls, best - ls); line[best - ls] = 0;
            ct_t *l;
            uint32_t lh_ = line_new(q, line, 0, &l);
            l->font = proto.font; l->has_color = proto.has_color; memcpy(l->rgba, proto.rgba, sizeof l->rgba);
            qd_cf_array_append(q, fr->lines, lh_);
            if (fr->nlines == cap) { cap = cap ? cap * 2 : 16; fr->ox = realloc(fr->ox, cap * sizeof(double)); fr->oy = realloc(fr->oy, cap * sizeof(double)); }
            fr->ox[fr->nlines] = r[0]; fr->oy[fr->nlines] = y; fr->nlines++;
            y -= lh;
            ls = best;
            while (ls < e && str[ls] == ' ') ls++;
        } while (ls < e && y >= r[1] - d);
        p = e + 1;
    }
    free(line);
    RET(h);
}
static void f_CTFrameGetLines(qd_t *q) { ct_t *f = ct_get(A(0), K_FRAME); RET(f ? f->lines : qd_cf_array(q)); }
/* CTFrameGetLineOrigins(frame, CFRange (2 words), CGPoint *): relative to the path's bounding box */
static void f_CTFrameGetLineOrigins(qd_t *q)
{
    ct_t *f = ct_get(A(0), K_FRAME);
    uint32_t start = A(1), n = A(2), out = A(3);
    if (!f || !out || start >= (uint32_t)f->nlines) return;
    if (!n || start + n > (uint32_t)f->nlines) n = (uint32_t)f->nlines - start;
    for (uint32_t i = 0; i < n; i++) {
        put_f(q, out + 8 * i, f->ox[start + i] - f->rx);
        put_f(q, out + 8 * i + 4, f->oy[start + i] - f->ry);
    }
}
static void f_CTFrameDraw(qd_t *q)
{
    ct_t *f = ct_get(A(0), K_FRAME);
    if (!f || !A(1)) return;
    uint32_t n = qd_cf_array_count(q, f->lines);
    for (uint32_t i = 0; i < n && (int)i < f->nlines; i++) {
        ct_t *l = ct_get(qd_cf_array_get(q, f->lines, i), K_LINE);
        if (l) draw_line(q, l, A(1), f->ox[i], f->oy[i]);
    }
}

static void f_GetSysDirection(qd_t *q) { RET(0); }   /* left to right */

/* the attribute names: CFStrings, the same as the AppKit ones where those exist */
static void key_font(qd_t *q, uint32_t a) { qd_w32(q, a, qd_cf_string(q, "NSFont")); }
static void key_color(qd_t *q, uint32_t a) { qd_w32(q, a, qd_cf_string(q, "CTForegroundColor")); }
static void key_para(qd_t *q, uint32_t a) { qd_w32(q, a, qd_cf_string(q, "NSParagraphStyle")); }
static void key_underline(qd_t *q, uint32_t a) { qd_w32(q, a, qd_cf_string(q, "NSUnderline")); }
static void key_kern(qd_t *q, uint32_t a) { qd_w32(q, a, qd_cf_string(q, "NSKern")); }
static void key_ctxcolor(qd_t *q, uint32_t a) { qd_w32(q, a, qd_cf_string(q, "CTForegroundColorFromContext")); }

#define X(n) { "_" #n, f_##n }
const qd_export_t qd_coretext[] = {
    X(CTFontCreateWithName), X(CTFontCreateWithQuickdrawInstance), X(CTFontCreateCopyWithAttributes),
    X(CTFontCreateCopyWithSymbolicTraits), X(CTFontCopyPostScriptName), X(CTFontCopyFamilyName), X(CTFontGetAscent),
    X(CTFontGetDescent), X(CTFontGetLeading), X(CTFontGetSize), X(CTFontGetBoundingBox), X(CTParagraphStyleCreate),
    X(CTLineCreateWithAttributedString), X(CTLineCreateWithUniCharProvider), X(CTLineGetTypographicBounds),
    X(CTLineGetPenOffsetForFlush), X(CTLineGetGlyphCount), X(CTLineGetStringRange), X(CTLineDraw),
    X(CTLineCreateTruncatedLine), X(CTLineCreateTruncatedLineWithTokenCallback), X(CTLineGetImageBounds),
    X(CTFramesetterCreateWithAttributedString), X(CTFramesetterCreateFrame), X(CTFrameGetLines), X(CTFrameGetLineOrigins),
    X(CTFrameDraw), X(GetSysDirection),
    { "_kCTFontAttributeName", NULL, 4, key_font }, { "_kCTForegroundColorAttributeName", NULL, 4, key_color },
    { "_kCTParagraphStyleAttributeName", NULL, 4, key_para }, { "_kCTUnderlineStyleAttributeName", NULL, 4, key_underline },
    { "_kCTKernAttributeName", NULL, 4, key_kern }, { "_kCTForegroundColorFromContextAttributeName", NULL, 4, key_ctxcolor },
    { NULL, NULL, 0, NULL }
};
