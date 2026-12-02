/* QRX OS One - qrx-win64: DirectWrite (dwrite.dll) for 64-bit programs, included by qrx_win64.c.
 *
 * The fonts are the host's (FreeType; QRX_W64_FONTS = directories, default /usr/share/fonts; on AROS separated
 * by ';', default FONTS:, SYS:Fonts/TrueType and SYS:FontsTTF),
 * grouped by family, with Windows names (Segoe UI, Arial, Times New Roman, ...) on the closest
 * fonts there are. The COM objects are small guest objects { vtable, id|kind, refs, extra } with
 * 8-byte vtables of bridge stubs (stub_fn); the vtable orders are those of the SDK headers.
 * Fonts of the program itself (web fonts: its own IDWriteFontFileLoader) are read through the
 * program's loader and stream into host memory. Glyphs are rasterised by FreeType
 * (IDWriteGlyphRunAnalysis) or handed out as outlines to the program's geometry sink. */
#ifdef QRX_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H
#include FT_TRUETYPE_IDS_H
#include FT_SFNT_NAMES_H

/* ---- the host's fonts */
typedef struct { char *path; int index; char family[64], style[64], psname[96]; int weight, stretch, italic; uint8_t *mem; size_t memlen; FT_Face face; } dwfont;
typedef struct { char name[64]; int font[96]; int n; } dwfamily;
static FT_Library g_ft;
typedef struct { int fam[64]; int n; } dwcoll;
static dwcoll *g_dwcc; static int g_ndwcc;
static dwfont *g_dwf; static int g_ndwf, g_capdwf;
static dwfamily *g_dwfam; static int g_ndwfam, g_ndwsys;   /* families 0..g_ndwsys-1: the system collection's; after them those of
                                                               * the program's own collections (CreateCustomFontCollection) */
static int dw_family_of(const char *name)
{
    int i;
    for (i = 0; i < (g_ndwsys ? g_ndwsys : g_ndwfam); i++) if (!strcasecmp(g_dwfam[i].name, name)) return i;
    return -1;
}
static int dw_add_family(const char *name)
{
    int i = dw_family_of(name);
    if (i >= 0) return i;
    g_dwfam = (dwfamily *)realloc(g_dwfam, sizeof(dwfamily) * (size_t)(g_ndwfam + 1));
    memset(&g_dwfam[g_ndwfam], 0, sizeof(dwfamily));
    snprintf(g_dwfam[g_ndwfam].name, sizeof g_dwfam[0].name, "%s", name);
    return g_ndwfam++;
}
static int dw_add_font(const char *path, int index, FT_Face f, uint8_t *mem, size_t memlen)
{
    dwfont *d;
    TT_OS2 *os2 = (TT_OS2 *)FT_Get_Sfnt_Table(f, FT_SFNT_OS2);
    if (g_ndwf == g_capdwf) { g_capdwf = g_capdwf ? g_capdwf * 2 : 256; g_dwf = (dwfont *)realloc(g_dwf, sizeof(dwfont) * (size_t)g_capdwf); }
    d = &g_dwf[g_ndwf];
    memset(d, 0, sizeof *d);
    d->path = path ? strdup(path) : NULL; d->index = index; d->mem = mem; d->memlen = memlen;
    snprintf(d->family, sizeof d->family, "%s", f->family_name ? f->family_name : "Unknown");
    snprintf(d->style, sizeof d->style, "%s", f->style_name ? f->style_name : "Regular");
    { const char *ps = FT_Get_Postscript_Name(f); snprintf(d->psname, sizeof d->psname, "%s", ps ? ps : d->family); }
    d->weight = os2 && os2->usWeightClass ? os2->usWeightClass : (f->style_flags & FT_STYLE_FLAG_BOLD) ? 700 : 400;
    d->stretch = os2 && os2->usWidthClass >= 1 && os2->usWidthClass <= 9 ? os2->usWidthClass : 5;
    d->italic = (f->style_flags & FT_STYLE_FLAG_ITALIC) ? 2 : 0;
    return g_ndwf++;
}
static void dw_scan(const char *dir, int depth)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d || depth > 6) { if (d) closedir(d); return; }
    while ((e = readdir(d)) && g_ndwf < 4000) {
        char p[1024];
        size_t L;
        struct stat st;
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s%s%s", dir, *dir && (dir[strlen(dir) - 1] == ':' || dir[strlen(dir) - 1] == '/') ? "" : "/", e->d_name);   /* FONTS: + name, not FONTS:/name (the parent on AROS) */
        if (stat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) { dw_scan(p, depth + 1); continue; }
        L = strlen(p);
        if (L < 5 || (strcasecmp(p + L - 4, ".ttf") && strcasecmp(p + L - 4, ".otf") && strcasecmp(p + L - 4, ".ttc"))) continue;
        {   FT_Face f; long n = 1, i;
            for (i = 0; i < n && i < 32; i++) {
                if (FT_New_Face(g_ft, p, i, &f)) break;
                n = f->num_faces;
                if (FT_IS_SCALABLE(f) && f->family_name) { int k = dw_add_font(p, (int)i, f, NULL, 0), fam = dw_add_family(g_dwf[k].family); if (g_dwfam[fam].n < 96) g_dwfam[fam].font[g_dwfam[fam].n++] = k; }
                FT_Done_Face(f);
            }
        }
    }
    closedir(d);
}
/* Windows family names on the host's fonts: the first that exists */
static const struct { const char *win, *host[5]; } g_dwalias[] = {
    { "Segoe UI", { "Noto Sans", "Liberation Sans", "DejaVu Sans", "FreeSans", NULL } },
    { "Segoe UI Variable", { "Noto Sans", "Liberation Sans", "DejaVu Sans", NULL } },
    { "Arial", { "Liberation Sans", "Arimo", "DejaVu Sans", "FreeSans", NULL } },
    { "Helvetica", { "Liberation Sans", "Arimo", "DejaVu Sans", NULL } },
    { "Times New Roman", { "Liberation Serif", "Tinos", "DejaVu Serif", "FreeSerif", NULL } },
    { "Courier New", { "Liberation Mono", "Cousine", "DejaVu Sans Mono", "FreeMono", NULL } },
    { "Consolas", { "Liberation Mono", "DejaVu Sans Mono", "JetBrains Mono", NULL } },
    { "Calibri", { "Carlito", "Liberation Sans", "DejaVu Sans", NULL } },
    { "Cambria", { "Caladea", "Liberation Serif", "DejaVu Serif", NULL } },
    { "Tahoma", { "DejaVu Sans", "Liberation Sans", NULL } },
    { "Verdana", { "DejaVu Sans", "Liberation Sans", NULL } },
    { "Microsoft Sans Serif", { "Liberation Sans", "DejaVu Sans", NULL } },
    { "Georgia", { "DejaVu Serif", "Liberation Serif", NULL } },
    { "Trebuchet MS", { "DejaVu Sans", "Liberation Sans", NULL } },
    { "Segoe UI Symbol", { "DejaVu Sans", "Noto Sans Symbols", NULL } },
    { "Segoe UI Emoji", { "Noto Color Emoji", "Noto Emoji", "DejaVu Sans", NULL } },
    { "Microsoft YaHei", { "WenQuanYi Zen Hei", "Noto Sans CJK SC", "Droid Sans Fallback", NULL } },
    { "SimSun", { "WenQuanYi Zen Hei", "Noto Sans CJK SC", NULL } },
    { "Meiryo", { "Noto Sans CJK JP", "IPAGothic", "Droid Sans Fallback", NULL } },
    { "Yu Gothic", { "Noto Sans CJK JP", "IPAGothic", NULL } },
    { "Malgun Gothic", { "Noto Sans CJK KR", "UnDotum", NULL } },
    { "Nirmala UI", { "Noto Sans Devanagari", "Lohit Devanagari", NULL } },
};
static int g_dwinit;
static int dw_init(void)
{
    const char *dirs;
    char buf[2048], *p, *q;
    unsigned i, k;
    if (g_dwinit) return g_ndwf > 0;
    g_dwinit = 1;
    if (FT_Init_FreeType(&g_ft)) return 0;
    dirs = getenv("QRX_W64_FONTS");
#ifdef __AROS__
    /* AROS paths have a colon (SYS:Fonts): the directories are separated by ';' there */
    snprintf(buf, sizeof buf, "%s", dirs ? dirs : "FONTS:;SYS:Fonts/TrueType;SYS:FontsTTF");
    for (p = buf; p && *p; p = q) { q = strchr(p, ';'); if (q) *q++ = 0; dw_scan(p, 0); }
#else
    snprintf(buf, sizeof buf, "%s", dirs ? dirs : "/usr/share/fonts:/usr/local/share/fonts");
    for (p = buf; p && *p; p = q) { q = strchr(p, ':'); if (q) *q++ = 0; dw_scan(p, 0); }
#endif
    for (i = 0; i < sizeof g_dwalias / sizeof g_dwalias[0]; i++) {
        if (dw_family_of(g_dwalias[i].win) >= 0) continue;
        for (k = 0; k < 5 && g_dwalias[i].host[k]; k++) {
            int h = dw_family_of(g_dwalias[i].host[k]);
            if (h >= 0) { int a = dw_add_family(g_dwalias[i].win); memcpy(g_dwfam[a].font, g_dwfam[h].font, sizeof g_dwfam[h].font); g_dwfam[a].n = g_dwfam[h].n; break; }
        }
    }
    g_ndwsys = g_ndwfam;
    qw_log(&g_w, "DirectWrite: %d fonts in %d families", g_ndwf, g_ndwfam);
    return g_ndwf > 0;
}
static FT_Face dw_face(int i)
{
    dwfont *d = &g_dwf[i];
    if (!d->face) {
        if (d->mem) FT_New_Memory_Face(g_ft, d->mem, (FT_Long)d->memlen, d->index, &d->face);
        else FT_New_Face(g_ft, d->path, d->index, &d->face);
    }
    return d->face;
}
/* the font of a family closest to weight/stretch/style (DirectWrite's order: style, stretch, weight) */
static int dw_match(int fam, int weight, int stretch, int style)
{
    int i, best = -1, bs = 1 << 30;
    for (i = 0; i < g_dwfam[fam].n; i++) {
        dwfont *d = &g_dwf[g_dwfam[fam].font[i]];
        int sc = (d->italic != style && !(style && d->italic) ? 100000 : 0) + abs(d->stretch - stretch) * 1000 + abs(d->weight - weight);
        if (sc < bs) { bs = sc; best = g_dwfam[fam].font[i]; }
    }
    return best;
}

