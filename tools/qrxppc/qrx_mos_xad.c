/* QRXMorphOS: xadmaster.library (the archive library of AmigaOS and MorphOS) as HLE.
 *
 * MorphOS programs call it through the 68k emulation (68k registers in the EmulHandle); the vectors
 * are those of the 68k library (AROS' include/amigaos/inline/xadmaster_protos.h), the structures
 * those of libraries/xadmaster.h (xadArchiveInfo, xadFileInfo, xadClient, xadDate).
 *
 * The archivers are built in: LhA (-lh0-, -lh4- to -lh7-, -lz4-, -lhd-; header levels 0, 1, 2) and
 * Zip (stored, deflated through zlib) - what Aminet and MorphOS packages come in.  Input: a file
 * name (XAD_INFILENAME) or memory (XAD_INMEMORY + XAD_INSIZE); output: a file name
 * (XAD_OUTFILENAME, with XAD_MAKEDIRECTORY and XAD_OVERWRITE) or memory (XAD_OUTMEMORY +
 * XAD_OUTSIZE).  xadGetInfoA lists the entries as xadFileInfo, xadFileUnArcA extracts entry
 * XAD_ENTRYNUMBER.  Disk archives, hooks, file handles and passwords are not supported. */

#include "qrx_mos.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <zlib.h>

#define RD8(a) qrx_mos_rd8(m, (a))
#define RD16(a) qrx_mos_rd16(m, (a))
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define WR32(a, v) qrx_mos_wr32(m, (a), (uint32_t)(v))

#define TAG_USER 0x80000000u
#define XAD_INSIZE (TAG_USER + 1)
#define XAD_INFILENAME (TAG_USER + 2)
#define XAD_INMEMORY (TAG_USER + 4)
#define XAD_OUTSIZE (TAG_USER + 10)
#define XAD_OUTFILENAME (TAG_USER + 11)
#define XAD_OUTMEMORY (TAG_USER + 13)
#define XAD_OBJNAMESIZE (TAG_USER + 20)
#define XAD_OBJCOMMENTSIZE (TAG_USER + 21)
#define XAD_ENTRYNUMBER (TAG_USER + 52)
#define XAD_OVERWRITE (TAG_USER + 54)
#define XAD_MAKEDIRECTORY (TAG_USER + 55)

enum { E_OK = 0, E_UNKNOWN, E_INPUT, E_OUTPUT, E_BADPARAMS, E_NOMEMORY, E_ILLEGALDATA,
       E_NOTSUPPORTED, E_RESOURCE, E_DECRUNCH, E_FILETYPE, E_OPENFILE, E_SKIP, E_BREAK,
       E_FILEEXISTS, E_PASSWORD, E_MAKEDIR, E_CHECKSUM };

/* sizes and offsets */
#define AI_SIZE 76u          /* xadArchiveInfo: Client 0, Flags 12, InSize 28, FileInfo 40, CurFile 48 */
#define FI_SIZE 100u         /* xadFileInfo: Next 0, EntryNumber 4, Flags 16, FileName 20, Comment 24,
                              * Protection 28, Size 48, CrunchSize 56, Date 64 (16), DataPos 84 */
#define FIF_DIRECTORY 2u
#define FIF_LINK 4u
#define FIF_NODATE 64u

/* ------------------------------------------------------------------ tags */

static int find_tag(qrx_mos_t *m, uint32_t list, uint32_t tag, uint32_t *val)
{
    int guard = 0;
    while (list && guard++ < 1000) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == 0)
            return 0;
        if (t == 2) {           /* TAG_MORE */
            list = d;
            continue;
        }
        if (t == 3) {           /* TAG_SKIP */
            list += 8 * (d + 1);
            continue;
        }
        if (t == tag) {
            *val = d;
            return 1;
        }
        list += 8;
    }
    return 0;
}

/* ------------------------------------------------------------------ archives */

typedef struct {
    char name[512];
    char method[6];
    uint32_t size, csize, dpos, mtime, attr, crc;
    int dir;
} xent_t;

typedef struct xarc {
    struct xarc *next;
    uint32_t ai;               /* the guest xadArchiveInfo */
    uint8_t *data;
    uint32_t len;
    int zip;
    xent_t *e;
    int n;
} xarc_t;

static xarc_t *arcs;

static xarc_t *arc_of(uint32_t ai)
{
    xarc_t *a;
    for (a = arcs; a; a = a->next)
        if (a->ai == ai)
            return a;
    return NULL;
}

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

