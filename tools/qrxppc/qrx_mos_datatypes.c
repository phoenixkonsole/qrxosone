/*
 * QRXMorphOS: datatypes.library.
 *
 * What MorphOS programs ask of it most is the type of a file: a file manager
 * (EasyFiles) shows "ILBM picture", "AmigaGuide document"..., and Hollywood
 * applets (MorphOS-CDPlayer) do not start without the library.  This one
 * recognizes files by their first bytes and their name (ObtainDataTypeA on a
 * lock or on memory) and answers with a struct DataType as the system's
 * descriptors would: name, base name, group and ID.  GetDTString gives the
 * group names.  Datatype objects (NewDTObjectA) are not made: the call fails
 * cleanly, as when no datatype fits; programs then load pictures themselves.
 * (QRXOS3 has its own datatypes.library for pictures, qrx_os3_bridge.c; it is
 * opened before this one.)
 */
#include "qrx_mos.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define MEMF_CLEAR (1u << 16)

#define ID4(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
#define GID_SYSTEM ID4('s', 'y', 's', 't')
#define GID_TEXT ID4('t', 'e', 'x', 't')
#define GID_DOCUMENT ID4('d', 'o', 'c', 'u')
#define GID_SOUND ID4('s', 'o', 'u', 'n')
#define GID_MUSIC ID4('m', 'u', 's', 'i')
#define GID_PICTURE ID4('p', 'i', 'c', 't')
#define GID_ANIMATION ID4('a', 'n', 'i', 'm')
#define GID_MOVIE ID4('m', 'o', 'v', 'i')
#define GID_INSTRUMENT ID4('i', 'n', 's', 't')

#define DTST_RAM 1
#define DTST_FILE 2
#define DTST_MEMORY 5
#define DTA_SourceSize 0x80001003u   /* DTA_Dummy + 3 (memory sources) */

#define DTF_BINARY 0
#define DTF_ASCII 1
#define DTF_IFF 2
#define DTF_MISC 3

#define DT_MAGIC 0x51445454u          /* 'QDTT': a DataType made here */

typedef struct {
    const char *name, *base;
    uint32_t group, id;
    uint16_t flags;
    const char *ext;                  /* ";"-separated, lower case */
} dtype_t;

/* order: the first that fits wins; the name-only ones come after the signatures */
static const dtype_t types[] = {
    { "directory", "directory", GID_SYSTEM, ID4('d', 'i', 'r', ' '), DTF_MISC, "" },
    { "ILBM", "ilbm", GID_PICTURE, ID4('i', 'l', 'b', 'm'), DTF_IFF, "iff;ilbm;lbm" },
    { "ANIM", "anim", GID_ANIMATION, ID4('a', 'n', 'i', 'm'), DTF_IFF, "anim" },
    { "8SVX", "8svx", GID_SOUND, ID4('8', 's', 'v', 'x'), DTF_IFF, "8svx;iff" },
    { "AIFF", "aiff", GID_SOUND, ID4('a', 'i', 'f', 'f'), DTF_IFF, "aiff;aif" },
    { "FTXT", "ftxt", GID_TEXT, ID4('f', 't', 'x', 't'), DTF_IFF, "" },
    { "PNG", "png", GID_PICTURE, ID4('p', 'n', 'g', ' '), DTF_BINARY, "png" },
    { "JPEG", "jpeg", GID_PICTURE, ID4('j', 'p', 'e', 'g'), DTF_BINARY, "jpg;jpeg;jfif" },
    { "GIF", "gif", GID_PICTURE, ID4('g', 'i', 'f', ' '), DTF_BINARY, "gif" },
    { "BMP", "bmp", GID_PICTURE, ID4('b', 'm', 'p', ' '), DTF_BINARY, "bmp" },
    { "WebP", "webp", GID_PICTURE, ID4('w', 'e', 'b', 'p'), DTF_BINARY, "webp" },
    { "TIFF", "tiff", GID_PICTURE, ID4('t', 'i', 'f', 'f'), DTF_BINARY, "tif;tiff" },
    { "ICO", "ico", GID_PICTURE, ID4('i', 'c', 'o', ' '), DTF_BINARY, "ico" },
    { "SVG", "svg", GID_PICTURE, ID4('s', 'v', 'g', ' '), DTF_ASCII, "svg" },
    { "WAVE", "wave", GID_SOUND, ID4('w', 'a', 'v', 'e'), DTF_BINARY, "wav" },
    { "MP3", "mp3", GID_SOUND, ID4('m', 'p', '3', ' '), DTF_BINARY, "mp3" },
    { "Ogg Vorbis", "ogg", GID_SOUND, ID4('o', 'g', 'g', ' '), DTF_BINARY, "ogg;oga" },
    { "FLAC", "flac", GID_SOUND, ID4('f', 'l', 'a', 'c'), DTF_BINARY, "flac" },
    { "Protracker", "mod", GID_MUSIC, ID4('m', 'o', 'd', ' '), DTF_BINARY, "mod" },
    { "MIDI", "midi", GID_MUSIC, ID4('m', 'i', 'd', 'i'), DTF_BINARY, "mid;midi" },
    { "AVI", "avi", GID_MOVIE, ID4('a', 'v', 'i', ' '), DTF_BINARY, "avi" },
    { "MPEG-4", "mp4", GID_MOVIE, ID4('m', 'p', '4', ' '), DTF_BINARY, "mp4;m4v;mov" },
    { "PDF", "pdf", GID_DOCUMENT, ID4('p', 'd', 'f', ' '), DTF_BINARY, "pdf" },
    { "AmigaGuide", "amigaguide", GID_DOCUMENT, ID4('a', 'g', 'u', 'i'), DTF_ASCII, "guide" },
    { "HTML", "html", GID_DOCUMENT, ID4('h', 't', 'm', 'l'), DTF_ASCII, "html;htm" },
    { "LhA", "lha", GID_SYSTEM, ID4('l', 'h', 'a', ' '), DTF_BINARY, "lha;lzh" },
    { "Zip", "zip", GID_SYSTEM, ID4('z', 'i', 'p', ' '), DTF_BINARY, "zip" },
    { "Executable", "exe", GID_SYSTEM, ID4('e', 'x', 'e', ' '), DTF_BINARY, "" },
    { "Icon", "info", GID_SYSTEM, ID4('i', 'n', 'f', 'o'), DTF_BINARY, "info" },
    { "Font", "font", GID_SYSTEM, ID4('f', 'o', 'n', 't'), DTF_BINARY, "font;ttf;otf" },
    { "Catalog", "catalog", GID_SYSTEM, ID4('c', 't', 'l', 'g'), DTF_IFF, "catalog" },
    { "ascii", "ascii", GID_TEXT, ID4('a', 's', 'c', 'i'), DTF_ASCII, "txt;readme;doc;c;h;s;asm;md;rexx" },
    { "binary", "binary", GID_SYSTEM, ID4('b', 'i', 'n', 'a'), DTF_BINARY, "" },
};
#define NTYPES (sizeof(types) / sizeof(types[0]))
#define T_DIR 0
#define T_ASCII (NTYPES - 2)
#define T_BINARY (NTYPES - 1)