/* ---- guest objects */
enum { DW_FACTORY, DW_COLL, DW_FAMILY, DW_FONT, DW_STRS, DW_FACE, DW_FILE, DW_LOADER, DW_STREAM, DW_ANALYSIS, DW_PARAMS, DW_GDI, DW_FALLBACK, DW_LIST, DW_NUMSUB, DW_N };
static uint64_t g_dwvt[DW_N];
static void dw_vtables(qwin *w);
static uint64_t dw_new(qwin *w, int kind, uint32_t id, uint64_t extra)
{
    uint32_t o;
    dw_vtables(w);
    o = tmp32(w, 32);
    wr64(o, g_dwvt[kind]); wr64(o + 8, (uint64_t)id | ((uint64_t)kind << 32)); wr64(o + 16, 1); wr64(o + 24, extra);
    return o;
}
static uint32_t dw_id(uint64_t o) { return (uint32_t)rd64(o + 8); }
static int dw_kind(uint64_t o) { return o ? (int)(rd64(o + 8) >> 32) : -1; }
static int dw_ours(uint64_t o) { uint64_t v = o ? rd64(o) : 0; int k; for (k = 0; k < DW_N; k++) if (v && v == g_dwvt[k]) return 1; return 0; }
/* localized strings: one (locale, string) pair per object */
typedef struct { char loc[16]; char s[160]; } dwstr;
static dwstr *g_dwstr; static int g_ndwstr;
static uint64_t dw_strings(qwin *w, const char *s)
{
    g_dwstr = (dwstr *)realloc(g_dwstr, sizeof(dwstr) * (size_t)(g_ndwstr + 1));
    snprintf(g_dwstr[g_ndwstr].loc, sizeof g_dwstr[0].loc, "en-us");
    snprintf(g_dwstr[g_ndwstr].s, sizeof g_dwstr[0].s, "%s", s);
    return dw_new(w, DW_STRS, (uint32_t)g_ndwstr++, 0);
}
/* faces: a font (index into g_dwf) and simulations; files: a font, or the program's loader + key */
typedef struct { int font; uint32_t sims; } dwface;
static dwface *g_dwface; static int g_ndwface;
typedef struct { int font; uint64_t loader; uint8_t *key; uint32_t keylen; uint64_t mapped; } dwfile;
static dwfile *g_dwfile; static int g_ndwfile;
static uint64_t dw_face_obj(qwin *w, int font, uint32_t sims)
{
    g_dwface = (dwface *)realloc(g_dwface, sizeof(dwface) * (size_t)(g_ndwface + 1));
    g_dwface[g_ndwface].font = font; g_dwface[g_ndwface].sims = sims;
    return dw_new(w, DW_FACE, (uint32_t)g_ndwface++, 0);
}
static int dw_file_new(int font, uint64_t loader, const uint8_t *key, uint32_t keylen)
{
    g_dwfile = (dwfile *)realloc(g_dwfile, sizeof(dwfile) * (size_t)(g_ndwfile + 1));
    memset(&g_dwfile[g_ndwfile], 0, sizeof(dwfile));
    g_dwfile[g_ndwfile].font = font; g_dwfile[g_ndwfile].loader = loader;
    if (keylen) { g_dwfile[g_ndwfile].key = (uint8_t *)malloc(keylen); memcpy(g_dwfile[g_ndwfile].key, key, keylen); g_dwfile[g_ndwfile].keylen = keylen; }
    return g_ndwfile++;
}
static FT_Face dw_face_of_obj(uint64_t o) { if (dw_kind(o) != DW_FACE) return NULL; return dw_face(g_dwface[dw_id(o)].font); }
static int dw_font_of_face(uint64_t o) { return dw_kind(o) == DW_FACE ? g_dwface[dw_id(o)].font : -1; }
static float f32(uint64_t bits) { float f; uint32_t b = (uint32_t)bits; memcpy(&f, &b, 4); return f; }
static float xmm_float(x64cpu *c, int i) { float f; memcpy(&f, c->xmm[i], 4); return f; }
static void put_float(x64cpu *c, uint64_t p, float f) { uint32_t b; memcpy(&b, &f, 4); wr32(p, b); }
static void ret_float(x64cpu *c, float f) { memcpy(c->xmm[0], &f, 4); }
static void wr16(uint64_t a, uint32_t v) { uint8_t b[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; x64_write_mem(&g_cur->c, a, b, 2); }

/* ---- IUnknown for all of them */
static const struct { const char *iid; int kind; } g_dwiid[] = {
    { "b859ee5a-d838-4b5b-a2e8-1adc7d93db48", DW_FACTORY }, { "30572f99-dac6-41db-a16e-0486307e606a", DW_FACTORY }, { "0439fc60-ca44-4994-8dee-3a9af7b732ec", DW_FACTORY }, { "9a1b41c3-d3bb-466a-87fc-fe67556a3b65", DW_FACTORY },
    { "a84cee02-3eea-4eee-a827-87c1a02a0fcc", DW_COLL }, { "da20d8ef-812a-4c43-9802-62ec4abd7add", DW_FAMILY }, { "1a0d8438-1d97-4ec1-aef9-a2fb86ed6acb", DW_LIST },
    { "acd16696-8c14-4f5d-877e-fe3fc1d32737", DW_FONT }, { "acd16696-8c14-4f5d-877e-fe3fc1d32738", DW_FONT }, { "29748ed6-8c9c-4a6a-be0b-d912e8538944", DW_FONT },
    { "5f49804d-7024-4d43-bfa9-d25984f53849", DW_FACE }, { "a71efdb4-9fdb-4838-ad90-cfc3be8c3daf", DW_FACE }, { "d8b768ff-64bc-4e66-982b-ec8e87f693f7", DW_FACE },
    { "739d886a-cef5-47dc-8769-1a8b41bebbb0", DW_FILE }, { "727cad4e-d6af-4c9e-8a08-d695b11caa49", DW_LOADER }, { "b2d9f3ec-c9fe-4a11-a2ec-d86208f7c0a2", DW_LOADER },
    { "6d4865fe-0ab8-4d91-8f62-5dd6be34a3e0", DW_STREAM }, { "08256209-099a-4b34-b86d-c22b110e7771", DW_STRS }, { "7d97dbf7-e085-42d4-81e3-6a883bded118", DW_ANALYSIS },
    { "2f0da53a-2add-47cd-82ee-d9ec34688e75", DW_PARAMS }, { "94413cf4-a6fc-4248-8b50-6674348fcad3", DW_PARAMS }, { "f9d711c3-9777-40ae-87e8-3e5af9bf0948", DW_PARAMS },
    { "1edd9491-9853-4299-898f-6432983b6f3a", DW_GDI }, { "efa008f9-f7a1-48bf-b05c-f224713cc0ff", DW_FALLBACK },
    { "14885cc9-bab0-4f90-b6ed-5c366a2cd03d", DW_NUMSUB },
    { "00000000-0000-0000-c000-000000000046", -1 },
};
static uint64_t dw_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t g[16], k[16];
    int i, me = dw_kind(A(0));
    x64_read_mem(c, A(1), g, 16);
    for (i = 0; i < (int)(sizeof g_dwiid / sizeof g_dwiid[0]); i++) {
        guid_bytes(g_dwiid[i].iid, k);
        if (memcmp(g, k, 16)) continue;
        if (g_dwiid[i].kind == -1 || g_dwiid[i].kind == me) { wr64(A(0) + 16, rd64(A(0) + 16) + 1); wr64(A(2), A(0)); return 0; }
        break;
    }
    if (w->verbose) { char t[48]; snprintf(t, sizeof t, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]); qw_log(w, "DirectWrite: no interface %s on a %d", t, me); }
    wr64(A(2), 0);
    return 0x80004002ull;
}
static uint64_t dw_AddRef(qwin *w, x64cpu *c, uint64_t *a) { uint64_t n = rd64(A(0) + 16) + 1; wr64(A(0) + 16, n); return n; }
static uint64_t dw_Release(qwin *w, x64cpu *c, uint64_t *a) { uint64_t n = rd64(A(0) + 16); if (n) n--; wr64(A(0) + 16, n); return n; }
static uint64_t dw_notimpl(qwin *w, x64cpu *c, uint64_t *a) { return 0x80004001ull; }
static uint64_t dw_zero(qwin *w, x64cpu *c, uint64_t *a) { return 0; }

