/*
 * 16-bit Windows starters.
 *
 * There is no Win16 here: the CPU core runs flat 32-bit code only. Many 16-bit programs of the
 * time are only a starter for a 32-bit one, and those are recognised and replaced:
 *
 *  - NAME.EXE next to NAME.W32 (Humongous games): the .w32 is the program.
 *  - An InstallShield 3 SETUP.EXE next to _INST32I.EX_: the archive holds the 32-bit engine
 *    (INSTALL.EXE, stored as _INSnnnn._MP) and its DLLs. They are unpacked beside SETUP.EXE,
 *    where the engine then finds SETUP.INS and the cabinets, and the engine starts instead.
 *
 * The archive is PKWARE DCL "implode" data; the decoder follows zlib's contrib/blast.
 */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "qrxwin.h"

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* "MZ" with a header at e_lfanew: 1 PE, 2 NE, 0 anything else. */
static int image_kind(const char *path)
{
    uint8_t h[64], s[2];
    FILE *f = fopen(path, "rb");
    int k = 0;
    if (!f) return 0;
    if (fread(h, 1, 64, f) == 64 && h[0] == 'M' && h[1] == 'Z' && !fseek(f, (long)le32(h + 60), SEEK_SET) && fread(s, 1, 2, f) == 2)
        k = s[0] == 'P' && s[1] == 'E' ? 1 : s[0] == 'N' && s[1] == 'E' ? 2 : 0;
    fclose(f);
    return k;
}

/* The folder part of an AmigaDOS path, and a file in it found without regard to case. */
static void dir_of(const char *path, char *dir, size_t max)
{
    const char *sl = strrchr(path, '/'), *co = strrchr(path, ':');
    size_t L = sl ? (size_t)(sl - path) : co ? (size_t)(co - path) + 1 : 0;
    if (L >= max) L = max - 1;
    memcpy(dir, path, L);
    dir[L] = 0;
}
static int find_in(const char *dir, const char *name, char *out, size_t max)
{
#ifdef __AROS__
    DIR *d = opendir(dir[0] ? dir : "");            /* "" is the current directory on AROS */
#else
    DIR *d = opendir(dir[0] ? dir : ".");
#endif
    struct dirent *e;
    size_t L = strlen(dir);
    if (!d) return 0;
    while ((e = readdir(d))) {
        if (strcasecmp(e->d_name, name)) continue;
        snprintf(out, max, "%s%s%s", dir, L && dir[L - 1] != '/' && dir[L - 1] != ':' ? "/" : "", e->d_name);
        closedir(d);
        return 1;
    }
    closedir(d);
    return 0;
}