static int find(const char *base)
{
    unsigned k;
    for (k = 0; k < NTYPES; k++)
        if (!strcmp(types[k].base, base))
            return (int)k;
    return T_BINARY;
}

static int ext_is(const char *name, const char *list)
{
    const char *dot = name ? strrchr(name, '.') : NULL;
    size_t n;
    if (!dot || !*list)
        return 0;
    dot++;
    n = strlen(dot);
    while (*list) {
        const char *e = strchr(list, ';');
        size_t l = e ? (size_t)(e - list) : strlen(list);
        if (l == n && !strncasecmp(list, dot, n))
            return 1;
        list += l + (e ? 1 : 0);
    }
    return 0;
}

/* the type of n bytes from the start of a file called name (or NULL) */
static int identify(const uint8_t *b, size_t n, const char *name)
{
    unsigned k, text = 1;
    if (n >= 12 && !memcmp(b, "FORM", 4)) {
        if (!memcmp(b + 8, "ILBM", 4) || !memcmp(b + 8, "PBM ", 4) || !memcmp(b + 8, "ACBM", 4))
            return find("ilbm");
        if (!memcmp(b + 8, "ANIM", 4)) return find("anim");
        if (!memcmp(b + 8, "8SVX", 4)) return find("8svx");
        if (!memcmp(b + 8, "AIFF", 4) || !memcmp(b + 8, "AIFC", 4)) return find("aiff");
        if (!memcmp(b + 8, "FTXT", 4)) return find("ftxt");
        if (!memcmp(b + 8, "CTLG", 4)) return find("catalog");
    }
    if (n >= 8 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8)) return find("png");
    if (n >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return find("jpeg");
    if (n >= 6 && (!memcmp(b, "GIF87a", 6) || !memcmp(b, "GIF89a", 6))) return find("gif");
    if (n >= 2 && b[0] == 'B' && b[1] == 'M' && ext_is(name, "bmp")) return find("bmp");
    if (n >= 12 && !memcmp(b, "RIFF", 4)) {
        if (!memcmp(b + 8, "WAVE", 4)) return find("wave");
        if (!memcmp(b + 8, "WEBP", 4)) return find("webp");
        if (!memcmp(b + 8, "AVI ", 4)) return find("avi");
    }
    if (n >= 4 && (!memcmp(b, "II*\0", 4) || !memcmp(b, "MM\0*", 4))) return find("tiff");
    if (n >= 4 && !memcmp(b, "OggS", 4)) return find("ogg");
    if (n >= 4 && !memcmp(b, "fLaC", 4)) return find("flac");
    if (n >= 3 && (!memcmp(b, "ID3", 3) || (b[0] == 0xFF && (b[1] & 0xE0) == 0xE0 && ext_is(name, "mp3"))))
        return find("mp3");
    if (n >= 4 && !memcmp(b, "MThd", 4)) return find("midi");
    if (n >= 1084 && (!memcmp(b + 1080, "M.K.", 4) || !memcmp(b + 1080, "M!K!", 4) ||
                      !memcmp(b + 1080, "4CHN", 4) || !memcmp(b + 1080, "8CHN", 4) ||
                      !memcmp(b + 1080, "FLT4", 4)))
        return find("mod");
    if (n >= 8 && !memcmp(b + 4, "ftyp", 4)) return find("mp4");
    if (n >= 5 && !memcmp(b, "%PDF-", 5)) return find("pdf");
    if (n >= 21 && b[2] == '-' && b[3] == 'l' && b[4] == 'h' && b[6] == '-') return find("lha");
    if (n >= 4 && !memcmp(b, "PK\3\4", 4)) return find("zip");
    if (n >= 4 && (!memcmp(b, "\0\0\x03\xf3", 4) || !memcmp(b, "\177ELF", 4))) return find("exe");
    if (n >= 2 && b[0] == 0xE3 && b[1] == 0x10) return find("info");
    if (n >= 9 && !strncasecmp((const char *)b, "@database", 9)) return find("amigaguide");
    if (n >= 5 && (!strncasecmp((const char *)b, "<html", 5) || !strncasecmp((const char *)b, "<!doc", 5)))
        return find("html");
    if (n >= 5 && (!strncasecmp((const char *)b, "<svg ", 5) ||
                   (!strncasecmp((const char *)b, "<?xml", 5) && ext_is(name, "svg"))))
        return find("svg");
    for (k = 0; k < n; k++)
        if (b[k] < 32 && b[k] != '\n' && b[k] != '\r' && b[k] != '\t' && b[k] != 12 && b[k] != 27) {
            text = 0;
            break;
        }
    for (k = 1; k < T_ASCII; k++)   /* the name alone */
        if (ext_is(name, types[k].ext))
            return (int)k;
    return text ? (int)T_ASCII : (int)T_BINARY;
}