/* ---- factory */
static uint64_t g_dwcoll, g_dwloader, g_dwparams, g_dwgdi, g_dwfallback;
static uint64_t dwf_GetSystemFontCollection(qwin *w, x64cpu *c, uint64_t *a) { if (!g_dwcoll) g_dwcoll = dw_new(w, DW_COLL, 0, 0); dw_AddRef(w, c, &g_dwcoll); wr64(A(1), g_dwcoll); return 0; }
static uint64_t dwf_RegisterLoader(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t dwf_CreateFontFileReference(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 t[600]; char win[600], host[1200]; int i;
    rdwstr(A(1), t, 600); w2a(win, t, 600);
    qw_fs_map(w, win, host, sizeof host);
    for (i = 0; i < g_ndwf; i++) if (g_dwf[i].path && !strcmp(g_dwf[i].path, host)) break;
    if (i == g_ndwf) { FT_Face f; if (FT_New_Face(g_ft, host, 0, &f)) { wr64(A(3), 0); return 0x80070002ull; } i = dw_add_font(host, 0, f, NULL, 0); FT_Done_Face(f); }
    wr64(A(3), dw_new(w, DW_FILE, (uint32_t)dw_file_new(i, 0, NULL, 0), 0));
    return 0;
}
static uint64_t dwf_CreateCustomFontFileReference(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t key[256];
    uint32_t n = (uint32_t)A(2) < sizeof key ? (uint32_t)A(2) : (uint32_t)sizeof key;
    x64_read_mem(c, A(1), key, n);
    if (dw_kind(A(3)) == DW_LOADER) {                                  /* our own loader: the key is a font index */
        wr64(A(4), dw_new(w, DW_FILE, (uint32_t)dw_file_new((int)((uint32_t)key[0] | (uint32_t)key[1] << 8 | (uint32_t)key[2] << 16), 0, NULL, 0), 0));
        return 0;
    }
    wr64(A(4), dw_new(w, DW_FILE, (uint32_t)dw_file_new(-1, A(3), key, n), 0));
    return 0;
}
/* a file of the program's loader: its stream read into host memory, a new font */
static int dw_load_program_file(qwin *w, x64cpu *c, int fi, int index)
{
    dwfile *f = &g_dwfile[fi];
    uint64_t cell = tmp32(w, 16), stream, size, start, ctx;
    uint8_t *mem;
    FT_Face face;
    uint64_t args[5];
    int k;
    if (f->font >= 0) return f->font;
    {   uint32_t key = tmp32(w, f->keylen + 1); x64_write_mem(c, key, f->key, f->keylen);
        args[0] = f->loader; args[1] = key; args[2] = f->keylen; args[3] = cell;
        if ((uint32_t)call64(w, rd64(rd64(f->loader) + 3 * 8), 4, args)) return -1;   /* CreateStreamFromKey */
    }
    stream = rd64(cell);
    args[0] = stream; args[1] = cell;
    call64(w, rd64(rd64(stream) + 5 * 8), 2, args);                    /* GetFileSize */
    size = rd64(cell);
    if (!size || size > (64u << 20) || !(mem = (uint8_t *)malloc(size))) return -1;
    args[0] = stream; args[1] = cell; args[2] = 0; args[3] = size; args[4] = cell + 8;
    if ((uint32_t)call64(w, rd64(rd64(stream) + 3 * 8), 5, args)) { free(mem); return -1; }   /* ReadFileFragment */
    start = rd64(cell); ctx = rd64(cell + 8);
    x64_read_mem(c, start, mem, size);
    args[0] = stream; args[1] = ctx; call64(w, rd64(rd64(stream) + 4 * 8), 2, args);  /* ReleaseFileFragment */
    args[0] = stream; call64(w, rd64(rd64(stream) + 2 * 8), 1, args);                 /* Release */
    if (FT_New_Memory_Face(g_ft, mem, (FT_Long)size, index, &face)) { free(mem); return -1; }
    k = dw_add_font(NULL, index, face, mem, size);
    g_dwf[k].face = face;
    f->font = k;
    return k;
}
static uint64_t dwf_CreateFontFace(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t file = A(3) ? rd64(A(3)) : 0;
    int font;
    if (dw_kind(file) != DW_FILE) { wr64(A(6), 0); return 0x80070057ull; }
    font = dw_load_program_file(w, c, (int)dw_id(file), (int)(uint32_t)A(4));
    if (font < 0 || !dw_face(font)) { wr64(A(6), 0); return 0x88985004ull; }   /* DWRITE_E_FILEFORMAT */
    wr64(A(6), dw_face_obj(w, font, (uint32_t)A(5)));
    return 0;
}
/* CreateCustomFontCollection(loader, key, keySize, collection**): the program's collection loader names
 * the files (Skia's web fonts: one stream each); each file's font becomes a family of its own, so a
 * web font called "Arial" does not mix with the system's Arial */
static uint64_t dwf_CreateCustomFontCollection(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t cell = tmp32(w, 16), args[4], en, file;
    dwcoll cc;
    int guard = 0;
    memset(&cc, 0, sizeof cc);
    if (!A(1) || !A(4)) return 0x80070057ull;
    wr64(A(4), 0);
    {   uint64_t b[5] = { A(1), A(0), A(2), A(3), cell };                /* CreateEnumeratorFromKey(factory, key, size, &enum) */
        wr64(cell, 0);
        if ((uint32_t)call64(w, rd64(rd64(A(1)) + 3 * 8), 5, b) || !(en = rd64(cell))) return 0x80004005ull; }
    for (;;) {
        args[0] = en; args[1] = cell; wr32(cell, 0);
        if ((uint32_t)call64(w, rd64(rd64(en) + 3 * 8), 2, args) || !rd32(cell) || ++guard > 64) break;   /* MoveNext(&has) */
        args[0] = en; args[1] = cell; wr64(cell, 0);
        if ((uint32_t)call64(w, rd64(rd64(en) + 4 * 8), 2, args) || !(file = rd64(cell))) break;          /* GetCurrentFontFile */
        if (dw_kind(file) == DW_FILE && dw_ours(file)) {
            int font = dw_load_program_file(w, c, (int)dw_id(file), 0);
            if (font >= 0 && dw_face(font) && cc.n < 64) {
                int fam;
                g_dwfam = (dwfamily *)realloc(g_dwfam, sizeof(dwfamily) * (size_t)(g_ndwfam + 1));
                fam = g_ndwfam++;
                memset(&g_dwfam[fam], 0, sizeof(dwfamily));
                snprintf(g_dwfam[fam].name, sizeof g_dwfam[0].name, "%s", g_dwf[font].family);
                g_dwfam[fam].font[0] = font; g_dwfam[fam].n = 1;
                cc.fam[cc.n++] = fam;
            }
        }
        args[0] = file; call64(w, rd64(rd64(file) + 2 * 8), 1, args);                                      /* Release */
    }
    args[0] = en; call64(w, rd64(rd64(en) + 2 * 8), 1, args);
    if (w->verbose) qw_log(w, "DirectWrite: the program's font collection, %d fonts%s%s", cc.n, cc.n ? ": " : "", cc.n ? g_dwfam[cc.fam[0]].name : "");
    g_dwcc = (dwcoll *)realloc(g_dwcc, sizeof(dwcoll) * (size_t)(g_ndwcc + 1));
    g_dwcc[g_ndwcc++] = cc;
    wr64(A(4), dw_new(w, DW_COLL, 0, (uint64_t)g_ndwcc));
    return 0;
}
static uint64_t dwf_CreateRenderingParams(qwin *w, x64cpu *c, uint64_t *a) { if (!g_dwparams) g_dwparams = dw_new(w, DW_PARAMS, 0, 0); wr64(A(1), g_dwparams); return 0; }
static uint64_t dwf_CreateMonitorRenderingParams(qwin *w, x64cpu *c, uint64_t *a) { if (!g_dwparams) g_dwparams = dw_new(w, DW_PARAMS, 0, 0); wr64(A(2), g_dwparams); return 0; }
static uint64_t dwf_CreateCustomRenderingParams(qwin *w, x64cpu *c, uint64_t *a)
{   /* the last argument is the out pointer: 6 (IDWriteFactory), 7 (1), 8 (2) arguments after this */
    int n = (int)(rd64(A(0) + 24));
    (void)n;
    if (!g_dwparams) g_dwparams = dw_new(w, DW_PARAMS, 0, 0);
    return g_dwparams;
}
static uint64_t dwf_CreateCustomRenderingParams0(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(6), dwf_CreateCustomRenderingParams(w, c, a)); return 0; }
static uint64_t dwf_CreateCustomRenderingParams1(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(7), dwf_CreateCustomRenderingParams(w, c, a)); return 0; }
static uint64_t dwf_CreateCustomRenderingParams2(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(8), dwf_CreateCustomRenderingParams(w, c, a)); return 0; }
static uint64_t dwf_GetGdiInterop(qwin *w, x64cpu *c, uint64_t *a) { if (!g_dwgdi) g_dwgdi = dw_new(w, DW_GDI, 0, 0); wr64(A(1), g_dwgdi); return 0; }
static uint64_t dwf_GetSystemFontFallback(qwin *w, x64cpu *c, uint64_t *a) { if (!g_dwfallback) g_dwfallback = dw_new(w, DW_FALLBACK, 0, 0); wr64(A(1), g_dwfallback); return 0; }
/* CreateNumberSubstitution(method, locale, ignoreUserOverride, out): an object that only carries its settings */
static uint64_t dwf_CreateNumberSubstitution(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(4), dw_new(w, DW_NUMSUB, (uint32_t)A(1), 0)); return 0; }
static uint64_t dwf_GetEudcFontCollection(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0x80004001ull; }
/* IDWriteFactory3: font sets are not there (Chromium's local() font matching then finds nothing) */
static uint64_t dwf_notimpl_out1(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr64(A(1), 0); return 0x80004001ull; }
static uint64_t dwf_notimpl_out2(qwin *w, x64cpu *c, uint64_t *a) { if (A(2)) wr64(A(2), 0); return 0x80004001ull; }
static uint64_t dwf_notimpl_out4(qwin *w, x64cpu *c, uint64_t *a) { if (A(4)) wr64(A(4), 0); return 0x80004001ull; }
static uint64_t dwf_notimpl_out5(qwin *w, x64cpu *c, uint64_t *a) { if (A(5)) wr64(A(5), 0); return 0x80004001ull; }

