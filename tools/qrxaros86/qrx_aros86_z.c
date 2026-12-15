/*
 * QRXAROS86: z1.library (AROS' shared zlib) on the zlib QRX OS One links in.
 *
 * A guest z_stream is mirrored by a host z_stream: each call copies the guest's input window in, runs
 * zlib, and writes the output and the counters back. The guest's z_stream layout is zlib's with the
 * program's pointer size p: next_in 0, avail_in p, total_in 2p, next_out 3p, avail_out 4p, total_out 5p,
 * msg 6p, state 7p, zalloc 8p, zfree 9p, opaque 10p, data_type 11p, adler 12p, reserved 13p.
 * The gz* file functions are not provided.
 */
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "qrx_aros86.h"

#define A(i) qa_arg(q, i)
#define MAXZ 32

static struct { qa_ctx *q; uint64_t g; z_stream *s; int inflate; } zs[MAXZ];

static uint64_t P(qa_ctx *q) { return q->is64 ? 8 : 4; }
static uint64_t gstrm_rd(qa_ctx *q, uint64_t g, int k) { return k == 1 || k == 4 || k == 11 ? qa_rd32(q, g + k * P(q)) : qa_rdptr(q, g + k * P(q)); }
static void gstrm_wr(qa_ctx *q, uint64_t g, int k, uint64_t v) { if (k == 1 || k == 4 || k == 11) qa_wr32(q, g + k * P(q), (uint32_t)v); else qa_wrptr(q, g + k * P(q), v); }

static int zfind(qa_ctx *q, uint64_t g)
{
    int i;
    for (i = 0; i < MAXZ; i++) if (zs[i].s && zs[i].q == q && zs[i].g == g) return i;
    return -1;
}
static int znew(qa_ctx *q, uint64_t g, int inflate)
{
    int i = zfind(q, g);
    if (i >= 0) { if (zs[i].inflate) inflateEnd(zs[i].s); else deflateEnd(zs[i].s); free(zs[i].s); zs[i].s = NULL; }
    for (i = 0; i < MAXZ; i++)
        if (!zs[i].s) {
            zs[i].s = (z_stream *)calloc(1, sizeof(z_stream));
            if (!zs[i].s) return -1;
            zs[i].q = q; zs[i].g = g; zs[i].inflate = inflate;
            return i;
        }
    return -1;
}
static void zdrop(int i) { free(zs[i].s); zs[i].s = NULL; }

/* the stream's fields back to the guest after init/reset (no data moved) */
static void zsync(qa_ctx *q, uint64_t g, z_stream *s)
{
    gstrm_wr(q, g, 2, s->total_in);
    gstrm_wr(q, g, 5, s->total_out);
    gstrm_wr(q, g, 6, 0);
    gstrm_wr(q, g, 7, g);          /* state: non-NULL, the guest only tests it */
    gstrm_wr(q, g, 11, (uint64_t)s->data_type);
    gstrm_wr(q, g, 12, s->adler);
}

/* one inflate()/deflate() call through host buffers */
static int zrun(qa_ctx *q, uint64_t g, int i, int flush)
{
    z_stream *s = zs[i].s;
    uint64_t gin = gstrm_rd(q, g, 0), gout = gstrm_rd(q, g, 3);
    uint32_t ain = (uint32_t)gstrm_rd(q, g, 1), aout = (uint32_t)gstrm_rd(q, g, 4);
    uint8_t *in = (uint8_t *)malloc(ain ? ain : 1), *out = (uint8_t *)malloc(aout ? aout : 1);
    uint32_t used, made;
    int r;
    if (!in || !out) { free(in); free(out); return Z_MEM_ERROR; }
    if (ain) qa_read(q, gin, in, ain);
    s->next_in = in; s->avail_in = ain;
    s->next_out = out; s->avail_out = aout;
    r = zs[i].inflate ? inflate(s, flush) : deflate(s, flush);
    used = ain - s->avail_in;
    made = aout - s->avail_out;
    if (made) qa_write(q, gout, out, made);
    gstrm_wr(q, g, 0, gin + used);
    gstrm_wr(q, g, 1, s->avail_in);
    gstrm_wr(q, g, 3, gout + made);
    gstrm_wr(q, g, 4, s->avail_out);
    s->next_in = NULL; s->next_out = NULL;
    zsync(q, g, s);
    free(in); free(out);
    return r;
}