static uint32_t put_str(qrx_mos_t *m, uint32_t at, const char *s)
{
    size_t i, n = strlen(s) + 1;
    for (i = 0; i < n; i++)
        qrx_mos_wr8(m, at + (uint32_t)i, (uint8_t)s[i]);
    return at + (uint32_t)n;
}

/* struct DataType (dtn_Header at 16, dtn_ToolList at 20, dtn_Length at 40) and its
 * DataTypeHeader (Name, BaseName, Pattern, Mask, GroupID, ID, MaskLen, Pad, Flags, Priority) */
static uint32_t make_dt(qrx_mos_t *m, int k)
{
    const dtype_t *t = &types[k];
    uint32_t d = qrx_mos_alloc(m, 4 + 44 + 32 + 96, MEMF_CLEAR), h, s;
    if (!d)
        return 0;
    WR32(d, DT_MAGIC);
    d += 4;
    h = d + 44;
    s = h + 32;
    WR32(d + 16, h);
    WR32(d + 20, d + 24);              /* dtn_ToolList: empty MinList */
    WR32(d + 24, 0);
    WR32(d + 28, d + 20);
    WR32(d + 40, 44 + 32 + 96);
    WR32(h + 0, s);
    s = put_str(m, s, t->name);
    WR32(h + 4, s);
    s = put_str(m, s, t->base);
    WR32(h + 8, s);
    put_str(m, s, "#?");
    WR32(h + 16, t->group);
    WR32(h + 20, t->id);
    WR16(h + 28, t->flags);
    return d;
}

static uint32_t tag_value(qrx_mos_t *m, uint32_t tags, uint32_t id, uint32_t def)
{
    unsigned n;
    for (n = 0; tags && n < 256 && qrx_mos_valid(m, tags, 8); n++, tags += 8) {
        uint32_t t = RD32(tags);
        if (t == 0)
            break;
        if (t == 2) { tags = RD32(tags + 4) - 8; continue; }
        if (t == 3) { tags += 8 * RD32(tags + 4); continue; }
        if (t == id)
            return RD32(tags + 4);
    }
    return def;
}

/* ObtainDataTypeA(type D0, handle A0, attrs A1) */
static uint32_t dt_obtain(qrx_mos_t *m)
{
    uint32_t type = QRX_D(0), handle = QRX_A(0);
    uint8_t buf[2048];
    size_t n = 0;
    if (type == DTST_FILE) {
        const char *host = qrx_mos_dos_lock_host(m, handle);
        FILE *f;
        const char *base;
        if (!host)
            return 0;
        struct stat st;
        if (stat(host, &st) == 0 && S_ISDIR(st.st_mode))
            return make_dt(m, T_DIR);
        if (!(f = fopen(host, "rb")))
            return 0;
        n = fread(buf, 1, sizeof(buf), f);
        fclose(f);
        base = strrchr(host, '/');
        return make_dt(m, identify(buf, n, base ? base + 1 : host));
    }
    if (type == DTST_MEMORY) {
        uint32_t size = tag_value(m, QRX_A(1), DTA_SourceSize, 0);
        n = size < sizeof(buf) ? size : sizeof(buf);
        if (!handle || !n || !qrx_mos_valid(m, handle, (uint32_t)n))
            return 0;
        memcpy(buf, m->mem + handle, n);
        return make_dt(m, identify(buf, n, NULL));
    }
    return 0;
}

static uint32_t dt_release(qrx_mos_t *m)
{
    uint32_t d = QRX_A(0);
    if (d >= 4 && qrx_mos_valid(m, d - 4, 4) && RD32(d - 4) == DT_MAGIC) {
        WR32(d - 4, 0);
        qrx_mos_dealloc(m, d - 4);
    }
    return 0;
}

static uint32_t dt_fail(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* ------------------------------------------------------------ picture objects */

/* NewDTObjectA on a picture (PNG, JPEG, ILBM, GIF: the decoders QRXOS4 and the SDL images use): a
 * BOOPSI object in guest memory whose class's h_Entry is the bridge's gate, so DoMethod reaches
 * qrx_mos_dtpic_dispatch; the bitmap (24-bit, AROS) is made on the first PDTA_(Dest)BitMap. */
uint8_t *qrx_mos_sdl_png_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
uint8_t *qrx_mos_sdl_jpeg_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
extern uint8_t *qrx_os4_ilbm_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h) __attribute__((weak));
extern uint8_t *qrx_os4_gif_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h) __attribute__((weak));
uint32_t qrx_mos_gui_argb_bitmap(qrx_mos_t *m, const uint8_t *argb, uint32_t w, uint32_t h);