/* glyph run analysis: the coverage of the whole run, rendered once */
typedef struct { int32_t l, t, r, b; uint8_t *cov; int aliased; } dwrun;
static dwrun *g_dwrun; static int g_ndwrun;
static uint64_t dw_analysis(qwin *w, x64cpu *c, uint64_t run, uint64_t xf, float ppd, int mode, float bx, float by, uint64_t out)
{
    uint64_t face = rd64(run), idx = rd64(run + 16), adv = rd64(run + 24), off = rd64(run + 32);
    float em = f32(rd32(run + 8)), sx = ppd, sy = ppd, tx = 0, ty = 0, pen = 0;
    uint32_t n = rd32(run + 12), i;
    FT_Face f = dw_face_of_obj(face);
    dwrun *r;
    int32_t l = 0x7FFFFFFF, t = 0x7FFFFFFF, rr = -0x7FFFFFFF, b = -0x7FFFFFFF;
    struct { int x, y, w, h, pitch; uint8_t *bits; } *gl;
    if (!f) { wr64(out, 0); return 0x80070057ull; }
    if (xf) { sx *= f32(rd32(xf)); sy *= f32(rd32(xf + 12)); tx = f32(rd32(xf + 16)) * ppd; ty = f32(rd32(xf + 20)) * ppd; }
    FT_Set_Char_Size(f, 0, (FT_F26Dot6)(em * sy * 64.0f + 0.5f), 72, 72);
    {   FT_Matrix m; m.xx = (FT_Fixed)(sx / (sy ? sy : 1) * 65536.0f); m.xy = 0; m.yx = 0; m.yy = 0x10000; FT_Set_Transform(f, &m, NULL); }
    gl = calloc(n ? n : 1, sizeof *gl);
    for (i = 0; i < n; i++) {
        uint32_t g = rd32(idx + i * 2u) & 0xFFFF;
        float ox = off ? f32(rd32(off + i * 8u)) : 0, oy = off ? f32(rd32(off + i * 8u + 4)) : 0;
        float x = bx + tx + (pen + ox) * sx, y = by + ty - oy * sy;
        if (!FT_Load_Glyph(f, g, FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP) && !FT_Render_Glyph(f->glyph, mode == 1 ? FT_RENDER_MODE_MONO : FT_RENDER_MODE_NORMAL)) {
            FT_Bitmap *bm = &f->glyph->bitmap;
            int k;
            gl[i].x = (int)floorf(x + 0.5f) + f->glyph->bitmap_left; gl[i].y = (int)floorf(y + 0.5f) - f->glyph->bitmap_top;
            gl[i].w = (int)bm->width; gl[i].h = (int)bm->rows;
            if (gl[i].w && gl[i].h && (gl[i].bits = (uint8_t *)malloc((size_t)gl[i].w * (size_t)gl[i].h))) {
                for (k = 0; k < gl[i].h; k++) {
                    int xx;
                    for (xx = 0; xx < gl[i].w; xx++) gl[i].bits[k * gl[i].w + xx] = bm->pixel_mode == FT_PIXEL_MODE_MONO ? ((bm->buffer[k * bm->pitch + xx / 8] >> (7 - xx % 8)) & 1) * 255 : bm->buffer[k * bm->pitch + xx];
                }
                if (gl[i].x < l) l = gl[i].x; if (gl[i].y < t) t = gl[i].y;
                if (gl[i].x + gl[i].w > rr) rr = gl[i].x + gl[i].w; if (gl[i].y + gl[i].h > b) b = gl[i].y + gl[i].h;
            }
            pen += adv ? f32(rd32(adv + i * 4u)) : (float)f->glyph->metrics.horiAdvance / 64.0f / sy;
        } else pen += adv ? f32(rd32(adv + i * 4u)) : 0;
    }
    FT_Set_Transform(f, NULL, NULL);
    g_dwrun = (dwrun *)realloc(g_dwrun, sizeof(dwrun) * (size_t)(g_ndwrun + 1));
    r = &g_dwrun[g_ndwrun];
    memset(r, 0, sizeof *r);
    r->aliased = mode == 1;
    if (rr > l && b > t) {
        r->l = l; r->t = t; r->r = rr; r->b = b;
        r->cov = (uint8_t *)calloc((size_t)(rr - l) * (size_t)(b - t), 1);
        for (i = 0; i < n; i++) if (gl[i].bits) {
            int yy, xx;
            for (yy = 0; yy < gl[i].h; yy++) for (xx = 0; xx < gl[i].w; xx++) {
                uint8_t *d = &r->cov[(size_t)(gl[i].y + yy - t) * (size_t)(rr - l) + (size_t)(gl[i].x + xx - l)];
                unsigned v = *d + gl[i].bits[yy * gl[i].w + xx];
                *d = (uint8_t)(v > 255 ? 255 : v);
            }
        }
    }
    for (i = 0; i < n; i++) free(gl[i].bits);
    free(gl);
    wr64(out, dw_new(w, DW_ANALYSIS, (uint32_t)g_ndwrun++, 0));
    return 0;
}
/* IDWriteFactory::CreateGlyphRunAnalysis(run, pixelsPerDip, transform, renderingMode, measuringMode, baselineX, baselineY, analysis) */
static uint64_t dwf_CreateGlyphRunAnalysis(qwin *w, x64cpu *c, uint64_t *a) { return dw_analysis(w, c, A(1), A(3), xmm_float(c, 2), (int)(uint32_t)A(4), f32(A(6)), f32(A(7)), A(8)); }
/* IDWriteFactory2::CreateGlyphRunAnalysis(run, transform, renderingMode, measuringMode, gridFit, antialias, baselineX, baselineY, analysis) */
static uint64_t dwf_CreateGlyphRunAnalysis2(qwin *w, x64cpu *c, uint64_t *a) { return dw_analysis(w, c, A(1), A(2), 1.0f, (int)(uint32_t)A(3), f32(A(7)), f32(A(8)), A(9)); }
static uint64_t dwa_GetAlphaTextureBounds(qwin *w, x64cpu *c, uint64_t *a)
{
    dwrun *r = &g_dwrun[dw_id(A(0))];
    int want = (int)(uint32_t)A(1);                                    /* 0 ALIASED_1x1, 1 CLEARTYPE_3x1 */
    int has = r->cov != NULL && (want == 0 ? 1 : !r->aliased);
    wr32(A(2), has ? (uint32_t)r->l : 0); wr32(A(2) + 4, has ? (uint32_t)r->t : 0); wr32(A(2) + 8, has ? (uint32_t)r->r : 0); wr32(A(2) + 12, has ? (uint32_t)r->b : 0);
    return 0;
}
static uint64_t dwa_CreateAlphaTexture(qwin *w, x64cpu *c, uint64_t *a)
{
    dwrun *r = &g_dwrun[dw_id(A(0))];
    int bpp = (uint32_t)A(1) == 1 ? 3 : 1;
    int32_t l = (int32_t)rd32(A(2)), t = (int32_t)rd32(A(2) + 4), rr = (int32_t)rd32(A(2) + 8), b = (int32_t)rd32(A(2) + 12), x, y;
    uint64_t need = (uint64_t)(rr - l) * (uint64_t)(b - t) * (uint64_t)bpp;
    uint8_t *row;
    if (rr <= l || b <= t) return 0;
    if (A(4) < need) return 0x8007007Aull;                             /* E_NOT_SUFFICIENT_BUFFER */
    row = (uint8_t *)malloc((size_t)(rr - l) * (size_t)bpp);
    for (y = t; y < b; y++) {
        for (x = l; x < rr; x++) {
            uint8_t v = 0;
            if (r->cov && x >= r->l && x < r->r && y >= r->t && y < r->b) v = r->cov[(size_t)(y - r->t) * (size_t)(r->r - r->l) + (size_t)(x - r->l)];
            if (bpp == 3) { row[(x - l) * 3] = v; row[(x - l) * 3 + 1] = v; row[(x - l) * 3 + 2] = v; } else row[x - l] = v;
        }
        x64_write_mem(c, A(3) + (uint64_t)(y - t) * (uint64_t)(rr - l) * (uint64_t)bpp, row, (size_t)(rr - l) * (size_t)bpp);
    }
    free(row);
    return 0;
}
static uint64_t dwa_GetAlphaBlendParams(qwin *w, x64cpu *c, uint64_t *a) { if (A(2)) put_float(c, A(2), 1.8f); if (A(3)) put_float(c, A(3), 0.5f); if (A(4)) put_float(c, A(4), 0.0f); return 0; }
/* rendering params */
static uint64_t dwp_GetGamma(qwin *w, x64cpu *c, uint64_t *a) { ret_float(c, 1.8f); return 0; }
static uint64_t dwp_GetEnhancedContrast(qwin *w, x64cpu *c, uint64_t *a) { ret_float(c, 0.5f); return 0; }
static uint64_t dwp_GetClearTypeLevel(qwin *w, x64cpu *c, uint64_t *a) { ret_float(c, 0.0f); return 0; }
static uint64_t dwp_GetPixelGeometry(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t dwp_GetRenderingMode(qwin *w, x64cpu *c, uint64_t *a) { return 5; }   /* NATURAL_SYMMETRIC */

/* ---- collection, family, list */
/* a collection object's extra field: 0 the system collection, k + 1 the program's collection k */
static dwcoll *dw_coll(uint64_t o) { uint64_t k = rd64(o + 24); return k && k <= (uint64_t)g_ndwcc ? &g_dwcc[k - 1] : NULL; }
static uint64_t dwc_GetFontFamilyCount(qwin *w, x64cpu *c, uint64_t *a) { dwcoll *cc = dw_coll(A(0)); return cc ? (uint64_t)cc->n : (uint64_t)g_ndwsys; }
static uint64_t dwc_GetFontFamily(qwin *w, x64cpu *c, uint64_t *a)
{
    dwcoll *cc = dw_coll(A(0));
    if (A(1) >= (cc ? (uint64_t)cc->n : (uint64_t)g_ndwsys)) { wr64(A(2), 0); return 0x80070057ull; }
    wr64(A(2), dw_new(w, DW_FAMILY, cc ? (uint32_t)cc->fam[A(1)] : (uint32_t)A(1), 0));
    return 0;
}
static uint64_t dwc_FindFamilyName(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 t[128]; char n[128]; int i;
    dwcoll *cc = dw_coll(A(0));
    rdwstr(A(1), t, 128); w2a(n, t, 128);
    if (cc) { for (i = 0; i < cc->n && strcasecmp(g_dwfam[cc->fam[i]].name, n); i++) ; if (i == cc->n) i = -1; }
    else i = dw_family_of(n);
    wr32(A(2), i >= 0 ? (uint32_t)i : 0xFFFFFFFFu); wr32(A(3), i >= 0);
    return 0;
}
static uint64_t dwc_GetFontFromFontFace(qwin *w, x64cpu *c, uint64_t *a)
{
    int f = dw_font_of_face(A(1)), i, k;
    for (i = 0; i < g_ndwfam && f >= 0; i++) for (k = 0; k < g_dwfam[i].n; k++) if (g_dwfam[i].font[k] == f) { wr64(A(2), dw_new(w, DW_FONT, (uint32_t)f, (uint64_t)i << 32)); return 0; }
    wr64(A(2), 0);
    return 0x88985002ull;                                              /* DWRITE_E_NOFONT */
}
static uint64_t dwfam_GetFontCollection(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b[2] = { 0, A(1) }; return dwf_GetSystemFontCollection(w, c, b); }
static uint64_t dwfam_GetFontCount(qwin *w, x64cpu *c, uint64_t *a) { int k = dw_kind(A(0)); uint32_t fam = dw_id(A(0)); return k == DW_LIST ? (uint64_t)(uint32_t)rd64(A(0) + 24) : (uint64_t)g_dwfam[fam].n; }
static uint64_t dwfam_GetFont(qwin *w, x64cpu *c, uint64_t *a) { uint32_t fam = dw_id(A(0)); if (A(1) >= (uint64_t)g_dwfam[fam].n) { wr64(A(2), 0); return 0x80070057ull; } wr64(A(2), dw_new(w, DW_FONT, (uint32_t)g_dwfam[fam].font[A(1)], (uint64_t)fam << 32)); return 0; }
static uint64_t dwfam_GetFamilyNames(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), dw_strings(w, g_dwfam[dw_id(A(0))].name)); return 0; }
static uint64_t dwfam_GetFirstMatchingFont(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t fam = dw_id(A(0));
    int f = dw_match((int)fam, (int)(uint32_t)A(1), (int)(uint32_t)A(2), (int)(uint32_t)A(3));
    if (f < 0) { wr64(A(4), 0); return 0x88985002ull; }
    wr64(A(4), dw_new(w, DW_FONT, (uint32_t)f, ((uint64_t)fam << 32) | ((int)(uint32_t)A(1) >= 600 && g_dwf[f].weight < 600 ? 1 : 0) | ((uint32_t)A(3) && !g_dwf[f].italic ? 2 : 0)));   /* simulations */
    return 0;
}
static uint64_t dwfam_GetMatchingFonts(qwin *w, x64cpu *c, uint64_t *a) { uint32_t fam = dw_id(A(0)); wr64(A(4), dw_new(w, DW_LIST, fam, (uint64_t)g_dwfam[fam].n)); return 0; }

