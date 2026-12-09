/*
 * 16-bit Windows starters.
 *
 * There is no Win16 here: the CPU core runs flat 32-bit code only. Many 16-bit programs of the
 * time are only a starter for a 32-bit one, and those are recognised and replaced:
 *
 *  - NAME.EXE next to NAME.W32 (Humongous games): the .w32 is the program.
 *  - A DOS ARJ self-extractor unpacks into its folder and ends (qw_dos_sfx).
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
    uint32_t eocd = 0, cd, cdsize, count, delta, i, p, scan, total;
    int ok = 0;
    setup[0] = 0; prog[0] = 0; *nprog = 0;
    if (!f) return 0;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n > 64 && n < (256L << 20) && (a = (uint8_t *)malloc((size_t)n)) && fread(a, 1, (size_t)n, f) == (size_t)n) ok = 1;
    fclose(f);
    if (!ok) { free(a); return 0; }
    for (i = (uint32_t)n - 22u; i > 0 && i + 65557u > (uint32_t)n; i--) if (le32(a + i) == 0x06054B50u) { eocd = i; break; }
    if (!eocd) { free(a); return 0; }
    mkdirs(dir);
    total = 0;
    /* InstallShield's ExeBuilder stub (Star Wars: Battle for Naboo) appends one small ZIP per
       file, so every end record whose central directory checks out is one archive; a plain
       WinZip extractor has just the one at the end. */
    for (scan = 0; ok; scan = eocd + 22u) {
        for (eocd = 0, i = scan; i + 22u <= (uint32_t)n; i++)
            if (a[i] == 'P' && le32(a + i) == 0x06054B50u) {
                uint32_t cs = le32(a + i + 12);
                if (cs >= 46u && cs <= i && le32(a + i - cs) == 0x02014B50u && le32(a + i + 16) <= i - cs) { eocd = i; break; }
            }
        if (!eocd) break;
    count = le16(a + eocd + 10); cdsize = le32(a + eocd + 12); cd = le32(a + eocd + 16);
    delta = eocd - cdsize - cd;                              /* archive start in the file */
    total += count;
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
    }
    free(a);
    if (ok) qw_log(w, "WinZip: %u files unpacked into %s", (unsigned)total, dir);
    return ok;
}
/* ---------------------------------------------------------------- ARJ self-extractor (DOS) */
/* A DOS ARJ self-extractor (Earthworm Jim's EWJFILES.EXE) unpacks its files into its own folder
   and ends; the user then starts the game. Methods 0 (stored) and 1-3 (LZ77 with Huffman codes,
   the decoder of UNARJ) are supported; each file is checked against its CRC-32. */