static time_t dos_time(uint32_t t)
{
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_sec = (int)(t & 31) * 2;
    tm.tm_min = (int)(t >> 5 & 63);
    tm.tm_hour = (int)(t >> 11 & 31);
    tm.tm_mday = (int)(t >> 16 & 31);
    tm.tm_mon = (int)(t >> 21 & 15) - 1;
    tm.tm_year = (int)(t >> 25) + 80;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

static int add_entry(xarc_t *a, const xent_t *e)
{
    xent_t *n = realloc(a->e, sizeof(xent_t) * (size_t)(a->n + 1));
    if (!n)
        return 0;
    a->e = n;
    a->e[a->n++] = *e;
    return 1;
}

static void slashes(char *s)
{
    for (; *s; s++)
        if (*s == '\\' || (uint8_t)*s == 0xFF)
            *s = '/';
}

static int parse_lha(xarc_t *a)
{
    uint32_t pos = 0;
    while (pos + 22 <= a->len && a->data[pos]) {
        const uint8_t *h = a->data + pos;
        xent_t e;
        int level = h[20];
        uint32_t hs, next;
        char dir[512] = "";
        memset(&e, 0, sizeof(e));
        if (h[2] != '-' || h[6] != '-')
            return a->n > 0;
        memcpy(e.method, h + 2, 5);
        e.csize = le32(h + 7);
        e.size = le32(h + 11);
        if (level == 0 || level == 1) {
            uint32_t nl = h[21], ext;
            hs = (uint32_t)h[0] + 2u;
            if (pos + hs > a->len || 22 + nl > hs)
                return a->n > 0;
            memcpy(e.name, h + 22, nl < sizeof(e.name) - 1 ? nl : sizeof(e.name) - 1);
            e.mtime = (uint32_t)dos_time(le32(h + 15));
            e.attr = h[19];
            next = pos + hs;
            if (level == 1) {
                ext = le16(h + hs - 2);
                while (ext && next + ext <= a->len) {
                    const uint8_t *x = a->data + next;
                    if (x[0] == 1 && ext > 3)
                        memcpy(e.name, x + 1, ext - 3 < sizeof(e.name) - 1 ? ext - 3 : sizeof(e.name) - 1);
                    else if (x[0] == 2 && ext > 3)
                        memcpy(dir, x + 1, ext - 3 < sizeof(dir) - 1 ? ext - 3 : sizeof(dir) - 1);
                    next += ext;
                    e.csize -= ext;
                    ext = le16(x + ext - 2);
                }
            }
        } else if (level == 2) {
            uint32_t ext, off;
            hs = le16(h);
            e.mtime = le32(h + 15);
            off = 24;
            ext = le16(h + off);
            off += 2;
            while (ext && pos + off + ext <= a->len && off + ext <= hs) {
                const uint8_t *x = h + off;
                if (x[0] == 1 && ext > 3)
                    memcpy(e.name, x + 1, ext - 3 < sizeof(e.name) - 1 ? ext - 3 : sizeof(e.name) - 1);
                else if (x[0] == 2 && ext > 3)
                    memcpy(dir, x + 1, ext - 3 < sizeof(dir) - 1 ? ext - 3 : sizeof(dir) - 1);
                else if (x[0] == 0x40 && ext >= 5)
                    e.attr = le16(x + 1);
                off += ext;
                ext = le16(x + ext - 2);
            }
            next = pos + hs;
        } else {
            return a->n > 0;
        }
        if (dir[0]) {
            char full[sizeof(e.name)];
            size_t dl = strlen(dir);
            int sep = dl && dir[dl - 1] != '/' && (uint8_t)dir[dl - 1] != 0xFF;
            if (dl + (size_t)sep + strlen(e.name) < sizeof(full)) {
                memcpy(full, dir, dl);
                if (sep)
                    full[dl++] = '/';
                memcpy(full + dl, e.name, strlen(e.name) + 1);
                memcpy(e.name, full, strlen(full) + 1);
            }
        }
        slashes(e.name);
        e.dir = strcmp(e.method, "-lhd-") == 0;
        if (e.dir) {
            size_t l = strlen(e.name);
            if (l && e.name[l - 1] == '/')
                e.name[l - 1] = 0;
        }
        e.dpos = next;
        if (next + e.csize > a->len)
            return a->n > 0;
        if (!add_entry(a, &e))
            return 0;
        pos = next + e.csize;
    }
    return a->n > 0;
}

static int parse_zip(xarc_t *a)
{
    uint32_t i, eocd = 0, cd, n, p;
    if (a->len < 22)
        return 0;
    for (i = a->len - 22; i + 1 > 0 && a->len - i < 65557; i--) {
        if (le32(a->data + i) == 0x06054b50u) {
            eocd = i + 1;
            break;
        }
        if (!i)
            break;
    }
    if (!eocd)
        return 0;
    eocd--;
    n = le16(a->data + eocd + 10);
    cd = le32(a->data + eocd + 16);
    for (p = cd, i = 0; i < n && p + 46 <= a->len && le32(a->data + p) == 0x02014b50u; i++) {
        const uint8_t *c = a->data + p;
        uint32_t nl = le16(c + 28), xl = le16(c + 30), cl = le16(c + 32), lho = le32(c + 42);
        uint32_t method = le16(c + 10);
        xent_t e;
        memset(&e, 0, sizeof(e));
        memcpy(e.name, c + 46, nl < sizeof(e.name) - 1 ? nl : sizeof(e.name) - 1);
        slashes(e.name);
        e.csize = le32(c + 20);
        e.size = le32(c + 24);
        e.crc = le32(c + 16);
        e.mtime = (uint32_t)dos_time(le32(c + 12) >> 16 | le32(c + 12) << 16);
        snprintf(e.method, sizeof(e.method), "%u", method);
        if (strlen(e.name) && e.name[strlen(e.name) - 1] == '/') {
            e.dir = 1;
            e.name[strlen(e.name) - 1] = 0;
        }
        if (lho + 30 <= a->len && le32(a->data + lho) == 0x04034b50u)
            e.dpos = lho + 30 + le16(a->data + lho + 26) + le16(a->data + lho + 28);
        if (!e.dir && e.dpos + e.csize > a->len)
            break;
        if (!add_entry(a, &e))
            return 0;
        p += 46 + nl + xl + cl;
    }
    a->zip = 1;
    return a->n > 0;
}

/* ------------------------------------------------------------------ LhA decoder (-lh4- .. -lh7-) */

typedef struct {
    const uint8_t *in;
    uint32_t inlen, inpos;
    uint32_t bitbuf;           /* next bits, MSB first */
    int bitcount;
    uint16_t c_table[65536], p_table[65536];
    uint8_t c_len[510], p_len[19 + 17];
} lh_t;

static void lh_fill(lh_t *s)
{
    while (s->bitcount <= 24) {
        uint32_t b = s->inpos < s->inlen ? s->in[s->inpos] : 0;
        s->inpos++;
        s->bitbuf |= b << (24 - s->bitcount);
        s->bitcount += 8;
    }
}

static uint32_t lh_bits(lh_t *s, int n)
{
    uint32_t v;
    if (!n)
        return 0;
    lh_fill(s);
    v = s->bitbuf >> (32 - n);
    s->bitbuf <<= n;
    s->bitcount -= n;
    return v;
}

static uint32_t lh_peek16(lh_t *s)
{
    lh_fill(s);
    return s->bitbuf >> 16;
}

static void lh_skip(lh_t *s, int n)
{
    lh_fill(s);
    s->bitbuf <<= n;
    s->bitcount -= n;
}

/* canonical table: lengths -> a 16-bit lookup of symbol (len in the len array) */
static int lh_table(const uint8_t *len, int n, uint16_t *table)
{
    uint32_t count[17] = { 0 }, start[18], i;
    int k;
    for (k = 0; k < n; k++)
        if (len[k] <= 16)
            count[len[k]]++;
    start[1] = 0;
    for (i = 1; i <= 16; i++)
        start[i + 1] = start[i] + (count[i] << (16 - i));
    if (start[17] != 0x10000u) {
        /* a single code (or none): every lookup gives it */
        for (k = 0; k < n; k++)
            if (len[k]) {
                for (i = 0; i < 65536; i++)
                    table[i] = (uint16_t)k;
                return 1;
            }
        return 0;
    }
    for (k = 0; k < n; k++) {
        uint32_t l = len[k], c, span;
        if (!l)
            continue;
        c = start[l];
        span = 1u << (16 - l);
        for (i = 0; i < span; i++)
            table[c + i] = (uint16_t)k;
        start[l] += span;
    }
    return 1;
}

static int lh_read_pt(lh_t *s, int nn, int nbit, int ispecial)
{
    int n = (int)lh_bits(s, nbit), i, c;
    if (n == 0) {
        c = (int)lh_bits(s, nbit);
        for (i = 0; i < nn; i++)
            s->p_len[i] = 0;
        for (i = 0; i < 65536; i++)
            s->p_table[i] = (uint16_t)c;
        return 1;
    }
    if (n > nn)
        return 0;
    i = 0;
    while (i < n) {
        c = (int)lh_bits(s, 3);
        if (c == 7) {
            while (lh_bits(s, 1)) {
                c++;
                if (c > 16)
                    return 0;
            }
        }
        s->p_len[i++] = (uint8_t)c;
        if (i == ispecial) {
            c = (int)lh_bits(s, 2);
            while (c-- > 0 && i < nn)
                s->p_len[i++] = 0;
        }
    }
    while (i < nn)
        s->p_len[i++] = 0;
    return lh_table(s->p_len, nn, s->p_table);
}

static int lh_read_c(lh_t *s)
{
    int n = (int)lh_bits(s, 9), i, c;
    if (n == 0) {
        c = (int)lh_bits(s, 9);
        memset(s->c_len, 0, sizeof(s->c_len));
        for (i = 0; i < 65536; i++)
            s->c_table[i] = (uint16_t)c;
        return 1;
    }
    if (n > 510)
        return 0;
    i = 0;
    while (i < n) {
        c = s->p_table[lh_peek16(s)];
        lh_skip(s, s->p_len[c]);
        if (c <= 2) {
            if (c == 0)
                c = 1;
            else if (c == 1)
                c = (int)lh_bits(s, 4) + 3;
            else
                c = (int)lh_bits(s, 9) + 20;
            while (c-- > 0 && i < 510)
                s->c_len[i++] = 0;
        } else {
            s->c_len[i++] = (uint8_t)(c - 2);
        }
    }
    while (i < 510)
        s->c_len[i++] = 0;
    return lh_table(s->c_len, 510, s->c_table);
}

static int lh_decode(const uint8_t *in, uint32_t inlen, uint8_t *out, uint32_t outlen, int dicbit)
{
    lh_t *s = calloc(1, sizeof(lh_t));
    uint32_t op = 0, blocksize = 0;
    int np = dicbit + 1, pbit = dicbit <= 13 ? 4 : 5;
    if (!s)
        return 0;
    s->in = in;
    s->inlen = inlen;
    while (op < outlen) {
        uint32_t c;
        if (!blocksize) {
            blocksize = lh_bits(s, 16);
            if (!blocksize || !lh_read_pt(s, 19, 5, 3) || !lh_read_c(s) || !lh_read_pt(s, np, pbit, -1)) {
                free(s);
                return 0;
            }
        }
        blocksize--;
        c = s->c_table[lh_peek16(s)];
        lh_skip(s, s->c_len[c]);
        if (c < 256) {
            out[op++] = (uint8_t)c;
        } else {
            uint32_t len = c - 256 + 3, j, dist;
            j = s->p_table[lh_peek16(s)];
            lh_skip(s, s->p_len[j]);
            dist = j ? (1u << (j - 1)) + lh_bits(s, (int)j - 1) : 0;
            if (dist + 1 > op) {
                free(s);
                return 0;
            }
            while (len-- && op < outlen) {
                out[op] = out[op - dist - 1];
                op++;
            }
        }
        if (s->inpos > inlen + 4) {
            free(s);
            return 0;
        }
    }
    free(s);
    return 1;
}

/* -lz4- and -lh0- are stored; -lz5- (LArc) is not supported */
static int unpack(xarc_t *a, const xent_t *e, uint8_t *out)
{
    const uint8_t *in = a->data + e->dpos;
    if (e->dir)
        return 1;
    if (a->zip) {
        if (strcmp(e->method, "0") == 0) {
            memcpy(out, in, e->size);
            return 1;
        }
        if (strcmp(e->method, "8") == 0) {
            z_stream z;
            int r;
            memset(&z, 0, sizeof(z));
            if (inflateInit2(&z, -15) != Z_OK)
                return 0;
            z.next_in = (Bytef *)in;
            z.avail_in = e->csize;
            z.next_out = out;
            z.avail_out = e->size;
            r = inflate(&z, Z_FINISH);
            inflateEnd(&z);
            return r == Z_STREAM_END || (r == Z_OK && z.avail_out == 0) || (r == Z_BUF_ERROR && z.avail_out == 0);
        }
        return 0;
    }
    if (!strcmp(e->method, "-lh0-") || !strcmp(e->method, "-lz4-")) {
        memcpy(out, in, e->size);
        return 1;
    }
    if (!strcmp(e->method, "-lh4-")) return lh_decode(in, e->csize, out, e->size, 12);
    if (!strcmp(e->method, "-lh5-")) return lh_decode(in, e->csize, out, e->size, 13);
    if (!strcmp(e->method, "-lh6-")) return lh_decode(in, e->csize, out, e->size, 15);
    if (!strcmp(e->method, "-lh7-")) return lh_decode(in, e->csize, out, e->size, 16);
    return 0;
}

/* ------------------------------------------------------------------ guest side */

static uint32_t client_lha, client_zip;

static uint32_t make_client(qrx_mos_t *m, const char *name, uint32_t id)
{
    uint32_t c = qrx_mos_perm(m, 48, 4);
    WR16(c + 4, 1);
    WR16(c + 6, 13);
    WR16(c + 8, 1);
    WR32(c + 20, id);
    WR32(c + 24, qrx_mos_perm_str(m, name));
    return c;
}

static void put_date(qrx_mos_t *m, uint32_t d, uint32_t t)
{
    time_t tt = (time_t)t;
    struct tm *tm = localtime(&tt);
    if (!tm)
        return;
    WR32(d, 0);
    WR32(d + 4, tm->tm_year + 1900);
    WR8(d + 8, tm->tm_mon + 1);
    WR8(d + 9, tm->tm_wday ? tm->tm_wday : 7);
    WR8(d + 10, tm->tm_mday);
    WR8(d + 11, tm->tm_hour);
    WR8(d + 12, tm->tm_min);
    WR8(d + 13, tm->tm_sec);
}

/* xadAllocObjectA(D0 type, A0 tags) */
static uint32_t x_allocobject(qrx_mos_t *m)
{
    uint32_t type = QRX_D(0), tags = QRX_A(0), v = 0, size, o;
    switch (type) {
    case 1: return qrx_mos_alloc(m, AI_SIZE, 1u << 16);
    case 2: {
        uint32_t ns = 0, cs = 0;
        if (find_tag(m, tags, XAD_OBJNAMESIZE, &v)) ns = v;
        if (find_tag(m, tags, XAD_OBJCOMMENTSIZE, &v)) cs = v;
        o = qrx_mos_alloc(m, FI_SIZE + ns + cs, 1u << 16);
        if (o && ns) WR32(o + 20, o + FI_SIZE);
        if (o && cs) WR32(o + 24, o + FI_SIZE + ns);
        return o;
    }
    case 0x100:
        size = find_tag(m, tags, TAG_USER + 30, &v) ? v : 0;   /* XAD_OBJMEMBLOCKSIZE */
        return size ? qrx_mos_alloc(m, size, 1u << 16) : 0;
    default:
        return qrx_mos_alloc(m, 128, 1u << 16);
    }
}

static void free_arc(qrx_mos_t *m, uint32_t ai)
{
    xarc_t **pp, *a;
    uint32_t fi;
    for (pp = &arcs; (a = *pp) != NULL; pp = &a->next)
        if (a->ai == ai)
            break;
    if (!a)
        return;
    *pp = a->next;
    fi = RD32(ai + 40);
    while (fi) {
        uint32_t nx = RD32(fi);
        qrx_mos_dealloc(m, fi);
        fi = nx;
    }
    WR32(ai + 40, 0);
    WR32(ai + 0, 0);
    free(a->data);
    free(a->e);
    free(a);
}

/* xadFreeObjectA(A0 object, A1 tags) */
static uint32_t x_freeobject(qrx_mos_t *m)
{
    uint32_t o = QRX_A(0);
    if (o) {
        free_arc(m, o);
        qrx_mos_dealloc(m, o);
    }
    return 0;
}

static uint8_t *read_host(const char *path, uint32_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b = NULL;
    long n;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) >= 0 && n < 0x40000000L && fseek(f, 0, SEEK_SET) == 0 &&
        (b = malloc((size_t)n + 1)) != NULL) {
        if (fread(b, 1, (size_t)n, f) != (size_t)n) {
            free(b);
            b = NULL;
        } else {
            *len = (uint32_t)n;
        }
    }
    fclose(f);
    return b;
}