/* ---- font */
static int dw_font_idx(uint64_t o) { return (int)dw_id(o); }
static uint64_t dwfo_GetFontFamily(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), dw_new(w, DW_FAMILY, (uint32_t)(rd64(A(0) + 24) >> 32), 0)); return 0; }
static uint64_t dwfo_GetWeight(qwin *w, x64cpu *c, uint64_t *a) { int f = dw_font_idx(A(0)); return (rd64(A(0) + 24) & 1) ? 700 : (uint64_t)g_dwf[f].weight; }
static uint64_t dwfo_GetStretch(qwin *w, x64cpu *c, uint64_t *a) { return (uint64_t)g_dwf[dw_font_idx(A(0))].stretch; }
static uint64_t dwfo_GetStyle(qwin *w, x64cpu *c, uint64_t *a) { return (rd64(A(0) + 24) & 2) ? 2 : (uint64_t)g_dwf[dw_font_idx(A(0))].italic; }
static uint64_t dwfo_IsSymbolFont(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t dwfo_GetFaceNames(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), dw_strings(w, g_dwf[dw_font_idx(A(0))].style)); return 0; }
static uint64_t dwfo_GetInformationalStrings(qwin *w, x64cpu *c, uint64_t *a)
{
    dwfont *d = &g_dwf[dw_font_idx(A(0))];
    char full[160];
    const char *s = NULL;
    snprintf(full, sizeof full, "%s %s", d->family, d->style);
    switch ((uint32_t)A(1)) {
    case 11: case 13: s = d->family; break;                           /* WIN32 / PREFERRED family names */
    case 12: case 14: s = d->style; break;                            /* subfamily */
    case 16: s = full; break;                                         /* FULL_NAME */
    case 17: s = d->psname; break;                                    /* POSTSCRIPT_NAME */
    }
    wr64(A(2), s ? dw_strings(w, s) : 0); wr32(A(3), s != NULL);
    return 0;
}
static uint64_t dwfo_GetSimulations(qwin *w, x64cpu *c, uint64_t *a) { return rd64(A(0) + 24) & 3; }
static void dw_metrics(FT_Face f, uint64_t m, int v1)
{
    TT_OS2 *os2 = (TT_OS2 *)FT_Get_Sfnt_Table(f, FT_SFNT_OS2);
    TT_HoriHeader *hh = (TT_HoriHeader *)FT_Get_Sfnt_Table(f, FT_SFNT_HHEA);
    int asc = os2 && os2->usWinAscent ? os2->usWinAscent : f->ascender, desc = os2 && os2->usWinDescent ? os2->usWinDescent : -f->descender;
    int gap = hh ? hh->Line_Gap : 0;
    wr16(m, f->units_per_EM); wr16(m + 2, (uint32_t)asc); wr16(m + 4, (uint32_t)desc); wr16(m + 6, (uint32_t)gap);
    wr16(m + 8, os2 && os2->version >= 2 ? os2->sCapHeight : (uint32_t)(asc * 7 / 10)); wr16(m + 10, os2 && os2->version >= 2 ? os2->sxHeight : (uint32_t)(asc / 2));
    wr16(m + 12, (uint32_t)(int32_t)f->underline_position); wr16(m + 14, (uint32_t)f->underline_thickness);
    wr16(m + 16, os2 ? os2->yStrikeoutPosition : (uint32_t)(asc / 3)); wr16(m + 18, os2 ? os2->yStrikeoutSize : (uint32_t)f->underline_thickness);
    if (v1) {
        wr16(m + 20, (uint32_t)f->bbox.xMin); wr16(m + 22, (uint32_t)f->bbox.yMax); wr16(m + 24, (uint32_t)f->bbox.xMax); wr16(m + 26, (uint32_t)f->bbox.yMin);
        wr16(m + 28, os2 ? os2->ySubscriptXOffset : 0); wr16(m + 30, os2 ? os2->ySubscriptYOffset : 0); wr16(m + 32, os2 ? os2->ySubscriptXSize : 0); wr16(m + 34, os2 ? os2->ySubscriptYSize : 0);
        wr16(m + 36, os2 ? os2->ySuperscriptXOffset : 0); wr16(m + 38, os2 ? os2->ySuperscriptYOffset : 0); wr16(m + 40, os2 ? os2->ySuperscriptXSize : 0); wr16(m + 42, os2 ? os2->ySuperscriptYSize : 0);
        wr32(m + 44, os2 && (os2->fsSelection & 0x80) ? 1 : 0);
    }
}
static uint64_t dwfo_GetMetrics(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face(dw_font_idx(A(0))); if (f) dw_metrics(f, A(1), 0); return 0; }
static uint64_t dwfo_GetMetrics1(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face(dw_font_idx(A(0))); if (f) dw_metrics(f, A(1), 1); return 0; }
static uint64_t dwfo_HasCharacter(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face(dw_font_idx(A(0))); wr32(A(2), f && FT_Get_Char_Index(f, (FT_ULong)(uint32_t)A(1)) != 0); return 0; }
static uint64_t dwfo_CreateFontFace(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), dw_face_obj(w, dw_font_idx(A(0)), (uint32_t)(rd64(A(0) + 24) & 3))); return 0; }
static uint64_t dwfo_GetPanose(qwin *w, x64cpu *c, uint64_t *a) { int i; for (i = 0; i < 10; i++) x64_write_mem(c, A(1) + (uint64_t)i, "\0", 1); return 0; }
static uint64_t dwfo_IsMonospacedFont(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face(dw_font_idx(A(0))); return f && FT_IS_FIXED_WIDTH(f); }
static uint64_t dwfo_GetUnicodeRanges(qwin *w, x64cpu *c, uint64_t *a) { if (A(3)) wr32(A(3), 0); return 0x80004001ull; }