#define DTA_Dummy 0x80001000u
#define DTA_TopVert (DTA_Dummy + 11)
#define DTA_VisibleVert (DTA_Dummy + 12)
#define DTA_TotalVert (DTA_Dummy + 13)
#define DTA_TopHoriz (DTA_Dummy + 15)
#define DTA_VisibleHoriz (DTA_Dummy + 16)
#define DTA_TotalHoriz (DTA_Dummy + 17)
#define DTA_GroupID (DTA_Dummy + 31)
#define DTA_SourceAddr2 (DTA_Dummy + 39)
#define DTA_SourceSize2 (DTA_Dummy + 40)
#define DTA_Name (DTA_Dummy + 100)
#define DTA_SourceType (DTA_Dummy + 101)
#define DTA_DataType (DTA_Dummy + 103)
#define DTA_NominalVert (DTA_Dummy + 124)
#define DTA_NominalHoriz (DTA_Dummy + 125)
#define PDTA_ModeID (DTA_Dummy + 200)
#define PDTA_BitMapHeader (DTA_Dummy + 201)
#define PDTA_BitMap (DTA_Dummy + 202)
#define PDTA_ColorRegisters (DTA_Dummy + 203)
#define PDTA_CRegs (DTA_Dummy + 204)
#define PDTA_GRegs (DTA_Dummy + 205)
#define PDTA_ColorTable (DTA_Dummy + 206)
#define PDTA_ColorTable2 (DTA_Dummy + 207)
#define PDTA_NumColors (DTA_Dummy + 209)
#define PDTA_NumAlloc (DTA_Dummy + 210)
#define PDTA_DestBitMap (DTA_Dummy + 215)
#define PDTA_MaskPlane (DTA_Dummy + 258)
#define OM_DISPOSE 0x102u
#define OM_SET 0x103u
#define OM_GET 0x104u
#define OM_UPDATE 0x105u
#define DTM_FRAMEBOX 0x601u
#define DTM_PROCLAYOUT 0x602u
#define DTM_ASYNCLAYOUT 0x603u
#define PDTM_READPIXELARRAY 0x661u

#define MAX_PIC 128
typedef struct {
    uint32_t guest;          /* the object (after its 12-byte _Object header) */
    uint32_t w, h;
    uint8_t *argb;           /* A,R,G,B bytes */
    uint32_t bm, bmhd, name;
    int alpha;
} dtpic_t;
static dtpic_t *pics[MAX_PIC];
static uint32_t pic_class;

static dtpic_t *pic_find(uint32_t obj)
{
    int i;
    for (i = 0; obj && i < MAX_PIC; i++)
        if (pics[i] && pics[i]->guest == obj)
            return pics[i];
    return NULL;
}

int qrx_mos_dtpic_owns(uint32_t obj) { return pic_find(obj) != NULL; }

static uint8_t *pic_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    if (n > 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G')
        return qrx_mos_sdl_png_decode(d, n, w, h);
    if (n > 3 && d[0] == 0xFF && d[1] == 0xD8)
        return qrx_mos_sdl_jpeg_decode(d, n, w, h);
    if (n > 12 && !memcmp(d, "FORM", 4) && (!memcmp(d + 8, "ILBM", 4) || !memcmp(d + 8, "PBM ", 4)) &&
        qrx_os4_ilbm_decode)
        return qrx_os4_ilbm_decode(d, n, w, h);
    if (n > 13 && !memcmp(d, "GIF8", 4) && qrx_os4_gif_decode)
        return qrx_os4_gif_decode(d, n, w, h);
    return NULL;
}

static void pic_free(qrx_mos_t *m, dtpic_t *p)
{
    int i;
    for (i = 0; i < MAX_PIC; i++)
        if (pics[i] == p)
            pics[i] = NULL;
    if (p->bm)
        qrx_mos_gui_bitmap_free(m, p->bm);
    if (p->bmhd)
        qrx_mos_dealloc(m, p->bmhd);
    if (p->name)
        qrx_mos_dealloc(m, p->name);
    qrx_mos_dealloc(m, p->guest - 12);
    free(p->argb);
    free(p);
}

/* NewDTObjectA(name D0, attrs A0) */
static uint32_t dt_newobject(qrx_mos_t *m)
{
    uint32_t name = QRX_D(0), tags = QRX_A(0), b, i, w = 0, h = 0, group, type;
    uint8_t *d = NULL, *px;
    size_t n = 0;
    char gname[512] = "", host[1024];
    dtpic_t *p = NULL;
    group = tag_value(m, tags, DTA_GroupID, 0);
    type = tag_value(m, tags, DTA_SourceType, DTST_FILE);
    if (group && group != GID_PICTURE)
        return 0;
    if (type == DTST_FILE) {
        FILE *f;
        long len;
        if (!name || !qrx_mos_valid(m, name, 1))
            return 0;
        qrx_mos_str(m, name, gname, sizeof(gname));
        if (!qrx_mos_dos_host_path(m, gname, host, sizeof(host)) || !(f = fopen(host, "rb")))
            goto fail;
        fseek(f, 0, SEEK_END);
        len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len > 0 && len < (64l << 20) && (d = (uint8_t *)malloc((size_t)len)))
            n = fread(d, 1, (size_t)len, f);
        fclose(f);
    } else if (type == DTST_MEMORY) {
        uint32_t addr = tag_value(m, tags, DTA_SourceAddr2, name);
        uint32_t size = tag_value(m, tags, DTA_SourceSize2, tag_value(m, tags, DTA_SourceSize, 0));
        if (addr && size && qrx_mos_valid(m, addr, size) && (d = (uint8_t *)malloc(size))) {
            memcpy(d, m->mem + addr, size);
            n = size;
        }
    }
    px = d ? pic_decode(d, n, &w, &h) : NULL;
    free(d);
    if (!px || !w || !h || w > 8192 || h > 8192) {
        free(px);
        goto fail;
    }
    for (i = 0; i < MAX_PIC && pics[i]; i++)
        ;
    if (!pic_class) {
        uint32_t gate = qrx_mos_alloc(m, 16, MEMF_CLEAR);
        pic_class = qrx_mos_alloc(m, 64, MEMF_CLEAR);
        if (!gate || !pic_class) {
            pic_class = 0;
            free(px);
            return 0;
        }
        WR16(gate, 0xFF00);                                   /* TRAP_LIB */
        WR32(gate + 4, QRX_MOS_MAGIC_LIB(QRX_MOS_BOOPSI_LIB, 0));
        WR32(pic_class + 8, gate);                            /* h_Entry */
        WR32(pic_class + 12, QRX_MOS_MAGIC_LIB(QRX_MOS_BOOPSI_LIB, 0));
    }
    if (i == MAX_PIC || !(p = (dtpic_t *)calloc(1, sizeof(*p))) ||
        !(b = qrx_mos_alloc(m, 12 + 128, MEMF_CLEAR))) {
        free(p);
        free(px);
        return 0;
    }
    WR32(b + 8, pic_class);
    p->guest = b + 12;
    WR16(p->guest + 12, 0);                                   /* struct Gadget: Width, Height */
    WR16(p->guest + 8, (uint16_t)w);
    WR16(p->guest + 10, (uint16_t)h);
    p->w = w;
    p->h = h;
    p->argb = px;
    for (n = 0; n < (size_t)w * h; n++)
        if (px[n * 4] != 0xFF) {
            p->alpha = 1;
            break;
        }
    if (gname[0] && (p->name = qrx_mos_alloc(m, (uint32_t)strlen(gname) + 1, 0)) != 0)
        put_str(m, p->name, gname);
    pics[i] = p;
    if (m->trace)
        qrx_mos_log(m, "datatypes.library: \"%s\": a picture, %ux%u%s -> 0x%08x", gname, w, h,
                    p->alpha ? " with alpha" : "", p->guest);
    return p->guest;
