/* RAR for ARES AV without the non-free UnRAR: ClamAV's unrar interface (libclamunrar_iface/unrar_iface.h,
 * the five libclamunrar_iface_LTX_unrar_* functions) on libarchive's own RAR readers (BSD licence;
 * RAR 1.5 to 4.x and RAR5, written from the format, not from RARLAB's code). libclamav is built with
 * UNRAR_LINKED and calls these directly (cli_scanrar_file in scanners.c): open, then for each entry
 * peek its header and extract it to a temporary file or skip it.
 *
 * libarchive does not tell an entry's CRC32 and compression method, which libclamav matches against
 * container metadata signatures (.cdb); a small walker over the archive's file headers (RAR4 and RAR5
 * block layout) reads them in the same order, checked by name, and leaves 0 where it cannot.
 * Not possible with libarchive: encrypted entries (reported as encrypted, as with UnRAR, for the
 * heuristic), archives whose headers are encrypted (UNRAR_ENCRYPTED at open), multi-volume sets beyond
 * the first volume, archive comments. */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <archive.h>
#include <archive_entry.h>
#include "unrar_iface.h"

struct rar_meta { uint32_t crc; uint8_t method; char name[256]; };
struct ares_rar {
    struct archive *a;
    struct archive_entry *e;          /* the entry peeked, until extracted or skipped */
    int have_entry, debug;
    struct rar_meta *meta;            /* file headers in archive order */
    int nmeta, next;                  /* next: index of the entry peeked next */
    char buf[64 * 1024];              /* extraction (no __thread: m68k64 AROS has no native TLS) */
};