/* ---- localized strings */
static uint64_t dws_GetCount(qwin *w, x64cpu *c, uint64_t *a) { return 1; }
static uint64_t dws_FindLocaleName(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(2), 0); wr32(A(3), 1); return 0; }   /* every locale: the one string */
static uint64_t dws_GetLocaleNameLength(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(2), (uint32_t)strlen(g_dwstr[dw_id(A(0))].loc)); return 0; }
static uint64_t dws_GetLocaleName(qwin *w, x64cpu *c, uint64_t *a) { wchar16 t[16]; a2w(t, g_dwstr[dw_id(A(0))].loc, 16); if (A(3) <= (uint64_t)wlen16(t)) return 0x8007007Aull; wrwstr(A(2), t, (int)A(3)); return 0; }
static uint64_t dws_GetStringLength(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(2), (uint32_t)strlen(g_dwstr[dw_id(A(0))].s)); return 0; }
static uint64_t dws_GetString(qwin *w, x64cpu *c, uint64_t *a) { wchar16 t[160]; a2w(t, g_dwstr[dw_id(A(0))].s, 160); if (A(3) <= (uint64_t)wlen16(t)) return 0x8007007Aull; wrwstr(A(2), t, (int)A(3)); return 0; }

/* ---- font face */
static uint64_t dwff_GetType(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face_of_obj(A(0)); return f && FT_HAS_GLYPH_NAMES(f) && FT_Get_Sfnt_Table(f, FT_SFNT_PCLT) ? 1 : 1; }   /* TRUETYPE (CFF would be 0) */
static uint64_t dwff_GetFiles(qwin *w, x64cpu *c, uint64_t *a)
{
    if (!A(2)) { wr32(A(1), 1); return 0; }
    wr64(A(2), dw_new(w, DW_FILE, (uint32_t)dw_file_new(dw_font_of_face(A(0)), 0, NULL, 0), 0));
    wr32(A(1), 1);
    return 0;
}
static uint64_t dwff_GetIndex(qwin *w, x64cpu *c, uint64_t *a) { int f = dw_font_of_face(A(0)); return f >= 0 ? (uint64_t)g_dwf[f].index : 0; }
static uint64_t dwff_GetSimulations(qwin *w, x64cpu *c, uint64_t *a) { return g_dwface[dw_id(A(0))].sims; }
static uint64_t dwff_GetMetrics(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face_of_obj(A(0)); if (f) dw_metrics(f, A(1), 0); return 0; }
static uint64_t dwff_GetMetrics1(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face_of_obj(A(0)); if (f) dw_metrics(f, A(1), 1); return 0; }
static uint64_t dwff_GetGdiMetrics(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face_of_obj(A(0)); if (f) dw_metrics(f, A(4), 0); return 0; }
static uint64_t dwff_GetGdiMetrics1(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face_of_obj(A(0)); if (f) dw_metrics(f, A(4), 1); return 0; }
static uint64_t dwff_GetGlyphCount(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face_of_obj(A(0)); return f ? (uint64_t)f->num_glyphs : 0; }
static void dw_glyph_metrics(FT_Face f, uint32_t g, uint64_t m)
{
    TT_OS2 *os2 = (TT_OS2 *)FT_Get_Sfnt_Table(f, FT_SFNT_OS2);
    int asc = os2 && os2->usWinAscent ? os2->usWinAscent : f->ascender, desc = os2 && os2->usWinDescent ? os2->usWinDescent : -f->descender;
    if (FT_Load_Glyph(f, g, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP)) { int i; for (i = 0; i < 28; i += 4) wr32(m + (uint64_t)i, 0); return; }
    {   FT_Glyph_Metrics *gm = &f->glyph->metrics;
        int32_t adv = (int32_t)gm->horiAdvance, lsb = (int32_t)gm->horiBearingX, wdt = (int32_t)gm->width, top = (int32_t)gm->horiBearingY, hgt = (int32_t)gm->height;
        wr32(m, (uint32_t)lsb); wr32(m + 4, (uint32_t)adv); wr32(m + 8, (uint32_t)(adv - lsb - wdt));
        wr32(m + 12, (uint32_t)(asc - top)); wr32(m + 16, (uint32_t)(asc + desc)); wr32(m + 20, (uint32_t)(asc + desc - (asc - top) - hgt)); wr32(m + 24, (uint32_t)asc); }
}
static uint64_t dwff_GetDesignGlyphMetrics(qwin *w, x64cpu *c, uint64_t *a)
{
    FT_Face f = dw_face_of_obj(A(0)); uint32_t i;
    if (!f) return 0x80070057ull;
    for (i = 0; i < (uint32_t)A(2); i++) dw_glyph_metrics(f, rd32(A(1) + i * 2u) & 0xFFFF, A(3) + i * 28u);
    return 0;
}
static uint64_t dwff_GetGdiGlyphMetrics(qwin *w, x64cpu *c, uint64_t *a)
{   /* (emSize, ppd, transform, useGdiNatural, indices, count, metrics, sideways) */
    FT_Face f = dw_face_of_obj(A(0)); uint32_t i;
    if (!f) return 0x80070057ull;
    for (i = 0; i < (uint32_t)A(6); i++) dw_glyph_metrics(f, rd32(A(5) + i * 2u) & 0xFFFF, A(7) + i * 28u);
    return 0;
}
static uint64_t dwff_GetGlyphIndices(qwin *w, x64cpu *c, uint64_t *a)
{
    FT_Face f = dw_face_of_obj(A(0)); uint32_t i;
    for (i = 0; i < (uint32_t)A(2); i++) wr16(A(3) + i * 2u, f ? FT_Get_Char_Index(f, rd32(A(1) + i * 4u)) : 0);
    return 0;
}
static uint64_t dwff_TryGetFontTable(qwin *w, x64cpu *c, uint64_t *a)
{
    FT_Face f = dw_face_of_obj(A(0));
    uint32_t t = (uint32_t)A(1);
    FT_ULong tag = ((FT_ULong)(t & 0xFF) << 24) | ((FT_ULong)((t >> 8) & 0xFF) << 16) | ((FT_ULong)((t >> 16) & 0xFF) << 8) | ((t >> 24) & 0xFF), len = 0;
    uint8_t *buf;
    uint64_t mem;
    wr64(A(2), 0); wr32(A(3), 0); wr64(A(4), 0); wr32(A(5), 0);
    if (!f || FT_Load_Sfnt_Table(f, tag, 0, NULL, &len) || !len) return 0;
    if (!(buf = (uint8_t *)malloc(len))) return 0x8007000Eull;
    FT_Load_Sfnt_Table(f, tag, 0, buf, &len);
    {   uint64_t b[4] = { 0, (len + 0xFFF) & ~0xFFFull, 0x3000, 0x04 }; mem = k_VirtualAlloc(w, c, b); }
    if (mem) x64_write_mem(c, mem, buf, len);
    free(buf);
    if (!mem) return 0x8007000Eull;
    wr64(A(2), mem); wr32(A(3), (uint32_t)len); wr64(A(4), mem); wr32(A(5), 1);
    return 0;
}
static uint64_t dwff_ReleaseFontTable(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) { uint64_t b[3] = { A(1), 0, 0x8000 }; k_VirtualFree(w, c, b); } return 0; }
/* outlines to the program's ID2D1SimplifiedGeometrySink: SetFillMode 3, BeginFigure 5, AddLines 6, AddBeziers 7, EndFigure 8 */
typedef struct { qwin *w; uint64_t sink, pts; float sx, sy, ox, oy; int open; FT_Vector last; } dwsink;
static void sink_call(dwsink *s, int slot, int n, uint64_t a1, uint64_t a2) { uint64_t args[3] = { s->sink, a1, a2 }; call64(s->w, rd64(rd64(s->sink) + (uint64_t)slot * 8u), n, args); }
static uint64_t sink_pt(dwsink *s, const FT_Vector *v) { float x = s->ox + (float)v->x * s->sx, y = s->oy - (float)v->y * s->sy; uint32_t bx, by; memcpy(&bx, &x, 4); memcpy(&by, &y, 4); return (uint64_t)bx | ((uint64_t)by << 32); }
static int sk_move(const FT_Vector *to, void *u) { dwsink *s = (dwsink *)u; if (s->open) sink_call(s, 8, 2, 1, 0); sink_call(s, 5, 3, sink_pt(s, to), 0); s->open = 1; s->last = *to; return 0; }
static int sk_line(const FT_Vector *to, void *u) { dwsink *s = (dwsink *)u; wr64(s->pts, sink_pt(s, to)); sink_call(s, 6, 3, s->pts, 1); s->last = *to; return 0; }
static int sk_cubic(const FT_Vector *c1, const FT_Vector *c2, const FT_Vector *to, void *u)
{
    dwsink *s = (dwsink *)u;
    wr64(s->pts, sink_pt(s, c1)); wr64(s->pts + 8, sink_pt(s, c2)); wr64(s->pts + 16, sink_pt(s, to));
    sink_call(s, 7, 3, s->pts, 1);
    s->last = *to;
    return 0;
}
static int sk_conic(const FT_Vector *c1, const FT_Vector *to, void *u)
{
    dwsink *s = (dwsink *)u;
    FT_Vector a = { s->last.x + (c1->x - s->last.x) * 2 / 3, s->last.y + (c1->y - s->last.y) * 2 / 3 }, b = { to->x + (c1->x - to->x) * 2 / 3, to->y + (c1->y - to->y) * 2 / 3 };
    return sk_cubic(&a, &b, to, u);
}
static uint64_t dwff_GetGlyphRunOutline(qwin *w, x64cpu *c, uint64_t *a)
{   /* (emSize, indices, advances, offsets, count, sideways, rtl, sink) */
    FT_Face f = dw_face_of_obj(A(0));
    float em = xmm_float(c, 1), pen = 0;
    uint32_t i, n = (uint32_t)A(5);
    FT_Outline_Funcs fn = { sk_move, sk_line, sk_conic, sk_cubic, 0, 0 };
    dwsink s;
    if (!f) return 0x80070057ull;
    s.w = w; s.sink = A(8); s.pts = tmp32(w, 32); s.open = 0;
    s.sx = s.sy = em / (float)f->units_per_EM;
    {   uint64_t args[2] = { s.sink, 1 }; call64(w, rd64(rd64(s.sink) + 3 * 8u), 2, args); }   /* SetFillMode(WINDING) */
    for (i = 0; i < n; i++) {
        uint32_t g = rd32(A(2) + i * 2u) & 0xFFFF;
        float ox = A(4) ? f32(rd32(A(4) + i * 8u)) : 0, oy = A(4) ? f32(rd32(A(4) + i * 8u + 4)) : 0;
        if (FT_Load_Glyph(f, g, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP)) continue;
        s.ox = ((uint32_t)A(7) ? -pen : pen) + ox; s.oy = -oy;
        if (f->glyph->format == FT_GLYPH_FORMAT_OUTLINE) { s.open = 0; FT_Outline_Decompose(&f->glyph->outline, &fn, &s); if (s.open) sink_call(&s, 8, 2, 1, 0); }
        pen += A(3) ? f32(rd32(A(3) + i * 4u)) : (float)f->glyph->metrics.horiAdvance * s.sx;
    }
    tfree(w, (uint32_t)s.pts);
    return 0;
}
static uint64_t dwff_GetRecommendedRenderingMode(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(5), 5); return 0; }
static uint64_t dwff_GetRecommendedRenderingMode1(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(7), 5); return 0; }   /* (em, dpiX, dpiY, transform, sideways, threshold, measuring, mode*) */
static uint64_t dwff_GetRecommendedRenderingMode2(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(8), 5); if (A(9)) wr32(A(9), 1); return 0; }   /* ..., params, mode*, gridFit* */
static uint64_t dwff_GetCaretMetrics(qwin *w, x64cpu *c, uint64_t *a) { wr16(A(1), 1); wr16(A(1) + 2, 0); wr16(A(1) + 4, 0); return 0; }
static uint64_t dwff_GetDesignGlyphAdvances(qwin *w, x64cpu *c, uint64_t *a)
{   /* (count, indices, advances, sideways) */
    FT_Face f = dw_face_of_obj(A(0)); uint32_t i;
    for (i = 0; i < (uint32_t)A(1); i++) wr32(A(3) + i * 4u, f && !FT_Load_Glyph(f, rd32(A(2) + i * 2u) & 0xFFFF, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP) ? (uint32_t)f->glyph->metrics.horiAdvance : 0);
    return 0;
}
static uint64_t dwff_GetGdiGlyphAdvances(qwin *w, x64cpu *c, uint64_t *a)
{   /* (em, ppd, transform, natural, sideways, count, indices, advances) */
    FT_Face f = dw_face_of_obj(A(0)); uint32_t i;
    for (i = 0; i < (uint32_t)A(6); i++) wr32(A(8) + i * 4u, f && !FT_Load_Glyph(f, rd32(A(7) + i * 2u) & 0xFFFF, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP) ? (uint32_t)f->glyph->metrics.horiAdvance : 0);
    return 0;
}
static uint64_t dwff_GetKerningPairAdjustments(qwin *w, x64cpu *c, uint64_t *a) { uint32_t i; for (i = 0; i < (uint32_t)A(1); i++) wr32(A(3) + i * 4u, 0); return 0; }
static uint64_t dwff_GetVerticalGlyphVariants(qwin *w, x64cpu *c, uint64_t *a) { uint32_t i; for (i = 0; i < (uint32_t)A(1); i++) wr16(A(3) + i * 2u, rd32(A(2) + i * 2u) & 0xFFFF); return 0; }
static uint64_t dwff_IsMonospacedFont(qwin *w, x64cpu *c, uint64_t *a) { FT_Face f = dw_face_of_obj(A(0)); return f && FT_IS_FIXED_WIDTH(f); }

