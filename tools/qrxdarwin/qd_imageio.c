/* QRXDarwin: ImageIO's image sources (CGImageSource) over the decoders of qd_toolbox.c (stb_image for
 * PNG, JPEG, GIF, BMP, TGA; TIFF natively). Image sources are CoreFoundation objects (CFRetain/CFRelease
 * work on them); incremental sources take the data as it arrives (WebKit) and decode once it is whole.
 * Written from Apple's public ImageIO documentation. See docs/QRXDARWIN.md. */
#include "qd.h"
#include "qd_objc.h"

#include <stdlib.h>
#include <string.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

enum { TID_IMAGE_SOURCE = 45 };
enum { ST_COMPLETE = 0, ST_INCOMPLETE = -1, ST_HEADER = -2, ST_UNKNOWN = -3, ST_INVALID = -4 };

typedef struct src {
    uint32_t self;
    uint8_t *data;
    size_t n;
    int final, w, h, tried;     /* tried: decoded (or failed) at this length */
    size_t tried_n;
    struct src *next;
} src_t;
static src_t *srcs;
static src_t *src_of(qd_t *q, uint32_t o)
{
    if (!o || qd_cf_type(q, o) != TID_IMAGE_SOURCE) return NULL;
    for (src_t *s = srcs; s; s = s->next) if (s->self == o) return s;
    return NULL;
}
static uint32_t src_new(qd_t *q, const uint8_t *d, size_t n, int final)
{
    src_t *s = calloc(1, sizeof *s);
    s->self = qd_cf_new(q, TID_IMAGE_SOURCE, 12);
    if (n) { s->data = malloc(n); memcpy(s->data, d, n); s->n = n; }
    s->final = final;
    s->next = srcs;
    srcs = s;
    return s->self;
}

static const char *uti_of(const uint8_t *d, size_t n)
{
    if (n >= 8 && !memcmp(d, "\x89PNG", 4)) return "public.png";
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8) return "public.jpeg";
    if (n >= 4 && !memcmp(d, "GIF8", 4)) return "com.compuserve.gif";
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') return "com.microsoft.bmp";
    if (n >= 4 && (!memcmp(d, "MM\0*", 4) || !memcmp(d, "II*\0", 4))) return "public.tiff";
    if (n >= 4 && !memcmp(d, "\0\0\1\0", 4)) return "com.microsoft.ico";
    return NULL;
}
/* the size from the header alone (so that layout can go on before the data is complete) */
static int header_size(const uint8_t *d, size_t n, int *w, int *h)
{
    if (n >= 24 && !memcmp(d, "\x89PNG", 4)) { *w = d[16] << 24 | d[17] << 16 | d[18] << 8 | d[19]; *h = d[20] << 24 | d[21] << 16 | d[22] << 8 | d[23]; return 1; }
    if (n >= 10 && !memcmp(d, "GIF8", 4)) { *w = d[6] | d[7] << 8; *h = d[8] | d[9] << 8; return 1; }
    if (n >= 26 && d[0] == 'B' && d[1] == 'M') { *w = d[18] | d[19] << 8 | d[20] << 16 | d[21] << 24; int hh = d[22] | d[23] << 8 | d[24] << 16 | d[25] << 24; *h = hh < 0 ? -hh : hh; return 1; }
    if (n >= 4 && d[0] == 0xFF && d[1] == 0xD8) {
        for (size_t i = 2; i + 9 < n;) {
            if (d[i] != 0xFF) { i++; continue; }
            int m = d[i + 1];
            if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
            size_t len = (size_t)(d[i + 2] << 8 | d[i + 3]);
            if ((m >= 0xC0 && m <= 0xC3) || (m >= 0xC5 && m <= 0xC7) || (m >= 0xC9 && m <= 0xCB) || (m >= 0xCD && m <= 0xCF)) {
                *h = d[i + 5] << 8 | d[i + 6];
                *w = d[i + 7] << 8 | d[i + 8];
                return 1;
            }
            i += 2 + len;
        }
    }
    return 0;
}
static uint8_t *decode(src_t *s, int *w, int *h)
{
    if (!s->n) return NULL;
    return qd_decode_image(s->data, s->n, w, h);
}
static int status_of(src_t *s)
{
    if (!s->n) return s->final ? ST_INVALID : ST_HEADER;
    if (!uti_of(s->data, s->n)) return s->n < 16 && !s->final ? ST_HEADER : ST_UNKNOWN;
    int w, h;
    if (!header_size(s->data, s->n, &w, &h) && !s->final) return ST_HEADER;
    return s->final ? ST_COMPLETE : ST_INCOMPLETE;
}