fail:
    qrx_mos_log(m, "datatypes.library: NewDTObjectA(\"%s\"): no picture datatype for it", gname);
    return 0;
}

static uint32_t pic_bmhd(qrx_mos_t *m, dtpic_t *p)
{
    uint32_t b;
    if (p->bmhd)
        return p->bmhd;
    if (!(b = qrx_mos_alloc(m, 20, MEMF_CLEAR)))
        return 0;
    /* struct BitMapHeader: Width, Height, Left, Top, Depth, Masking, Compression, Pad1, Transparent,
     * XAspect, YAspect, PageWidth, PageHeight */
    WR16(b + 0, p->w);
    WR16(b + 2, p->h);
    qrx_mos_wr8(m, b + 8, p->alpha ? 32 : 24);
    qrx_mos_wr8(m, b + 9, p->alpha ? 4 : 0);   /* mskHasAlpha */
    qrx_mos_wr8(m, b + 14, 1);
    qrx_mos_wr8(m, b + 15, 1);
    WR16(b + 16, p->w);
    WR16(b + 18, p->h);
    return p->bmhd = b;
}

/* one attribute: 1 when it is known (*v the value) */
static int pic_get(qrx_mos_t *m, dtpic_t *p, uint32_t id, uint32_t *v)
{
    switch (id) {
    case PDTA_BitMapHeader: *v = pic_bmhd(m, p); return 1;
    case PDTA_BitMap:
    case PDTA_DestBitMap:
        if (!p->bm)
            p->bm = qrx_mos_gui_argb_bitmap(m, p->argb, p->w, p->h);
        *v = p->bm;
        return 1;
    case DTA_NominalHoriz: case DTA_TotalHoriz: case DTA_VisibleHoriz: *v = p->w; return 1;
    case DTA_NominalVert: case DTA_TotalVert: case DTA_VisibleVert: *v = p->h; return 1;
    case DTA_TopHoriz: case DTA_TopVert: case PDTA_ModeID: case PDTA_NumColors: case PDTA_NumAlloc:
    case PDTA_ColorRegisters: case PDTA_CRegs: case PDTA_GRegs: case PDTA_ColorTable:
    case PDTA_ColorTable2: case PDTA_MaskPlane:
        *v = 0;
        return 1;
    case DTA_Name: *v = p->name; return 1;
    case DTA_DataType: *v = 0; return 1;
    }
    *v = 0;
    return 0;
}

/* PDTM_READPIXELARRAY: struct pdtBlitPixelArray { MethodID, PixelData, PixelFormat, PixelArrayMod,
 * Left, Top, Width, Height } */
static uint32_t pic_read(qrx_mos_t *m, dtpic_t *p, uint32_t msg)
{
    uint32_t dst = RD32(msg + 4), fmt = RD32(msg + 8), mod = RD32(msg + 12);
    uint32_t l = RD32(msg + 16), t = RD32(msg + 20), w = RD32(msg + 24), h = RD32(msg + 28), x, y;
    uint32_t bpp = fmt == 0 ? 3 : 4;
    if (l >= p->w || t >= p->h)
        return 0;
    if (w > p->w - l) w = p->w - l;
    if (h > p->h - t) h = p->h - t;
    if (!dst || !qrx_mos_valid(m, dst, (h - 1) * mod + w * bpp))
        return 0;
    for (y = 0; y < h; y++) {
        const uint8_t *s = p->argb + ((size_t)(t + y) * p->w + l) * 4;
        uint8_t *o = m->mem + dst + y * mod;
        for (x = 0; x < w; x++, s += 4) {
            if (fmt == 2) { memcpy(o, s, 4); o += 4; }               /* PBPAFMT_ARGB */
            else if (fmt == 1) { o[0] = s[1]; o[1] = s[2]; o[2] = s[3]; o[3] = s[0]; o += 4; }   /* RGBA */
            else { o[0] = s[1]; o[1] = s[2]; o[2] = s[3]; o += 3; }  /* RGB */
        }
    }
    return 1;
}

int qrx_mos_dtpic_dispatch(qrx_mos_t *m, uint32_t obj, uint32_t msg, uint32_t *r)
{
    dtpic_t *p = pic_find(obj);
    uint32_t id, v;
    if (!p || !msg || !qrx_mos_valid(m, msg, 4))
        return 0;
    id = RD32(msg);
    *r = 0;
    switch (id) {
    case OM_GET:
        if (pic_get(m, p, RD32(msg + 4), &v)) {
            if (RD32(msg + 8))
                WR32(RD32(msg + 8), v);
            *r = 1;
        }
        break;
    case OM_DISPOSE:
        pic_free(m, p);
        break;
    case DTM_FRAMEBOX: case DTM_PROCLAYOUT: case DTM_ASYNCLAYOUT:
        *r = 1;
        break;
    case PDTM_READPIXELARRAY:
        *r = pic_read(m, p, msg);
        break;
    default:
        if (m->trace)
            qrx_mos_log(m, "datatypes.library: picture object: method 0x%x ignored", id);
    }
    return 1;
}