static int input(qrx_mos_t *m, uint32_t tags, uint8_t **data, uint32_t *len)
{
    uint32_t v, sz;
    char name[QRX_MOS_PATH], host[QRX_MOS_PATH];
    if (find_tag(m, tags, XAD_INFILENAME, &v)) {
        qrx_mos_str(m, v, name, sizeof(name));
        if (!qrx_mos_host_path(m, name, host, sizeof(host)))
            return E_OPENFILE;
        *data = read_host(host, len);
        return *data ? E_OK : E_OPENFILE;
    }
    if (find_tag(m, tags, XAD_INMEMORY, &v) && find_tag(m, tags, XAD_INSIZE, &sz)) {
        if (!qrx_mos_valid(m, v, sz))
            return E_BADPARAMS;
        *data = malloc(sz ? sz : 1);
        if (!*data)
            return E_NOMEMORY;
        memcpy(*data, m->mem + v, sz);
        *len = sz;
        return E_OK;
    }
    return E_NOTSUPPORTED;
}

/* xadGetInfoA(A0 ai, A1 tags) */
static uint32_t x_getinfo(qrx_mos_t *m)
{
    uint32_t ai = QRX_A(0), tags = QRX_A(1), prev = 0;
    xarc_t *a;
    int r, i;
    if (!ai)
        return E_BADPARAMS;
    free_arc(m, ai);
    a = calloc(1, sizeof(*a));
    if (!a)
        return E_NOMEMORY;
    a->ai = ai;
    if ((r = input(m, tags, &a->data, &a->len)) != E_OK) {
        free(a);
        return (uint32_t)r;
    }
    if (!parse_lha(a) && !parse_zip(a)) {
        free(a->data);
        free(a->e);
        free(a);
        return E_FILETYPE;
    }
    a->next = arcs;
    arcs = a;
    WR32(ai + 0, a->zip ? client_zip : client_lha);
    WR32(ai + 12, RD32(ai + 12) | 4u);   /* XADAIF_FILEARCHIVE */
    WR32(ai + 28, a->len);
    for (i = 0; i < a->n; i++) {
        xent_t *e = &a->e[i];
        size_t nl = strlen(e->name) + 1;
        uint32_t fi = qrx_mos_alloc(m, FI_SIZE + (uint32_t)nl, 1u << 16);
        if (!fi)
            return E_NOMEMORY;
        WR32(fi + 4, (uint32_t)i + 1u);
        WR32(fi + 16, e->dir ? FIF_DIRECTORY : 0);
        memcpy(m->mem + fi + FI_SIZE, e->name, nl);
        WR32(fi + 20, fi + FI_SIZE);
        WR32(fi + 28, (e->attr & 0x0F) ^ 0x0F ? 0 : 0);   /* RWED allowed */
        WR32(fi + 48, e->size);
        WR32(fi + 56, e->csize);
        put_date(m, fi + 64, e->mtime);
        WR32(fi + 84, e->dpos);
        if (prev)
            WR32(prev, fi);
        else
            WR32(ai + 40, fi);
        prev = fi;
    }
    return E_OK;
}