static void f_CGImageSourceCreateWithData(qd_t *q)
{
    uint32_t d = A(0);
    uint32_t n = qd_cf_data_len(q, d), p = qd_cf_data_ptr(q, d);
    RET(src_new(q, n ? qd_ptr(q, p) : NULL, n, 1));
}
/* CGImageSourceCreateWithDataProvider(provider, options): the provider's bytes, read once */
uint32_t qd_cg_provider_copy(qd_t *q, uint32_t h, uint8_t **out);
static void f_CGImageSourceCreateWithDataProvider(qd_t *q)
{
    uint8_t *d;
    uint32_t n = qd_cg_provider_copy(q, A(0), &d);
    RET(src_new(q, d, n, 1));
    free(d);
}
static void f_CGImageSourceCreateWithURL(qd_t *q)
{
    const char *path = qd_cf_url_path(q, A(0));
    if (!path) { RET(0); return; }
    if (!strncmp(path, "file://localhost", 16)) path += 16;
    else if (!strncmp(path, "file://", 7)) path += 7;
    char hb[4096];
    const char *hp = qd_host_path(q, path, hb, sizeof hb);
    FILE *f = hp ? fopen(hp, "rb") : NULL;
    if (!f) { RET(0); return; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(n > 0 ? (size_t)n : 1);
    size_t got = n > 0 ? fread(b, 1, (size_t)n, f) : 0;
    fclose(f);
    RET(src_new(q, b, got, 1));
    free(b);
}
static void f_CGImageSourceCreateIncremental(qd_t *q) { RET(src_new(q, NULL, 0, 0)); }
/* CGImageSourceUpdateData(src, data, final): data holds everything so far */
static void f_CGImageSourceUpdateData(qd_t *q)
{
    src_t *s = src_of(q, A(0));
    if (!s) return;
    uint32_t n = qd_cf_data_len(q, A(1)), p = qd_cf_data_ptr(q, A(1));
    free(s->data);
    s->data = malloc(n ? n : 1);
    if (n) memcpy(s->data, qd_ptr(q, p), n);
    s->n = n;
    s->final = A(2) & 0xFF;
}
static void f_CGImageSourceGetStatus(qd_t *q) { src_t *s = src_of(q, A(0)); RET(s ? (uint32_t)status_of(s) : (uint32_t)ST_INVALID); }
static void f_CGImageSourceGetStatusAtIndex(qd_t *q)
{
    src_t *s = src_of(q, A(0));
    RET(s && !A(1) ? (uint32_t)status_of(s) : (uint32_t)ST_INVALID);
}
static void f_CGImageSourceGetCount(qd_t *q)
{
    src_t *s = src_of(q, A(0));
    int w, h;
    RET(s && s->n && uti_of(s->data, s->n) && (s->final || header_size(s->data, s->n, &w, &h)) ? 1 : 0);
}
static void f_CGImageSourceGetType(qd_t *q)
{
    src_t *s = src_of(q, A(0));
    const char *t = s && s->n ? uti_of(s->data, s->n) : NULL;
    RET(t ? qd_cf_string(q, t) : 0);
}
static void f_CGImageSourceGetTypeID(qd_t *q) { RET(TID_IMAGE_SOURCE); }

/* property keys: the strings Apple documents (programs compare them by value) */
static uint32_t key_w, key_h, key_depth, key_orient, key_model, key_alpha, key_dpi_w, key_dpi_h, key_gif, key_delay, key_loop, key_filesize;
#define KEY(var, sym, text) static void init_##var(qd_t *q, uint32_t a) { var = qd_cf_string(q, text); qd_w32(q, a, var); }
KEY(key_w, kCGImagePropertyPixelWidth, "PixelWidth")
KEY(key_h, kCGImagePropertyPixelHeight, "PixelHeight")
KEY(key_depth, kCGImagePropertyDepth, "Depth")
KEY(key_orient, kCGImagePropertyOrientation, "Orientation")
KEY(key_model, kCGImagePropertyColorModel, "ColorModel")
KEY(key_alpha, kCGImagePropertyHasAlpha, "HasAlpha")
KEY(key_dpi_w, kCGImagePropertyDPIWidth, "DPIWidth")
KEY(key_dpi_h, kCGImagePropertyDPIHeight, "DPIHeight")
KEY(key_gif, kCGImagePropertyGIFDictionary, "{GIF}")
KEY(key_delay, kCGImagePropertyGIFDelayTime, "DelayTime")
KEY(key_loop, kCGImagePropertyGIFLoopCount, "LoopCount")
KEY(key_filesize, kCGImagePropertyFileSize, "FileSize")
static uint32_t K(qd_t *q, uint32_t *var, const char *text) { if (!*var) *var = qd_cf_string(q, text); return *var; }

static void f_CGImageSourceCopyPropertiesAtIndex(qd_t *q)
{
    src_t *s = src_of(q, A(0));
    int w = 0, h = 0;
    if (!s || A(1) || !s->n || !header_size(s->data, s->n, &w, &h)) {
        if (s && s->final && s->n && !A(1)) {
            uint8_t *px = decode(s, &w, &h);
            free(px);
            if (!px) { RET(0); return; }
        } else { RET(0); return; }
    }
    uint32_t d = qd_cf_dict(q);
    qd_cf_dict_set(q, d, K(q, &key_w, "PixelWidth"), qd_cf_number(q, w));
    qd_cf_dict_set(q, d, K(q, &key_h, "PixelHeight"), qd_cf_number(q, h));
    qd_cf_dict_set(q, d, K(q, &key_depth, "Depth"), qd_cf_number(q, 8));
    qd_cf_dict_set(q, d, K(q, &key_model, "ColorModel"), qd_cf_string(q, "RGB"));
    qd_cf_dict_set(q, d, K(q, &key_dpi_w, "DPIWidth"), qd_cf_number(q, 72));
    qd_cf_dict_set(q, d, K(q, &key_dpi_h, "DPIHeight"), qd_cf_number(q, 72));
    if (!strcmp(uti_of(s->data, s->n) ? uti_of(s->data, s->n) : "", "com.compuserve.gif")) {
        uint32_t g = qd_cf_dict(q);
        qd_cf_dict_set(q, g, K(q, &key_delay, "DelayTime"), qd_cf_number(q, 0.1));
        qd_cf_dict_set(q, d, K(q, &key_gif, "{GIF}"), g);
    }
    RET(d);
}
static void f_CGImageSourceCopyProperties(qd_t *q)
{
    src_t *s = src_of(q, A(0));
    if (!s) { RET(0); return; }
    uint32_t d = qd_cf_dict(q);
    qd_cf_dict_set(q, d, K(q, &key_filesize, "FileSize"), qd_cf_number(q, (double)s->n));
    if (s->n && uti_of(s->data, s->n) && !strcmp(uti_of(s->data, s->n), "com.compuserve.gif")) {
        uint32_t g = qd_cf_dict(q);
        qd_cf_dict_set(q, g, K(q, &key_loop, "LoopCount"), qd_cf_number(q, 0));
        qd_cf_dict_set(q, d, K(q, &key_gif, "{GIF}"), g);
    }
    RET(d);
}
static void f_CGImageSourceCreateImageAtIndex(qd_t *q)
{
    src_t *s = src_of(q, A(0));
    if (!s || A(1) || !s->n) { RET(0); return; }
    int w = 0, h = 0;
    uint8_t *px = decode(s, &w, &h);
    if (!px) { RET(0); return; }
    uint32_t img = qd_cg_image_rgba(q, px, w, h);
    free(px);
    RET(img);
}
static void f_CGImageSourceCopyTypeIdentifiers(qd_t *q)
{
    uint32_t a = qd_cf_array(q);
    static const char *const t[] = { "public.png", "public.jpeg", "com.compuserve.gif", "com.microsoft.bmp", "public.tiff", "com.microsoft.ico" };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) qd_cf_array_append(q, a, qd_cf_string(q, t[i]));
    RET(a);
}