uint32_t qrx_mos_dtpic_getattr(qrx_mos_t *m, uint32_t id, uint32_t obj, uint32_t store)
{
    dtpic_t *p = pic_find(obj);
    uint32_t v;
    if (!p || !pic_get(m, p, id, &v))
        return 0;
    if (store)
        WR32(store, v);
    return 1;
}

void qrx_mos_dtpic_dispose(qrx_mos_t *m, uint32_t obj)
{
    dtpic_t *p = pic_find(obj);
    if (p)
        pic_free(m, p);
}

/* DisposeDTObject(o A0) */
static uint32_t dt_disposeobject(qrx_mos_t *m)
{
    qrx_mos_dtpic_dispose(m, QRX_A(0));
    return 0;
}

/* GetDTAttrsA(o A0, attrs A2): the number of attributes answered */
static uint32_t dt_getattrs(qrx_mos_t *m)
{
    dtpic_t *p = pic_find(QRX_A(0));
    uint32_t tags = QRX_A(2), n = 0, v, k;
    if (!p)
        return 0;
    for (k = 0; tags && k < 256 && qrx_mos_valid(m, tags, 8); k++, tags += 8) {
        uint32_t t = RD32(tags), s = RD32(tags + 4);
        if (t == 0)
            break;
        if (t == 1) continue;
        if (t == 2) { tags = s - 8; continue; }
        if (t == 3) { tags += 8 * s; continue; }
        if (pic_get(m, p, t, &v))
            n++;
        else if (m->trace)
            qrx_mos_log(m, "datatypes.library: GetDTAttrs 0x%08x unknown", t);
        if (s && qrx_mos_valid(m, s, 4))
            WR32(s, v);
    }
    return n;
}

/* DoDTMethodA(o A0, win A1, req A2, msg A3) */
static uint32_t dt_domethod(qrx_mos_t *m)
{
    uint32_t r = 0;
    qrx_mos_dtpic_dispatch(m, QRX_A(0), QRX_A(3), &r);
    return r;
}

/* SetDTAttrsA / RefreshDTObjectA / AddDTObject: the picture is drawn by the program itself */
static uint32_t dt_zero(qrx_mos_t *m) { (void)m; return 0; }

/* GetDTString(id D0): DTERROR_* texts (2000...) and the group names (MSG_* 2100...) */
static uint32_t dt_string(qrx_mos_t *m)
{
    static const char *const err[] = {
        "Unknown data type", "Could not save", "Could not open", "Could not save",
        "Unknown compression", "Not enough data", "Invalid version",
    };
    static const struct { uint32_t gid; const char *s; } groups[] = {
        { GID_SYSTEM, "System" }, { GID_TEXT, "Text" }, { GID_DOCUMENT, "Document" },
        { GID_SOUND, "Sound" }, { GID_INSTRUMENT, "Instrument" }, { GID_MUSIC, "Music" },
        { GID_PICTURE, "Picture" }, { GID_ANIMATION, "Animation" }, { GID_MOVIE, "Movie" },
    };
    static uint32_t cache[32];
    static qrx_mos_t *owner;
    uint32_t id = QRX_D(0), k;
    const char *s = "";
    if (owner != m) {
        memset(cache, 0, sizeof(cache));
        owner = m;
    }
    for (k = 0; k < sizeof(groups) / sizeof(groups[0]); k++)
        if (groups[k].gid == id)
            s = groups[k].s;
    if (id >= 2000 && id < 2000 + sizeof(err) / sizeof(err[0]))
        s = err[id - 2000];
    else if (id >= 2100 && id < 2100 + sizeof(groups) / sizeof(groups[0]))
        s = groups[id - 2100].s;
    k = (id >= 2000 && id < 2032) ? id - 2000 : id >= 2100 && id < 2116 ? 16 + id - 2100 : 31;
    if (k == 31) {
        uint32_t g;
        for (g = 0; g < sizeof(groups) / sizeof(groups[0]); g++)
            if (groups[g].gid == id)
                k = 16 + g;
    }
    if (!cache[k] || k == 31) {
        uint32_t a = qrx_mos_alloc(m, (uint32_t)strlen(s) + 1, 0);
        if (!a)
            return 0;
        put_str(m, a, s);
        if (k == 31)
            return a;
        cache[k] = a;
    }
    return cache[k];
}