/* xadFreeInfo(A0 ai) */
static uint32_t x_freeinfo(qrx_mos_t *m)
{
    free_arc(m, QRX_A(0));
    return 0;
}

static int make_dirs(char *path)
{
    char *p;
    for (p = path + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0777);
            *p = '/';
        }
    }
    return 1;
}

/* xadFileUnArcA(A0 ai, A1 tags) */
static uint32_t x_fileunarc(qrx_mos_t *m)
{
    uint32_t ai = QRX_A(0), tags = QRX_A(1), num = 0, v = 0, sz = 0;
    xarc_t *a = arc_of(ai);
    xent_t *e;
    uint8_t *out;
    char name[QRX_MOS_PATH], host[QRX_MOS_PATH];
    if (!a)
        return E_BADPARAMS;
    if (!find_tag(m, tags, XAD_ENTRYNUMBER, &num) || num < 1 || (int)num > a->n)
        return E_BADPARAMS;
    e = &a->e[num - 1];
    out = malloc(e->size ? e->size : 1);
    if (!out)
        return E_NOMEMORY;
    if (!unpack(a, e, out)) {
        free(out);
        return E_DECRUNCH;
    }
    if (find_tag(m, tags, XAD_OUTMEMORY, &v) && find_tag(m, tags, XAD_OUTSIZE, &sz)) {
        if (sz < e->size || !qrx_mos_valid(m, v, e->size)) {
            free(out);
            return E_OUTPUT;
        }
        memcpy(m->mem + v, out, e->size);
        free(out);
        return E_OK;
    }
    if (find_tag(m, tags, XAD_OUTFILENAME, &v)) {
        FILE *f;
        uint32_t ow = 0, md = 0;
        struct stat st;
        qrx_mos_str(m, v, name, sizeof(name));
        if (!qrx_mos_host_path(m, name, host, sizeof(host))) {
            free(out);
            return E_OPENFILE;
        }
        find_tag(m, tags, XAD_OVERWRITE, &ow);
        find_tag(m, tags, XAD_MAKEDIRECTORY, &md);
        if (md)
            make_dirs(host);
        if (e->dir) {
            free(out);
            return mkdir(host, 0777) == 0 || stat(host, &st) == 0 ? E_OK : E_MAKEDIR;
        }
        if (!ow && stat(host, &st) == 0) {
            free(out);
            return E_FILEEXISTS;
        }
        f = fopen(host, "wb");
        if (!f) {
            free(out);
            return E_OPENFILE;
        }
        sz = (uint32_t)fwrite(out, 1, e->size, f);
        fclose(f);
        free(out);
        return sz == e->size ? E_OK : E_OUTPUT;
    }
    free(out);
    return E_NOTSUPPORTED;
}