/* ---------------------------------------------------------------- PKWARE DCL implode */
typedef struct { const uint8_t *in; size_t n, pos; uint32_t buf; int cnt; int bad; } bits_t;
typedef struct { short count[14]; short sym[256]; } huff_t;
static int getbits(bits_t *s, int need)
{
    uint32_t v;
    while (s->cnt < need) {
        if (s->pos >= s->n) { s->bad = 1; return 0; }
        s->buf |= (uint32_t)s->in[s->pos++] << s->cnt;
        s->cnt += 8;
    }
    v = s->buf & ((1u << need) - 1u);
    s->buf >>= need;
    s->cnt -= need;
    return (int)v;
}
/* The tables are stored as run lengths: low nibble the code length, high nibble repeats - 1. */
static void construct(huff_t *h, const uint8_t *rep, int n)
{
    short length[256], offs[15];
    int symbol = 0, len, i;
    while (n--) { int l = *rep & 15, k = (*rep++ >> 4) + 1; while (k--) length[symbol++] = (short)l; }
    memset(h->count, 0, sizeof(h->count));
    for (i = 0; i < symbol; i++) h->count[length[i]]++;
    offs[1] = 0;
    for (len = 1; len < 13; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (i = 0; i < symbol; i++) if (length[i]) h->sym[offs[length[i]]++] = (short)i;
}
/* Codes are stored bit-inverted, so each bit read is flipped. */
static int decode(bits_t *s, const huff_t *h)
{
    int len, code = 0, first = 0, index = 0, count;
    for (len = 1; len < 14; len++) {
        code |= getbits(s, 1) ^ 1;
        count = h->count[len];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
        if (s->bad) return -1;
    }
    return -1;
}
static long blast(const uint8_t *in, size_t n, uint8_t *out, size_t max)
{
    static const uint8_t litlen[] = { 11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8, 9, 7, 6, 7, 8, 7, 6, 55, 8, 23, 24, 12, 11,
        7, 9, 11, 12, 6, 7, 22, 5, 8, 11, 8, 3, 7, 8, 6, 7, 6, 7, 8, 5, 8, 7, 9, 6, 8, 5, 7, 6, 7, 6, 5, 6, 7, 4, 5, 6, 5, 6, 7, 5, 6, 5, 4, 8, 5, 7, 4, 6,
        4, 5, 6, 5, 4, 3, 4, 4, 4, 5, 5, 4, 5, 4, 3, 4, 4, 3, 2, 3, 2, 2 };
    static const uint8_t lenlen[] = { 2, 35, 36, 53, 38, 23 };
    static const uint8_t distlen[] = { 2, 20, 53, 230, 247, 151, 248 };
    static const short base[16] = { 3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264 };
    static const uint8_t extra[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8 };
    static huff_t lit, len, dist;
    static int built;
    bits_t s;
    int lit_coded, dict, symbol;
    size_t at = 0;
    if (!built) { construct(&lit, litlen, sizeof(litlen)); construct(&len, lenlen, sizeof(lenlen)); construct(&dist, distlen, sizeof(distlen)); built = 1; }
    memset(&s, 0, sizeof(s));
    s.in = in; s.n = n;
    lit_coded = getbits(&s, 8);
    dict = getbits(&s, 8);
    if (s.bad || lit_coded > 1 || dict < 4 || dict > 6) return -1;
    for (;;) {
        if (getbits(&s, 1)) {
            int l, shift;
            size_t d;
            if ((symbol = decode(&s, &len)) < 0) return -1;
            l = base[symbol] + getbits(&s, extra[symbol]);
            if (l == 519) return (long)at;                         /* end of stream */
            shift = l == 2 ? 2 : dict;
            if ((symbol = decode(&s, &dist)) < 0) return -1;
            d = ((size_t)symbol << shift) + (size_t)getbits(&s, shift) + 1u;
            if (s.bad || d > at || at + (size_t)l > max) return -1;
            while (l--) { out[at] = out[at - d]; at++; }
        } else {
            symbol = lit_coded ? decode(&s, &lit) : getbits(&s, 8);
            if (s.bad || symbol < 0 || at >= max) return -1;
            out[at++] = (uint8_t)symbol;
        }
    }
}

/* ---------------------------------------------------------------- InstallShield 3 */
/* Header 0x4E: number of entries; from 0x52: offset, packed size, size, 8 bytes, then the
   name the setup uses and the name it is stored under, each as a 16-bit length and text. */
static int is3_unpack(qwin *w, const char *archive, const char *dir, char *engine, size_t max)
{
    FILE *f = fopen(archive, "rb");
    uint8_t *a = NULL, *out;
    long n;
    uint32_t count, i, p = 0x52;
    int ok = 0;
    engine[0] = 0;
    if (!f) return 0;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n > 0x60 && n < (32L << 20) && (a = (uint8_t *)malloc((size_t)n)) && fread(a, 1, (size_t)n, f) == (size_t)n) ok = 1;
    fclose(f);
    if (!ok || le32(a) != 0xD879AB2Au) { free(a); return 0; }   /* 2A AB 79 D8 */
    count = le16(a + 0x4E);
    for (i = 0; i < count && ok; i++) {
        uint32_t off, csize, usize, l1, l2;
        char name[64], stored[64], path[1200], have[1200];
        if (p + 22u > (uint32_t)n) { ok = 0; break; }
        off = le32(a + p); csize = le32(a + p + 4); usize = le32(a + p + 8);
        p += 20;
        l1 = le16(a + p); p += 2;
        if (l1 >= sizeof(name) || p + l1 + 2u > (uint32_t)n) { ok = 0; break; }
        memcpy(name, a + p, l1); name[l1] = 0; p += l1;
        l2 = le16(a + p); p += 2;
        if (l2 >= sizeof(stored) || p + l2 > (uint32_t)n) { ok = 0; break; }
        memcpy(stored, a + p, l2); stored[l2] = 0; p += l2;
        if (off + csize > (uint32_t)n || usize > (16u << 20)) { ok = 0; break; }
        snprintf(path, sizeof(path), "%s%s%s", dir, dir[0] && dir[strlen(dir) - 1] != '/' && dir[strlen(dir) - 1] != ':' ? "/" : "", stored);
        if (!strcasecmp(name, "INSTALL.EXE")) snprintf(engine, max, "%s", path);
        if (find_in(dir, stored, have, sizeof(have))) continue;     /* unpacked by an earlier start */
        out = (uint8_t *)malloc(usize + 16u);
        if (!out) { ok = 0; break; }
        if (blast(a + off, csize, out, usize + 16u) != (long)usize) {
            qw_log(w, "InstallShield: %s in %s does not unpack", stored, archive);
            ok = 0;
        } else if ((f = fopen(path, "wb"))) {
            ok = fwrite(out, 1, usize, f) == usize;
            fclose(f);
        } else { qw_log(w, "InstallShield: cannot write %s", path); ok = 0; }
        free(out);
    }
    free(a);
    return ok && engine[0];
}


