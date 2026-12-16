/* QRXDarwin: fonts and Unicode text (ATS, the Font Manager's FM calls and ATSUI) on FreeType.
 *
 * The fonts are the host's TrueType/OpenType files (QRX_DARWIN_FONTS=dir:dir, else the usual font
 * folders), registered by family and style. The classic Mac families (Lucida Grande, Helvetica,
 * Geneva, Times, Courier, Monaco, ...) are aliases of free look-alikes (DejaVu, Liberation), so
 * programs asking for them by name find a font. One number serves as ATSFontRef, FMFont and
 * ATSUFontID (the face's index + 1), another as FMFontFamily and ATSFontFamilyRef.
 *
 * ATSUI: styles hold font, size, face, colour; a layout holds a pointer to the program's UniChar
 * text, style runs and controls (the CGContext to draw into). Layout is a single line left to
 * right with the fonts' advances; a character the run's font lacks comes from a fallback font.
 * Drawing renders glyphs with FreeType (anti-aliased) into the CGContext of the layout or the
 * current QuickDraw port, through qd_cg.c. */
#include "qd.h"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#include <dirent.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#ifdef QD_HAVE_FT
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H
#endif

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))
enum { noErr = 0, paramErr = -50, kATSIterationCompleted = -980, kATSUInvalidFontErr = -8796,
       kATSUInvalidStyleErr = -8791, kATSUInvalidTextLayoutErr = -8790, kATSUNoFontNameErr = -8795 };
static float wf(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
static uint32_t fw(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }

/* ---- the font registry ---- */
typedef struct {
    char path[512]; int index;
    char family[64], style[64];
    int bold, italic;
    int fam;                         /* family number */
#ifdef QD_HAVE_FT
    FT_Face face; double cur_px;
#endif
} font_t;
typedef struct { char name[64]; int faces[4]; int alias_of; } family_t;   /* faces: plain, bold, italic, bold italic */
#define MAXF 512
static font_t fonts[MAXF];
static int nfonts;
static family_t fams[MAXF];
static int nfams;
static int scanned;
#ifdef QD_HAVE_FT
static FT_Library ft;
#endif

static int find_family(const char *name)
{
    for (int i = 0; i < nfams; i++) if (!strcasecmp(fams[i].name, name)) return i;
    return -1;
}
static int add_family(const char *name)
{
    int i = find_family(name);
    if (i >= 0 || nfams == MAXF) return i;
    snprintf(fams[nfams].name, sizeof fams[nfams].name, "%s", name);
    for (int k = 0; k < 4; k++) fams[nfams].faces[k] = -1;
    fams[nfams].alias_of = -1;
    return nfams++;
}
#ifdef QD_HAVE_FT
static void add_file(const char *path)
{
    if (nfonts >= MAXF) return;
    FT_Face f;
    if (FT_New_Face(ft, path, 0, &f)) return;
    if (!f->family_name || !FT_IS_SCALABLE(f)) { FT_Done_Face(f); return; }
    font_t *e = &fonts[nfonts];
    memset(e, 0, sizeof *e);
    snprintf(e->path, sizeof e->path, "%s", path);
    snprintf(e->family, sizeof e->family, "%s", f->family_name);
    snprintf(e->style, sizeof e->style, "%s", f->style_name ? f->style_name : "Regular");
    e->bold = (f->style_flags & FT_STYLE_FLAG_BOLD) != 0;
    e->italic = (f->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
    FT_Done_Face(f);
    /* condensed, light, black ... are faces of their own, not the family's plain/bold slots */
    const char *st = e->style;
    int odd = strcasestr(st, "condensed") || strcasestr(st, "light") || strcasestr(st, "black") ||
              strcasestr(st, "medium") || strcasestr(st, "thin") || strcasestr(st, "semi") || strcasestr(st, "extra") ||
              strcasestr(st, "narrow") || strcasestr(st, "book") || strcasestr(st, "heavy") || strcasestr(st, "display");
    int fi = add_family(e->family);
    if (fi < 0) return;
    e->fam = fi;
    int slot = e->bold * 1 + e->italic * 2;
    if (!odd && fams[fi].faces[slot] < 0) fams[fi].faces[slot] = nfonts;
    else if (fams[fi].faces[0] < 0 && !e->bold && !e->italic) fams[fi].faces[0] = nfonts;
    nfonts++;
}
static void scan_dir(const char *dir, int depth)
{
    if (depth > 5) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) && nfonts < MAXF) {
        if (de->d_name[0] == '.') continue;
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        struct stat st;
        if (stat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) { scan_dir(p, depth + 1); continue; }
        const char *x = strrchr(de->d_name, '.');
        if (x && (!strcasecmp(x, ".ttf") || !strcasecmp(x, ".otf"))) add_file(p);
    }
    closedir(d);
}
#endif
/* the classic Mac families and the free fonts that stand in for them */
static const struct { const char *mac; const char *subs[3]; } aliases[] = {
    { "Lucida Grande", { "DejaVu Sans", "Liberation Sans", "FreeSans" } },
    { "Helvetica", { "Liberation Sans", "DejaVu Sans", "FreeSans" } },
    { "Helvetica Neue", { "Liberation Sans", "DejaVu Sans", "FreeSans" } },
    { "Arial", { "Liberation Sans", "DejaVu Sans", "FreeSans" } },
    { "Geneva", { "DejaVu Sans", "Liberation Sans", "FreeSans" } },
    { "Verdana", { "DejaVu Sans", "Liberation Sans", "FreeSans" } },
    { "Tahoma", { "DejaVu Sans", "Liberation Sans", "FreeSans" } },
    { "Trebuchet MS", { "DejaVu Sans", "Liberation Sans", "FreeSans" } },
    { "Times", { "Liberation Serif", "DejaVu Serif", "FreeSerif" } },
    { "Times New Roman", { "Liberation Serif", "DejaVu Serif", "FreeSerif" } },
    { "Georgia", { "DejaVu Serif", "Liberation Serif", "FreeSerif" } },
    { "New York", { "DejaVu Serif", "Liberation Serif", "FreeSerif" } },
    { "Palatino", { "Liberation Serif", "DejaVu Serif", "FreeSerif" } },
    { "Courier", { "Liberation Mono", "DejaVu Sans Mono", "FreeMono" } },
    { "Courier New", { "Liberation Mono", "DejaVu Sans Mono", "FreeMono" } },
    { "Monaco", { "DejaVu Sans Mono", "Liberation Mono", "FreeMono" } },
    { "Andale Mono", { "DejaVu Sans Mono", "Liberation Mono", "FreeMono" } },
    { "Chicago", { "DejaVu Sans", "Liberation Sans", "FreeSans" } },
    { "Charcoal", { "DejaVu Sans", "Liberation Sans", "FreeSans" } },
    { "Symbol", { "DejaVu Sans", "FreeSerif", "Liberation Serif" } },
};
static int default_face = -1;
static void scan(void)
{
    if (scanned) return;
    scanned = 1;
#ifdef QD_HAVE_FT
    if (FT_Init_FreeType(&ft)) return;
    const char *env = getenv("QRX_DARWIN_FONTS");
    if (env) {
        char b[2048];
        snprintf(b, sizeof b, "%s", env);
        for (char *t = strtok(b, ":"); t; t = strtok(NULL, ":")) scan_dir(t, 0);
    }
    if (!nfonts) {
        scan_dir("/usr/share/fonts/truetype/dejavu", 0);       /* the stand-ins first */
        scan_dir("/usr/share/fonts/truetype/liberation", 0);
        scan_dir("/usr/share/fonts", 0);
        scan_dir("/usr/local/share/fonts", 0);
        const char *home = getenv("HOME");
        if (home) { char p[512]; snprintf(p, sizeof p, "%s/.fonts", home); scan_dir(p, 0); }
    }
    /* families without a plain face use their first face */
    for (int i = 0; i < nfams; i++)
        if (fams[i].faces[0] < 0)
            for (int k = 0; k < nfonts; k++) if (fonts[k].fam == i) { fams[i].faces[0] = k; break; }
    for (size_t a = 0; a < sizeof aliases / sizeof aliases[0]; a++) {
        if (find_family(aliases[a].mac) >= 0) continue;
        for (int s = 0; s < 3; s++) {
            int t = find_family(aliases[a].subs[s]);
            if (t < 0 || fams[t].faces[0] < 0) continue;
            int fi = add_family(aliases[a].mac);
            if (fi < 0) break;
            memcpy(fams[fi].faces, fams[t].faces, sizeof fams[fi].faces);
            fams[fi].alias_of = t;
            break;
        }
    }
    int d = find_family("Lucida Grande");
    if (d < 0) d = 0;
    if (d < nfams) default_face = fams[d].faces[0];
    if (getenv("QRX_DARWIN_TRACE_FONTS"))
        fprintf(stderr, "qrx-darwin: %d font files, %d families\n", nfonts, nfams);
#endif
}
static int valid_font(uint32_t id) { scan(); return id >= 1 && (int)id <= nfonts; }
static font_t *font(uint32_t id) { return valid_font(id) ? &fonts[id - 1] : NULL; }
/* a family's face for QuickDraw style bits (bold 1, italic 2) */
static int family_face(int fam, int style)
{
    if (fam < 0 || fam >= nfams) return default_face;
    int slot = (style & 1) | ((style & 2) ? 2 : 0);
    int f = fams[fam].faces[slot];
    if (f < 0 && slot == 3) f = fams[fam].faces[1];
    if (f < 0) f = fams[fam].faces[slot & 2 ? 2 : 0];
    if (f < 0) f = fams[fam].faces[0];
    return f < 0 ? default_face : f;
}
/* the family a program sees for a font: an alias family when the font came through one */
static int font_family_number(int face) { return face >= 0 && face < nfonts ? fonts[face].fam + 1 : 0; }

#ifdef QD_HAVE_FT
static FT_Face face_at(int fi, double px)
{
    if (fi < 0 || fi >= nfonts) return NULL;
    font_t *e = &fonts[fi];
    if (!e->face && FT_New_Face(ft, e->path, e->index, &e->face)) { e->face = NULL; return NULL; }
    if (px > 0 && e->cur_px != px) {
        FT_Set_Char_Size(e->face, 0, (FT_F26Dot6)(px * 64 + 0.5), 72, 72);
        e->cur_px = px;
    }
    return e->face;
}
#endif

/* host-side text for the compositor (menu bar): draws UTF-8 at a baseline into an ABGR buffer, or only
 * measures it when buf is NULL; the width in pixels */
