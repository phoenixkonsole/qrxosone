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
    { -48, "NewDTObjectA", dt_fail, 0 },
    { -54, "DisposeDTObject", dt_fail, 0 },
    { -60, "SetDTAttrsA", dt_fail, 0 },
    { -66, "GetDTAttrsA", dt_fail, 0 },
    { -72, "AddDTObject", dt_fail, 0 },
    { -78, "RefreshDTObjectA", dt_fail, 0 },
    { -84, "DoAsyncLayout", dt_fail, 0 },
    { -90, "DoDTMethodA", dt_fail, 0 },
    { -96, "RemoveDTObject", dt_fail, 0 },
    { -102, "GetDTMethods", dt_fail, 0 },
    { -108, "GetDTTriggerMethods", dt_fail, 0 },
    { -114, "PrintDTObjectA", dt_fail, 0 },
    { -138, "GetDTString", dt_string, 0 },
    { -300, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_datatypes_lib = {
    "datatypes.library", 45, 0, 256, dt_funcs, sizeof(dt_funcs) / sizeof(dt_funcs[0])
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