static const char *const errtext[] = {
    "no error", "unknown error", "input data buffers border exceeded", "output data buffers border exceeded",
    "function called with illegal parameters", "not enough memory available", "data is corrupted",
    "command is not supported", "required resource missing", "error on decrunching", "unknown file type",
    "opening file failed", "file, disk has been skipped", "user break in progress hook",
    "file already exists", "missing or wrong password", "could not create directory", "wrong checksum",
};

static uint32_t x_geterrortext(qrx_mos_t *m)
{
    static uint32_t txt[sizeof(errtext) / sizeof(errtext[0])];
    uint32_t e = QRX_D(0);
    if (e >= sizeof(errtext) / sizeof(errtext[0]))
        e = 1;
    if (!txt[e])
        txt[e] = qrx_mos_perm_str(m, errtext[e]);
    return txt[e];
}

static uint32_t x_getclientinfo(qrx_mos_t *m)
{
    (void)m;
    return client_lha;
}

/* xadCalcCRC16/32(D0 id, D1 init, D2 size, A0 buffer): the standard ones (IBM CRC-16, CRC-32) */
static uint32_t x_crc16(qrx_mos_t *m)
{
    uint32_t crc = QRX_D(1) & 0xFFFFu, n = QRX_D(2), p = QRX_A(0), i;
    int b;
    for (i = 0; i < n; i++) {
        crc ^= RD8(p + i);
        for (b = 0; b < 8; b++)
            crc = crc & 1 ? (crc >> 1) ^ 0xA001u : crc >> 1;
    }
    return crc;
}