int qd_text_host_draw(uint32_t *buf, int W, int H, int x, int base, const char *s, double px, uint32_t abgr, int bold)
{
    scan();
#ifdef QD_HAVE_FT
    int fam = find_family("Lucida Grande");
    int fi = bold ? family_face(fam, 1) : family_face(fam, 0);
    FT_Face f = face_at(fi, px);
    if (f) {
        int pen = x;
        const unsigned char *p = (const unsigned char *)s;
        while (*p) {
            uint32_t c = *p++;
            if (c >= 0xC0) {
                int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
                c &= 0x3F >> n;
                while (n-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
            }
            if (FT_Load_Char(f, c, buf ? FT_LOAD_RENDER : FT_LOAD_DEFAULT)) continue;
            FT_GlyphSlot g = f->glyph;
            if (buf) {
                for (int yy = 0; yy < (int)g->bitmap.rows; yy++)
                    for (int xx = 0; xx < (int)g->bitmap.width; xx++) {
                        int X = pen + g->bitmap_left + xx, Y = base - g->bitmap_top + yy;
                        unsigned a = g->bitmap.buffer[yy * g->bitmap.pitch + xx];
                        if (!a || X < 0 || Y < 0 || X >= W || Y >= H) continue;
                        uint32_t d = buf[(size_t)Y * W + X], o = 0xFF000000u;
                        for (int sh = 0; sh < 24; sh += 8)
                            o |= (((abgr >> sh & 255) * a + (d >> sh & 255) * (255 - a)) / 255) << sh;
                        buf[(size_t)Y * W + X] = o;
                    }
            }
            pen += (int)((g->advance.x + 32) >> 6);
        }
        return pen - x;
    }
#endif
    (void)buf; (void)W; (void)H; (void)base; (void)abgr; (void)bold;
    return (int)(strlen(s) * px * 0.55);
}

/* text for AppKit: UTF-8 drawn with a family at a user-space baseline point of a Quartz context in the
 * given colour (rgba all 0: the context's fill colour); returns the advance in points. With ctxh 0 it only
 * measures. asc/desc (optional) get the font's ascent and descent. */
int qd_cg_user_to_device(qd_t *q, uint32_t ctxh, double x, double y, double *dx, double *dy, double m[4]);
int qd_cg_draw_coverage(qd_t *q, uint32_t ctxh, const uint8_t *mask, int mw, int mh, int ox, int oy, const float rgba[4]);
double qd_text_draw(qd_t *q, uint32_t ctxh, double x, double y, const char *s, const char *family, double size, int bold,
                    const float rgba[4], double *asc, double *desc)
{
    scan();
#ifdef QD_HAVE_FT
    int fam = find_family(family && *family ? family : "Lucida Grande");
    if (fam < 0) fam = find_family("Lucida Grande");
    double scale = 1, dx = 0, dy = 0, m[4] = { 1, 0, 0, 1 };
    if (ctxh && qd_cg_user_to_device(q, ctxh, x, y, &dx, &dy, m)) scale = sqrt(fabs(m[0] * m[3] - m[1] * m[2]));
    if (ctxh && getenv("QRX_DARWIN_TRACE_UI"))
        fprintf(stderr, "qrx-darwin: text \"%.40s\" %s %.1f at dev %.0f,%.0f scale %.2f rgba %.2f %.2f %.2f %.2f\n", s, family ? family : "-",
                size, dx, dy, scale, rgba ? rgba[0] : -1, rgba ? rgba[1] : -1, rgba ? rgba[2] : -1, rgba ? rgba[3] : -1);
    if (scale <= 0) scale = 1;
    FT_Face f = face_at(family_face(fam, bold ? 1 : 0), size * scale);
    if (f) {
        if (asc) *asc = f->size->metrics.ascender / 64.0 / scale;
        if (desc) *desc = -f->size->metrics.descender / 64.0 / scale;
        double pen = 0;
        const unsigned char *p = (const unsigned char *)s;
        while (*p) {
            uint32_t c = *p++;
            if (c >= 0xC0) {
                int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
                c &= 0x3F >> n;
                while (n-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
            }
            if (FT_Load_Char(f, c, ctxh ? FT_LOAD_RENDER : FT_LOAD_DEFAULT)) continue;
            FT_GlyphSlot g = f->glyph;
            if (ctxh && g->bitmap.width && g->bitmap.rows) {
                int mw = (int)g->bitmap.width, mh = (int)g->bitmap.rows;
                uint8_t *mask = malloc((size_t)mw * mh);
                for (int yy = 0; yy < mh; yy++) memcpy(mask + (size_t)yy * mw, g->bitmap.buffer + yy * g->bitmap.pitch, (size_t)mw);
                qd_cg_draw_coverage(q, ctxh, mask, mw, mh, (int)lround(dx + pen) + g->bitmap_left, (int)lround(dy) - g->bitmap_top, rgba);
                free(mask);
            }
            pen += g->advance.x / 64.0;
        }
        return pen / scale;
    }
#endif
    (void)q; (void)ctxh; (void)x; (void)y; (void)family; (void)bold; (void)rgba;
    if (asc) *asc = size * 0.8;
    if (desc) *desc = size * 0.2;
    return strlen(s) * size * 0.55;
}

/* ---- ATS and FM ---- */
/* ATSFontIteratorCreate(context, filter *, refCon, options, ATSFontIterator *): iterators are counters */
static uint32_t iter_pos[64];
static int n_iters;
static void f_ATSFontIteratorCreate(qd_t *q)
{
    scan();
    int i = n_iters < 64 ? n_iters++ : 63;
    iter_pos[i] = 0;
    if (A(4)) qd_w32(q, A(4), 0x41540000u + (uint32_t)i);
    RET(noErr);
}
static void f_ATSFontIteratorNext(qd_t *q)
{
    uint32_t it = A(0) & 0xFFFF;
    if (it >= 64 || iter_pos[it] >= (uint32_t)nfonts) { if (A(1)) qd_w32(q, A(1), 0); RET(kATSIterationCompleted); return; }
    if (A(1)) qd_w32(q, A(1), ++iter_pos[it]);
    RET(noErr);
}
static void f_ATSFontIteratorRelease(qd_t *q) { RET(noErr); }
/* the alias families are fonts of their own for programs that look fonts up by family name */
static void f_ATSFontFamilyIteratorCreate(qd_t *q) { f_ATSFontIteratorCreate(q); }
static void f_ATSFontFamilyIteratorNext(qd_t *q)
{
    uint32_t it = A(0) & 0xFFFF;
    if (it >= 64 || iter_pos[it] >= (uint32_t)nfams) { if (A(1)) qd_w32(q, A(1), 0); RET(kATSIterationCompleted); return; }
    if (A(1)) qd_w32(q, A(1), ++iter_pos[it]);
    RET(noErr);
}
/* ATSFontGetName(ATSFontRef, options, CFStringRef *): the full name, "Family Style" */
static void f_ATSFontGetName(qd_t *q)
{
    font_t *e = font(A(0));
    if (!e) { RET(kATSUInvalidFontErr); return; }
    char b[160];
    if (!strcasecmp(e->style, "Regular") || !strcasecmp(e->style, "Book") || !strcasecmp(e->style, "Roman"))
        snprintf(b, sizeof b, "%s", e->family);
    else snprintf(b, sizeof b, "%s %s", e->family, e->style);
    if (A(2)) qd_w32(q, A(2), qd_cf_string(q, b));
    RET(noErr);
}
static void f_ATSFontGetPostScriptName(qd_t *q)
{
    font_t *e = font(A(0));
    if (!e) { RET(kATSUInvalidFontErr); return; }
    char b[160];
    snprintf(b, sizeof b, "%s-%s", e->family, e->style);
    for (char *c = b; *c; c++) if (*c == ' ') memmove(c, c + 1, strlen(c));
    if (A(2)) qd_w32(q, A(2), qd_cf_string(q, b));
    RET(noErr);
}
static void f_ATSFontFamilyGetName(qd_t *q)
{
    scan();
    uint32_t f = A(0);
    if (f < 1 || (int)f > nfams) { RET(kATSUInvalidFontErr); return; }
    if (A(2)) qd_w32(q, A(2), qd_cf_string(q, fams[f - 1].name));
    RET(noErr);
}
static void f_ATSFontFindFromName(qd_t *q)    /* (CFStringRef, options) -> ATSFontRef */
{
    scan();
    const char *n = qd_cf_cstr(q, A(0));
    if (!n) { RET(0); return; }
    int fi = find_family(n);
    if (fi >= 0) { RET(fams[fi].faces[0] + 1); return; }
    for (int i = 0; i < nfonts; i++) {
        char b[160];
        snprintf(b, sizeof b, "%s %s", fonts[i].family, fonts[i].style);
        if (!strcasecmp(b, n)) { RET(i + 1); return; }
    }
    RET(0);
}
static void f_ATSFontFamilyFindFromName(qd_t *q) { scan(); const char *n = qd_cf_cstr(q, A(0)); int fi = n ? find_family(n) : -1; RET(fi + 1); }
static void f_ATSFontFamilyFindFromQuickDrawName(qd_t *q)
{
    scan();
    char b[256] = { 0 };
    int n = A(0) ? *qd_ptr(q, A(0)) : 0;
    memcpy(b, qd_ptr(q, A(0) + 1), n);
    RET(find_family(b) + 1);
}
/* ATSFontGetTable(font, tag, offset, bufferSize, buffer, ByteCount *size) */
static void f_ATSFontGetTable(qd_t *q)
{
#ifdef QD_HAVE_FT
    font_t *e = font(A(0));
    FT_Face f = e ? face_at((int)A(0) - 1, 0) : NULL;
    if (!f) { RET(kATSUInvalidFontErr); return; }
    FT_ULong len = 0;
    if (FT_Load_Sfnt_Table(f, A(1), 0, NULL, &len)) { if (A(5)) qd_w32(q, A(5), 0); RET(-985); return; }   /* kATSInvalidFontTableAccess */
    uint32_t off = A(2), want = A(3);
    if (A(4) && want) {
        uint8_t *tmp = malloc(len);
        FT_Load_Sfnt_Table(f, A(1), 0, tmp, &len);
        uint32_t n = off < len ? (uint32_t)len - off : 0;
        if (n > want) n = want;
        memcpy(qd_ptr(q, A(4)), tmp + off, n);
        free(tmp);
        if (A(5)) qd_w32(q, A(5), n);
    } else if (A(5)) qd_w32(q, A(5), (uint32_t)len);
    RET(noErr);
#else
    RET(-985);
#endif
}
static void f_ATSFontActivateFromMemory(qd_t *q) { if (A(6)) qd_w32(q, A(6), 0); RET(paramErr); }
static void f_ATSFontFindFromContainer(qd_t *q) { if (A(4)) qd_w32(q, A(4), 0); RET(paramErr); }
static void f_ATSFontDeactivate(qd_t *q) { RET(noErr); }
static void f_FMGetATSFontFamilyRefFromFontFamily(qd_t *q) { RET(A(0) & 0xFFFF); }
static void f_FMGetFontFamilyFromATSFontFamilyRef(qd_t *q) { RET(A(0) & 0xFFFF); }
static void f_FMGetFontFromATSFontRef(qd_t *q) { RET(A(0)); }
static void f_FMGetATSFontRefFromFont(qd_t *q) { RET(A(0)); }
/* FMGetFontFamilyInstanceFromFont(FMFont, FMFontFamily *, FMFontStyle *) */
static void f_FMGetFontFamilyInstanceFromFont(qd_t *q)
{
    font_t *e = font(A(0));
    if (!e) { RET(kATSUInvalidFontErr); return; }
    if (A(1)) qd_w16(q, A(1), (uint16_t)(e->fam + 1));
    if (A(2)) qd_w16(q, A(2), (uint16_t)(e->bold | e->italic << 1));
    RET(noErr);
}
/* FMGetFontFromFontFamilyInstance(family, style, FMFont *, FMFontStyle *intrinsic) */
static void f_FMGetFontFromFontFamilyInstance(qd_t *q)
{
    scan();
    int f = family_face((int16_t)A(0) - 1, (int)(A(1) & 0xFF));
    if (f < 0) { RET(kATSUInvalidFontErr); return; }
    if (A(2)) qd_w32(q, A(2), (uint32_t)f + 1);
    if (A(3)) qd_w16(q, A(3), (uint16_t)(fonts[f].bold | fonts[f].italic << 1));
    RET(noErr);
}
static void f_FMGetFontFamilyFromName(qd_t *q)   /* (ConstStr255Param) */
{
    f_ATSFontFamilyFindFromQuickDrawName(q);
}
static void f_FMGetFontFamilyName(qd_t *q)       /* (family, Str255) */
{
    scan();
    uint32_t f = A(0) & 0xFFFF;
    const char *n = f >= 1 && (int)f <= nfams ? fams[f - 1].name : "";
    size_t l = strlen(n);
    if (A(1)) { *qd_ptr(q, A(1)) = (uint8_t)l; memcpy(qd_ptr(q, A(1) + 1), n, l); }
    RET(f >= 1 && (int)f <= nfams ? noErr : kATSUInvalidFontErr);
}
static void f_GetFNum(qd_t *q)                   /* (ConstStr255Param, short *) */
{
    scan();
    char b[256] = { 0 };
    int n = A(0) ? *qd_ptr(q, A(0)) : 0;
    memcpy(b, qd_ptr(q, A(0) + 1), n);
    if (A(1)) qd_w16(q, A(1), (uint16_t)(find_family(b) + 1));
}
static void f_GetFontName(qd_t *q)               /* (short family, Str255) */
{
    scan();
    uint32_t f = A(0) & 0xFFFF;
    const char *n = f >= 1 && (int)f <= nfams ? fams[f - 1].name : "";
    size_t l = strlen(n);
    if (A(1)) { *qd_ptr(q, A(1)) = (uint8_t)l; memcpy(qd_ptr(q, A(1) + 1), n, l); }
}
static void f_FontToScript(qd_t *q) { RET(0); }     /* smRoman */
/* ATSUFONDtoFontID(short family, Style, ATSUFontID *) / ATSUFontIDtoFOND(ATSUFontID, short *, Style *) */
static void f_ATSUFONDtoFontID(qd_t *q)
{
    scan();
    int f = family_face((int16_t)A(0) - 1, (int)(A(1) & 0xFF));
    if (f < 0) { RET(kATSUInvalidFontErr); return; }
    if (A(2)) qd_w32(q, A(2), (uint32_t)f + 1);
    RET(noErr);
}
static void f_ATSUFontIDtoFOND(qd_t *q)
{
    font_t *e = font(A(0));
    if (!e) { RET(kATSUInvalidFontErr); return; }
    if (A(1)) qd_w16(q, A(1), (uint16_t)(e->fam + 1));
    if (A(2)) *qd_ptr(q, A(2)) = (uint8_t)(e->bold | e->italic << 1);
    RET(noErr);
}
/* ATSUFindFontFromName(name, length, nameCode, platform, script, language, ATSUFontID *): the
 * name in MacRoman/ASCII or UTF-16; family names and full names */
static void f_ATSUFindFontFromName(qd_t *q)
{
    scan();
    char b[256];
    uint32_t n = A(1) < 255 ? A(1) : 255, j = 0;
    const uint8_t *p = qd_ptr(q, A(0));
    int utf16 = n >= 2 && p[0] == 0;
    for (uint32_t i = utf16 ? 1 : 0; i < n && j < 255; i += utf16 ? 2 : 1) b[j++] = (char)p[i];
    b[j] = 0;
    int fi = find_family(b), f = fi >= 0 ? fams[fi].faces[0] : -1;
    for (int i = 0; f < 0 && i < nfonts; i++) {
        char full[160];
        snprintf(full, sizeof full, "%s %s", fonts[i].family, fonts[i].style);
        if (!strcasecmp(full, b)) f = i;
    }
    if (A(6)) qd_w32(q, A(6), f >= 0 ? (uint32_t)f + 1 : 0);
    RET(f >= 0 ? noErr : kATSUInvalidFontErr);
}

/* ---- ATSUI ---- */
#define ATSU_MAGIC 0x41545355u   /* "ATSU" */
typedef struct {
    int face;                    /* font index, -1 default */
    double size;                 /* points */
    int bold, italic, underline;
    float r, g, b, a;
} style_t;
typedef struct { uint32_t off, len; uint32_t style; } run_t;
typedef struct {
    uint32_t text; uint32_t off, len, total;
    run_t *runs; int nruns;
    uint32_t cgctx;
    double line_width;
} layout_t;
#define MAXO 4096
static void *aobj[MAXO];
static uint8_t akind[MAXO];
static uint32_t ahandle(qd_t *q, int kind, void *rec)
{
    int i;
    for (i = 1; i < MAXO && aobj[i]; i++) ;
    if (i == MAXO) return 0;
    aobj[i] = rec; akind[i] = (uint8_t)kind;
    uint32_t h = qd_malloc(q, 12);
    qd_w32(q, h, ATSU_MAGIC); qd_w32(q, h + 4, (uint32_t)kind); qd_w32(q, h + 8, (uint32_t)i);
    return h;
}
static void *aget(qd_t *q, uint32_t h, int kind)
{
    if (!h || h >= QD_SPACE - 12 || qd_r32(q, h) != ATSU_MAGIC) return NULL;
    uint32_t i = qd_r32(q, h + 8);
    return i < MAXO && akind[i] == kind ? aobj[i] : NULL;
}
static void adrop(qd_t *q, uint32_t h)
{
    if (!h || h >= QD_SPACE - 12 || qd_r32(q, h) != ATSU_MAGIC) return;
    uint32_t i = qd_r32(q, h + 8);
    if (i < MAXO) { aobj[i] = NULL; akind[i] = 0; }
    qd_w32(q, h, 0);
    qd_free(q, h);
}
static style_t *ST(qd_t *q, uint32_t h) { return aget(q, h, 1); }
static layout_t *LY(qd_t *q, uint32_t h) { return aget(q, h, 2); }

static void style_defaults(style_t *s) { memset(s, 0, sizeof *s); s->face = -1; s->size = 12; s->a = 1; }
static void f_ATSUCreateStyle(qd_t *q)
{
    scan();
    style_t *s = malloc(sizeof *s);
    style_defaults(s);
    uint32_t h = ahandle(q, 1, s);
    if (A(0)) qd_w32(q, A(0), h);
    RET(h ? noErr : paramErr);
}
static void f_ATSUCreateAndCopyStyle(qd_t *q)
{
    style_t *src = ST(q, A(0)), *s = malloc(sizeof *s);
    if (src) *s = *src; else style_defaults(s);
    uint32_t h = ahandle(q, 1, s);
    if (A(1)) qd_w32(q, A(1), h);
    RET(noErr);
}
static void f_ATSUDisposeStyle(qd_t *q) { style_t *s = ST(q, A(0)); if (s) { free(s); adrop(q, A(0)); } RET(noErr); }
static void f_ATSUClearStyle(qd_t *q) { style_t *s = ST(q, A(0)); if (s) style_defaults(s); RET(noErr); }
/* ATSUSetAttributes(style, count, tags[], sizes[], values[]) */
static void f_ATSUSetAttributes(qd_t *q)
{
    style_t *s = ST(q, A(0));
    if (!s) { RET(kATSUInvalidStyleErr); return; }
    for (uint32_t i = 0; i < A(1); i++) {
        uint32_t tag = qd_r32(q, A(2) + 4 * i), size = qd_r32(q, A(3) + 4 * i), v = qd_r32(q, A(4) + 4 * i);
        if (!v) continue;
        switch (tag) {
        case 256: s->bold = *qd_ptr(q, v) != 0; break;               /* kATSUQDBoldfaceTag */
        case 257: s->italic = *qd_ptr(q, v) != 0; break;             /* kATSUQDItalicTag */
        case 258: s->underline = *qd_ptr(q, v) != 0; break;          /* kATSUQDUnderlineTag */
        case 261: {                                                  /* kATSUFontTag */
            uint32_t id = qd_r32(q, v);
            if (!valid_font(id)) { RET(kATSUInvalidFontErr); return; }
            s->face = (int)id - 1;
            break;
        }
        case 262: s->size = (int32_t)qd_r32(q, v) / 65536.0; if (s->size <= 0) s->size = 12; break;   /* kATSUSizeTag */
        case 263:                                                    /* kATSUColorTag: RGBColor */
            s->r = qd_r16(q, v) / 65535.f; s->g = qd_r16(q, v + 2) / 65535.f; s->b = qd_r16(q, v + 4) / 65535.f; s->a = 1;
            break;
        case 288:                                                    /* kATSURGBAlphaColorTag */
            s->r = wf(qd_r32(q, v)); s->g = wf(qd_r32(q, v + 4)); s->b = wf(qd_r32(q, v + 8)); s->a = wf(qd_r32(q, v + 12));
            break;
        }
        (void)size;
    }
    RET(noErr);
}
static void f_ATSUGetAttribute(qd_t *q)   /* (style, tag, expectedSize, value *, actualSize *) */
{
    style_t *s = ST(q, A(0));
    if (!s) { RET(kATSUInvalidStyleErr); return; }
    uint32_t v = A(3), n = 0;
    switch (A(1)) {
    case 261: if (v) qd_w32(q, v, s->face >= 0 ? (uint32_t)s->face + 1 : (uint32_t)default_face + 1); n = 4; break;
    case 262: if (v) qd_w32(q, v, (uint32_t)(int32_t)(s->size * 65536)); n = 4; break;
    case 256: if (v) *qd_ptr(q, v) = (uint8_t)s->bold; n = 1; break;
    case 257: if (v) *qd_ptr(q, v) = (uint8_t)s->italic; n = 1; break;
    default: RET(-8800); return;                                     /* kATSUNotSetErr */
    }
    if (A(4)) qd_w32(q, A(4), n);
    RET(noErr);
}
static void f_ATSUSetFontFeatures(qd_t *q) { RET(noErr); }
static void f_ATSUSetVariations(qd_t *q) { RET(noErr); }
static void f_ATSUGetNativeCurveType(qd_t *q) { if (A(1)) qd_w16(q, A(1), 2); RET(noErr); }   /* kATSQuadCurveType */

static layout_t *new_layout(void) { layout_t *l = calloc(1, sizeof *l); return l; }
static void f_ATSUCreateTextLayout(qd_t *q)
{
    layout_t *l = new_layout();
    uint32_t h = ahandle(q, 2, l);
    if (A(0)) qd_w32(q, A(0), h);
    RET(h ? noErr : paramErr);
}
static void set_run(layout_t *l, uint32_t off, uint32_t len, uint32_t style)
{
    /* runs are kept non-overlapping: the new one replaces what it covers */
    run_t *o = malloc(sizeof(run_t) * (l->nruns * 2 + 2));
    int n = 0;
    for (int i = 0; i < l->nruns; i++) {
        run_t r = l->runs[i];
        uint32_t a = r.off, b = r.off + r.len;
        if (b <= off || a >= off + len) { o[n++] = r; continue; }
        if (a < off) { o[n].off = a; o[n].len = off - a; o[n].style = r.style; n++; }
        if (b > off + len) { o[n].off = off + len; o[n].len = b - (off + len); o[n].style = r.style; n++; }
    }
    o[n].off = off; o[n].len = len; o[n].style = style; n++;
    free(l->runs);
    l->runs = o; l->nruns = n;
}
/* ATSUCreateTextLayoutWithTextPtr(text, offset, length, total, numberOfRuns, runLengths[], styles[], layout *) */
static void f_ATSUCreateTextLayoutWithTextPtr(qd_t *q)
{
    layout_t *l = new_layout();
    l->text = A(0); l->off = A(1); l->len = A(2); l->total = A(3);
    uint32_t pos = l->off;
    for (uint32_t i = 0; i < A(4); i++) {
        uint32_t rl = qd_r32(q, A(5) + 4 * i), st = qd_r32(q, A(6) + 4 * i);
        if (rl == 0xFFFFFFFFu) rl = l->off + l->len - pos;          /* kATSUToTextEnd */
        set_run(l, pos, rl, st);
        pos += rl;
    }
    uint32_t h = ahandle(q, 2, l);
    if (A(7)) qd_w32(q, A(7), h);
    RET(noErr);
}
static void f_ATSUDisposeTextLayout(qd_t *q) { layout_t *l = LY(q, A(0)); if (l) { free(l->runs); free(l); adrop(q, A(0)); } RET(noErr); }
/* ATSUSetTextPointerLocation(layout, text, offset, length, total) */
static void f_ATSUSetTextPointerLocation(qd_t *q)
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    l->text = A(1); l->off = A(2); l->len = A(3); l->total = A(4);
    RET(noErr);
}
static void f_ATSUSetRunStyle(qd_t *q)   /* (layout, style, offset, length) */
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    uint32_t off = A(2), len = A(3);
    if (off == 0xFFFFFFFFu) off = l->off;                           /* kATSUFromTextBeginning */
    if (len == 0xFFFFFFFFu) len = l->off + l->len > off ? l->off + l->len - off : 0;
    set_run(l, off, len, A(1));
    RET(noErr);
}
static void f_ATSUSetLayoutControls(qd_t *q)   /* (layout, count, tags[], sizes[], values[]) */
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    for (uint32_t i = 0; i < A(1); i++) {
        uint32_t tag = qd_r32(q, A(2) + 4 * i), v = qd_r32(q, A(4) + 4 * i);
        if (!v) continue;
        if (tag == 32767) l->cgctx = qd_r32(q, v);                  /* kATSUCGContextTag */
        else if (tag == 1) l->line_width = (int32_t)qd_r32(q, v) / 65536.0;
    }
    RET(noErr);
}
static void f_ATSUSetTransientFontMatching(qd_t *q) { RET(noErr); }
static void f_ATSUSetTabArray(qd_t *q) { RET(noErr); }
static void f_ATSUSetSoftLineBreak(qd_t *q) { RET(noErr); }