/* ---- Uniform Type Identifiers (LaunchServices): a fixed table of the common types ---- */
static const struct { const char *uti, *ext, *mime, *parent; } uti_tab[] = {
    { "public.html", "html", "text/html", "public.text" },
    { "public.xhtml", "xhtml", "application/xhtml+xml", "public.xml" },
    { "public.xml", "xml", "application/xml", "public.text" },
    { "public.plain-text", "txt", "text/plain", "public.text" },
    { "public.rtf", "rtf", "text/rtf", "public.text" },
    { "com.netscape.javascript-source", "js", "text/javascript", "public.text" },
    { "public.css", "css", "text/css", "public.text" },
    { "public.png", "png", "image/png", "public.image" },
    { "public.jpeg", "jpeg", "image/jpeg", "public.image" },
    { "public.jpeg", "jpg", "image/jpeg", "public.image" },
    { "com.compuserve.gif", "gif", "image/gif", "public.image" },
    { "public.tiff", "tiff", "image/tiff", "public.image" },
    { "com.microsoft.bmp", "bmp", "image/bmp", "public.image" },
    { "com.microsoft.ico", "ico", "image/x-icon", "public.image" },
    { "com.apple.icns", "icns", "image/x-icns", "public.image" },
    { "com.adobe.pdf", "pdf", "application/pdf", "public.data" },
    { "public.zip-archive", "zip", "application/zip", "public.data" },
    { "public.mp3", "mp3", "audio/mpeg", "public.audio" },
    { "public.mpeg-4-audio", "m4a", "audio/mp4", "public.audio" },
    { "public.mpeg-4", "mp4", "video/mp4", "public.movie" },
    { "com.apple.quicktime-movie", "mov", "video/quicktime", "public.movie" },
    { "com.apple.web-archive", "webarchive", "application/x-webarchive", "public.data" },
    { "com.apple.disk-image-udif", "dmg", "application/x-apple-diskimage", "public.data" },
};
#define UTI_N (sizeof uti_tab / sizeof uti_tab[0])
static const char *const ut_ext = "public.filename-extension", *const ut_mime = "public.mime-type";
static uint32_t ut_tag_ext, ut_tag_mime, ut_tag_ostype, ut_t_html, ut_t_text, ut_t_plain, ut_t_image, ut_t_png,
    ut_t_jpeg, ut_t_gif, ut_t_tiff, ut_t_data, ut_t_url, ut_t_fileurl, ut_t_folder, ut_t_app, ut_t_pdf, ut_t_audio,
    ut_t_movie, ut_t_item, ut_t_content;