/* ---- files, our loader, streams */
static uint64_t dwfi_GetReferenceKey(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t k = tmp32(w, 4), fi = dw_id(A(0));
    wr32(k, (uint32_t)(g_dwfile[fi].font >= 0 ? g_dwfile[fi].font : 0));
    wr64(A(1), k); wr32(A(2), 4);
    return 0;
}
static uint64_t dwfi_GetLoader(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t fi = dw_id(A(0));
    if (g_dwfile[fi].loader) { wr64(A(1), g_dwfile[fi].loader); return 0; }
    if (!g_dwloader) g_dwloader = dw_new(w, DW_LOADER, 0, 0);
    wr64(A(1), g_dwloader);
    return 0;
}
static uint64_t dwfi_Analyze(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 1); wr32(A(2), 2); wr32(A(3), 1); wr32(A(4), 1); return 0; }   /* TRUETYPE file, TRUETYPE face, 1 face */
static int dw_key_font(uint64_t key) { return (int)rd32(key); }
static uint64_t dwl_CreateStreamFromKey(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(3), dw_new(w, DW_STREAM, (uint32_t)dw_key_font(A(1)), 0)); return 0; }
static const char *dw_font_file(int f) { return f >= 0 && f < g_ndwf ? g_dwf[f].path : NULL; }
static uint64_t dwl_GetFilePathLengthFromKey(qwin *w, x64cpu *c, uint64_t *a) { const char *p = dw_font_file(dw_key_font(A(1))); wr32(A(3), p ? (uint32_t)strlen(p) + 3 : 0); return 0; }
static uint64_t dwl_GetFilePathFromKey(qwin *w, x64cpu *c, uint64_t *a)
{   /* the host path as a Windows path on drive Z: */
    const char *p = dw_font_file(dw_key_font(A(1)));
    char win[1100]; wchar16 t[1100]; size_t i;
    if (!p) return 0x80070057ull;
    snprintf(win, sizeof win, "Z:%s", p);
    for (i = 0; win[i]; i++) if (win[i] == '/') win[i] = '\\';
    a2w(t, win, 1100);
    if (A(4) <= (uint64_t)wlen16(t)) return 0x8007007Aull;
    wrwstr(A(3), t, (int)A(4));
    return 0;
}
static uint64_t dwl_GetLastWriteTimeFromKey(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(3), 132000000000000000ull); return 0; }
/* streams: the whole file mapped once into the program's memory */
static uint64_t dw_stream_mem(qwin *w, x64cpu *c, int f, uint64_t *size)
{
    dwfont *d = &g_dwf[f];
    static uint64_t *mapped; static int nmapped;
    if (nmapped <= f) { mapped = (uint64_t *)realloc(mapped, sizeof(uint64_t) * (size_t)(f + 1)); memset(mapped + nmapped, 0, sizeof(uint64_t) * (size_t)(f + 1 - nmapped)); nmapped = f + 1; }
    if (!mapped[f]) {
        uint8_t *buf = NULL; size_t n = 0;
        if (d->mem) { buf = d->mem; n = d->memlen; }
        else { FILE *fp = fopen(d->path, "rb"); if (fp) { fseek(fp, 0, SEEK_END); n = (size_t)ftell(fp); fseek(fp, 0, SEEK_SET); buf = (uint8_t *)malloc(n); if (buf && fread(buf, 1, n, fp) != n) n = 0; fclose(fp); } }
        if (buf && n) { uint64_t b[4] = { 0, (n + 0xFFF) & ~0xFFFull, 0x3000, 0x04 }; mapped[f] = k_VirtualAlloc(w, c, b); if (mapped[f]) x64_write_mem(c, mapped[f], buf, n); wr64(mapped[f] + ((n + 0xFFF) & ~0xFFFull) - 8, n); }
        if (buf && !d->mem) free(buf);
        if (!mapped[f]) return 0;
        *size = n;
        d->memlen = n;
    }
    *size = d->memlen;
    return mapped[f];
}
static uint64_t dwst_ReadFileFragment(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t size = 0, m = dw_stream_mem(w, c, (int)dw_id(A(0)), &size);
    if (!m || A(2) + A(3) > size) { wr64(A(1), 0); wr64(A(4), 0); return 0x80004005ull; }
    wr64(A(1), m + A(2)); wr64(A(4), 0);
    return 0;
}
static uint64_t dwst_GetFileSize(qwin *w, x64cpu *c, uint64_t *a) { uint64_t size = 0; dw_stream_mem(w, c, (int)dw_id(A(0)), &size); wr64(A(1), size); return 0; }
static uint64_t dwst_GetLastWriteTime(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 132000000000000000ull); return 0; }

/* ---- GDI interop: LOGFONTW { height, width, escapement, orientation, weight, italic, underline, strikeout, charset, ..., faceName[32] at 28 } */
static int dw_family_or_default(const char *n)
{
    int f = dw_family_of(n);
    if (f < 0) f = dw_family_of("Segoe UI");
    if (f < 0) f = dw_family_of("DejaVu Sans");
    if (f < 0 && g_ndwfam) f = 0;
    return f;
}
static uint64_t dwg_CreateFontFromLOGFONT(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 t[32]; char n[64]; int fam, f, weight = (int)rd32(A(1) + 16), italic = (int)(rd32(A(1) + 20) & 0xFF);
    rdwstr(A(1) + 28, t, 32); w2a(n, t, 64);
    fam = dw_family_or_default(n);
    f = fam >= 0 ? dw_match(fam, weight ? weight : 400, 5, italic ? 2 : 0) : -1;
    if (f < 0) { wr64(A(2), 0); return 0x88985002ull; }
    wr64(A(2), dw_new(w, DW_FONT, (uint32_t)f, (uint64_t)fam << 32));
    return 0;
}
static void dw_logfont(qwin *w, x64cpu *c, int f, uint64_t lf)
{
    wchar16 t[32]; int i;
    for (i = 0; i < 92; i += 4) wr32(lf + (uint64_t)i, 0);
    wr32(lf + 16, (uint32_t)g_dwf[f].weight); x64_write_mem(c, lf + 20, g_dwf[f].italic ? "\1" : "\0", 1);
    x64_write_mem(c, lf + 23, "\1", 1);                                /* DEFAULT_CHARSET */
    a2w(t, g_dwf[f].family, 32);
    wrwstr(lf + 28, t, 32);
}
static uint64_t dwg_ConvertFontToLOGFONT(qwin *w, x64cpu *c, uint64_t *a) { dw_logfont(w, c, dw_font_idx(A(1)), A(2)); if (A(3)) wr32(A(3), 0); return 0; }
static uint64_t dwg_ConvertFontFaceToLOGFONT(qwin *w, x64cpu *c, uint64_t *a) { int f = dw_font_of_face(A(1)); if (f < 0) return 0x80070057ull; dw_logfont(w, c, f, A(2)); return 0; }