/* ---- layout: glyphs of a range ---- */
typedef struct { uint32_t ch; int face; uint32_t glyph; double x, adv; style_t *st; uint32_t sth; uint32_t ci; } gl_t;
static style_t default_style = { -1, 12, 0, 0, 0, 0, 0, 0, 1 };
static uint32_t style_at(layout_t *l, uint32_t i)
{
    for (int k = 0; k < l->nruns; k++)
        if (i >= l->runs[k].off && i < l->runs[k].off + l->runs[k].len) return l->runs[k].style;
    return l->nruns ? l->runs[l->nruns - 1].style : 0;
}
static int glyph_face(style_t *s)
{
    int f = s->face >= 0 ? s->face : default_face;
    if ((s->bold || s->italic) && f >= 0 && f < nfonts) {
        int want = (s->bold ? 1 : 0) | (s->italic ? 2 : 0);
        int g = family_face(fonts[f].fam, want | (fonts[f].bold ? 1 : 0) | (fonts[f].italic ? 2 : 0));
        if (g >= 0) f = g;
    }
    return f;
}
/* scale: device pixels per point (CTM) */
static int layout_glyphs(qd_t *q, layout_t *l, uint32_t start, uint32_t len, double scale, gl_t **out, double *asc, double *desc)
{
    if (start == 0xFFFFFFFFu) start = l->off;
    if (len == 0xFFFFFFFFu) len = l->off + l->len > start ? l->off + l->len - start : 0;
    gl_t *g = calloc(len ? len : 1, sizeof *g);
    int n = 0;
    double x = 0, a = 0, d = 0;
    for (uint32_t i = 0; i < len; i++) {
        uint32_t ci = start + i;
        uint32_t ch = l->text ? qd_r16(q, l->text + 2 * ci) : ' ';
        if (ch >= 0xD800 && ch < 0xDC00 && i + 1 < len) {            /* surrogate pair */
            uint32_t lo = qd_r16(q, l->text + 2 * (ci + 1));
            if (lo >= 0xDC00 && lo < 0xE000) { ch = 0x10000 + ((ch - 0xD800) << 10) + (lo - 0xDC00); i++; }
        }
        uint32_t sth = style_at(l, ci);
        style_t *s = ST(q, sth);
        if (!s) s = &default_style;
        g[n].ch = ch; g[n].st = s; g[n].sth = sth; g[n].ci = ci;
        g[n].face = glyph_face(s);
        double px = s->size * scale;
#ifdef QD_HAVE_FT
        FT_Face f = face_at(g[n].face, px);
        FT_UInt gi = f ? FT_Get_Char_Index(f, ch) : 0;
        if (!gi && ch >= 0x20) {
            /* fallback: the default font, then any font with the character */
            for (int k = -1; k < nfonts && !gi; k++) {
                int fi = k < 0 ? default_face : k;
                if (fi == g[n].face || fi < 0) continue;
                FT_Face ff = face_at(fi, px);
                if (ff && (gi = FT_Get_Char_Index(ff, ch))) { g[n].face = fi; f = ff; }
                if (k > 40) break;                                   /* do not open every font */
            }
        }
        g[n].glyph = gi;
        if (f) {
            if (ch == '\t') g[n].adv = px * 2;
            else if (ch < 0x20 || ch == 0x200B || ch == 0xFEFF) g[n].adv = 0;
            else if (!FT_Load_Glyph(f, gi, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP)) g[n].adv = f->glyph->advance.x / 64.0;
            double fa = f->size->metrics.ascender / 64.0, fd = -f->size->metrics.descender / 64.0;
            if (fa > a) a = fa;
            if (fd > d) d = fd;
        }
#else
        g[n].adv = ch < 0x20 ? 0 : px * 0.55;
        if (px * 0.8 > a) a = px * 0.8;
        if (px * 0.2 > d) d = px * 0.2;
#endif
        g[n].x = x;
        x += g[n].adv;
        n++;
    }
    if (!n) {   /* an empty line still has the style's height */
        style_t *s = ST(q, style_at(l, start));
        double px = (s ? s->size : 12) * scale;
        a = px * 0.8; d = px * 0.2;
#ifdef QD_HAVE_FT
        FT_Face f = face_at(s ? glyph_face(s) : default_face, px);
        if (f) { a = f->size->metrics.ascender / 64.0; d = -f->size->metrics.descender / 64.0; }
#endif
    }
    *out = g;
    if (asc) *asc = a;
    if (desc) *desc = d;
    return n;
}
static double total_width(const gl_t *g, int n) { return n ? g[n - 1].x + g[n - 1].adv : 0; }
static uint32_t fixed(double v) { return (uint32_t)(int32_t)lround(v * 65536.0); }

