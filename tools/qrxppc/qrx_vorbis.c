/*
 * QRX: a small Ogg Vorbis decoder (Vorbis I), written for QRX OS One from the
 * Vorbis I specification, for the music of SDL games (Mix_LoadMUS on .ogg).
 *
 * The whole file is in memory. Ogg pages are joined into packets; the three
 * header packets set up the codebooks, floors (type 1; type 0 is refused),
 * residues (0, 1, 2), mappings and modes; every audio packet is decoded into
 * a spectrum per channel (floor curve times residue, channel coupling undone),
 * turned into samples by an inverse MDCT (one complex FFT of the block size),
 * windowed and overlapped with the previous block.  Output: interleaved
 * 16-bit frames, at most two channels (more are mixed down to the first two).
 */
#include "qrx_vorbis.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define MAX_CH 8
#define FAST_BITS 8

typedef struct {
    int dims, entries;
    uint8_t *len;              /* code lengths, 0: unused entry */
    /* the decoding tree: node k has children tree[2k], tree[2k+1]; > 0 a node index,
     * <= 0 a leaf -(entry), -0x7fffffff: no code */
    int32_t *tree;
    int nodes;
    int16_t fast[1 << FAST_BITS]; /* entry for the next FAST_BITS bits, -1: use the tree */
    uint8_t fastlen[1 << FAST_BITS];
    float *vq;                 /* entries x dims values (lookup types 1 and 2) */
} book_t;

typedef struct {
    int partitions;
    int pclass[32];
    int cdim[16], csub[16], cmaster[16], cbooks[16][8];
    int mult;
    int nx;
    int x[65];
    int sorted[65];            /* indices of x in ascending order */
    int lo[65], hi[65];        /* neighbours of each point (index into x) */
} floor1_t;

typedef struct {
    int type, begin, end, psize, classes, classbook;
    int books[64][8];
} residue_t;

typedef struct {
    int submaps, steps;
    int mag[256], ang[256];
    int mux[MAX_CH];
    int floor[16], residue[16];
} mapping_t;

typedef struct {
    int blockflag, mapping;
} mode_t_;

struct qrx_vorbis {
    const uint8_t *data;
    size_t size, pos;          /* the next page */
    /* the current packet, gathered from pages */
    uint8_t *pkt;
    size_t pkt_len, pkt_cap;
    int seg_n, seg_i;          /* segments of the current page */
    uint8_t segs[255];
    size_t seg_pos;            /* where the current page's data goes on */
    /* bit reader */
    size_t bpos;
    int bbit;
    int eop;

    int channels, rate, bs[2];
    int nbooks, nfloors, nresidues, nmappings, nmodes;
    book_t *books;
    floor1_t *floors;
    residue_t *residues;
    mapping_t *mappings;
    mode_t_ modes[64];

    /* decoding */
    float *spec[MAX_CH];       /* the block's spectrum, then its samples (bs[1] long) */
    float *prev[MAX_CH];       /* the previous block's right half, windowed */
    int prev_n;                /* its block size; 0: no block yet */
    float *win[2];             /* the rising half windows for both block sizes */
    float *fft_re, *fft_im;
    int fft_n;
    float *tw_re, *tw_im;      /* twiddles for fft_n */
    float *pre_c[2], *pre_s[2];  /* the IMDCT's twiddles before and after the FFT, per block size */
    float *post_c[2], *post_s[2];
    /* decoded, not yet handed out */
    int16_t *out;
    int out_n, out_pos, out_cap;
    int header_done;
};

/* --------------------------------------------------------------------- Ogg */

/* the next packet into v->pkt; 0 at the end of the stream */
static int next_packet(qrx_vorbis_t *v)
{
    v->pkt_len = 0;
    for (;;) {
        if (v->seg_i >= v->seg_n) {
            /* the next page */
            const uint8_t *p;
            int i;
            size_t body;
            if (v->pos + 27 > v->size)
                return 0;
            p = v->data + v->pos;
            if (memcmp(p, "OggS", 4) != 0) {
                /* resynchronise */
                size_t k;
                for (k = v->pos + 1; k + 4 <= v->size; k++)
                    if (!memcmp(v->data + k, "OggS", 4))
                        break;
                if (k + 27 > v->size)
                    return 0;
                v->pos = k;
                continue;
            }
            v->seg_n = p[26];
            if (v->pos + 27 + (size_t)v->seg_n > v->size)
                return 0;
            memcpy(v->segs, p + 27, (size_t)v->seg_n);
            body = 0;
            for (i = 0; i < v->seg_n; i++)
                body += v->segs[i];
            v->seg_pos = v->pos + 27 + (size_t)v->seg_n;
            if (v->seg_pos + body > v->size)
                return 0;
            v->pos = v->seg_pos + body;
            v->seg_i = 0;
            if (!(p[5] & 1) && v->pkt_len) {
                /* not continued: a partial packet before is dropped */
                v->pkt_len = 0;
            }
            continue;
        }
        {
            int s = v->segs[v->seg_i++];
            if (v->pkt_len + (size_t)s > v->pkt_cap) {
                size_t nc = (v->pkt_cap ? v->pkt_cap * 2 : 65536);
                uint8_t *np;
                while (nc < v->pkt_len + (size_t)s)
                    nc *= 2;
                np = (uint8_t *)realloc(v->pkt, nc);
                if (!np)
                    return 0;
                v->pkt = np;
                v->pkt_cap = nc;
            }
            memcpy(v->pkt + v->pkt_len, v->data + v->seg_pos, (size_t)s);
            v->pkt_len += (size_t)s;
            v->seg_pos += (size_t)s;
            if (s < 255) {
                v->bpos = 0;
                v->bbit = 0;
                v->eop = 0;
                return 1;
            }
        }
    }
}