static uint64_t ret_int(int r) { return (uint64_t)(int64_t)r; }
static uint64_t z_version(qa_ctx *q)
{
    static uint64_t v;
    static qa_ctx *vq;
    if (!v || vq != q) { size_t n = strlen(ZLIB_VERSION) + 1; v = qa_alloc(q, n, 0); if (v) qa_write(q, v, ZLIB_VERSION, n); vq = q; }
    return v;
}
static uint64_t z_definit2(qa_ctx *q, uint64_t g, int level, int method, int wbits, int mem, int strat)
{
    int i = znew(q, g, 0), r;
    if (i < 0) return ret_int(Z_MEM_ERROR);
    r = deflateInit2(zs[i].s, level, method, wbits, mem, strat);
    if (r != Z_OK) { zdrop(i); return ret_int(r); }
    zsync(q, g, zs[i].s);
    return ret_int(r);
}
static uint64_t z_deflateinit(qa_ctx *q) { return z_definit2(q, A(0), (int)A(1), Z_DEFLATED, MAX_WBITS, 8, Z_DEFAULT_STRATEGY); }
static uint64_t z_deflateinit2(qa_ctx *q) { return z_definit2(q, A(0), (int)A(1), (int)A(2), (int)A(3), (int)A(4), (int)A(5)); }
static uint64_t z_ininit2(qa_ctx *q, uint64_t g, int wbits)
{
    int i = znew(q, g, 1), r;
    if (i < 0) return ret_int(Z_MEM_ERROR);
    r = inflateInit2(zs[i].s, wbits);
    if (r != Z_OK) { zdrop(i); return ret_int(r); }
    zsync(q, g, zs[i].s);
    return ret_int(r);
}
static uint64_t z_inflateinit(qa_ctx *q) { return z_ininit2(q, A(0), MAX_WBITS); }
static uint64_t z_inflateinit2(qa_ctx *q) { return z_ininit2(q, A(0), (int)A(1)); }
static uint64_t z_deflate(qa_ctx *q) { int i = zfind(q, A(0)); return ret_int(i < 0 || zs[i].inflate ? Z_STREAM_ERROR : zrun(q, A(0), i, (int)A(1))); }
static uint64_t z_inflate(qa_ctx *q) { int i = zfind(q, A(0)); return ret_int(i < 0 || !zs[i].inflate ? Z_STREAM_ERROR : zrun(q, A(0), i, (int)A(1))); }
static uint64_t z_end(qa_ctx *q)
{
    int i = zfind(q, A(0)), r;
    if (i < 0) return ret_int(Z_STREAM_ERROR);
    r = zs[i].inflate ? inflateEnd(zs[i].s) : deflateEnd(zs[i].s);
    zdrop(i);
    gstrm_wr(q, A(0), 7, 0);
    return ret_int(r);
}
static uint64_t z_reset(qa_ctx *q)
{
    int i = zfind(q, A(0)), r;
    if (i < 0) return ret_int(Z_STREAM_ERROR);
    r = zs[i].inflate ? inflateReset(zs[i].s) : deflateReset(zs[i].s);
    zsync(q, A(0), zs[i].s);
    return ret_int(r);
}
static uint64_t z_inflatereset2(qa_ctx *q)
{
    int i = zfind(q, A(0)), r;
    if (i < 0 || !zs[i].inflate) return ret_int(Z_STREAM_ERROR);
    r = inflateReset2(zs[i].s, (int)A(1));
    zsync(q, A(0), zs[i].s);
    return ret_int(r);
}
static uint64_t z_deflateparams(qa_ctx *q) { int i = zfind(q, A(0)); return ret_int(i < 0 || zs[i].inflate ? Z_STREAM_ERROR : deflateParams(zs[i].s, (int)A(1), (int)A(2))); }
static uint64_t z_setdict(qa_ctx *q)
{
    int i = zfind(q, A(0)), r;
    uint32_t n = (uint32_t)A(2);
    uint8_t *d;
    if (i < 0) return ret_int(Z_STREAM_ERROR);
    d = (uint8_t *)malloc(n ? n : 1);
    if (!d) return ret_int(Z_MEM_ERROR);
    qa_read(q, A(1), d, n);
    r = zs[i].inflate ? inflateSetDictionary(zs[i].s, d, n) : deflateSetDictionary(zs[i].s, d, n);
    free(d);
    zsync(q, A(0), zs[i].s);
    return ret_int(r);
}
static uint64_t z_deflatebound(qa_ctx *q) { int i = zfind(q, A(0)); return i < 0 || zs[i].inflate ? compressBound((uLong)A(1)) : deflateBound(zs[i].s, (uLong)A(1)); }
static uint64_t z_compressbound(qa_ctx *q) { return compressBound((uLong)A(0)); }