/* ATSUGetUnjustifiedBounds(layout, start, length, Fixed *before, *after, *ascent, *descent) */
static void f_ATSUGetUnjustifiedBounds(qd_t *q)
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    gl_t *g; double a, d;
    int n = layout_glyphs(q, l, A(1), A(2), 1, &g, &a, &d);
    if (A(3)) qd_w32(q, A(3), 0);
    if (A(4)) qd_w32(q, A(4), fixed(total_width(g, n)));
    if (A(5)) qd_w32(q, A(5), fixed(a));
    if (A(6)) qd_w32(q, A(6), fixed(d));
    free(g);
    RET(noErr);
}
/* ATSUMeasureTextImage(layout, start, length, Fixed x, Fixed y, Rect *): the ink box, QuickDraw coordinates */
static void f_ATSUMeasureTextImage(qd_t *q)
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    gl_t *g; double a, d;
    int n = layout_glyphs(q, l, A(1), A(2), 1, &g, &a, &d);
    double x = (int32_t)A(3) / 65536.0, y = (int32_t)A(4) / 65536.0;
    if (A(5)) {
        qd_w16(q, A(5), (uint16_t)(int16_t)floor(y - a));
        qd_w16(q, A(5) + 2, (uint16_t)(int16_t)floor(x));
        qd_w16(q, A(5) + 4, (uint16_t)(int16_t)ceil(y + d));
        qd_w16(q, A(5) + 6, (uint16_t)(int16_t)ceil(x + total_width(g, n)));
    }
    free(g);
    RET(noErr);
}
/* ATSUGetGlyphInfo(layout, start, length, ByteCount *ioSize, ATSUGlyphInfoArray *):
 * { layout, numGlyphs, { glyphID u16, reserved u16, layoutFlags u32, charIndex u32, style, deltaY f32,
 *   idealX f32, screenX s16, caretX s16 }[] } */