/* ------------------------------------------------------------------- bits */

static uint32_t bits(qrx_vorbis_t *v, int n)
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < n; i++) {
        if (v->bpos >= v->pkt_len) {
            v->eop = 1;
            return r;
        }
        r |= (uint32_t)((v->pkt[v->bpos] >> v->bbit) & 1) << i;
        if (++v->bbit == 8) {
            v->bbit = 0;
            v->bpos++;
        }
    }
    return r;
}

/* the next n bits without taking them (missing bits as 0) */
static uint32_t peek(qrx_vorbis_t *v, int n)
{
    uint32_t r = 0;
    size_t p = v->bpos;
    int b = v->bbit, i;
    for (i = 0; i < n; i++) {
        if (p >= v->pkt_len)
            break;
        r |= (uint32_t)((v->pkt[p] >> b) & 1) << i;
        if (++b == 8) {
            b = 0;
            p++;
        }
    }
    return r;
}

static void skip(qrx_vorbis_t *v, int n)
{
    size_t t = v->bpos * 8 + (size_t)v->bbit + (size_t)n;
    v->bpos = t / 8;
    v->bbit = (int)(t % 8);
    if (v->bpos > v->pkt_len || (v->bpos == v->pkt_len && v->bbit)) {
        v->bpos = v->pkt_len;
        v->bbit = 0;
        v->eop = 1;
    }
}

static int ilog(uint32_t x)
{
    int n = 0;
    while (x) {
        n++;
        x >>= 1;
    }
    return n;
}

static float float32_unpack(uint32_t x)
{
    uint32_t mant = x & 0x1fffff, sign = x & 0x80000000u, e = (x & 0x7fe00000u) >> 21;
    double r = ldexp((double)mant, (int)e - 788);
    return (float)(sign ? -r : r);
}

static uint32_t bitrev(uint32_t n)
{
    n = ((n & 0xAAAAAAAAu) >> 1) | ((n & 0x55555555u) << 1);
    n = ((n & 0xCCCCCCCCu) >> 2) | ((n & 0x33333333u) << 2);
    n = ((n & 0xF0F0F0F0u) >> 4) | ((n & 0x0F0F0F0Fu) << 4);
    n = ((n & 0xFF00FF00u) >> 8) | ((n & 0x00FF00FFu) << 8);
    return (n >> 16) | (n << 16);
}

/* -------------------------------------------------------------- codebooks */

#define NO_CODE (-0x7fffffff)

static int tree_add(book_t *b, uint32_t code, int len, int entry)
{
    int node = 0, i;
    for (i = 0; i < len; i++) {
        int bit = (int)((code >> i) & 1);
        int32_t *slot = &b->tree[node * 2 + bit];
        if (i == len - 1) {
            if (*slot != NO_CODE)
                return 0;
            *slot = -entry;
        } else {
            if (*slot == NO_CODE) {
                if (b->nodes >= b->entries * 2 + 2)
                    return 0;
                *slot = b->nodes;
                b->tree[b->nodes * 2] = NO_CODE;
                b->tree[b->nodes * 2 + 1] = NO_CODE;
                b->nodes++;
            } else if (*slot <= 0) {
                return 0;
            }
            node = *slot;
        }
    }
    if (len <= FAST_BITS) {
        uint32_t k;
        for (k = code; k < (1u << FAST_BITS); k += 1u << len) {
            b->fast[k] = (int16_t)entry;
            b->fastlen[k] = (uint8_t)len;
        }
    }
    return 1;
}

static int book_build(book_t *b)
{
    uint32_t avail[33];
    int i, first = -1, used = 0;
    memset(avail, 0, sizeof(avail));
    b->tree = (int32_t *)malloc(sizeof(int32_t) * 2 * (size_t)(b->entries * 2 + 3));
    if (!b->tree)
        return 0;
    b->tree[0] = b->tree[1] = NO_CODE;
    b->nodes = 1;
    for (i = 0; i < (1 << FAST_BITS); i++)
        b->fast[i] = -1;
    for (i = 0; i < b->entries; i++)
        if (b->len[i]) {
            used++;
            if (first < 0)
                first = i;
        }
    if (first < 0)
        return 1;
    if (used == 1) {
        /* a single code: one bit, 0 */
        return tree_add(b, 0, b->len[first] ? 1 : 1, first);
    }
    {
        int z = b->len[first], y;
        if (!tree_add(b, 0, z, first))
            return 0;
        for (y = 1; y <= z; y++)
            avail[y] = 1u << (32 - y);
    }
    for (i = first + 1; i < b->entries; i++) {
        int z = b->len[i], y;
        uint32_t res;
        if (!z)
            continue;
        while (z > 0 && !avail[z])
            z--;
        if (z == 0)
            return 0;
        res = avail[z];
        avail[z] = 0;
        if (!tree_add(b, bitrev(res), b->len[i], i))
            return 0;
        for (y = b->len[i]; y > z; y--)
            avail[y] = res + (1u << (32 - y));
    }
    return 1;
}