KEY(ut_tag_ext, kUTTagClassFilenameExtension, "public.filename-extension")
KEY(ut_tag_mime, kUTTagClassMIMEType, "public.mime-type")
KEY(ut_tag_ostype, kUTTagClassOSType, "com.apple.ostype")
KEY(ut_t_html, kUTTypeHTML, "public.html")
KEY(ut_t_text, kUTTypeText, "public.text")
KEY(ut_t_plain, kUTTypePlainText, "public.plain-text")
KEY(ut_t_image, kUTTypeImage, "public.image")
KEY(ut_t_png, kUTTypePNG, "public.png")
KEY(ut_t_jpeg, kUTTypeJPEG, "public.jpeg")
KEY(ut_t_gif, kUTTypeGIF, "com.compuserve.gif")
KEY(ut_t_tiff, kUTTypeTIFF, "public.tiff")
KEY(ut_t_data, kUTTypeData, "public.data")
KEY(ut_t_url, kUTTypeURL, "public.url")
KEY(ut_t_fileurl, kUTTypeFileURL, "public.file-url")
KEY(ut_t_folder, kUTTypeFolder, "public.folder")
KEY(ut_t_app, kUTTypeApplication, "com.apple.application")
KEY(ut_t_pdf, kUTTypePDF, "com.adobe.pdf")
KEY(ut_t_audio, kUTTypeAudio, "public.audio")
KEY(ut_t_movie, kUTTypeMovie, "public.movie")
KEY(ut_t_item, kUTTypeItem, "public.item")
KEY(ut_t_content, kUTTypeContent, "public.content")