#define ARJ_NC 510
#define ARJ_NP 17
#define ARJ_NT 19
typedef struct {
    const uint8_t *in; size_t n, pos;
    unsigned bitbuf, subbitbuf; int bitcount, bad;
    uint16_t left[2 * ARJ_NC - 1], right[2 * ARJ_NC - 1];
    uint8_t c_len[ARJ_NC], pt_len[ARJ_NT];
    uint16_t c_table[4096], pt_table[256];
    unsigned blocksize;
} arj_t;
static void arj_fill(arj_t *s, int n)
{
    s->bitbuf = (s->bitbuf << n) & 0xFFFFu;
    while (n > s->bitcount) {
        s->bitbuf |= (s->subbitbuf << (n -= s->bitcount)) & 0xFFFFu;
        s->subbitbuf = s->pos < s->n ? s->in[s->pos++] : 0u;
        s->bitcount = 8;
    }
    s->bitbuf |= s->subbitbuf >> (s->bitcount -= n);
}
static unsigned arj_bits(arj_t *s, int n) { unsigned x = s->bitbuf >> (16 - n); arj_fill(s, n); return x; }
static void arj_table(arj_t *s, int nchar, const uint8_t *bitlen, int tablebits, uint16_t *table)
{
    unsigned count[17], weight[17], start[18], i, k, len, ch, jutbits, avail, nextcode, mask;
    uint16_t *p;
    for (i = 1; i <= 16; i++) count[i] = 0;
    for (i = 0; i < (unsigned)nchar; i++) { if (bitlen[i] > 16) { s->bad = 1; return; } count[bitlen[i]]++; }
    start[1] = 0;
    for (i = 1; i <= 16; i++) start[i + 1] = start[i] + (count[i] << (16 - i));
    if (start[17] != 65536u) { s->bad = 1; return; }
    jutbits = 16u - (unsigned)tablebits;
    for (i = 1; i <= (unsigned)tablebits; i++) { start[i] >>= jutbits; weight[i] = 1u << (tablebits - (int)i); }
    for (; i <= 16; i++) weight[i] = 1u << (16 - i);
    i = start[tablebits + 1] >> jutbits;
    for (k = 1u << tablebits; i < k; i++) table[i] = 0;
    avail = (unsigned)nchar;
    mask = 1u << (15 - tablebits);
    for (ch = 0; ch < (unsigned)nchar; ch++) {
        if (!(len = bitlen[ch])) continue;
        k = start[len]; nextcode = k + weight[len];
        if ((int)len <= tablebits) { for (i = k; i < nextcode; i++) table[i] = (uint16_t)ch; }
        else {
            p = &table[k >> jutbits];
            for (i = len - (unsigned)tablebits; i; i--) {
                if (!*p) { if (avail >= 2 * ARJ_NC - 1) { s->bad = 1; return; } s->right[avail] = s->left[avail] = 0; *p = (uint16_t)avail++; }
                p = (k & mask) ? &s->right[*p] : &s->left[*p];
                k <<= 1;
            }
            *p = (uint16_t)ch;
        }
        start[len] = nextcode;
    }
}
static void arj_pt_len(arj_t *s, int nn, int nbit, int special)
{
    int i, n = (int)arj_bits(s, nbit), c;
    if (!n) {
        c = (int)arj_bits(s, nbit);
        for (i = 0; i < nn; i++) s->pt_len[i] = 0;
        for (i = 0; i < 256; i++) s->pt_table[i] = (uint16_t)c;
        return;
    }
    for (i = 0; i < n && i < nn; ) {
        c = (int)(s->bitbuf >> 13);
        if (c == 7) { unsigned m = 1u << 12; while (m & s->bitbuf) { m >>= 1; c++; } }
        arj_fill(s, c < 7 ? 3 : c - 3);
        s->pt_len[i++] = (uint8_t)c;
        if (i == special) { c = (int)arj_bits(s, 2); while (--c >= 0 && i < nn) s->pt_len[i++] = 0; }
    }
    while (i < nn) s->pt_len[i++] = 0;
    arj_table(s, nn, s->pt_len, 8, s->pt_table);
}
static void arj_c_len(arj_t *s)
{
    int i, n = (int)arj_bits(s, 9), c;
    if (!n) {
        c = (int)arj_bits(s, 9);
        for (i = 0; i < ARJ_NC; i++) s->c_len[i] = 0;
        for (i = 0; i < 4096; i++) s->c_table[i] = (uint16_t)c;
        return;
    }
    for (i = 0; i < n && i < ARJ_NC; ) {
        c = s->pt_table[s->bitbuf >> 8];
        if (c >= ARJ_NT) { unsigned m = 1u << 7; do { c = (s->bitbuf & m) ? s->right[c] : s->left[c]; m >>= 1; } while (c >= ARJ_NT && m); }
        arj_fill(s, s->pt_len[c < ARJ_NT ? c : 0]);
        if (c <= 2) {
            c = c == 0 ? 1 : c == 1 ? (int)arj_bits(s, 4) + 3 : (int)arj_bits(s, 9) + 20;
            while (--c >= 0 && i < ARJ_NC) s->c_len[i++] = 0;
        } else s->c_len[i++] = (uint8_t)(c - 2);
    }
    while (i < ARJ_NC) s->c_len[i++] = 0;
    arj_table(s, ARJ_NC, s->c_len, 12, s->c_table);
}
static unsigned arj_code(arj_t *s)
{
    unsigned j, m;
    if (!s->blocksize) {
        s->blocksize = arj_bits(s, 16);
        arj_pt_len(s, ARJ_NT, 5, 3);
        arj_c_len(s);
        arj_pt_len(s, ARJ_NP, 5, -1);
    }
    s->blocksize--;
    j = s->c_table[s->bitbuf >> 4];
    if (j >= ARJ_NC) { m = 1u << 3; do { j = (s->bitbuf & m) ? s->right[j] : s->left[j]; m >>= 1; } while (j >= ARJ_NC && m); }
    if (j >= ARJ_NC) { s->bad = 1; return 0; }
    arj_fill(s, s->c_len[j]);
    return j;
}
static unsigned arj_dist(arj_t *s)
{
    unsigned j = s->pt_table[s->bitbuf >> 8], m;
    if (j >= ARJ_NP) { m = 1u << 7; do { j = (s->bitbuf & m) ? s->right[j] : s->left[j]; m >>= 1; } while (j >= ARJ_NP && m); }
    if (j >= ARJ_NP) { s->bad = 1; return 0; }
    arj_fill(s, s->pt_len[j]);
    if (j) { j--; j = (1u << j) + arj_bits(s, (int)j); }
    return j;
}
static int arj_decode(const uint8_t *in, size_t n, uint8_t *out, size_t size)
{
    arj_t *s = (arj_t *)calloc(1, sizeof(arj_t));
    size_t r = 0;
    if (!s) return 0;
    s->in = in; s->n = n;
    arj_fill(s, 16);
    while (r < size && !s->bad) {
        unsigned c = arj_code(s);
        if (c <= 255) out[r++] = (uint8_t)c;
        else {
            size_t len = c - 253u, d = arj_dist(s) + 1u;      /* 256 - THRESHOLD(3) = 253 */
            if (d > r) { s->bad = 1; break; }
            while (len-- && r < size) { out[r] = out[r - d]; r++; }
        }
    }
    n = !s->bad && r == size;
    free(s);
    return (int)n;
}
static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    static uint32_t t[256];
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    if (!t[1]) { uint32_t k, j, v; for (k = 0; k < 256; k++) { v = k; for (j = 0; j < 8; j++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1; t[k] = v; } }
    for (i = 0; i < n; i++) c = t[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}
/* One ARJ header at o: 0x60 0xEA, size, basic header, its CRC, extended headers. Returns the
   offset after the headers (where the data starts), 0 if there is none, 1 at the end marker. */
static size_t arj_header(const uint8_t *a, size_t n, size_t o, const uint8_t **h, unsigned *hs)
{
    unsigned sz, ext;
    if (o + 4 > n || a[o] != 0x60 || a[o + 1] != 0xEA) return 0;
    sz = le16(a + o + 2);
    if (!sz) return 1;
    if (sz > 2600 || o + 8u + sz > n || le32(a + o + 4 + sz) != crc32_of(a + o + 4, sz)) return 0;
    *h = a + o + 4; *hs = sz;
    o += 8u + sz;
    while (o + 2 <= n && (ext = le16(a + o)) != 0) o += 2u + ext + 4u;
    return o + 2 <= n ? o + 2 : 0;
}
static int arj_sfx_unpack(qwin *w, const char *exe, const char *dir)
{
    FILE *f = fopen(exe, "rb");
    uint8_t *a = NULL;
    long n;
    size_t o, d = 0;
    const uint8_t *h;
    unsigned hs, files = 0;
    int ok = 0;
    if (!f) return 0;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n > 64 && n < (256L << 20) && (a = (uint8_t *)malloc((size_t)n)) && fread(a, 1, (size_t)n, f) == (size_t)n) ok = 1;
    fclose(f);
    if (!ok || a[0] != 'M' || a[1] != 'Z') { free(a); return 0; }
    /* the main header: the first one whose CRC holds and whose type is 2 (archive) */
    for (o = 0; o + 4 < (size_t)n; o++)
        if (a[o] == 0x60 && a[o + 1] == 0xEA && (d = arj_header(a, (size_t)n, o, &h, &hs)) > 1 && hs > 7 && h[6] == 2) break;
    if (o + 4 >= (size_t)n || d <= 1) { free(a); return 0; }
    for (o = d; ok; ) {
        uint32_t csize, osize, crc;
        char name[260], path[1500];
        size_t k;
        uint8_t *out;
        d = arj_header(a, (size_t)n, o, &h, &hs);
        if (d == 1) break;                              /* end of the archive */
        if (!d || hs < 30 || h[0] > hs) { ok = 0; break; }
        csize = le32(h + 12); osize = le32(h + 16); crc = le32(h + 20);
        if (d + csize > (size_t)n || osize > (128u << 20)) { ok = 0; break; }
        snprintf(name, sizeof(name), "%.*s", (int)strnlen((const char *)h + h[0], hs - h[0]), (const char *)h + h[0]);
        for (k = 0; name[k]; k++) if (name[k] == '\\') name[k] = '/';
        snprintf(path, sizeof(path), "%s%s%s", dir, dir[0] && dir[strlen(dir) - 1] != '/' && dir[strlen(dir) - 1] != ':' ? "/" : "", name);
        o = d + csize;
        if (h[6] == 3) { mkdirs(path); continue; }       /* a directory */
        if (h[6] > 1) continue;                          /* labels, chapters */
        { char d2[1500]; dir_of(path, d2, sizeof(d2)); if (d2[0]) mkdirs(d2); }
        out = (uint8_t *)malloc(osize ? osize : 1u);
        if (!out) { ok = 0; break; }
        if (h[5] == 0 && csize == osize) memcpy(out, a + d, osize);
        else if (h[5] < 1 || h[5] > 3 || !arj_decode(a + d, csize, out, osize)) {
            qw_log(w, "ARJ: %s does not unpack (method %u)", name, h[5]); free(out); ok = 0; break;
        }
        if (crc32_of(out, osize) != crc) { qw_log(w, "ARJ: %s: CRC error", name); free(out); ok = 0; break; }
        if ((f = fopen(path, "wb"))) { ok = fwrite(out, 1, osize, f) == osize; fclose(f); } else ok = 0;
        free(out);
        if (ok) files++;
    }
    free(a);
    if (ok) qw_log(w, "ARJ: %u files unpacked into %s", files, dir[0] ? dir : ".");
    return ok && files;
}
/* path: a DOS program. A self-extractor unpacks here, as it would under DOS; 1 if it was one. */
int qw_dos_sfx(qwin *w, const char *path)
{
    char dir[1024];
    if (image_kind(path) != 0) return 0;
    dir_of(path, dir, sizeof(dir));
    return arj_sfx_unpack(w, path, dir);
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
                    if (image_kind(run) == 2) {
                        /* a 16-bit InstallShield 3 starter in the archive (ExeBuilder's): its
                           32-bit engine runs in the temporary folder */
                        qw_fs_force_root(dir[0] ? dir : ".", sub);
                        if (qw_ne_redirect(w, run, out, max)) {
                            const char *eb = strrchr(out, '/');
                            snprintf(w->exe_win, sizeof(w->exe_win), "C:\\WINDOWS\\TEMP\\WZSE0.TMP\\%s", eb ? eb + 1 : out);
                            return 1;
                        }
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