static int decode_entry(qrx_vorbis_t *v, const book_t *b)
{
    uint32_t p = peek(v, FAST_BITS);
    int node = 0;
    if (b->fast[p] >= 0) {
        skip(v, b->fastlen[p]);
        return v->eop ? -1 : b->fast[p];
    }
    for (;;) {
        int32_t nx;
        if (v->eop)
            return -1;
        nx = b->tree[node * 2 + (int)bits(v, 1)];
        if (v->eop)
            return -1;
        if (nx == NO_CODE)
            return -1;
        if (nx <= 0)
            return -nx;
        node = nx;
    }
}

static int read_book(qrx_vorbis_t *v, book_t *b)
{
    int i, ordered, lookup;
    if (bits(v, 24) != 0x564342)
        return 0;
    b->dims = (int)bits(v, 16);
    b->entries = (int)bits(v, 24);
    if (b->entries <= 0 || b->entries > (1 << 20))
        return 0;
    b->len = (uint8_t *)calloc((size_t)b->entries, 1);
    if (!b->len)
        return 0;
    ordered = (int)bits(v, 1);
    if (!ordered) {
        int sparse = (int)bits(v, 1);
        for (i = 0; i < b->entries; i++) {
            if (sparse && !bits(v, 1)) {
                b->len[i] = 0;
                continue;
            }
            b->len[i] = (uint8_t)(bits(v, 5) + 1);
        }
    } else {
        int cur = (int)bits(v, 5) + 1;
        i = 0;
        while (i < b->entries) {
            int n = (int)bits(v, ilog((uint32_t)(b->entries - i)));
            if (i + n > b->entries || cur > 32)
                return 0;
            memset(b->len + i, cur, (size_t)n);
            i += n;
            cur++;
        }
    }
    lookup = (int)bits(v, 4);
    if (lookup == 1 || lookup == 2) {
        float minv = float32_unpack(bits(v, 32)), delta = float32_unpack(bits(v, 32));
        int vbits = (int)bits(v, 4) + 1, seq = (int)bits(v, 1);
        long nv, e;
        uint32_t *mult;
        if (lookup == 1) {
            /* the largest n with n^dims <= entries */
            long r = (long)floor(exp(log((double)b->entries) / (b->dims ? b->dims : 1)));
            for (;;) {
                long p1 = 1, p2 = 1;
                int d;
                for (d = 0; d < b->dims; d++) {
                    p1 *= r;
                    p2 *= r + 1;
                }
                if (p1 <= b->entries && p2 > b->entries)
                    break;
                if (p1 > b->entries)
                    r--;
                else
                    r++;
            }
            nv = r;
        } else {
            nv = (long)b->entries * b->dims;
        }
        mult = (uint32_t *)malloc(sizeof(uint32_t) * (size_t)(nv > 0 ? nv : 1));
        b->vq = (float *)malloc(sizeof(float) * (size_t)b->entries * (size_t)(b->dims ? b->dims : 1));
        if (!mult || !b->vq) {
            free(mult);
            return 0;
        }
        for (e = 0; e < nv; e++)
            mult[e] = bits(v, vbits);
        for (e = 0; e < b->entries; e++) {
            float last = 0;
            long div = 1;
            int d;
            for (d = 0; d < b->dims; d++) {
                long off = lookup == 1 ? (e / div) % nv : e * b->dims + d;
                float val = (float)mult[off] * delta + minv + last;
                b->vq[e * b->dims + d] = val;
                if (seq)
                    last = val;
                div *= nv;
            }
        }
        free(mult);
    } else if (lookup != 0) {
        return 0;
    }
    return !v->eop && book_build(b);
}

/* ------------------------------------------------------------------ setup */

static const int *sort_x;
static int cmp_x(const void *a, const void *b)
{
    return sort_x[*(const int *)a] - sort_x[*(const int *)b];
}

static int read_floor1(qrx_vorbis_t *v, floor1_t *f)
{
    int i, j, maxc = -1, rb;
    f->partitions = (int)bits(v, 5);
    for (i = 0; i < f->partitions; i++) {
        f->pclass[i] = (int)bits(v, 4);
        if (f->pclass[i] > maxc)
            maxc = f->pclass[i];
    }
    for (i = 0; i <= maxc; i++) {
        f->cdim[i] = (int)bits(v, 3) + 1;
        f->csub[i] = (int)bits(v, 2);
        f->cmaster[i] = f->csub[i] ? (int)bits(v, 8) : -1;
        for (j = 0; j < (1 << f->csub[i]); j++)
            f->cbooks[i][j] = (int)bits(v, 8) - 1;
    }
    f->mult = (int)bits(v, 2) + 1;
    rb = (int)bits(v, 4);
    f->x[0] = 0;
    f->x[1] = 1 << rb;
    f->nx = 2;
    for (i = 0; i < f->partitions; i++)
        for (j = 0; j < f->cdim[f->pclass[i]]; j++) {
            if (f->nx >= 65)
                return 0;
            f->x[f->nx++] = (int)bits(v, rb);
        }
    for (i = 0; i < f->nx; i++)
        f->sorted[i] = i;
    sort_x = f->x;
    qsort(f->sorted, (size_t)f->nx, sizeof(int), cmp_x);
    /* low and high neighbours among the points before each one */
    for (i = 2; i < f->nx; i++) {
        int lo = 0, hi = 1, lx = -1, hx = 1 << 30;
        for (j = 0; j < i; j++) {
            if (f->x[j] < f->x[i] && f->x[j] > lx) {
                lx = f->x[j];
                lo = j;
            }
            if (f->x[j] > f->x[i] && f->x[j] < hx) {
                hx = f->x[j];
                hi = j;
            }
        }
        f->lo[i] = lo;
        f->hi[i] = hi;
    }
    for (i = 0; i <= maxc; i++) {
        if (f->cmaster[i] >= v->nbooks)
            return 0;
        for (j = 0; j < (1 << f->csub[i]); j++)
            if (f->cbooks[i][j] >= v->nbooks)
                return 0;
    }
    return !v->eop;
}