static void f_ATSUGetGlyphInfo(qd_t *q)
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    gl_t *g;
    int n = layout_glyphs(q, l, A(1), A(2), 1, &g, NULL, NULL);
    uint32_t need = 8 + 28 * (uint32_t)n, avail = A(3) ? qd_r32(q, A(3)) : 0;
    uint32_t out = A(4);
    if (out && avail >= 8) {
        qd_w32(q, out, A(0));
        int fit = (int)((avail - 8) / 28);
        if (fit > n) fit = n;
        qd_w32(q, out + 4, (uint32_t)fit);
        for (int i = 0; i < fit; i++) {
            uint32_t e = out + 8 + 28 * (uint32_t)i;
            qd_w16(q, e, (uint16_t)g[i].glyph); qd_w16(q, e + 2, 0);
            qd_w32(q, e + 4, 0);
            qd_w32(q, e + 8, g[i].ci);
            qd_w32(q, e + 12, g[i].sth);
            qd_w32(q, e + 16, fw(0));
            qd_w32(q, e + 20, fw((float)g[i].x));
            qd_w16(q, e + 24, (uint16_t)(int16_t)lround(g[i].x));
            qd_w16(q, e + 26, (uint16_t)(int16_t)lround(g[i].x));
        }
    }
    if (A(3)) qd_w32(q, A(3), out ? (avail < need ? avail : need) : need);
    free(g);
    RET(noErr);
}
/* ATSUGlyphGetIdealMetrics(style, count, GlyphID[], ByteOffset stride, ATSGlyphIdealMetrics[]):
 * { advance CGPoint, sideBearing CGPoint, otherSideBearing CGPoint } */
static void f_ATSUGlyphGetIdealMetrics(qd_t *q)
{
    style_t *s = ST(q, A(0));
    if (!s) s = &default_style;
    uint32_t stride = A(3) ? A(3) : 2;
    for (uint32_t i = 0; i < A(1); i++) {
        uint32_t gid = qd_r16(q, A(2) + i * stride), o = A(4) + 24 * i;
        double adv = 0, lsb = 0, rsb = 0;
#ifdef QD_HAVE_FT
        FT_Face f = face_at(glyph_face(s), s->size);
        if (f && !FT_Load_Glyph(f, gid, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP)) {
            adv = f->glyph->advance.x / 64.0;
            lsb = f->glyph->metrics.horiBearingX / 64.0;
            rsb = adv - lsb - f->glyph->metrics.width / 64.0;
        }
#endif
        qd_w32(q, o, fw((float)adv)); qd_w32(q, o + 4, 0);
        qd_w32(q, o + 8, fw((float)lsb)); qd_w32(q, o + 12, 0);
        qd_w32(q, o + 16, fw((float)rsb)); qd_w32(q, o + 20, 0);
    }
    RET(noErr);
}
#ifdef QD_HAVE_FT
/* glyph outlines through the program's callbacks; points are Float32Point, y down */
typedef struct { qd_t *q; uint32_t move, line, curve, close, data, pt; int cubic, open; double lx, ly; uint32_t status; } out_t;
static uint32_t put_pt(out_t *o, int i, double x, double y)
{
    uint32_t a = o->pt + 8 * (uint32_t)i;
    qd_w32(o->q, a, fw((float)x)); qd_w32(o->q, a + 4, fw((float)-y));
    return a;
}
static void close_open(out_t *o)
{
    if (o->open && o->close) { uint32_t a[1] = { o->data }; o->status = qd_call(o->q, o->close, 1, a); }
    o->open = 0;
}
static int o_move(const FT_Vector *to, void *u)
{
    out_t *o = u;
    close_open(o);
    o->lx = to->x / 64.0; o->ly = to->y / 64.0;
    if (o->cubic) { uint32_t a[2] = { put_pt(o, 0, o->lx, o->ly), o->data }; o->status = qd_call(o->q, o->move, 2, a); }
    else { uint32_t a[1] = { o->data }; o->status = qd_call(o->q, o->move, 1, a); }   /* NewPath */
    o->open = 1;
    return (int)o->status;
}
static int o_line(const FT_Vector *to, void *u)
{
    out_t *o = u;
    double x = to->x / 64.0, y = to->y / 64.0;
    if (o->cubic) { uint32_t a[2] = { put_pt(o, 0, x, y), o->data }; o->status = qd_call(o->q, o->line, 2, a); }
    else { uint32_t a[3] = { put_pt(o, 0, o->lx, o->ly), put_pt(o, 1, x, y), o->data }; o->status = qd_call(o->q, o->line, 3, a); }
    o->lx = x; o->ly = y;
    return (int)o->status;
}
static int o_conic(const FT_Vector *c, const FT_Vector *to, void *u)
{
    out_t *o = u;
    double cx = c->x / 64.0, cy = c->y / 64.0, x = to->x / 64.0, y = to->y / 64.0;
    if (o->cubic) {
        double c1x = o->lx + 2.0 / 3 * (cx - o->lx), c1y = o->ly + 2.0 / 3 * (cy - o->ly);
        double c2x = x + 2.0 / 3 * (cx - x), c2y = y + 2.0 / 3 * (cy - y);
        uint32_t a[4] = { put_pt(o, 0, c1x, c1y), put_pt(o, 1, c2x, c2y), put_pt(o, 2, x, y), o->data };
        o->status = qd_call(o->q, o->curve, 4, a);
    } else {
        uint32_t a[4] = { put_pt(o, 0, o->lx, o->ly), put_pt(o, 1, cx, cy), put_pt(o, 2, x, y), o->data };
        o->status = qd_call(o->q, o->curve, 4, a);
    }
    o->lx = x; o->ly = y;
    return (int)o->status;
}
static int o_cubic(const FT_Vector *c1, const FT_Vector *c2, const FT_Vector *to, void *u)
{
    out_t *o = u;
    if (o->cubic) {
        uint32_t a[4] = { put_pt(o, 0, c1->x / 64.0, c1->y / 64.0), put_pt(o, 1, c2->x / 64.0, c2->y / 64.0),
                          put_pt(o, 2, to->x / 64.0, to->y / 64.0), o->data };
        o->status = qd_call(o->q, o->curve, 4, a);
        o->lx = to->x / 64.0; o->ly = to->y / 64.0;
        return (int)o->status;
    }
    /* quadratic callbacks: approximate with two conics through the midpoint */
    FT_Vector m = { (c1->x + c2->x) / 2, (c1->y + c2->y) / 2 };
    o_conic(c1, &m, u);
    return o_conic(c2, to, u);
}
static void glyph_paths(qd_t *q, int cubic)
{
    style_t *s = ST(q, A(0));
    if (!s) s = &default_style;
    FT_Face f = face_at(glyph_face(s), s->size);
    out_t o = { q, A(2), A(3), A(4), A(5), A(6), qd_malloc(q, 32), cubic, 0, 0, 0, 0 };
    if (f && !FT_Load_Glyph(f, A(1) & 0xFFFF, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) && f->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
        FT_Outline_Funcs fn = { o_move, o_line, o_conic, o_cubic, 0, 0 };
        FT_Outline_Decompose(&f->glyph->outline, &fn, &o);
        close_open(&o);
    }
    qd_free(q, o.pt);
    if (A(7)) qd_w32(q, A(7), o.status);
    RET(noErr);
}
#endif
/* ATSUGlyphGetCubicPaths(style, glyph, moveTo, lineTo, curveTo, closePath, data, OSStatus *) */
static void f_ATSUGlyphGetCubicPaths(qd_t *q)
{
#ifdef QD_HAVE_FT
    glyph_paths(q, 1);
#else
    RET(noErr);
#endif
}
/* ATSUGlyphGetQuadraticPaths(style, glyph, newPath, lineTo, curveTo, closePath, data, OSStatus *) */
static void f_ATSUGlyphGetQuadraticPaths(qd_t *q)
{
#ifdef QD_HAVE_FT
    glyph_paths(q, 0);
#else
    RET(noErr);
#endif
}

/* ATSUDrawText(layout, start, length, Fixed x, Fixed y): into the layout's CGContext (user space,
 * y up) or the current QuickDraw port (local coordinates, y down) */
uint32_t qd_current_port(void);
static void f_ATSUDrawText(qd_t *q)
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    double x = (int32_t)A(3) / 65536.0, y = (int32_t)A(4) / 65536.0;
    uint32_t ctx = l->cgctx, temp = 0;
    if (!ctx || !qd_cg_is_context(q, ctx)) {
        uint32_t port = qd_current_port();
        temp = ctx = port ? qd_cg_context_for_port(q, port) : 0;
        if (!ctx) { RET(noErr); return; }
        double dx, dy;
        qd_cg_user_to_device(q, ctx, 0, 0, &dx, &dy, NULL);   /* dy = port height */
        y = dy - y;                                            /* QuickDraw y down -> user y up */
    }
    double dx, dy, m[4];
    qd_cg_user_to_device(q, ctx, x, y, &dx, &dy, m);
    double scale = sqrt(fabs(m[0] * m[3] - m[1] * m[2]));
    if (scale <= 0) scale = 1;
    gl_t *g;
    int n = layout_glyphs(q, l, A(1), A(2), scale, &g, NULL, NULL);