/* ---- font fallback: MapCharacters(source, position, length, collection, family, weight, style, stretch, mappedLength*, font**, scale*) */
static uint64_t dwfb_MapCharacters(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t src = A(1), cell = tmp32(w, 16), args[4];
    uint32_t pos = (uint32_t)A(2), len = (uint32_t)A(3), n, i, k;
    uint64_t text;
    wchar16 base[128]; char bn[128];
    int fam = -1, f = -1;
    args[0] = src; args[1] = pos; args[2] = cell; args[3] = cell + 8;
    call64(w, rd64(rd64(src) + 3 * 8u), 4, args);                      /* GetTextAtPosition */
    text = rd64(cell); n = rd32(cell + 8);
    if (n > len) n = len;
    if (A(5)) { rdwstr(A(5), base, 128); w2a(bn, base, 128); fam = dw_family_of(bn); }
    put_float(c, A(11), 1.0f);
    if (!text || !n) { wr32(A(9), len); wr64(A(10), 0); return 0; }
    {   uint32_t ch = rd32(text) & 0xFFFF;
        if (ch >= 0xD800 && ch < 0xDC00 && n > 1) ch = 0x10000 + ((ch - 0xD800) << 10) + ((rd32(text + 2) & 0xFFFF) - 0xDC00);
        if (fam >= 0) { int m = dw_match(fam, (int)(uint32_t)A(6), (int)(uint32_t)A(8), (int)(uint32_t)A(7)); if (m >= 0 && dw_face(m) && FT_Get_Char_Index(dw_face(m), ch)) f = m; }
        for (k = 0; f < 0 && k < (uint32_t)g_ndwfam; k++) {
            int m = dw_match((int)k, (int)(uint32_t)A(6), (int)(uint32_t)A(8), (int)(uint32_t)A(7));
            if (m >= 0 && dw_face(m) && FT_Get_Char_Index(dw_face(m), ch)) { f = m; fam = (int)k; }
        }
    }
    if (f < 0) { wr32(A(9), 1); wr64(A(10), 0); return 0; }
    for (i = 1; i < n; i++) { uint32_t ch = rd32(text + i * 2u) & 0xFFFF; if (ch >= 0xD800 && ch < 0xE000) continue; if (!FT_Get_Char_Index(dw_face(f), ch)) break; }
    wr32(A(9), i);
    wr64(A(10), dw_new(w, DW_FONT, (uint32_t)f, (uint64_t)fam << 32));
    return 0;
}

static void dw_vtables(qwin *w)
{
    static const struct { int kind; int n; w64fn f[40]; } t[] = {
        { DW_FACTORY, 37, { dwf_GetSystemFontCollection, dwf_CreateCustomFontCollection, dwf_RegisterLoader, dwf_RegisterLoader, dwf_CreateFontFileReference, dwf_CreateCustomFontFileReference,
            dwf_CreateFontFace, dwf_CreateRenderingParams, dwf_CreateMonitorRenderingParams, dwf_CreateCustomRenderingParams0, dwf_RegisterLoader, dwf_RegisterLoader,
            dw_notimpl, dw_notimpl, dwf_GetGdiInterop, dw_notimpl, dw_notimpl, dw_notimpl, dw_notimpl, dwf_CreateNumberSubstitution, dwf_CreateGlyphRunAnalysis,
            dwf_GetEudcFontCollection, dwf_CreateCustomRenderingParams1, dwf_GetSystemFontFallback, dw_notimpl, dw_notimpl, dwf_CreateCustomRenderingParams2, dwf_CreateGlyphRunAnalysis2,
            /* IDWriteFactory3: CreateGlyphRunAnalysis, CreateCustomRenderingParams, CreateFontFaceReference (file), (path),
               GetSystemFontSet, CreateFontSetBuilder, CreateFontCollectionFromFontSet, GetSystemFontCollection, GetFontDownloadQueue */
            dw_notimpl, dw_notimpl, dwf_notimpl_out4, dwf_notimpl_out5, dwf_notimpl_out1, dwf_notimpl_out1, dwf_notimpl_out2, dwf_notimpl_out2, dwf_notimpl_out1 } },
        { DW_COLL, 4, { dwc_GetFontFamilyCount, dwc_GetFontFamily, dwc_FindFamilyName, dwc_GetFontFromFontFace } },
        { DW_FAMILY, 6, { dwfam_GetFontCollection, dwfam_GetFontCount, dwfam_GetFont, dwfam_GetFamilyNames, dwfam_GetFirstMatchingFont, dwfam_GetMatchingFonts } },
        { DW_LIST, 3, { dwfam_GetFontCollection, dwfam_GetFontCount, dwfam_GetFont } },
        { DW_FONT, 16, { dwfo_GetFontFamily, dwfo_GetWeight, dwfo_GetStretch, dwfo_GetStyle, dwfo_IsSymbolFont, dwfo_GetFaceNames, dwfo_GetInformationalStrings,
            dwfo_GetSimulations, dwfo_GetMetrics, dwfo_HasCharacter, dwfo_CreateFontFace, dwfo_GetMetrics1, dwfo_GetPanose, dwfo_GetUnicodeRanges, dwfo_IsMonospacedFont, dw_zero } },
        { DW_STRS, 6, { dws_GetCount, dws_FindLocaleName, dws_GetLocaleNameLength, dws_GetLocaleName, dws_GetStringLength, dws_GetString } },
        { DW_FACE, 32, { dwff_GetType, dwff_GetFiles, dwff_GetIndex, dwff_GetSimulations, dwfo_IsSymbolFont, dwff_GetMetrics, dwff_GetGlyphCount, dwff_GetDesignGlyphMetrics,
            dwff_GetGlyphIndices, dwff_TryGetFontTable, dwff_ReleaseFontTable, dwff_GetGlyphRunOutline, dwff_GetRecommendedRenderingMode, dwff_GetGdiMetrics, dwff_GetGdiGlyphMetrics,
            dwff_GetMetrics1, dwff_GetGdiMetrics1, dwff_GetCaretMetrics, dwfo_GetUnicodeRanges, dwff_IsMonospacedFont, dwff_GetDesignGlyphAdvances, dwff_GetGdiGlyphAdvances,
            dwff_GetKerningPairAdjustments, dw_zero, dwff_GetRecommendedRenderingMode1, dwff_GetVerticalGlyphVariants, dw_zero,
            dw_zero, dw_zero, dw_zero, dw_notimpl, dwff_GetRecommendedRenderingMode2 } },
        { DW_FILE, 3, { dwfi_GetReferenceKey, dwfi_GetLoader, dwfi_Analyze } },
        { DW_LOADER, 4, { dwl_CreateStreamFromKey, dwl_GetFilePathLengthFromKey, dwl_GetFilePathFromKey, dwl_GetLastWriteTimeFromKey } },
        { DW_STREAM, 4, { dwst_ReadFileFragment, dw_zero, dwst_GetFileSize, dwst_GetLastWriteTime } },
        { DW_ANALYSIS, 3, { dwa_GetAlphaTextureBounds, dwa_CreateAlphaTexture, dwa_GetAlphaBlendParams } },
        { DW_PARAMS, 5, { dwp_GetGamma, dwp_GetEnhancedContrast, dwp_GetClearTypeLevel, dwp_GetPixelGeometry, dwp_GetRenderingMode } },
        { DW_GDI, 5, { dwg_CreateFontFromLOGFONT, dwg_ConvertFontToLOGFONT, dwg_ConvertFontFaceToLOGFONT, dw_notimpl, dw_notimpl } },
        { DW_FALLBACK, 1, { dwfb_MapCharacters } },
        { DW_NUMSUB, 0, { NULL } },
    };
    static const w64fn unk[3] = { dw_QueryInterface, dw_AddRef, dw_Release };
    unsigned i;
    int k;
    if (g_dwvt[DW_FACTORY]) return;
    for (i = 0; i < sizeof t / sizeof t[0]; i++) {
        uint32_t v = tmp32(w, (uint32_t)(3 + t[i].n) * 8u);
        char nm[48];
        for (k = 0; k < 3; k++) { snprintf(nm, sizeof nm, "dwrite%d.%d", t[i].kind, k); wr64(v + (uint32_t)k * 8u, stub_fn(w, nm, unk[k])); }
        for (k = 0; k < t[i].n; k++) { snprintf(nm, sizeof nm, "dwrite%d.%d", t[i].kind, 3 + k); wr64(v + (uint32_t)(3 + k) * 8u, stub_fn(w, nm, t[i].f[k])); }
        g_dwvt[t[i].kind] = v;
    }
}
/* DWriteCreateFactory(type, riid, factory**) */
static uint64_t dw_DWriteCreateFactory(qwin *w, x64cpu *c, uint64_t *a)
{
    static uint64_t factory;
    if (!dw_init()) { wr64(A(2), 0); return 0x80004005ull; }
    if (!factory) factory = dw_new(w, DW_FACTORY, 0, 0);
    {   uint64_t q[3] = { factory, A(1), A(2) }; return dw_QueryInterface(w, c, q); }
}
#else
static uint64_t dw_DWriteCreateFactory(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(2), 0); qw_log(w, "DirectWrite: built without FreeType"); return 0x80004005ull; }
#endif