static int read_setup(qrx_vorbis_t *v)
{
    int i, j, n;
    if (bits(v, 8) != 5)
        return 0;
    for (i = 0; i < 6; i++)
        bits(v, 8);   /* "vorbis" */
    v->nbooks = (int)bits(v, 8) + 1;
    v->books = (book_t *)calloc((size_t)v->nbooks, sizeof(book_t));
    if (!v->books)
        return 0;
    for (i = 0; i < v->nbooks; i++)
        if (!read_book(v, &v->books[i]))
            return 0;
    n = (int)bits(v, 6) + 1;          /* time domain transforms: placeholders */
    for (i = 0; i < n; i++)
        if (bits(v, 16) != 0)
            return 0;
    v->nfloors = (int)bits(v, 6) + 1;
    v->floors = (floor1_t *)calloc((size_t)v->nfloors, sizeof(floor1_t));
    if (!v->floors)
        return 0;
    for (i = 0; i < v->nfloors; i++) {
        if (bits(v, 16) != 1)
            return 0;   /* floor 0: not supported */
        if (!read_floor1(v, &v->floors[i]))
            return 0;
    }
    v->nresidues = (int)bits(v, 6) + 1;
    v->residues = (residue_t *)calloc((size_t)v->nresidues, sizeof(residue_t));
    if (!v->residues)
        return 0;
    for (i = 0; i < v->nresidues; i++) {
        residue_t *r = &v->residues[i];
        int casc[64];
        r->type = (int)bits(v, 16);
        if (r->type > 2)
            return 0;
        r->begin = (int)bits(v, 24);
        r->end = (int)bits(v, 24);
        r->psize = (int)bits(v, 24) + 1;
        r->classes = (int)bits(v, 6) + 1;
        r->classbook = (int)bits(v, 8);
        if (r->classbook >= v->nbooks)
            return 0;
        for (j = 0; j < r->classes; j++) {
            int lo = (int)bits(v, 3), hi = 0;
            if (bits(v, 1))
                hi = (int)bits(v, 5);
            casc[j] = hi * 8 + lo;
        }
        for (j = 0; j < r->classes; j++) {
            int k;
            for (k = 0; k < 8; k++) {
                r->books[j][k] = (casc[j] & (1 << k)) ? (int)bits(v, 8) : -1;
                if (r->books[j][k] >= v->nbooks)
                    return 0;
            }
        }
    }
    v->nmappings = (int)bits(v, 6) + 1;
    v->mappings = (mapping_t *)calloc((size_t)v->nmappings, sizeof(mapping_t));
    if (!v->mappings)
        return 0;
    for (i = 0; i < v->nmappings; i++) {
        mapping_t *mp = &v->mappings[i];
        if (bits(v, 16) != 0)
            return 0;
        mp->submaps = bits(v, 1) ? (int)bits(v, 4) + 1 : 1;
        if (bits(v, 1)) {
            int cb = ilog((uint32_t)(v->channels - 1));
            mp->steps = (int)bits(v, 8) + 1;
            for (j = 0; j < mp->steps; j++) {
                mp->mag[j] = (int)bits(v, cb);
                mp->ang[j] = (int)bits(v, cb);
                if (mp->mag[j] >= v->channels || mp->ang[j] >= v->channels || mp->mag[j] == mp->ang[j])
                    return 0;
            }
        }
        if (bits(v, 2) != 0)
            return 0;
        for (j = 0; j < v->channels; j++)
            mp->mux[j] = mp->submaps > 1 ? (int)bits(v, 4) : 0;
        for (j = 0; j < mp->submaps; j++) {
            bits(v, 8);
            mp->floor[j] = (int)bits(v, 8);
            mp->residue[j] = (int)bits(v, 8);
            if (mp->floor[j] >= v->nfloors || mp->residue[j] >= v->nresidues)
                return 0;
        }
    }
    v->nmodes = (int)bits(v, 6) + 1;
    if (v->nmodes > 64)
        return 0;
    for (i = 0; i < v->nmodes; i++) {
        v->modes[i].blockflag = (int)bits(v, 1);
        if (bits(v, 16) != 0 || bits(v, 16) != 0)
            return 0;
        v->modes[i].mapping = (int)bits(v, 8);
        if (v->modes[i].mapping >= v->nmappings)
            return 0;
    }
    return bits(v, 1) == 1 && !v->eop;
}