#ifdef QD_HAVE_FT
    for (int i = 0; i < n; i++) {
        if (g[i].ch < 0x20 || g[i].ch == ' ') continue;
        style_t *s = g[i].st;
        FT_Face f = face_at(g[i].face, s->size * scale);
        if (!f) continue;
        int synth_bold = s->bold && !fonts[g[i].face].bold, synth_italic = s->italic && !fonts[g[i].face].italic;
        if (synth_italic) { FT_Matrix sh = { 0x10000, 0x366A, 0, 0x10000 }; FT_Set_Transform(f, &sh, NULL); }
        if (FT_Load_Glyph(f, g[i].glyph, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT)) { if (synth_italic) FT_Set_Transform(f, NULL, NULL); continue; }
        if (synth_bold && f->glyph->format == FT_GLYPH_FORMAT_OUTLINE) FT_Outline_Embolden(&f->glyph->outline, (FT_Pos)(s->size * scale * 2));
        if (FT_Render_Glyph(f->glyph, FT_RENDER_MODE_NORMAL)) { if (synth_italic) FT_Set_Transform(f, NULL, NULL); continue; }
        if (synth_italic) FT_Set_Transform(f, NULL, NULL);
        FT_Bitmap *b = &f->glyph->bitmap;
        if (b->pixel_mode != FT_PIXEL_MODE_GRAY || !b->width || !b->rows) continue;
        uint8_t *mask = malloc((size_t)b->width * b->rows);
        for (unsigned r = 0; r < b->rows; r++) memcpy(mask + (size_t)r * b->width, b->buffer + (ptrdiff_t)r * b->pitch, b->width);
        int ox = (int)lround(dx + g[i].x) + f->glyph->bitmap_left, oy = (int)lround(dy) - f->glyph->bitmap_top;
        float col[4] = { s->r, s->g, s->b, s->a };
        qd_cg_draw_coverage(q, ctx, mask, (int)b->width, (int)b->rows, ox, oy, col);
        free(mask);
    }
    /* underlines */
    for (int i = 0; i < n; i++) {
        style_t *s = g[i].st;
        if (!s->underline || !g[i].adv) continue;
        int w = (int)ceil(g[i].adv), th = (int)ceil(s->size * scale / 14);
        if (th < 1) th = 1;
        uint8_t *mask = malloc((size_t)w * th);
        memset(mask, 255, (size_t)w * th);
        float col[4] = { s->r, s->g, s->b, s->a };
        qd_cg_draw_coverage(q, ctx, mask, w, th, (int)lround(dx + g[i].x), (int)lround(dy) + (int)ceil(s->size * scale / 8), col);
        free(mask);
    }
#endif
    free(g);
    if (temp) qd_cg_release(q, temp);
    RET(noErr);
}
/* caret and hit testing for single-line layouts */
static void f_ATSUOffsetToPosition(qd_t *q)   /* (layout, offset, isLeading, ATSUCaret *main, *second, Boolean *split) */
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    gl_t *g; double a, d;
    int n = layout_glyphs(q, l, l->off, l->len, 1, &g, &a, &d);
    double x = 0;
    for (int i = 0; i < n; i++) if (g[i].ci < A(1)) x = g[i].x + g[i].adv;
    for (int k = 3; k <= 4; k++)
        if (A(k)) { uint32_t c = A(k); qd_w32(q, c, fixed(x)); qd_w32(q, c + 4, fixed(-a)); qd_w32(q, c + 8, fixed(x)); qd_w32(q, c + 12, fixed(d)); }
    if (A(5)) *qd_ptr(q, A(5)) = 0;
    free(g);
    RET(noErr);
}
static void f_ATSUPositionToOffset(qd_t *q)   /* (layout, Fixed x, Fixed y, UniCharArrayOffset *primary, Boolean *leading, *secondary) */
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    gl_t *g;
    int n = layout_glyphs(q, l, l->off, l->len, 1, &g, NULL, NULL);
    double x = (int32_t)A(1) / 65536.0;
    uint32_t off = l->off + l->len;
    for (int i = 0; i < n; i++) if (x < g[i].x + g[i].adv / 2) { off = g[i].ci; break; }
    if (A(3)) qd_w32(q, A(3), off);
    if (A(4)) *qd_ptr(q, A(4)) = 1;
    if (A(5)) qd_w32(q, A(5), off);
    free(g);
    RET(noErr);
}
static void f_ATSUBreakLine(qd_t *q)   /* (layout, start, Fixed width, Boolean useAsSoftBreak, UniCharArrayOffset *end) */
{
    layout_t *l = LY(q, A(0));
    if (!l) { RET(kATSUInvalidTextLayoutErr); return; }
    gl_t *g;
    uint32_t start = A(1);
    int n = layout_glyphs(q, l, start, l->off + l->len - start, 1, &g, NULL, NULL);
    double w = (int32_t)A(2) / 65536.0;
    uint32_t end = l->off + l->len, sp = 0;
    for (int i = 0; i < n; i++) {
        if (g[i].ch == ' ') sp = g[i].ci + 1;
        if (g[i].ch == '\n' || g[i].ch == '\r') { end = g[i].ci + 1; break; }
        if (g[i].x + g[i].adv > w && i) { end = sp > start ? sp : g[i].ci; break; }
    }
    if (A(4)) qd_w32(q, A(4), end);
    free(g);
    RET(end < l->off + l->len ? noErr : -8813);    /* kATSULineBreakInWord would be another case */
}

#define X(n) { "_" #n, f_##n }
/* ---- CGFont and glyph drawing in a CGContext ----
 * a CGFontRef is a small guest record {'QCGF', face index + 1}; glyph ids are FreeType glyph indices,
 * the same ids ATSUI hands out */
#define CGF_MAGIC 0x51434746u
/* "Family Style", "Family-Style" or "FamilyStyle" (PostScript-like) names */
static int face_named(int i, const char *n)
{
    char a[160], b[160], c[160];
    snprintf(a, sizeof a, "%s %s", fonts[i].family, fonts[i].style);
    snprintf(b, sizeof b, "%s-%s", fonts[i].family, fonts[i].style);
    snprintf(c, sizeof c, "%s%s", fonts[i].family, fonts[i].style);
    return !strcasecmp(a, n) || !strcasecmp(b, n) || !strcasecmp(c, n);
}
static uint32_t cgfont_new(qd_t *q, int face)
{
    static uint32_t cache[MAXF];
    if (face < 0 || face >= nfonts) return 0;
    if (!cache[face]) {
        cache[face] = qd_malloc(q, 8);
        qd_w32(q, cache[face], CGF_MAGIC);
        qd_w32(q, cache[face] + 4, (uint32_t)face + 1);
    }
    return cache[face];
}
static int cgfont_face(qd_t *q, uint32_t f)
{
    if (!f || f >= QD_SPACE - 8 || qd_r32(q, f) != CGF_MAGIC) return default_face;
    return (int)qd_r32(q, f + 4) - 1;
}
static void f_CGFontCreateWithPlatformFont(qd_t *q)   /* (void *platformFontReference: ATSFontRef *) */
{
    scan();
    uint32_t id = A(0) ? qd_r32(q, A(0)) : 0;
    RET(cgfont_new(q, valid_font(id) ? (int)id - 1 : default_face));
}
static void f_CGFontCreateWithFontName(qd_t *q)
{
    scan();
    const char *n = qd_cf_cstr(q, A(0));
    int fi = n ? find_family(n) : -1, face = fi >= 0 ? family_face(fi, 0) : -1;
    if (face < 0 && n)                      /* a PostScript or full name */
        for (int i = 0; i < nfonts && face < 0; i++) if (face_named(i, n)) face = i;
    RET(cgfont_new(q, face >= 0 ? face : default_face));
}
static void f_CGFontRetain(qd_t *q) { RET(A(0)); }
static void f_CGFontRelease(qd_t *q) { (void)q; }
static void f_CGFontGetUnitsPerEm(qd_t *q)
{
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(0)), 0);
    RET(f && f->units_per_EM ? f->units_per_EM : 2048);
#else
    RET(2048);
#endif
}
static void f_CGFontGetNumberOfGlyphs(qd_t *q)
{
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(0)), 0);
    RET(f ? (uint32_t)f->num_glyphs : 0);
#else
    RET(0);
#endif
}
/* CGFontGetGlyphAdvances(font, const CGGlyph *, count, int advances[]) in font units */
static void f_CGFontGetGlyphAdvances(qd_t *q)
{
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(0)), 0);
    for (uint32_t i = 0; i < A(2); i++) {
        int32_t adv = 0;
        if (f && !FT_Load_Glyph(f, qd_r16(q, A(1) + 2 * i), FT_LOAD_NO_SCALE)) adv = (int32_t)f->glyph->advance.x;
        qd_w32(q, A(3) + 4 * i, (uint32_t)adv);
    }
    RET(f != NULL);
#else
    RET(0);
#endif
}
static void f_CGFontGetAscent(qd_t *q)
{
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(0)), 0);
    RET(f ? (uint32_t)(int32_t)f->ascender : 0);
#else
    RET(0);
#endif
}
static void f_CGFontGetDescent(qd_t *q)
{
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(0)), 0);
    RET(f ? (uint32_t)(int32_t)f->descender : 0);
#else
    RET(0);