/* ---------------------------------------------------------------- deflate (inflate), after zlib's contrib/puff */
typedef struct { const uint8_t *in; size_t n, pos; uint32_t bitbuf; int bitcnt; uint8_t *out; size_t max, cnt; int bad; } inf_t;
typedef struct { short *count, *symbol; } hf_t;
static int ibits(inf_t *s, int need)
{
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->pos >= s->n) { s->bad = 1; return 0; }
        val |= (uint32_t)s->in[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need; s->bitcnt -= need;
    return (int)(val & ((1u << need) - 1u));
}
static int idecode(inf_t *s, const hf_t *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len <= 15; len++) {
        int count;
        code |= ibits(s, 1);
        count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
        if (s->bad) return -1;
    }
    return -1;
}
static int iconstruct(hf_t *h, const short *length, int n)
{
    int sym, len, left = 1; short offs[16];
    for (len = 0; len <= 15; len++) h->count[len] = 0;
    for (sym = 0; sym < n; sym++) h->count[length[sym]]++;
    if (h->count[0] == n) return 0;
    for (len = 1; len <= 15; len++) { left <<= 1; left -= h->count[len]; if (left < 0) return left; }
    offs[1] = 0;
    for (len = 1; len < 15; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (sym = 0; sym < n; sym++) if (length[sym]) h->symbol[offs[length[sym]]++] = (short)sym;
    return left;
}
static int icodes(inf_t *s, const hf_t *lencode, const hf_t *distcode)
{
    static const short lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const short lext[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const short dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const short dext[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    for (;;) {
        int symbol = idecode(s, lencode);
        if (symbol < 0 || s->bad) return -1;
        if (symbol < 256) { if (s->cnt >= s->max) return -1; s->out[s->cnt++] = (uint8_t)symbol; }
        else if (symbol == 256) return 0;
        else {
            size_t len, dist;
            symbol -= 257;
            if (symbol >= 29) return -1;
            len = (size_t)(lbase[symbol] + ibits(s, lext[symbol]));
            symbol = idecode(s, distcode);
            if (symbol < 0 || symbol >= 30) return -1;
            dist = (size_t)(dbase[symbol] + ibits(s, dext[symbol]));
            if (dist > s->cnt || s->cnt + len > s->max) return -1;
            while (len--) { s->out[s->cnt] = s->out[s->cnt - dist]; s->cnt++; }
        }
    }
}
static long inflate_raw(const uint8_t *in, size_t n, uint8_t *out, size_t max)
{
    inf_t s; int last;
    static short lencnt[16], lensym[288], distcnt[16], distsym[30];
    memset(&s, 0, sizeof(s)); s.in = in; s.n = n; s.out = out; s.max = max;
    do {
        int type;
        last = ibits(&s, 1); type = ibits(&s, 2);
        if (s.bad) return -1;
        if (type == 0) {                                     /* stored */
            unsigned len;
            s.bitbuf = 0; s.bitcnt = 0;
            if (s.pos + 4 > s.n) return -1;
            len = (unsigned)(s.in[s.pos] | s.in[s.pos + 1] << 8); s.pos += 4;
            if (s.pos + len > s.n || s.cnt + len > s.max) return -1;
            memcpy(s.out + s.cnt, s.in + s.pos, len); s.pos += len; s.cnt += len;
        } else if (type == 1) {                              /* fixed codes */
            hf_t lc = { lencnt, lensym }, dc = { distcnt, distsym };
            short lengths[288]; int k;
            for (k = 0; k < 144; k++) lengths[k] = 8;
            for (; k < 256; k++) lengths[k] = 9;
            for (; k < 280; k++) lengths[k] = 7;
            for (; k < 288; k++) lengths[k] = 8;
            iconstruct(&lc, lengths, 288);
            for (k = 0; k < 30; k++) lengths[k] = 5;
            iconstruct(&dc, lengths, 30);
            if (icodes(&s, &lc, &dc)) return -1;
        } else if (type == 2) {                              /* dynamic codes */
            static const short order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            hf_t lc = { lencnt, lensym }, dc = { distcnt, distsym };
            short lengths[320]; int nlen, ndist, ncode, idx, k;
            nlen = ibits(&s, 5) + 257; ndist = ibits(&s, 5) + 1; ncode = ibits(&s, 4) + 4;
            if (nlen > 286 || ndist > 30) return -1;
            for (idx = 0; idx < ncode; idx++) lengths[order[idx]] = (short)ibits(&s, 3);
            for (; idx < 19; idx++) lengths[order[idx]] = 0;
            if (iconstruct(&lc, lengths, 19) != 0) return -1;
            for (idx = 0; idx < nlen + ndist;) {
                int symbol = idecode(&s, &lc), len = 0;
                if (symbol < 0) return -1;
                if (symbol < 16) lengths[idx++] = (short)symbol;
                else {
                    if (symbol == 16) { if (!idx) return -1; len = lengths[idx - 1]; symbol = 3 + ibits(&s, 2); }
                    else if (symbol == 17) symbol = 3 + ibits(&s, 3);
                    else symbol = 11 + ibits(&s, 7);
                    if (idx + symbol > nlen + ndist) return -1;
                    while (symbol--) lengths[idx++] = (short)len;
                }
            }
            k = iconstruct(&lc, lengths, nlen);
            if (k < 0 || (k > 0 && nlen - lc.count[0] != 1)) return -1;
            k = iconstruct(&dc, lengths + nlen, ndist);
            if (k < 0 || (k > 0 && ndist - dc.count[0] != 1)) return -1;
            if (icodes(&s, &lc, &dc)) return -1;
        } else return -1;
    } while (!last);
    return (long)s.cnt;
}

/* ---------------------------------------------------------------- WinZip Self-Extractor */
/* A 16-bit WinZip self-extractor is a ZIP archive behind a Win16 stub that unpacks it into a
   temporary folder and starts the setup in it. That is done here: the archive goes to
   C:\WINDOWS\TEMP\WZSE0.TMP below the folder the extractor is in (drive C:), and SETUP.EXE
   there runs instead (3DMark99 MAX). */
static void mkdirs(const char *path)
{
    char t[1200]; size_t k;
    snprintf(t, sizeof(t), "%s", path);
    for (k = 1; t[k]; k++) if (t[k] == '/') { t[k] = 0; mkdir(t, 0755); t[k] = '/'; }
    mkdir(t, 0755);
}
static int wzse_unpack(qwin *w, const char *exe, const char *dir, char *setup, size_t max, char *prog, size_t pmax, unsigned *nprog)
{
    FILE *f = fopen(exe, "rb");
    uint8_t *a = NULL;
    long n;
    uint32_t eocd = 0, cd, cdsize, count, delta, i, p;
    int ok = 0;
    setup[0] = 0; prog[0] = 0; *nprog = 0;
    if (!f) return 0;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n > 64 && n < (256L << 20) && (a = (uint8_t *)malloc((size_t)n)) && fread(a, 1, (size_t)n, f) == (size_t)n) ok = 1;
    fclose(f);
    if (!ok) { free(a); return 0; }
    for (i = (uint32_t)n - 22u; i > 0 && i + 65557u > (uint32_t)n; i--) if (le32(a + i) == 0x06054B50u) { eocd = i; break; }
    if (!eocd) { free(a); return 0; }
    count = le16(a + eocd + 10); cdsize = le32(a + eocd + 12); cd = le32(a + eocd + 16);
    delta = eocd - cdsize - cd;                              /* archive start in the file */
    mkdirs(dir);
    for (i = 0, p = eocd - cdsize; i < count && ok; i++) {
        uint32_t method, csize, usize, nl, xl, cl, lho, data;
        char name[260], path[1500];
        size_t k;
        uint8_t *out;
        if (p + 46u > (uint32_t)n || le32(a + p) != 0x02014B50u) { ok = 0; break; }
        method = le16(a + p + 10); csize = le32(a + p + 20); usize = le32(a + p + 24);
        nl = le16(a + p + 28); xl = le16(a + p + 30); cl = le16(a + p + 32); lho = le32(a + p + 42) + delta;
        if (nl >= sizeof(name)) { ok = 0; break; }
        memcpy(name, a + p + 46, nl); name[nl] = 0;
        p += 46u + nl + xl + cl;
        for (k = 0; name[k]; k++) if (name[k] == '\\') name[k] = '/';
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        if (nl && name[nl - 1] == '/') { mkdirs(path); continue; }
        if (lho + 30u > (uint32_t)n || le32(a + lho) != 0x04034B50u) { ok = 0; break; }
        data = lho + 30u + le16(a + lho + 26) + le16(a + lho + 28);
        if (data + csize > (uint32_t)n || usize > (128u << 20)) { ok = 0; break; }
        { char d2[1500]; dir_of(path, d2, sizeof(d2)); mkdirs(d2); }
        out = (uint8_t *)malloc(usize ? usize : 1u);
        if (!out) { ok = 0; break; }
        if (method == 0 && csize == usize) memcpy(out, a + data, usize);
        else if (method != 8 || inflate_raw(a + data, csize, out, usize) != (long)usize) {
            qw_log(w, "WinZip: %s does not unpack (method %u)", name, method); free(out); ok = 0; break;
        }
        if ((f = fopen(path, "wb"))) { ok = fwrite(out, 1, usize, f) == usize; fclose(f); } else ok = 0;
        free(out);
        if (!strchr(name, '/') && !strcasecmp(name, "setup.exe")) snprintf(setup, max, "%s", name);
        else if (!strchr(name, '/') && nl > 4 && !strcasecmp(name + nl - 4, ".exe")) { if (!prog[0]) snprintf(prog, pmax, "%s", name); (*nprog)++; }
    }
    free(a);
    if (ok) qw_log(w, "WinZip: %u files unpacked into %s", (unsigned)count, dir);
    return ok;
}
/* path: an AmigaDOS path of a 16-bit program. Fills out with the 32-bit program to run. */
int qw_ne_redirect(qwin *w, const char *path, char *out, size_t max)
{
    char dir[1024], name[256], alt[1200];
    const char *base = strrchr(path, '/');
    char *dot;
    if (image_kind(path) != 2) return 0;
    if (!base) base = strrchr(path, ':');
    base = base ? base + 1 : path;
    dir_of(path, dir, sizeof(dir));
    snprintf(name, sizeof(name), "%s", base);
    if ((dot = strrchr(name, '.'))) *dot = 0;
    if (strlen(name) + 5 < sizeof(name)) strcat(name, ".w32");
    if (find_in(dir, name, alt, sizeof(alt)) && image_kind(alt) == 1) {
        qw_log(w, "%s is a 16-bit starter: running %s", base, alt);
        snprintf(out, max, "%s", alt);
        return 1;
    }
    {   /* a WinZip self-extractor: the ZIP behind the stub */
        static const char *const sub = "WINDOWS/TEMP/WZSE0.TMP";
        char tmp[1200], setup[1500];
        FILE *f = fopen(path, "rb");
        int zip = 0;
        if (f) {
            uint8_t t[1024];
            long len, k;
            /* the end record near the end: NFS II has a stray byte after it */
            fseek(f, 0, SEEK_END); len = ftell(f);
            if (len > 22 && !fseek(f, len > (long)sizeof(t) ? len - (long)sizeof(t) : 0, SEEK_SET)) {
                long got = (long)fread(t, 1, sizeof(t), f);
                for (k = got - 22; k >= 0 && !zip; k--) if (le32(t + k) == 0x06054B50u && k + 22 + le16(t + k + 20) <= got) zip = 1;
            }
            fclose(f);
        }
        snprintf(tmp, sizeof(tmp), "%s%s%s", dir, dir[0] && dir[strlen(dir) - 1] != '/' && dir[strlen(dir) - 1] != ':' ? "/" : "", sub);
        if (zip) {
            extern void qw_fs_force_root(const char *root, const char *cwd);
            char prog[260], run[1500], dest[1300], top[64];
            unsigned nprog;
            size_t k;
            if (wzse_unpack(w, path, tmp, setup, sizeof(setup), prog, sizeof(prog), &nprog)) {
                if (setup[0]) {
                    snprintf(run, sizeof(run), "%s/%s", tmp, setup);
                    if (image_kind(run) == 1) {
                        qw_log(w, "%s is a WinZip self-extractor: running %s", base, run);
                        qw_fs_force_root(dir[0] ? dir : ".", sub);
                        snprintf(w->exe_win, sizeof(w->exe_win), "C:\\WINDOWS\\TEMP\\WZSE0.TMP\\%s", setup);
                        snprintf(out, max, "%s", run);
                        return 1;
                    }
                } else if (nprog == 1) {
                    /* No setup program: a self-extracting game (Need for Speed II's demo, whose
                       16-bit stub copies the folders install.win names). It goes to C:\NAME, the
                       archive's name, and its one program starts there. */
                    snprintf(top, sizeof(top), "%s", base);
                    if ((dot = strrchr(top, '.'))) *dot = 0;
                    for (k = 0; top[k]; k++) top[k] = (char)toupper((unsigned char)top[k]);
                    snprintf(dest, sizeof(dest), "%s%s%s", dir, dir[0] && dir[strlen(dir) - 1] != '/' && dir[strlen(dir) - 1] != ':' ? "/" : "", top);
                    snprintf(run, sizeof(run), "%s/%s", dest, prog);
                    if (image_kind(run) != 1) {          /* not there yet: move the unpacked folder */
                        if (rename(tmp, dest) != 0) { qw_log(w, "%s: cannot move %s to %s", base, tmp, dest); return 0; }
                    }
                    if (image_kind(run) == 1) {
                        qw_log(w, "%s is a self-extracting program: unpacked to C:\\%s, running %s", base, top, prog);
                        qw_fs_force_root(dir[0] ? dir : ".", top);
                        snprintf(w->exe_win, sizeof(w->exe_win), "C:\\%s\\%s", top, prog);
                        snprintf(out, max, "%s", run);
                        return 1;
                    }
                }
            }
        }
    }
    if (find_in(dir, "_INST32I.EX_", alt, sizeof(alt))) {
        char engine[1200];
        if (is3_unpack(w, alt, dir, engine, sizeof(engine)) && image_kind(engine) == 1) {
            qw_log(w, "%s is InstallShield's 16-bit starter: running its engine %s", base, engine);
            snprintf(out, max, "%s", engine);
            return 1;
        }
    }
    return 0;
}