/* --------------------------------------------------------------- the IMDCT */

static int fft_setup(qrx_vorbis_t *v, int n)
{
    int i;
    v->fft_n = n;
    v->fft_re = (float *)malloc(sizeof(float) * (size_t)n);
    v->fft_im = (float *)malloc(sizeof(float) * (size_t)n);
    v->tw_re = (float *)malloc(sizeof(float) * (size_t)n / 2);
    v->tw_im = (float *)malloc(sizeof(float) * (size_t)n / 2);
    if (!v->fft_re || !v->fft_im || !v->tw_re || !v->tw_im)
        return 0;
    for (i = 0; i < n / 2; i++) {
        v->tw_re[i] = (float)cos(2 * M_PI * i / n);
        v->tw_im[i] = (float)sin(2 * M_PI * i / n);   /* e^{+i2πk/n}: the inverse transform */
    }
    return 1;
}

/* in place, size n (a power of two <= fft_n), sum_k a_k e^{+i 2π jk/n} */
static void fft(qrx_vorbis_t *v, float *re, float *im, int n)
{
    int i, j = 0, len, step = v->fft_n / n;
    for (i = 1; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (len = 2; len <= n; len <<= 1) {
        int half = len >> 1, tstep = (n / len) * step;
        for (i = 0; i < n; i += len) {
            int k;
            for (k = 0; k < half; k++) {
                float wr = v->tw_re[k * tstep], wi = v->tw_im[k * tstep];
                float ur = re[i + k], ui = im[i + k];
                float xr = re[i + k + half], xi = im[i + k + half];
                float tr = xr * wr - xi * wi, ti = xr * wi + xi * wr;
                re[i + k] = ur + tr;
                im[i + k] = ui + ti;
                re[i + k + half] = ur - tr;
                im[i + k + half] = ui - ti;
            }
        }
    }
}

static int imdct_setup(qrx_vorbis_t *v)
{
    int b, k;
    for (b = 0; b < 2; b++) {
        int n = v->bs[b];
        double n0 = 0.5 + n / 4.0;
        v->pre_c[b] = (float *)malloc(sizeof(float) * (size_t)n / 2);
        v->pre_s[b] = (float *)malloc(sizeof(float) * (size_t)n / 2);
        v->post_c[b] = (float *)malloc(sizeof(float) * (size_t)n);
        v->post_s[b] = (float *)malloc(sizeof(float) * (size_t)n);
        if (!v->pre_c[b] || !v->pre_s[b] || !v->post_c[b] || !v->post_s[b])
            return 0;
        for (k = 0; k < n / 2; k++) {
            double a = 2 * M_PI * n0 * k / n;
            v->pre_c[b][k] = (float)cos(a);
            v->pre_s[b][k] = (float)sin(a);
        }
        for (k = 0; k < n; k++) {
            double a = M_PI * (k + n0) / n;
            v->post_c[b][k] = (float)cos(a);
            v->post_s[b][k] = (float)sin(a);
        }
    }
    return 1;
}

/* y[t] = sum_{k<n/2} X[k] cos(2pi/n (t + 1/2 + n/4)(k + 1/2)), t < n; X in, y out (n long):
 * with n0 = 1/2 + n/4, y[t] = Re(e^{i pi (t+n0)/n} sum_k X[k] e^{i 2pi n0 k/n} e^{i 2pi t k/n}) */
static void imdct(qrx_vorbis_t *v, float *x, int n, int b)
{
    float *re = v->fft_re, *im = v->fft_im;
    const float *pc = v->pre_c[b], *ps = v->pre_s[b], *qc = v->post_c[b], *qs = v->post_s[b];
    int k, t;
    for (k = 0; k < n / 2; k++) {
        re[k] = x[k] * pc[k];
        im[k] = x[k] * ps[k];
    }
    for (; k < n; k++)
        re[k] = im[k] = 0;
    fft(v, re, im, n);
    for (t = 0; t < n; t++)
        x[t] = re[t] * qc[t] - im[t] * qs[t];
}

/* ----------------------------------------------------------------- floor 1 */

static float inv_db(int i)
{
    return (float)pow(10.0, (i - 255) * 0.02734375);
}

static float db_table[256];

static void render_line(int x0, int y0, int x1, int y1, float *out, int n)
{
    int dy = y1 - y0, adx = x1 - x0, ady = dy < 0 ? -dy : dy, base, sy, x = x0, y = y0, err = 0;
    if (adx <= 0)
        return;
    base = dy / adx;
    sy = dy < 0 ? base - 1 : base + 1;
    ady -= (base < 0 ? -base : base) * adx;
    if (x < n)
        out[x] *= db_table[y < 0 ? 0 : y > 255 ? 255 : y];
    for (x = x0 + 1; x < x1 && x < n; x++) {
        err += ady;
        if (err >= adx) {
            err -= adx;
            y += sy;
        } else {
            y += base;
        }
        out[x] *= db_table[y < 0 ? 0 : y > 255 ? 255 : y];
    }
}

static int render_point(int x0, int y0, int x1, int y1, int x)
{
    int dy = y1 - y0, adx = x1 - x0, ady = dy < 0 ? -dy : dy, off = ady * (x - x0) / adx;
    return dy < 0 ? y0 - off : y0 + off;
}

/* reads the floor's points: 0 when the channel is unused in this block */
static int floor_read(qrx_vorbis_t *v, const floor1_t *f, int *y)
{
    static const int ranges[4] = { 256, 128, 86, 64 };
    int range = ranges[f->mult - 1], rb = ilog((uint32_t)(range - 1)), off = 2, i, j;
    if (!bits(v, 1))
        return 0;
    y[0] = (int)bits(v, rb);
    y[1] = (int)bits(v, rb);
    for (i = 0; i < f->partitions; i++) {
        int c = f->pclass[i], cdim = f->cdim[c], cb = f->csub[c], csub = (1 << cb) - 1, cval = 0;
        if (cb) {
            cval = decode_entry(v, &v->books[f->cmaster[c]]);
            if (cval < 0)
                return 0;
        }
        for (j = 0; j < cdim; j++) {
            int book = f->cbooks[c][cval & csub];
            cval >>= cb;
            if (book >= 0) {
                int e = decode_entry(v, &v->books[book]);
                if (e < 0)
                    return 0;
                y[off++] = e;
            } else {
                y[off++] = 0;
            }
        }
    }
    return !v->eop;
}

/* the floor curve times the spectrum (n/2 values) */
static void floor_apply(const floor1_t *f, const int *yin, float *out, int n2)
{
    static const int ranges[4] = { 256, 128, 86, 64 };
    int range = ranges[f->mult - 1], fy[65], step2[65], i, lx, ly, hx = 0;
    step2[0] = step2[1] = 1;
    fy[0] = yin[0];
    fy[1] = yin[1];
    for (i = 2; i < f->nx; i++) {
        int lo = f->lo[i], hi = f->hi[i];
        int pred = render_point(f->x[lo], fy[lo], f->x[hi], fy[hi], f->x[i]);
        int val = yin[i], hiroom = range - pred, loroom = pred, room = (hiroom < loroom ? hiroom : loroom) * 2;
        if (val) {
            step2[lo] = step2[hi] = 1;
            step2[i] = 1;
            if (val >= room)
                fy[i] = hiroom > loroom ? val - loroom + pred : pred - val + hiroom - 1;
            else
                fy[i] = (val & 1) ? pred - (val + 1) / 2 : pred + val / 2;
        } else {
            step2[i] = 0;
            fy[i] = pred;
        }
    }
    lx = 0;
    ly = fy[f->sorted[0]] * f->mult;
    for (i = 1; i < f->nx; i++) {
        int k = f->sorted[i];
        if (step2[k]) {
            int hy = fy[k] * f->mult;
            hx = f->x[k];
            render_line(lx, ly, hx, hy, out, n2);
            lx = hx;
            ly = hy;
        }
    }
    if (lx < n2) {
        int x;
        for (x = lx; x < n2; x++)
            out[x] *= db_table[ly < 0 ? 0 : ly > 255 ? 255 : ly];
    }
}

/* ---------------------------------------------------------------- residue */

static void residue_decode(qrx_vorbis_t *v, const residue_t *r, float **vec, int ch, const int *skipch, int n2)
{
    const book_t *cb = &v->books[r->classbook];
    int cpw = cb->dims, i, pass, c;
    float *tmp = NULL;
    float *vv[MAX_CH];
    int nvec = ch, len = n2, all_skip = 1;
    int begin, end, nparts, maxparts;
    int *cls;
    for (c = 0; c < ch; c++) {
        vv[c] = vec[c];
        if (!skipch[c])
            all_skip = 0;
    }
    if (all_skip || cpw <= 0)
        return;
    if (r->type == 2) {
        tmp = (float *)calloc((size_t)(n2 * ch), sizeof(float));
        if (!tmp)
            return;
        vv[0] = tmp;
        nvec = 1;
        len = n2 * ch;
    }
    begin = r->begin < len ? r->begin : len;
    end = r->end < len ? r->end : len;
    if (end <= begin) {
        free(tmp);
        return;
    }
    nparts = (end - begin) / r->psize;
    maxparts = nparts + cpw;
    cls = (int *)calloc((size_t)(nvec * maxparts), sizeof(int));
    if (!cls) {
        free(tmp);
        return;
    }
    for (pass = 0; pass < 8; pass++) {
        int p = 0;
        while (p < nparts) {
            if (pass == 0) {
                for (c = 0; c < nvec; c++) {
                    int e, k;
                    if (r->type != 2 && skipch[c])
                        continue;
                    e = decode_entry(v, cb);
                    if (e < 0)
                        goto done;
                    for (k = cpw - 1; k >= 0; k--) {
                        cls[c * maxparts + p + k] = e % r->classes;
                        e /= r->classes;
                    }
                }
            }
            for (i = 0; i < cpw && p < nparts; i++, p++) {
                for (c = 0; c < nvec; c++) {
                    int book, off = begin + p * r->psize, j, k;
                    const book_t *b;
                    float *out;
                    if (r->type != 2 && skipch[c])
                        continue;
                    book = r->books[cls[c * maxparts + p]][pass];
                    if (book < 0)
                        continue;
                    b = &v->books[book];
                    if (!b->vq || b->dims <= 0)
                        continue;
                    out = vv[c];
                    if (r->type == 0) {
                        int step = r->psize / b->dims;
                        for (j = 0; j < step; j++) {
                            int e = decode_entry(v, b);
                            if (e < 0)
                                goto done;
                            for (k = 0; k < b->dims; k++)
                                out[off + j + k * step] += b->vq[e * b->dims + k];
                        }
                    } else {
                        for (j = 0; j < r->psize;) {
                            int e = decode_entry(v, b);
                            if (e < 0)
                                goto done;
                            for (k = 0; k < b->dims && j < r->psize; k++, j++)
                                out[off + j] += b->vq[e * b->dims + k];
                        }
                    }
                }
            }
        }
    }
done:
    if (r->type == 2) {
        for (i = 0; i < n2; i++)
            for (c = 0; c < ch; c++)
                vec[c][i] += tmp[i * ch + c];
        free(tmp);
    }
    free(cls);
}

/* --------------------------------------------------------------- packets */

static void put_frames(qrx_vorbis_t *v, float **cur, int n)
{
    /* output: prev positions pn/2 .. 3pn/4 + n/4, current block placed at 3pn/4 - n/4 */
    int pn = v->prev_n, start = pn / 2, stop = 3 * pn / 4 + n / 4, shift = 3 * pn / 4 - n / 4, t, c;
    int count = stop - start;
    if (count <= 0)
        return;
    if (v->out_n + count > v->out_cap) {
        int nc = v->out_cap ? v->out_cap : 8192;
        int16_t *no;
        while (nc < v->out_n + count)
            nc *= 2;
        no = (int16_t *)realloc(v->out, sizeof(int16_t) * 2 * (size_t)nc);
        if (!no)
            return;
        v->out = no;
        v->out_cap = nc;
    }
    for (t = start; t < stop; t++) {
        float s[2] = { 0, 0 };
        for (c = 0; c < v->channels; c++) {
            float a = 0;
            int q = t - shift;
            if (t < pn)
                a += v->prev[c][t - pn / 2];
            if (q >= 0 && q < n)
                a += cur[c][q];
            s[c < 2 ? c : (c & 1)] += a;
        }
        if (v->channels == 1)
            s[1] = s[0];
        for (c = 0; c < 2; c++) {
            float x = s[c] * 32767.0f;
            v->out[(v->out_n) * 2 + c] = (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
        }
        v->out_n++;
    }
}

static int audio_packet(qrx_vorbis_t *v)
{
    int mode_n, c, i, n, n2, ls, le, rs, re, prevw = 0, nextw = 0;
    const mode_t_ *mode;
    const mapping_t *mp;
    int fy[MAX_CH][65], nonzero[MAX_CH], skipch[MAX_CH];
    if (bits(v, 1) != 0)
        return 1;                      /* not audio: ignored */
    mode_n = (int)bits(v, ilog((uint32_t)(v->nmodes - 1)));
    if (mode_n >= v->nmodes)
        return 1;
    mode = &v->modes[mode_n];
    mp = &v->mappings[mode->mapping];
    n = v->bs[mode->blockflag];
    n2 = n / 2;
    if (mode->blockflag) {
        prevw = (int)bits(v, 1);
        nextw = (int)bits(v, 1);
    }
    if (v->eop)
        return 1;
    for (c = 0; c < v->channels; c++) {
        const floor1_t *f = &v->floors[mp->floor[mp->mux[c]]];
        nonzero[c] = floor_read(v, f, fy[c]);
        memset(v->spec[c], 0, sizeof(float) * (size_t)n);
    }
    for (i = 0; i < mp->steps; i++)
        if (nonzero[mp->mag[i]] || nonzero[mp->ang[i]])
            nonzero[mp->mag[i]] = nonzero[mp->ang[i]] = 1;
    for (i = 0; i < mp->submaps; i++) {
        float *vec[MAX_CH];
        int k = 0;
        for (c = 0; c < v->channels; c++)
            if (mp->mux[c] == i) {
                vec[k] = v->spec[c];
                skipch[k] = !nonzero[c];
                k++;
            }
        residue_decode(v, &v->residues[mp->residue[i]], vec, k, skipch, n2);
    }
    for (i = mp->steps - 1; i >= 0; i--) {
        float *M = v->spec[mp->mag[i]], *A = v->spec[mp->ang[i]];
        int j;
        for (j = 0; j < n2; j++) {
            float m = M[j], a = A[j];
            if (m > 0) {
                if (a > 0) { A[j] = m - a; }
                else { A[j] = m; M[j] = m + a; }
            } else {
                if (a > 0) { A[j] = m + a; }
                else { A[j] = m; M[j] = m - a; }
            }
        }
    }
    for (c = 0; c < v->channels; c++) {
        if (!nonzero[c]) {
            memset(v->spec[c], 0, sizeof(float) * (size_t)n);
            continue;
        }
        floor_apply(&v->floors[mp->floor[mp->mux[c]]], fy[c], v->spec[c], n2);
        imdct(v, v->spec[c], n, mode->blockflag);
    }
    /* the window */
    if (mode->blockflag && !prevw) {
        ls = n / 4 - v->bs[0] / 4;
        le = n / 4 + v->bs[0] / 4;
    } else {
        ls = 0;
        le = n2;
    }
    if (mode->blockflag && !nextw) {
        rs = 3 * n / 4 - v->bs[0] / 4;
        re = 3 * n / 4 + v->bs[0] / 4;
    } else {
        rs = n2;
        re = n;
    }
    for (c = 0; c < v->channels; c++) {
        float *s = v->spec[c];
        const float *wl = v->win[(le - ls) == v->bs[1] / 2], *wr = v->win[(re - rs) == v->bs[1] / 2];
        for (i = 0; i < ls; i++)
            s[i] = 0;
        for (i = ls; i < le; i++)
            s[i] *= wl[i - ls];
        for (i = rs; i < re; i++)
            s[i] *= wr[re - 1 - i];
        for (i = re; i < n; i++)
            s[i] = 0;
    }
    if (v->prev_n)
        put_frames(v, v->spec, n);
    for (c = 0; c < v->channels; c++)
        memcpy(v->prev[c], v->spec[c] + n2, sizeof(float) * (size_t)n2);
    v->prev_n = n;
    return 1;
}

/* --------------------------------------------------------------- interface */

static void free_all(qrx_vorbis_t *v)
{
    int i;
    if (v->books)
        for (i = 0; i < v->nbooks; i++) {
            free(v->books[i].len);
            free(v->books[i].tree);
            free(v->books[i].vq);
        }
    free(v->books);
    free(v->floors);
    free(v->residues);
    free(v->mappings);
    for (i = 0; i < MAX_CH; i++) {
        free(v->spec[i]);
        free(v->prev[i]);
    }
    free(v->win[0]);
    free(v->win[1]);
    for (i = 0; i < 2; i++) {
        free(v->pre_c[i]);
        free(v->pre_s[i]);
        free(v->post_c[i]);
        free(v->post_s[i]);
    }
    free(v->fft_re);
    free(v->fft_im);
    free(v->tw_re);
    free(v->tw_im);
    free(v->out);
    free(v->pkt);
}

qrx_vorbis_t *qrx_vorbis_open(const uint8_t *data, size_t size)
{
    qrx_vorbis_t *v = (qrx_vorbis_t *)calloc(1, sizeof(*v));
    int i, k;
    static int db_ok;
    if (!v)
        return NULL;
    if (!db_ok) {
        for (i = 0; i < 256; i++)
            db_table[i] = inv_db(i);
        db_ok = 1;
    }
    v->data = data;
    v->size = size;
    /* identification */
    if (!next_packet(v) || bits(v, 8) != 1)
        goto fail;
    for (i = 0; i < 6; i++)
        bits(v, 8);
    if (bits(v, 32) != 0)
        goto fail;
    v->channels = (int)bits(v, 8);
    v->rate = (int)bits(v, 32);
    bits(v, 32);
    bits(v, 32);
    bits(v, 32);
    v->bs[0] = 1 << bits(v, 4);
    v->bs[1] = 1 << bits(v, 4);
    if (v->channels < 1 || v->channels > MAX_CH || v->rate <= 0 || v->bs[0] < 64 || v->bs[1] > 8192 ||
        v->bs[0] > v->bs[1] || !bits(v, 1))
        goto fail;
    /* comments, then the setup */
    if (!next_packet(v) || bits(v, 8) != 3)
        goto fail;
    if (!next_packet(v) || !read_setup(v))
        goto fail;
    for (i = 0; i < v->channels; i++) {
        v->spec[i] = (float *)calloc((size_t)v->bs[1], sizeof(float));
        v->prev[i] = (float *)calloc((size_t)v->bs[1] / 2, sizeof(float));
        if (!v->spec[i] || !v->prev[i])
            goto fail;
    }
    for (k = 0; k < 2; k++) {
        int h = v->bs[k] / 2;
        v->win[k] = (float *)malloc(sizeof(float) * (size_t)h);
        if (!v->win[k])
            goto fail;
        for (i = 0; i < h; i++) {
            double s = sin((i + 0.5) / h * M_PI / 2);
            v->win[k][i] = (float)sin(M_PI / 2 * s * s);
        }
    }
    if (!fft_setup(v, v->bs[1]) || !imdct_setup(v))
        goto fail;
    v->header_done = 1;
    return v;
fail:
    free_all(v);
    free(v);
    return NULL;
}

void qrx_vorbis_info(qrx_vorbis_t *v, int *channels, int *rate)
{
    if (channels)
        *channels = v->channels;
    if (rate)
        *rate = v->rate;
}

int qrx_vorbis_read(qrx_vorbis_t *v, int16_t *frames, int max)
{
    int got = 0;
    while (got < max) {
        if (v->out_pos < v->out_n) {
            int k = v->out_n - v->out_pos;
            if (k > max - got)
                k = max - got;
            memcpy(frames + got * 2, v->out + v->out_pos * 2, sizeof(int16_t) * 2 * (size_t)k);
            v->out_pos += k;
            got += k;
            continue;
        }
        v->out_n = v->out_pos = 0;
        if (!next_packet(v))
            break;
        audio_packet(v);
    }
    return got;
}

void qrx_vorbis_rewind(qrx_vorbis_t *v)
{
    int skip3 = 3;
    v->pos = 0;
    v->seg_n = v->seg_i = 0;
    v->prev_n = 0;
    v->out_n = v->out_pos = 0;
    while (skip3-- > 0 && next_packet(v))
        ;
}

void qrx_vorbis_close(qrx_vorbis_t *v)
{
    if (!v)
        return;
    free_all(v);
    free(v);
}