static uint32_t x_crc32(qrx_mos_t *m)
{
    uint32_t n = QRX_D(2), p = QRX_A(0);
    if (!qrx_mos_valid(m, p, n))
        return 0;
    return (uint32_t)crc32(QRX_D(1) ^ 0xFFFFFFFFu, m->mem + p, n) ^ 0xFFFFFFFFu;
}

static uint32_t x_allocvec(qrx_mos_t *m) { return qrx_mos_alloc(m, QRX_D(0) ? QRX_D(0) : 1, QRX_D(1)); }

static uint32_t x_copymem(qrx_mos_t *m)
{
    if (QRX_D(0) && qrx_mos_valid(m, QRX_A(0), QRX_D(0)) && qrx_mos_valid(m, QRX_A(1), QRX_D(0)))
        memmove(m->mem + QRX_A(1), m->mem + QRX_A(0), QRX_D(0));
    return 0;
}

static uint32_t x_notsupported(qrx_mos_t *m) { (void)m; return E_NOTSUPPORTED; }
static uint32_t x_zero(qrx_mos_t *m) { (void)m; return 0; }

static const qrx_mos_func_t xad_funcs[] = {
    { -30, "xadAllocObjectA", x_allocobject, 0 },
    { -36, "xadFreeObjectA", x_freeobject, 0 },
    { -42, "xadRecogFileA", x_zero, 0 },
    { -48, "xadGetInfoA", x_getinfo, 0 },
    { -54, "xadFreeInfo", x_freeinfo, 0 },
    { -60, "xadFileUnArcA", x_fileunarc, 0 },
    { -66, "xadDiskUnArcA", x_notsupported, 0 },
    { -72, "xadGetErrorText", x_geterrortext, 0 },
    { -78, "xadGetClientInfo", x_getclientinfo, 0 },
    { -84, "xadHookAccess", x_notsupported, 0 },
    { -90, "xadConvertDatesA", x_notsupported, 0 },
    { -96, "xadCalcCRC16", x_crc16, 0 },
    { -102, "xadCalcCRC32", x_crc32, 0 },
    { -108, "xadAllocVec", x_allocvec, 0 },
    { -114, "xadCopyMem", x_copymem, 0 },
    { -120, "xadHookTagAccessA", x_notsupported, 0 },
    { -126, "xadConvertProtectionA", x_notsupported, 0 },
    { -132, "xadGetDiskInfoA", x_notsupported, 0 },
    { -138, "xadDiskFileUnArcA", x_notsupported, 0 },
    { -144, "xadGetHookAccessA", x_notsupported, 0 },
    { -150, "xadFreeHookAccessA", x_zero, 0 },
    { -156, "xadAddFileEntryA", x_notsupported, 0 },
    { -162, "xadAddDiskEntryA", x_notsupported, 0 },
    { -168, "xadGetFilenameA", x_notsupported, 0 },
    { -174, "xadConvertNameA", x_zero, 0 },
};