/* compress/compress2/uncompress: dest, destLen (uLongf *), source, sourceLen */
static uint64_t z_compress_lvl(qa_ctx *q, int level, int un)
{
    uint64_t dl = qa_rdptr(q, A(1)), sl = A(3);
    uLongf outn = (uLongf)dl;
    uint8_t *src = (uint8_t *)malloc(sl ? sl : 1), *dst = (uint8_t *)malloc(dl ? dl : 1);
    int r;
    if (!src || !dst) { free(src); free(dst); return ret_int(Z_MEM_ERROR); }
    qa_read(q, A(2), src, sl);
    r = un ? uncompress(dst, &outn, src, (uLong)sl) : compress2(dst, &outn, src, (uLong)sl, level);
    if (r == Z_OK || (un && r == Z_BUF_ERROR)) { qa_write(q, A(0), dst, outn); qa_wrptr(q, A(1), outn); }
    free(src); free(dst);
    return ret_int(r);
}
static uint64_t z_compress(qa_ctx *q) { return z_compress_lvl(q, Z_DEFAULT_COMPRESSION, 0); }
static uint64_t z_compress2(qa_ctx *q) { return z_compress_lvl(q, (int)A(4), 0); }
static uint64_t z_uncompress(qa_ctx *q) { return z_compress_lvl(q, 0, 1); }

static uint64_t z_sum(qa_ctx *q, int crc)
{
    uint64_t a = A(0), buf = A(1);
    uint32_t n = (uint32_t)A(2), k;
    uint8_t tmp[4096];
    uLong v = (uLong)(q->is64 ? a : (uint32_t)a);
    if (!buf) return crc ? crc32(v, Z_NULL, 0) : adler32(v, Z_NULL, 0);
    while (n) {
        k = n > sizeof(tmp) ? (uint32_t)sizeof(tmp) : n;
        qa_read(q, buf, tmp, k);
        v = crc ? crc32(v, tmp, k) : adler32(v, tmp, k);
        buf += k; n -= k;
    }
    return v;
}
static uint64_t z_adler32(qa_ctx *q) { return z_sum(q, 0); }
static uint64_t z_crc32(qa_ctx *q) { return z_sum(q, 1); }
static uint64_t z_crc32comb(qa_ctx *q) { return crc32_combine((uLong)A(0), (uLong)A(1), (z_off_t)A(2)); }
static uint64_t z_adler32comb(qa_ctx *q) { return adler32_combine((uLong)A(0), (uLong)A(1), (z_off_t)A(2)); }
static uint64_t z_crctable(qa_ctx *q)
{
    static uint64_t t;
    static qa_ctx *tq;
    if (!t || tq != q) {
        const z_crc_t *h = get_crc_table();
        int i;
        t = qa_alloc(q, 256 * 4, 0);
        for (i = 0; t && i < 256; i++) qa_wr32(q, t + 4 * (uint64_t)i, (uint32_t)h[i]);
        tq = q;
    }
    return t;
}
static uint64_t z_error(qa_ctx *q)
{
    static uint64_t s[10];
    static qa_ctx *sq;
    int e = (int)A(0), k = 2 - e;     /* Z_NEED_DICT 2 .. Z_VERSION_ERROR -6 */
    const char *m = zError(e);
    if (sq != q) { memset(s, 0, sizeof(s)); sq = q; }
    if (k < 0 || k > 9) k = 9;
    if (!s[k]) { size_t n = strlen(m) + 1; s[k] = qa_alloc(q, n, 0); if (s[k]) qa_write(q, s[k], m, n); }
    return s[k];
}
static uint64_t z_flags(qa_ctx *q) { (void)q; return zlibCompileFlags(); }

static const qa_func z_funcs[] = {
    { -30, "zlibVersion", z_version }, { -36, "deflateInit_", z_deflateinit }, { -42, "deflateInit2_", z_deflateinit2 },
    { -48, "deflate", z_deflate }, { -54, "deflateEnd", z_end }, { -60, "deflateSetDictionary", z_setdict },
    { -72, "deflateReset", z_reset }, { -78, "deflateParams", z_deflateparams },
    { -84, "inflateInit_", z_inflateinit }, { -90, "inflateInit2_", z_inflateinit2 }, { -96, "inflate", z_inflate },
    { -102, "inflateEnd", z_end }, { -108, "inflateSetDictionary", z_setdict }, { -120, "inflateReset", z_reset },
    { -126, "compress", z_compress }, { -132, "compress2", z_compress2 }, { -138, "uncompress", z_uncompress },
    { -144, "adler32", z_adler32 }, { -150, "crc32", z_crc32 }, { -156, "zError", z_error },
    { -168, "get_crc_table", z_crctable }, { -198, "deflateBound", z_deflatebound },
    { -210, "compressBound", z_compressbound }, { -216, "zlibCompileFlags", z_flags },
    { -270, "adler32_combine", z_adler32comb }, { -276, "crc32_combine", z_crc32comb },
    { -282, "inflateReset2", z_inflatereset2 },
};
const qa_libdef qa_z1_lib = { "z1.library", 1, z_funcs, sizeof(z_funcs) / sizeof(z_funcs[0]), 0, 98, NULL, 0 };