#endif
}
/* draw glyphs from the text position; advances (user-space CGSize pairs) or the font's own */
static void show_glyphs(qd_t *q, uint32_t ctx, const uint16_t *glyphs, const double *adv, int n)
{
    uint32_t font; double size, tm[6], tx, ty, sp;
    if (!qd_cg_text_state(q, ctx, &font, &size, tm, &tx, &ty, &sp)) return;
    if (getenv("QRX_DARWIN_TRACE_UI")) {
        double dx0, dy0;
        qd_cg_user_to_device(q, ctx, tx, ty, &dx0, &dy0, NULL);
        fprintf(stderr, "qrx-darwin: glyphs %d at dev %.0f,%.0f size %.1f\n", n, dx0, dy0, size);
    }
#ifdef QD_HAVE_FT
    int face = cgfont_face(q, font);
    double dx, dy, m[4];
    qd_cg_user_to_device(q, ctx, 0, 0, &dx, &dy, m);
    double cscale = sqrt(fabs(m[0] * m[3] - m[1] * m[2]));
    if (cscale <= 0) cscale = 1;
    double scale = cscale * sqrt(fabs(tm[0] * tm[3] - tm[1] * tm[2]));
    if (scale <= 0) scale = 1;
    double px = size * scale;
    FT_Face f = face_at(face, px > 0 ? px : 12);
    /* what the text matrix and the CTM leave besides scale: the shear WebCore sets for synthetic
     * italics (and rotation), applied by FreeType; device y up here */
    double M00 = (m[0] * tm[0] + m[2] * tm[1]) / scale, M10 = (m[0] * tm[2] + m[2] * tm[3]) / scale;
    double M01 = (m[1] * tm[0] + m[3] * tm[1]) / scale, M11 = (m[1] * tm[2] + m[3] * tm[3]) / scale;
    int xform = f && (fabs(M10) > 0.01 || fabs(M01) > 0.01 || fabs(M00 - 1) > 0.01 || fabs(M11 - 1) > 0.01) &&
                M00 * M11 - M01 * M10 > 0;      /* not mirrored */
    if (xform) {
        FT_Matrix fm = { (FT_Fixed)lround(M00 * 65536), (FT_Fixed)lround(M10 * 65536), (FT_Fixed)lround(M01 * 65536), (FT_Fixed)lround(M11 * 65536) };
        FT_Set_Transform(f, &fm, NULL);
    }
    for (int i = 0; i < n; i++) {
        /* the pen in user space: the text position is the text matrix's translation */
        double ux = tx, uy = ty;
        double gx, gy;
        qd_cg_user_to_device(q, ctx, ux, uy, &gx, &gy, NULL);
        double step = 0;
        if (f && !FT_Load_Glyph(f, glyphs[i], FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT)) {
            step = f->glyph->advance.x / 64.0 / cscale;      /* user space */
            if (!FT_Render_Glyph(f->glyph, FT_RENDER_MODE_NORMAL)) {
                FT_Bitmap *b = &f->glyph->bitmap;
                if (b->pixel_mode == FT_PIXEL_MODE_GRAY && b->width && b->rows) {
                    uint8_t *mask = malloc((size_t)b->width * b->rows);
                    for (unsigned r = 0; r < b->rows; r++) memcpy(mask + (size_t)r * b->width, b->buffer + (ptrdiff_t)r * b->pitch, b->width);
                    float col[4] = { 0, 0, 0, 0 };     /* the fill colour */
                    qd_cg_draw_coverage(q, ctx, mask, (int)b->width, (int)b->rows, (int)lround(gx) + f->glyph->bitmap_left,
                                        (int)lround(gy) - f->glyph->bitmap_top, col);
                    free(mask);
                }
            }
        }
        if (adv) { tx += adv[2 * i]; ty += adv[2 * i + 1]; }
        else tx += step + sp;
    }
    if (xform) FT_Set_Transform(f, NULL, NULL);
#else
    (void)glyphs;
    if (!adv) tx += n * size * 0.5;
    else for (int i = 0; i < n; i++) { tx += adv[2 * i]; ty += adv[2 * i + 1]; }
#endif
    qd_cg_set_text_position(q, ctx, tx, ty);
}
static uint16_t *read_glyphs(qd_t *q, uint32_t p, int n)
{
    uint16_t *g = malloc(sizeof *g * (size_t)(n > 0 ? n : 1));
    for (int i = 0; i < n; i++) g[i] = qd_r16(q, p + 2 * (uint32_t)i);
    return g;
}
static void f_CGContextShowGlyphs(qd_t *q)       /* (ctx, const CGGlyph *, count) */
{
    int n = (int)A(2);
    uint16_t *g = read_glyphs(q, A(1), n);
    show_glyphs(q, A(0), g, NULL, n);
    free(g);
}
static void f_CGContextShowGlyphsAtPoint(qd_t *q)   /* (ctx, x, y, glyphs, count) */
{
    qd_cg_set_text_position(q, A(0), qd_farg(q, 0), qd_farg(q, 1));
    int n = (int)A(4);
    uint16_t *g = read_glyphs(q, A(3), n);
    show_glyphs(q, A(0), g, NULL, n);
    free(g);
}
static void f_CGContextShowGlyphsWithAdvances(qd_t *q)   /* (ctx, glyphs, const CGSize *advances, count) */
{
    int n = (int)A(3);
    uint16_t *g = read_glyphs(q, A(1), n);
    double *a = malloc(sizeof *a * 2 * (size_t)(n > 0 ? n : 1));
    for (int i = 0; i < n; i++) { a[2 * i] = wf(qd_r32(q, A(2) + 8 * (uint32_t)i)); a[2 * i + 1] = wf(qd_r32(q, A(2) + 8 * (uint32_t)i + 4)); }
    show_glyphs(q, A(0), g, a, n);
    free(a);
    free(g);
}
/* CGContextShowGlyphsAtPositions(ctx, glyphs, const CGPoint *positions, count): positions in text space */
static void f_CGContextShowGlyphsAtPositions(qd_t *q)
{
    for (uint32_t i = 0; i < A(3); i++) {
        qd_cg_set_text_position(q, A(0), wf(qd_r32(q, A(2) + 8 * i)), wf(qd_r32(q, A(2) + 8 * i + 4)));
        uint16_t g = qd_r16(q, A(1) + 2 * i);
        show_glyphs(q, A(0), &g, NULL, 1);
    }
}
/* CGContextSelectFont(ctx, const char *name, size, encoding) and MacRoman text */
static void f_CGContextSelectFont(qd_t *q)
{
    scan();
    const char *n = (const char *)qd_ptr(q, A(1));
    int fi = find_family(n), face = fi >= 0 ? family_face(fi, 0) : -1;
    for (int i = 0; i < nfonts && face < 0; i++) if (face_named(i, n)) face = i;
    qd_cg_set_font(q, A(0), cgfont_new(q, face >= 0 ? face : default_face), qd_farg(q, 0));
}
static void show_text(qd_t *q, uint32_t ctx, uint32_t str, int n)
{
    uint32_t font; double size, tm[6], tx, ty, sp;
    if (!qd_cg_text_state(q, ctx, &font, &size, tm, &tx, &ty, &sp)) return;
    uint16_t *g = malloc(sizeof *g * (size_t)(n > 0 ? n : 1));
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, font), 0);
    for (int i = 0; i < n; i++) g[i] = f ? (uint16_t)FT_Get_Char_Index(f, *qd_ptr(q, str + (uint32_t)i)) : 0;
#else
    memset(g, 0, sizeof *g * (size_t)(n > 0 ? n : 1));
#endif
    show_glyphs(q, ctx, g, NULL, n);
    free(g);
}
static void f_CGContextShowText(qd_t *q) { show_text(q, A(0), A(1), (int)A(2)); }
static void f_CGContextShowTextAtPoint(qd_t *q)   /* (ctx, x, y, const char *, length) */
{
    qd_cg_set_text_position(q, A(0), qd_farg(q, 0), qd_farg(q, 1));
    show_text(q, A(0), A(3), (int)A(4));
}

/* ---- the CGFont and CoreText calls WebCore makes; a CTFontRef is our NSFont {isa, name, size (float), bold} ---- */
static int ctfont_face(qd_t *q, uint32_t f)
{
    scan();
    const char *n = f && f < QD_SPACE - 16 ? qd_cf_cstr(q, qd_r32(q, f + 4)) : NULL;
    int bold = f && f < QD_SPACE - 16 ? qd_r32(q, f + 12) != 0 : 0;
    int fi = n ? find_family(n) : -1, face = fi >= 0 ? family_face(fi, bold) : -1;
    if (face < 0 && n)
        for (int i = 0; i < nfonts && face < 0; i++) if (face_named(i, n)) face = i;
    if (face < 0 && n) {
        /* a Mac name: a monospaced, serif or sans host family, in the style the name asks for */
        int mono = strstr(n, "Courier") || strstr(n, "Monaco") || strstr(n, "Menlo") || strstr(n, "Mono");
        int serif = !mono && (strstr(n, "Times") || strstr(n, "Georgia") || strstr(n, "Serif") || strstr(n, "Palatino") || strstr(n, "Charter"));
        int style = (bold || strstr(n, "Bold") ? 1 : 0) | (strstr(n, "Italic") || strstr(n, "Oblique") ? 2 : 0);
        static const char *const monos[] = { "DejaVu Sans Mono", "Liberation Mono", "FreeMono", NULL };
        static const char *const serifs[] = { "DejaVu Serif", "Liberation Serif", "FreeSerif", NULL };
        static const char *const sans[] = { "DejaVu Sans", "Liberation Sans", "FreeSans", NULL };
        for (const char *const *c = mono ? monos : serif ? serifs : sans; *c && face < 0; c++)
            if ((fi = find_family(*c)) >= 0) face = family_face(fi, style);
    }
    if (face < 0 && bold && default_face >= 0) {
        for (int i = 0; i < nfonts && face < 0; i++)
            if (!strcasecmp(fonts[i].family, fonts[default_face].family) && strstr(fonts[i].style, "Bold") && !strstr(fonts[i].style, "Oblique") && !strstr(fonts[i].style, "Italic")) face = i;
    }
    return face >= 0 ? face : default_face;
}
static double ctfont_size(qd_t *q, uint32_t f)
{
    if (!f || f >= QD_SPACE - 16) return 12;
    uint32_t b = qd_r32(q, f + 8);
    float v;
    memcpy(&v, &b, 4);
    return v > 0 && v < 1000 ? v : 12;
}
static void put_f32(qd_t *q, uint32_t a, double v) { float f = (float)v; uint32_t b; memcpy(&b, &f, 4); qd_w32(q, a, b); }
static double get_f32(qd_t *q, uint32_t a) { uint32_t b = qd_r32(q, a); float f; memcpy(&f, &b, 4); return f; }
static void f_CGFontSetShouldUseMulticache(qd_t *q) { (void)q; }
/* ATSFontNotificationSubscribe(callback, options, refcon, ATSFontNotificationRef *): no font changes are ever sent */
static void f_ATSFontNotificationSubscribe(qd_t *q) { if (A(3)) qd_w32(q, A(3), 0); RET(0); }
static void f_ATSFontNotificationUnsubscribe(qd_t *q) { RET(0); }
static void f_CTFontCopyGraphicsFont(qd_t *q) { RET(cgfont_new(q, ctfont_face(q, A(0)))); }
/* CGFontGetGlyphsForUnichars(font, const UniChar[], CGGlyph[], count) */
static void f_CGFontGetGlyphsForUnichars(qd_t *q)
{
    uint32_t n = A(3), ok = 1;
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(0)), 0);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t c = qd_r16(q, A(1) + 2 * i), g = 0;
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) {      /* a surrogate pair: the glyph goes in the first slot */
            uint32_t lo = qd_r16(q, A(1) + 2 * (i + 1));
            if (lo >= 0xDC00 && lo < 0xE000) {
                uint32_t cp = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                g = f ? FT_Get_Char_Index(f, cp) : 0;
                qd_w16(q, A(2) + 2 * i, (uint16_t)g);
                qd_w16(q, A(2) + 2 * (i + 1), 0);
                if (!g) ok = 0;
                i++;
                continue;
            }
        }
        g = f ? FT_Get_Char_Index(f, c) : 0;
        if (!g) ok = 0;
        qd_w16(q, A(2) + 2 * i, (uint16_t)g);
    }