const qrx_mos_libdef_t qrx_mos_xadmaster_lib = {
    "xadmaster.library", 13, 30, 64, xad_funcs, sizeof(xad_funcs) / sizeof(xad_funcs[0])
};

void qrx_mos_xad_init(qrx_mos_t *m)
{
    client_lha = make_client(m, "LhA", 1);
    client_zip = make_client(m, "Zip", 2);
}

/* the decoders, for the host test (test_mos_fast/test_xad) */
int qrx_xad_test_unpack(const uint8_t *arc, uint32_t len, int entry, uint8_t **out, uint32_t *outlen, char *name, size_t ns)
{
    xarc_t a;
    int ok;
    memset(&a, 0, sizeof(a));
    a.data = (uint8_t *)arc;
    a.len = len;
    if (!parse_lha(&a) && !parse_zip(&a))
        return -1;
    if (entry < 0 || entry >= a.n) {
        ok = a.n;
        free(a.e);
        return ok;
    }
    *out = malloc(a.e[entry].size + 1);
    *outlen = a.e[entry].size;
    snprintf(name, ns, "%s", a.e[entry].name);
    ok = *out && unpack(&a, &a.e[entry], *out);
    free(a.e);
    return ok ? a.n : -2;
}

/* ------------------------------------------------------------------ xpkmaster.library
 *
 * xpkmaster.library (the XPK compression library; vectors of its fd) for MorphOS programs that open
 * it at startup (ReggaeTracker's libnix auto-open: without it the program ended before its window).
 * No packers are built in: XpkPack/XpkUnpack/XpkOpen/XpkExamine answer XPKERR_MISSINGLIB as
 * xpkmaster does when the sub-library of a method is not in LIBS:Compressors, and XpkFault/
 * XpkPrintFault give its texts.  XpkAllocObject/XpkFreeObject hand out cleared memory. */