static const qrx_mos_func_t dt_funcs[] = {
    { -36, "ObtainDataTypeA", dt_obtain, 0 },
    { -42, "ReleaseDataType", dt_release, 0 },
    { -48, "NewDTObjectA", dt_newobject, 0 },
    { -54, "DisposeDTObject", dt_disposeobject, 0 },
    { -60, "SetDTAttrsA", dt_zero, 0 },
    { -66, "GetDTAttrsA", dt_getattrs, 0 },
    { -72, "AddDTObject", dt_fail, 0 },
    { -78, "RefreshDTObjectA", dt_zero, 0 },
    { -84, "DoAsyncLayout", dt_fail, 0 },
    { -90, "DoDTMethodA", dt_domethod, 0 },
    { -96, "RemoveDTObject", dt_fail, 0 },
    { -102, "GetDTMethods", dt_fail, 0 },
    { -108, "GetDTTriggerMethods", dt_fail, 0 },
    { -114, "PrintDTObjectA", dt_fail, 0 },
    { -138, "GetDTString", dt_string, 0 },
    { -300, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_datatypes_lib = {
    "datatypes.library", 51, 10, 256, dt_funcs, sizeof(dt_funcs) / sizeof(dt_funcs[0])
};

/*
 * vorbisfile.library (Ogg Vorbis files for MorphOS programs) on qrx_vorbis.c.  Its functions
 * are PPC SysV ones with libvorbisfile's arguments; the offsets are those Papio-Music's
 * Resonance calls when it loads its piano samples (SYS:../Shared/Piano/<note>.ogg).  The
 * program's OggVorbis_File holds our handle: "QRXV", the slot, the guest vorbis_info.
 */
#include "qrx_vorbis.h"

#define OV_SLOTS 128
/* a file's samples, decoded once: Resonance opens one file for several neighbouring keys */
typedef struct ov_pcm {
    char path[512];
    int16_t *pcm;           /* interleaved stereo */
    uint64_t frames;
    int channels, rate, refs;
} ov_pcm_t;
static ov_pcm_t *ov_last;  /* the last file opened (kept while a handle or this uses it) */

static struct ov_slot {
    qrx_mos_t *m;
    ov_pcm_t *p;
    uint64_t pos;
    uint32_t info;
} ov_slot[OV_SLOTS];

static void ov_unref(ov_pcm_t *p)
{
    if (p && --p->refs == 0) {
        free(p->pcm);
        free(p);
    }
}

/* Decoding is slow under emulation (Resonance's 31 piano samples took about two and a half
 * minutes), so a decoded file is kept in SYS:T/QRXVorbisCache, named by a hash of its path,
 * size and date: the next start reads it back. */
#define OV_CACHE "SYS:T/QRXVorbisCache"
static int ov_cache_name(qrx_mos_t *m, const char *host, char *out, size_t size)
{
    struct stat st;
    char dir[512];
    uint32_t h = 2166136261u;
    const char *c;
    if (stat(host, &st) != 0 || !qrx_mos_dos_host_path(m, OV_CACHE, dir, sizeof(dir)))
        return 0;
    for (c = host; *c; c++)
        h = (h ^ (uint8_t)*c) * 16777619u;
    snprintf(out, size, "%s/%08x-%lx-%lx.pcm", dir, (unsigned)h, (unsigned long)st.st_size,
             (unsigned long)st.st_mtime);
    return 1;
}

static ov_pcm_t *ov_cache_read(const char *cname, const char *host)
{
    FILE *f = fopen(cname, "rb");
    uint32_t hdr[5];
    ov_pcm_t *p;
    if (!f)
        return NULL;
    if (fread(hdr, sizeof(hdr), 1, f) != 1 || hdr[0] != 0x51525650u || hdr[1] < 1 || hdr[1] > 2 ||
        !(p = calloc(1, sizeof(*p)))) {
        fclose(f);
        return NULL;
    }
    p->channels = (int)hdr[1];
    p->rate = (int)hdr[2];
    p->frames = (uint64_t)hdr[3] << 32 | hdr[4];
    if (p->frames > (1u << 28) || !(p->pcm = malloc((size_t)p->frames * 4 + 4)) ||
        fread(p->pcm, 4, (size_t)p->frames, f) != (size_t)p->frames) {
        fclose(f);
        free(p->pcm);
        free(p);
        return NULL;
    }
    fclose(f);
    snprintf(p->path, sizeof(p->path), "%s", host);
    return p;
}

static void ov_cache_write(qrx_mos_t *m, const char *cname, const ov_pcm_t *p)
{
    char dir[512], tmp[600];
    uint32_t hdr[5] = { 0x51525650u, (uint32_t)p->channels, (uint32_t)p->rate,
                        (uint32_t)(p->frames >> 32), (uint32_t)p->frames };
    FILE *f;
    if (qrx_mos_dos_host_path(m, OV_CACHE, dir, sizeof(dir)))
        mkdir(dir, 0755);
    snprintf(tmp, sizeof(tmp), "%s.new", cname);
    if (!(f = fopen(tmp, "wb")))
        return;
    if (fwrite(hdr, sizeof(hdr), 1, f) != 1 || fwrite(p->pcm, 4, (size_t)p->frames, f) != (size_t)p->frames) {
        fclose(f);
        remove(tmp);
        return;
    }
    fclose(f);
    remove(cname);
    rename(tmp, cname);
}

static ov_pcm_t *ov_decode(qrx_mos_t *m, const char *host)
{
    char cname[700];
    int cached;
    FILE *f;
    long len;
    uint8_t *data;
    qrx_vorbis_t *v;
    ov_pcm_t *p;
    size_t cap = 0;
    int k;

    if (ov_last && strcmp(ov_last->path, host) == 0) {
        ov_last->refs++;
        return ov_last;
    }
    cached = ov_cache_name(m, host, cname, sizeof(cname));
    if (cached && (p = ov_cache_read(cname, host)) != NULL) {
        p->refs = 2;
        ov_unref(ov_last);
        ov_last = p;
        return p;
    }
    if (!(f = fopen(host, "rb")))
        return NULL;
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = len > 0 ? malloc((size_t)len) : NULL;
    if (!data || fread(data, 1, (size_t)len, f) != (size_t)len) {
        fclose(f);
        free(data);
        return NULL;
    }
    fclose(f);
    if (!(v = qrx_vorbis_open(data, (size_t)len)) || !(p = calloc(1, sizeof(*p)))) {
        if (v)
            qrx_vorbis_close(v);
        free(data);
        return NULL;
    }
    snprintf(p->path, sizeof(p->path), "%s", host);
    qrx_vorbis_info(v, &p->channels, &p->rate);
    for (;;) {
        if (p->frames + 4096 > cap) {
            int16_t *n = realloc(p->pcm, (size_t)(cap = cap ? cap * 2 : 65536) * 4);
            if (!n)
                break;
            p->pcm = n;
        }
        if ((k = qrx_vorbis_read(v, p->pcm + p->frames * 2, 4096)) <= 0)
            break;
        p->frames += (uint64_t)k;
    }
    qrx_vorbis_close(v);
    free(data);
    if (cached && p->frames > 48000)   /* only long files are worth it */
        ov_cache_write(m, cname, p);
    p->refs = 2;            /* the handle and ov_last */
    ov_unref(ov_last);
    ov_last = p;
    return p;
}

static struct ov_slot *ov_get(qrx_mos_t *m, uint32_t vf)
{
    uint32_t i;
    if (!vf || !qrx_mos_valid(m, vf, 12) || RD32(vf) != 0x51525856u)
        return NULL;
    i = RD32(vf + 4);
    if (i >= OV_SLOTS || ov_slot[i].m != m || !ov_slot[i].p)
        return NULL;
    return &ov_slot[i];
}

/* -636 ov_fopen(path, vf): 0, or -1 / OV_ENOTVORBIS (-132) */
static uint32_t ov_fopen(qrx_mos_t *m)
{
    uint32_t path = QRX_R(3), vf = QRX_R(4), i, n;
    char name[512], host[1024];
    struct stat st;
    ov_pcm_t *p;

    if (!vf || !qrx_mos_valid(m, vf, 12) || !path)
        return (uint32_t)-1;
    WR32(vf, 0);
    for (n = 0; n + 1 < sizeof(name) && qrx_mos_valid(m, path + n, 1) && m->mem[path + n]; n++)
        name[n] = (char)m->mem[path + n];
    name[n] = 0;
    for (i = 0; i < OV_SLOTS && ov_slot[i].p; i++)
        ;
    if (i == OV_SLOTS || !qrx_mos_dos_host_path(m, name, host, sizeof(host)) || stat(host, &st) != 0) {
        if (m->trace)   /* Resonance asks for every key; only some have their own file */
            qrx_mos_log(m, "vorbisfile.library: ov_fopen(\"%s\"): cannot open it", name);
        return (uint32_t)-1;
    }
    if (!(p = ov_decode(m, host)))
        return (uint32_t)-132;
    ov_slot[i].m = m;
    ov_slot[i].p = p;
    ov_slot[i].pos = 0;
    /* vorbis_info: version, channels, rate, bitrate_upper, _nominal, _lower, _window, codec_setup */
    ov_slot[i].info = qrx_mos_alloc(m, 32, 1u << 16);
    if (ov_slot[i].info) {
        WR32(ov_slot[i].info + 4, (uint32_t)p->channels);
        WR32(ov_slot[i].info + 8, (uint32_t)p->rate);
    }
    WR32(vf, 0x51525856u);
    WR32(vf + 4, i);
    WR32(vf + 8, ov_slot[i].info);
    return 0;
}

/* -30 ov_clear(vf) */
static uint32_t ov_clear(qrx_mos_t *m)
{
    struct ov_slot *s = ov_get(m, QRX_R(3));
    if (!s)
        return 0;
    ov_unref(s->p);
    if (s->info)
        qrx_mos_dealloc(m, s->info);
    memset(s, 0, sizeof(*s));
    WR32(QRX_R(3), 0);
    return 0;
}

/* -156 ov_info(vf, link): the vorbis_info */
static uint32_t ov_info(qrx_mos_t *m)
{
    struct ov_slot *s = ov_get(m, QRX_R(3));
    return s ? s->info : 0;
}

/* -96 ov_pcm_total(vf, link): ogg_int64_t in r3:r4 */
static uint32_t ov_pcm_total(qrx_mos_t *m)
{
    struct ov_slot *s = ov_get(m, QRX_R(3));
    if (!s) {
        QRX_R(4) = (uint32_t)-131;
        return 0xffffffffu;
    }
    QRX_R(4) = (uint32_t)s->p->frames;
    return (uint32_t)(s->p->frames >> 32);
}

/* -168 ov_read(vf, buffer, length, bigendianp, word, sgned, bitstream): bytes, 0 at the end */
static uint32_t ov_read(qrx_mos_t *m)
{
    struct ov_slot *s = ov_get(m, QRX_R(3));
    uint32_t buf = QRX_R(4), len = QRX_R(5), big = QRX_R(6), word = QRX_R(7), sgn = QRX_R(8);
    uint32_t bs = QRX_R(9), fsize, frames, o = 0, i;
    int c;
    if (!s || !buf || word < 1 || word > 2)
        return (uint32_t)-131;
    fsize = word * (uint32_t)s->p->channels;
    frames = len / fsize;
    if ((uint64_t)frames > s->p->frames - s->pos)
        frames = (uint32_t)(s->p->frames - s->pos);
    if (!frames || !qrx_mos_valid(m, buf, frames * fsize))
        return 0;
    if (bs && qrx_mos_valid(m, bs, 4))
        WR32(bs, 0);
    for (i = 0; i < frames; i++) {
        const int16_t *f = s->p->pcm + (s->pos + i) * 2;
        for (c = 0; c < s->p->channels; c++) {
            int v = f[c ? 1 : 0];
            uint8_t *d = m->mem + buf + o;
            if (word == 1) {
                v >>= 8;
                d[0] = (uint8_t)(sgn ? v : v + 128);
            } else {
                uint16_t u = (uint16_t)(sgn ? v : v + 32768);
                d[big ? 0 : 1] = (uint8_t)(u >> 8);
                d[big ? 1 : 0] = (uint8_t)u;
            }
            o += word;
        }
    }
    s->pos += frames;
    return o;
}

static const qrx_mos_func_t ov_funcs[] = {
    { -30, "ov_clear", ov_clear, 1 },
    { -96, "ov_pcm_total", ov_pcm_total, 1 },
    { -156, "ov_info", ov_info, 1 },
    { -168, "ov_read", ov_read, 1 },
    { -636, "ov_fopen", ov_fopen, 1 },
    { -702, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_vorbisfile_lib = {
    "vorbisfile.library", 51, 0, 256, ov_funcs, sizeof(ov_funcs) / sizeof(ov_funcs[0])
};