/* UTTypeCopyPreferredTagWithClass(uti, tagClass) */
static void f_UTTypeCopyPreferredTagWithClass(qd_t *q)
{
    const char *u = qd_cf_cstr(q, A(0)), *c = qd_cf_cstr(q, A(1));
    if (!u || !c) { RET(0); return; }
    for (unsigned i = 0; i < UTI_N; i++)
        if (!strcasecmp(uti_tab[i].uti, u)) {
            if (!strcmp(c, ut_ext)) { RET(qd_cf_string(q, uti_tab[i].ext)); return; }
            if (!strcmp(c, ut_mime)) { RET(qd_cf_string(q, uti_tab[i].mime)); return; }
        }
    RET(0);
}
/* UTCreateStringForOSType(OSType): the four characters as a CFString */
static void f_UTCreateStringForOSType(qd_t *q)
{
    uint32_t t = A(0);
    char b[5] = { (char)(t >> 24), (char)(t >> 16), (char)(t >> 8), (char)t, 0 };
    RET(qd_cf_string(q, b));
}
/* UTGetOSTypeFromString(CFString): its first four characters */
static void f_UTGetOSTypeFromString(qd_t *q)
{
    const char *s = qd_cf_cstr(q, A(0));
    uint32_t t = 0;
    for (int k = 0; k < 4; k++) t = t << 8 | (uint8_t)(s && strlen(s) > (size_t)k ? s[k] : ' ');
    RET(s && *s ? t : 0);
}
/* UTTypeCreatePreferredIdentifierForTag(tagClass, tag, conformingTo): unknown tags get a dyn. identifier */
static void f_UTTypeCreatePreferredIdentifierForTag(qd_t *q)
{
    const char *c = qd_cf_cstr(q, A(0)), *t = qd_cf_cstr(q, A(1));
    if (!c || !t) { RET(0); return; }
    int ext = !strcmp(c, ut_ext), mime = !strcmp(c, ut_mime);
    for (unsigned i = 0; i < UTI_N; i++)
        if ((ext && !strcasecmp(uti_tab[i].ext, t)) || (mime && !strcasecmp(uti_tab[i].mime, t))) {
            RET(qd_cf_string(q, uti_tab[i].uti));
            return;
        }
    char buf[300];
    snprintf(buf, sizeof buf, "dyn.qrx-%s-%s", ext ? "ext" : mime ? "mime" : "tag", t);
    RET(qd_cf_string(q, buf));
}
static void f_UTTypeCreateAllIdentifiersForTag(qd_t *q)
{
    f_UTTypeCreatePreferredIdentifierForTag(q);
    uint32_t s = q->p.cpu.gpr[3], a = qd_cf_array(q);
    if (s) qd_cf_array_append(q, a, s);
    RET(a);
}
static const char *uti_parent(const char *u)
{
    for (unsigned i = 0; i < UTI_N; i++)
        if (!strcasecmp(uti_tab[i].uti, u)) return uti_tab[i].parent;
    if (!strcmp(u, "public.text") || !strcmp(u, "public.image") || !strcmp(u, "public.audio") ||
        !strcmp(u, "public.movie")) return "public.content";
    if (!strcmp(u, "public.content") || !strcmp(u, "public.data")) return "public.item";
    return NULL;
}
static void f_UTTypeConformsTo(qd_t *q)
{
    const char *a = qd_cf_cstr(q, A(0)), *b = qd_cf_cstr(q, A(1));
    if (!a || !b) { RET(0); return; }
    if (!strcmp(b, "public.data") && strncmp(a, "public.folder", 13)) { RET(1); return; }
    for (int d = 0; a && d < 8; d++, a = uti_parent(a))
        if (!strcasecmp(a, b)) { RET(1); return; }
    RET(0);
}
static void f_UTTypeEqual(qd_t *q)
{
    const char *a = qd_cf_cstr(q, A(0)), *b = qd_cf_cstr(q, A(1));
    RET(a && b && !strcasecmp(a, b));
}
static void f_UTTypeCopyDescription(qd_t *q) { RET(0); }
static void f_UTTypeCopyDeclaration(qd_t *q) { RET(0); }

