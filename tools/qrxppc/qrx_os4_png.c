/*
 * QRXOS4: PNG decoding for the picture datatype (qrx_os4_gfx.c).
 *
 * All colour types and bit depths of PNG 1.2 without interlacing, decoded to ARGB (8 bits per
 * channel, big endian A,R,G,B bytes). Inflate comes from zlib.
 */
#include "qrx_os4.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int paeth(int a, int b, int c)
{
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

uint8_t *qrx_os4_png_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    uint32_t width = 0, height = 0, bpc = 0, ct = 0, interlace = 0, npal = 0, y, x;
    uint8_t pal[256][4];
    int trns_g = -1, trns_r = -1, trns_gg = -1, trns_b = -1;
    uint8_t *idat = NULL, *raw = NULL, *out = NULL;
    size_t nidat = 0, pos = 8;
    unsigned chans, bpp, stride;
    uLongf rawlen;

    if (n < 8 || memcmp(d, sig, 8))
        return NULL;
    memset(pal, 255, sizeof(pal));
    while (pos + 12 <= n) {
        uint32_t len = rd32(d + pos);
        const uint8_t *type = d + pos + 4, *c = d + pos + 8;
        if (len > n - pos - 12)
            break;
        if (!memcmp(type, "IHDR", 4) && len >= 13) {
            width = rd32(c);
            height = rd32(c + 4);
            bpc = c[8];
            ct = c[9];
            interlace = c[12];
        } else if (!memcmp(type, "PLTE", 4)) {
            for (npal = 0; npal < 256 && npal * 3 + 2 < len; npal++) {
                pal[npal][1] = c[npal * 3];
                pal[npal][2] = c[npal * 3 + 1];
                pal[npal][3] = c[npal * 3 + 2];
            }
        } else if (!memcmp(type, "tRNS", 4)) {
            if (ct == 3) {
                for (x = 0; x < len && x < 256; x++)
                    pal[x][0] = c[x];
            } else if (ct == 0 && len >= 2) {
                trns_g = c[0] << 8 | c[1];
            } else if (ct == 2 && len >= 6) {
                trns_r = c[0] << 8 | c[1];
                trns_gg = c[2] << 8 | c[3];
                trns_b = c[4] << 8 | c[5];
            }
        } else if (!memcmp(type, "IDAT", 4)) {
            uint8_t *ni = (uint8_t *)realloc(idat, nidat + len);
            if (!ni)
                goto fail;
            idat = ni;
            memcpy(idat + nidat, c, len);
            nidat += len;
        } else if (!memcmp(type, "IEND", 4)) {
            break;
        }
        pos += 12 + len;
    }
    if (!width || !height || width > 16384 || height > 16384 || interlace || !idat)
        goto fail;
    chans = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 0;
    if (!chans || (bpc != 1 && bpc != 2 && bpc != 4 && bpc != 8 && bpc != 16))
        goto fail;
    stride = (width * chans * bpc + 7) / 8;
    bpp = (chans * bpc + 7) / 8;
    rawlen = (uLongf)(stride + 1) * height;
    raw = (uint8_t *)malloc(rawlen);
    out = (uint8_t *)malloc((size_t)width * height * 4);
    if (!raw || !out || uncompress(raw, &rawlen, idat, (uLong)nidat) != Z_OK || rawlen < (uLongf)(stride + 1) * height)
        goto fail;
    for (y = 0; y < height; y++) {            /* unfilter in place */
        uint8_t *row = raw + y * (stride + 1), *cur = row + 1, *prev = y ? row - stride : NULL;
        unsigned f = row[0], i;
        for (i = 0; i < stride; i++) {
            int a = i >= bpp ? cur[i - bpp] : 0, b = prev ? prev[i] : 0, cc = prev && i >= bpp ? prev[i - bpp] : 0;
            switch (f) {
            case 1: cur[i] = (uint8_t)(cur[i] + a); break;
            case 2: cur[i] = (uint8_t)(cur[i] + b); break;
            case 3: cur[i] = (uint8_t)(cur[i] + ((a + b) >> 1)); break;
            case 4: cur[i] = (uint8_t)(cur[i] + paeth(a, b, cc)); break;
            default: break;
            }
        }
    }
    for (y = 0; y < height; y++) {
        const uint8_t *s = raw + y * (stride + 1) + 1;
        uint8_t *o = out + (size_t)y * width * 4;
        for (x = 0; x < width; x++, o += 4) {
            unsigned v[4], k, maxv = (1u << bpc) - 1u;
            for (k = 0; k < chans; k++) {
                if (bpc == 16)
                    v[k] = (unsigned)(s[(x * chans + k) * 2] << 8 | s[(x * chans + k) * 2 + 1]);
                else if (bpc == 8)
                    v[k] = s[x * chans + k];
                else {
                    unsigned bit = (x * chans + k) * bpc;
                    v[k] = (s[bit / 8] >> (8 - bpc - bit % 8)) & maxv;
                }
            }
            if (ct == 3) {
                memcpy(o, pal[v[0] & 255], 4);
                continue;
            }
#define SC(q) (bpc == 16 ? (uint8_t)((q) >> 8) : (uint8_t)((q) * 255u / maxv))
            if (ct == 0 || ct == 4) {
                o[1] = o[2] = o[3] = SC(v[0]);
                o[0] = ct == 4 ? SC(v[1]) : (trns_g >= 0 && v[0] == (unsigned)trns_g ? 0 : 255);
            } else {
                o[1] = SC(v[0]);
                o[2] = SC(v[1]);
                o[3] = SC(v[2]);
                o[0] = ct == 6 ? SC(v[3]) :
                       (trns_r >= 0 && v[0] == (unsigned)trns_r && v[1] == (unsigned)trns_gg && v[2] == (unsigned)trns_b ? 0 : 255);
            }
#undef SC
        }
    }
    free(idat);
    free(raw);
    *w = width;
    *h = height;
    return out;
fail:
    free(idat);
    free(raw);
    free(out);
    return NULL;
}