#else
    for (uint32_t i = 0; i < n; i++) qd_w16(q, A(2) + 2 * i, 0);
    ok = 0;
#endif
    RET(ok);
}
/* CGFontGetGlyphAdvancesForStyle(font, const CGAffineTransform *, style, const CGGlyph *, count, CGSize *advances):
   the advances in the units of the transform (font size for a scale) */
static void f_CGFontGetGlyphAdvancesForStyle(qd_t *q)
{
    double upem = 2048, a = 1, b = 0;
    uint32_t n = A(4);
    if (A(1)) { a = get_f32(q, A(1)); b = get_f32(q, A(1) + 4); }
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(0)), 0);
    if (f && f->units_per_EM) upem = f->units_per_EM;
#endif
    for (uint32_t i = 0; i < n && A(5); i++) {
        double adv = 0;
#ifdef QD_HAVE_FT
        if (f && A(3) && !FT_Load_Glyph(f, qd_r16(q, A(3) + 2 * i), FT_LOAD_NO_SCALE)) adv = f->glyph->advance.x;
#endif
        put_f32(q, A(5) + 8 * i, adv / upem * a);
        put_f32(q, A(5) + 8 * i + 4, adv / upem * b);
    }
    RET(1);
}
static void f_CGFontGetLeading(qd_t *q)
{
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(0)), 0);
    int lg = f ? f->height - (f->ascender - f->descender) : 0;
    RET((uint32_t)(lg > 0 ? lg : 0));
#else
    RET(0);
#endif
}
static int font_glyph_top(int face, uint32_t ch, int cap)
{
#ifdef QD_HAVE_FT
    FT_Face f = face_at(face, 0);
    if (f && !FT_Load_Glyph(f, FT_Get_Char_Index(f, ch), FT_LOAD_NO_SCALE)) return (int)f->glyph->metrics.horiBearingY;
    if (f) return (int)(f->units_per_EM * (cap ? 0.7 : 0.5));
#endif
    (void)face; (void)ch;
    return cap ? 1434 : 1024;
}
static void f_CGFontGetXHeight(qd_t *q) { RET((uint32_t)font_glyph_top(cgfont_face(q, A(0)), 'x', 0)); }
static void f_CGFontGetCapHeight(qd_t *q) { RET((uint32_t)font_glyph_top(cgfont_face(q, A(0)), 'H', 1)); }
static void f_CGFontGetItalicAngle(qd_t *q) { qd_fret(q, 0); }
/* CGFontGetFontBBox: CGRect by hidden pointer, in font units */
static void f_CGFontGetFontBBox(qd_t *q)
{
    double x = 0, y = -500, w = 2048, h = 2548;
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(1)), 0);
    if (f) { x = f->bbox.xMin; y = f->bbox.yMin; w = f->bbox.xMax - f->bbox.xMin; h = f->bbox.yMax - f->bbox.yMin; }
#endif
    put_f32(q, A(0), x); put_f32(q, A(0) + 4, y); put_f32(q, A(0) + 8, w); put_f32(q, A(0) + 12, h);
}
/* CGFontCopyTableForTag(font, tag) -> CFData or NULL */
static void f_CGFontCopyTableForTag(qd_t *q)
{
#ifdef QD_HAVE_FT
    FT_Face f = face_at(cgfont_face(q, A(0)), 0);
    FT_ULong len = 0;
    if (f && FT_IS_SFNT(f) && !FT_Load_Sfnt_Table(f, A(1), 0, NULL, &len) && len && len < (16u << 20)) {
        uint8_t *b = malloc(len);
        if (b && !FT_Load_Sfnt_Table(f, A(1), 0, b, &len)) { uint32_t d = qd_cf_data(q, b, (uint32_t)len); free(b); RET(d); return; }
        free(b);
    }
#endif
    RET(0);
}
/* CTFontGetBoundingRectsForGlyphs(font, orientation, const CGGlyph *, CGRect *rects, count): the overall CGRect
   comes back through the hidden pointer in r3, so the arguments start at A(1) */
static void f_CTFontGetBoundingRectsForGlyphs(qd_t *q)
{
    uint32_t font = A(1), glyphs = A(3), rects = A(4), n = A(5);
    double sz = ctfont_size(q, font), x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
#ifdef QD_HAVE_FT
    FT_Face f = face_at(ctfont_face(q, font), 0);
    double k = f && f->units_per_EM ? sz / f->units_per_EM : sz / 2048;
#endif
    for (uint32_t i = 0; i < n; i++) {
        double x = 0, y = 0, w = 0, h = 0;
#ifdef QD_HAVE_FT
        if (f && glyphs && !FT_Load_Glyph(f, qd_r16(q, glyphs + 2 * i), FT_LOAD_NO_SCALE)) {
            FT_Glyph_Metrics *m = &f->glyph->metrics;
            x = m->horiBearingX * k; y = (m->horiBearingY - m->height) * k; w = m->width * k; h = m->height * k;
        }
#endif
        if (rects) { put_f32(q, rects + 16 * i, x); put_f32(q, rects + 16 * i + 4, y); put_f32(q, rects + 16 * i + 8, w); put_f32(q, rects + 16 * i + 12, h); }
        if (w > 0 && h > 0) { if (x < x0) x0 = x; if (y < y0) y0 = y; if (x + w > x1) x1 = x + w; if (y + h > y1) y1 = y + h; }
    }
    if (x1 < x0) x0 = y0 = x1 = y1 = 0;
    put_f32(q, A(0), x0); put_f32(q, A(0) + 4, y0); put_f32(q, A(0) + 8, x1 - x0); put_f32(q, A(0) + 12, y1 - y0);
}

const qd_export_t qd_text[] = {
    X(CGFontSetShouldUseMulticache), X(ATSFontNotificationSubscribe), X(ATSFontNotificationUnsubscribe), X(CTFontCopyGraphicsFont), X(CGFontGetGlyphsForUnichars), X(CGFontGetGlyphAdvancesForStyle), X(CGFontGetLeading),
    X(CGFontGetXHeight), X(CGFontGetCapHeight), X(CGFontGetItalicAngle), X(CGFontGetFontBBox), X(CGFontCopyTableForTag),
    X(CTFontGetBoundingRectsForGlyphs),
    X(CGFontCreateWithPlatformFont), X(CGFontCreateWithFontName), X(CGFontRetain), X(CGFontRelease), X(CGFontGetUnitsPerEm),
    X(CGFontGetNumberOfGlyphs), X(CGFontGetGlyphAdvances), X(CGFontGetAscent), X(CGFontGetDescent),
    X(CGContextShowGlyphs), X(CGContextShowGlyphsAtPoint), X(CGContextShowGlyphsWithAdvances),
    { "_CGContextShowGlyphsWithDeviceAdvances", f_CGContextShowGlyphsWithAdvances }, X(CGContextShowGlyphsAtPositions),
    X(CGContextSelectFont), X(CGContextShowText), X(CGContextShowTextAtPoint),
    X(ATSFontIteratorCreate), X(ATSFontIteratorNext), X(ATSFontIteratorRelease), X(ATSFontFamilyIteratorCreate),
    X(ATSFontFamilyIteratorNext), { "_ATSFontFamilyIteratorRelease", f_ATSFontIteratorRelease },
    X(ATSFontGetName), X(ATSFontGetPostScriptName), X(ATSFontFamilyGetName), X(ATSFontFindFromName), { "_ATSFontFindFromPostScriptName", f_ATSFontFindFromName },
    X(ATSFontFamilyFindFromName), X(ATSFontFamilyFindFromQuickDrawName), X(ATSFontGetTable),
    X(ATSFontActivateFromMemory), X(ATSFontFindFromContainer), X(ATSFontDeactivate),
    X(FMGetATSFontFamilyRefFromFontFamily), X(FMGetFontFamilyFromATSFontFamilyRef), X(FMGetFontFromATSFontRef),
    X(FMGetATSFontRefFromFont), X(FMGetFontFamilyInstanceFromFont), X(FMGetFontFromFontFamilyInstance),
    X(FMGetFontFamilyFromName), X(FMGetFontFamilyName), X(GetFNum), X(GetFontName), X(FontToScript),
    X(ATSUFONDtoFontID), X(ATSUFontIDtoFOND), X(ATSUFindFontFromName),
    X(ATSUCreateStyle), X(ATSUCreateAndCopyStyle), X(ATSUDisposeStyle), X(ATSUClearStyle), X(ATSUSetAttributes),
    X(ATSUGetAttribute), X(ATSUSetFontFeatures), X(ATSUSetVariations), X(ATSUGetNativeCurveType),
    X(ATSUCreateTextLayout), X(ATSUCreateTextLayoutWithTextPtr), X(ATSUDisposeTextLayout),
    X(ATSUSetTextPointerLocation), X(ATSUSetRunStyle), X(ATSUSetLayoutControls), X(ATSUSetTransientFontMatching),
    X(ATSUSetTabArray), X(ATSUSetSoftLineBreak),
    X(ATSUGetUnjustifiedBounds), X(ATSUMeasureTextImage), X(ATSUGetGlyphInfo), X(ATSUGlyphGetIdealMetrics),
    X(ATSUGlyphGetCubicPaths), X(ATSUGlyphGetQuadraticPaths), X(ATSUDrawText), X(ATSUOffsetToPosition),
    X(ATSUPositionToOffset), X(ATSUBreakLine),
    { NULL, NULL, 0, NULL }
};