#define X(n) { "_" #n, f_##n }
#define KX(var, sym) { "_" #sym, NULL, 4, init_##var }
const qd_export_t qd_imageio[] = {
    X(CGImageSourceCreateWithData), X(CGImageSourceCreateWithDataProvider), X(CGImageSourceCreateWithURL), X(CGImageSourceCreateIncremental),
    X(CGImageSourceUpdateData), X(CGImageSourceGetStatus), X(CGImageSourceGetStatusAtIndex), X(CGImageSourceGetCount),
    X(CGImageSourceGetType), X(CGImageSourceGetTypeID), X(CGImageSourceCopyPropertiesAtIndex), X(CGImageSourceCopyProperties),
    X(CGImageSourceCreateImageAtIndex), { "_CGImageSourceCreateThumbnailAtIndex", f_CGImageSourceCreateImageAtIndex },
    X(CGImageSourceCopyTypeIdentifiers),
    X(UTTypeCopyPreferredTagWithClass), X(UTCreateStringForOSType), X(UTGetOSTypeFromString), X(UTTypeCreatePreferredIdentifierForTag), X(UTTypeCreateAllIdentifiersForTag),
    X(UTTypeConformsTo), X(UTTypeEqual), X(UTTypeCopyDescription), X(UTTypeCopyDeclaration),
    KX(ut_tag_ext, kUTTagClassFilenameExtension), KX(ut_tag_mime, kUTTagClassMIMEType), KX(ut_tag_ostype, kUTTagClassOSType),
    KX(ut_t_html, kUTTypeHTML), KX(ut_t_text, kUTTypeText), KX(ut_t_plain, kUTTypePlainText), KX(ut_t_image, kUTTypeImage),
    KX(ut_t_png, kUTTypePNG), KX(ut_t_jpeg, kUTTypeJPEG), KX(ut_t_gif, kUTTypeGIF), KX(ut_t_tiff, kUTTypeTIFF),
    KX(ut_t_data, kUTTypeData), KX(ut_t_url, kUTTypeURL), KX(ut_t_fileurl, kUTTypeFileURL), KX(ut_t_folder, kUTTypeFolder),
    KX(ut_t_app, kUTTypeApplication), KX(ut_t_pdf, kUTTypePDF), KX(ut_t_audio, kUTTypeAudio), KX(ut_t_movie, kUTTypeMovie),
    KX(ut_t_item, kUTTypeItem), KX(ut_t_content, kUTTypeContent),
    KX(key_w, kCGImagePropertyPixelWidth), KX(key_h, kCGImagePropertyPixelHeight), KX(key_depth, kCGImagePropertyDepth),
    KX(key_orient, kCGImagePropertyOrientation), KX(key_model, kCGImagePropertyColorModel), KX(key_alpha, kCGImagePropertyHasAlpha),
    KX(key_dpi_w, kCGImagePropertyDPIWidth), KX(key_dpi_h, kCGImagePropertyDPIHeight), KX(key_gif, kCGImagePropertyGIFDictionary),
    KX(key_delay, kCGImagePropertyGIFDelayTime), KX(key_loop, kCGImagePropertyGIFLoopCount), KX(key_filesize, kCGImagePropertyFileSize),
    { NULL, NULL },
};