#define XPKERR_NOFUNC (-1)
#define XPKERR_MISSINGLIB (-15)

static const char *const xpk_errs[] = {
    "Operation successful", "Function not implemented", "No files allowed for this function",
    "Input error happened", "Output error happened", "Checksum test failed",
    "Packed file's version newer than lib's", "Out of memory", "Library already in use",
    "Wrong input file format", "Output buffer too small", "Input buffer too large",
    "This packing mode not supported", "Password needed for decoding this file",
    "Packed file is corrupt", "Required library is missing", "Caller's TagList was screwed up",
    "Would have caused data expansion", "Cannot find requested method", "Operation aborted by user",
    "Input file is truncated", "Better CPU required for this library", "Data are already XPacked",
    "Data not packed", "File already exists", "Master library too old", "Sub library too old",
    "Cannot encrypt", "Can't get info on that packer", "This compression method is lossy",
    "Compression hook error", "Security error", "Error in hook used for decompression",
};

static int32_t xpk_err_tag(qrx_mos_t *m, uint32_t tags, int32_t e)
{
    /* (XPK_GetError in the tags is left alone: the programs read the return value) */
    (void)m;
    (void)tags;
    return e;
}

static uint32_t k_missing_a0(qrx_mos_t *m) { return (uint32_t)xpk_err_tag(m, QRX_A(0), XPKERR_MISSINGLIB); }
static uint32_t k_missing_a1(qrx_mos_t *m) { return (uint32_t)xpk_err_tag(m, QRX_A(1), XPKERR_MISSINGLIB); }
static uint32_t k_nofunc(qrx_mos_t *m) { (void)m; return (uint32_t)XPKERR_NOFUNC; }
static uint32_t k_zero(qrx_mos_t *m) { (void)m; return 0; }

static const char *xpk_errtext(int32_t e)
{
    int32_t i = -e;
    if (i < 0 || i >= (int32_t)(sizeof(xpk_errs) / sizeof(xpk_errs[0])))
        return "Unknown error";
    return xpk_errs[i];
}

/* XpkFault(code D0, header A0, buffer A1, size D1): "header: text" into the buffer, its length */
static uint32_t k_fault(qrx_mos_t *m)
{
    char t[160];
    uint32_t hdr = QRX_A(0), buf = QRX_A(1), size = QRX_D(1), i, n;
    char h[64] = "";
    for (i = 0; hdr && i + 1 < sizeof(h) && RD8(hdr + i); i++)
        h[i] = (char)RD8(hdr + i);
    h[i] = 0;
    n = (uint32_t)snprintf(t, sizeof(t), "%s%s%s", h, h[0] ? ": " : "", xpk_errtext((int32_t)QRX_D(0)));
    if (!buf || !size)
        return 0;
    if (n >= size)
        n = size - 1;
    for (i = 0; i < n; i++)
        WR8(buf + i, t[i]);
    WR8(buf + n, 0);
    return n;
}

static uint32_t k_printfault(qrx_mos_t *m)
{
    qrx_mos_log(m, "xpkmaster: %s", xpk_errtext((int32_t)QRX_D(0)));
    return 1;
}

static uint32_t k_allocobject(qrx_mos_t *m)
{
    /* XPKOBJ_FIB 0 (struct XpkFib, 168 bytes), XPKOBJ_FIB 1 (XpkPackerInfo), 2 (XpkMode) */
    return qrx_mos_alloc(m, 256, 0x10000u);   /* MEMF_CLEAR */
}

static uint32_t k_freeobject(qrx_mos_t *m)
{
    if (QRX_A(0))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static const qrx_mos_func_t xpk_funcs[] = {
    { -30, "XpkExamine", k_missing_a1, 0 },
    { -36, "XpkPack", k_missing_a0, 0 },
    { -42, "XpkUnpack", k_missing_a0, 0 },
    { -48, "XpkOpen", k_missing_a1, 0 },
    { -54, "XpkRead", k_nofunc, 0 },
    { -60, "XpkWrite", k_nofunc, 0 },
    { -66, "XpkSeek", k_nofunc, 0 },
    { -72, "XpkClose", k_zero, 0 },
    { -78, "XpkQuery", k_missing_a0, 0 },
    { -84, "XpkAllocObject", k_allocobject, 0 },
    { -90, "XpkFreeObject", k_freeobject, 0 },
    { -96, "XpkPrintFault", k_printfault, 0 },
    { -102, "XpkFault", k_fault, 0 },
    { -108, "XpkPassRequest", k_nofunc, 0 },
};

const qrx_mos_libdef_t qrx_mos_xpkmaster_lib = {
    "xpkmaster.library", 5, 2, 32, xpk_funcs, sizeof(xpk_funcs) / sizeof(xpk_funcs[0])
};