/* ------------------------------------------------------------------ the header walker */
static int add_meta(struct ares_rar *h, uint32_t crc, uint8_t method, const char *name, size_t nlen)
{
    if (h->nmeta % 64 == 0) {
        struct rar_meta *m = realloc(h->meta, (h->nmeta + 64) * sizeof *m);
        if (!m) return -1;
        h->meta = m;
    }
    struct rar_meta *m = &h->meta[h->nmeta++];
    m->crc = crc; m->method = method;
    if (nlen >= sizeof m->name) nlen = sizeof m->name - 1;
    memcpy(m->name, name, nlen); m->name[nlen] = 0;
    for (char *p = m->name; *p; p++) if (*p == '\\') *p = '/';
    return 0;
}
static uint32_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
/* RAR5 variable-length integer at *p (at most end); 0 on a broken one */
static int vint(const uint8_t **p, const uint8_t *end, uint64_t *v)
{
    *v = 0;
    for (int s = 0; s < 64 && *p < end; s += 7) {
        uint8_t b = *(*p)++;
        *v |= (uint64_t)(b & 0x7F) << s;
        if (!(b & 0x80)) return 1;
    }
    return 0;
}
/* returns 1 if the archive's headers are encrypted, 0 otherwise (also when it cannot tell) */
static int walk(struct ares_rar *h, FILE *f)
{
    uint8_t sig[8], b[4096];
    if (fread(sig, 1, 8, f) != 8) return 0;
    if (!memcmp(sig, "Rar!\x1a\x07\x01\x00", 8)) {                         /* RAR5 */
        long pos = 8;
        for (int n = 0; n < 100000; n++) {
            if (fseek(f, pos, SEEK_SET)) return 0;
            size_t got = fread(b, 1, sizeof b, f);
            if (got < 7) return 0;
            const uint8_t *p = b + 4, *end = b + got;
            uint64_t hsize, type, flags, extra = 0, data = 0;
            if (!vint(&p, end, &hsize)) return 0;
            long body = pos + (long)(p - b);
            if (!vint(&p, end, &type) || !vint(&p, end, &flags)) return 0;
            if ((flags & 1) && !vint(&p, end, &extra)) return 0;
            if ((flags & 2) && !vint(&p, end, &data)) return 0;
            if (type == 4) return 1;                                         /* encryption header */
            if (type == 5) return 0;                                         /* end of archive */
            if (type == 2) {                                                 /* file */
                uint64_t ff, usize, attr, ci, os, nlen;
                uint32_t crc = 0;
                if (!vint(&p, end, &ff) || !vint(&p, end, &usize) || !vint(&p, end, &attr)) return 0;
                if (ff & 2) p += 4;                                          /* mtime */
                if (ff & 4) { if (p + 4 > end) return 0; crc = le32(p); p += 4; }
                if (!vint(&p, end, &ci) || !vint(&p, end, &os) || !vint(&p, end, &nlen)) return 0;
                if (p + nlen > end) return 0;
                if (add_meta(h, crc, (uint8_t)((ci >> 7) & 7), (const char *)p, (size_t)nlen)) return 0;
            }
            if (hsize > (1u << 21) || data > ((uint64_t)1 << 40)) return 0;
            pos = body + (long)hsize + (long)data;
        }
        return 0;
    }
    if (!memcmp(sig, "Rar!\x1a\x07\x00", 7)) {                              /* RAR 1.5 - 4.x */
        long pos = 7;
        for (int n = 0; n < 100000; n++) {
            if (fseek(f, pos, SEEK_SET)) return 0;
            size_t got = fread(b, 1, sizeof b, f);
            if (got < 7) return 0;
            uint32_t type = b[2], flags = le16(b + 3), hsize = le16(b + 5);
            uint64_t add = 0;
            if (hsize < 7) return 0;
            if (type == 0x73 && (flags & 0x0080)) return 1;                  /* main header: encrypted headers */
            if (type == 0x7B) return 0;                                      /* end of archive */
            if (type == 0x74) {                                              /* file */
                if (got < 32) return 0;
                uint64_t pack = le32(b + 7);
                uint32_t nlen = le16(b + 26);
                size_t off = 32;
                if (flags & 0x100) { pack |= (uint64_t)le32(b + 32) << 32; off += 8; }
                if (off + nlen > got) return 0;
                /* a Unicode name follows the ASCII one after a 0 byte (flag 0x200): the ASCII part */
                size_t l = 0;
                while (l < nlen && b[off + l]) l++;
                if (add_meta(h, le32(b + 16), b[26 - 1], (const char *)b + off, l)) return 0;
                add = pack;
            } else if (flags & 0x8000) {
                if (got < 11) return 0;
                add = le32(b + 7);
            }
            pos += (long)hsize + (long)add;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ the interface */
#define DBG(h, ...) do { if ((h)->debug) { fprintf(stderr, "LibClamAV debug: ares_unrar: " __VA_ARGS__); } } while (0)

cl_unrar_error_t unrar_open(const char *filename, void **hArchive, char **comment, uint32_t *comment_size, uint8_t debug_flag)
{
    if (!filename || !hArchive) return UNRAR_ERR;
    if (comment) *comment = NULL;
    if (comment_size) *comment_size = 0;
    struct ares_rar *h = calloc(1, sizeof *h);
    if (!h) return UNRAR_EMEM;
    h->debug = debug_flag;
    FILE *f = fopen(filename, "rb");
    if (!f) { free(h); return UNRAR_EOPEN; }
    int enc = walk(h, f);
    fclose(f);
    if (enc) { DBG(h, "headers are encrypted\n"); free(h->meta); free(h); return UNRAR_ENCRYPTED; }
    h->a = archive_read_new();
    if (!h->a) { free(h->meta); free(h); return UNRAR_EMEM; }
    archive_read_support_format_rar(h->a);
    archive_read_support_format_rar5(h->a);
    if (archive_read_open_filename(h->a, filename, 64 * 1024) != ARCHIVE_OK) {
        DBG(h, "open: %s\n", archive_error_string(h->a));
        archive_read_free(h->a); free(h->meta); free(h);
        return UNRAR_EOPEN;
    }
    DBG(h, "opened %s, %d file headers\n", filename, h->nmeta);
    *hArchive = h;
    return UNRAR_OK;
}

cl_unrar_error_t unrar_peek_file_header(void *hArchive, unrar_metadata_t *md)
{
    struct ares_rar *h = hArchive;
    if (!h || !md) return UNRAR_ERR;
    if (h->have_entry) {                     /* the caller neither extracted nor skipped: skip now */
        archive_read_data_skip(h->a);
        h->have_entry = 0;
    }
    int r = archive_read_next_header(h->a, &h->e);
    if (r == ARCHIVE_EOF) return UNRAR_BREAK;
    if (r < ARCHIVE_WARN) {
        const char *err = archive_error_string(h->a);
        DBG(h, "header: %s\n", err ? err : "?");
        if (err && (strstr(err, "ncrypt") || strstr(err, "assword"))) return UNRAR_ENCRYPTED;
        return UNRAR_ERR;
    }
    h->have_entry = 1;
    memset(md, 0, sizeof *md);
    const char *name = archive_entry_pathname(h->e);
    if (!name) name = archive_entry_pathname_utf8(h->e);
    snprintf(md->filename, sizeof md->filename, "%s", name ? name : "");
    md->unpack_size = archive_entry_size_is_set(h->e) ? (uint64_t)archive_entry_size(h->e) : 0;
    md->pack_size = md->unpack_size;          /* libarchive has no packed size; only for display */
    md->is_dir = archive_entry_filetype(h->e) == AE_IFDIR;
    md->encrypted = archive_entry_is_data_encrypted(h->e) || archive_entry_is_metadata_encrypted(h->e);
    /* CRC and method from the header walker, when its entry has the same name */
    if (h->next < h->nmeta) {
        const char *wn = h->meta[h->next].name, *ln = md->filename;
        size_t wl = strlen(wn);
        while (wl && wn[wl - 1] == '/') wl--;
        if (!strncmp(wn, ln, wl) && (ln[wl] == 0 || ln[wl] == '/')) {
            md->crc = h->meta[h->next].crc;
            md->method = h->meta[h->next].method;
        }
    }
    h->next++;
    return UNRAR_OK;
}

cl_unrar_error_t unrar_extract_file(void *hArchive, const char *destPath, char *outputBuffer)
{
    struct ares_rar *h = hArchive;
    (void)outputBuffer;
    if (!h || !destPath || !h->have_entry) return UNRAR_ERR;
    h->have_entry = 0;
    int fd = open(destPath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return UNRAR_EOPEN;
    char *buf = h->buf;
    long long total = 0;
    ssize_t n;
    while ((n = archive_read_data(h->a, buf, sizeof h->buf)) > 0) {
        for (ssize_t w = 0; w < n;) {
            ssize_t k = write(fd, buf + w, (size_t)(n - w));
            if (k <= 0) { close(fd); return UNRAR_ERR; }
            w += k;
        }
        total += n;
    }
    close(fd);
    if (n < 0) {
        /* damaged data: what came out is scanned anyway (UnRAR's "bad data" is a warning too) */
        DBG(h, "extract: %s after %lld bytes\n", archive_error_string(h->a), total);
        if (total == 0) return UNRAR_ERR;
    }
    return UNRAR_OK;
}

cl_unrar_error_t unrar_skip_file(void *hArchive)
{
    struct ares_rar *h = hArchive;
    if (!h) return UNRAR_ERR;
    if (h->have_entry) {
        h->have_entry = 0;
        if (archive_read_data_skip(h->a) < ARCHIVE_WARN) return UNRAR_ERR;
    }
    return UNRAR_OK;
}

void unrar_close(void *hArchive)
{
    struct ares_rar *h = hArchive;
    if (!h) return;
    if (h->a) archive_read_free(h->a);
    free(h->meta);
    free(h);
}
