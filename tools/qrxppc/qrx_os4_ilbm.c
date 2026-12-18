/*
 * IFF ILBM decoding for the picture datatype (qrx_os4_gfx.c), the Amiga's own picture format:
 * BMHD, CMAP and BODY, planar with up to 8 planes (palette) or 24/32 (true colour), uncompressed
 * or ByteRun1, with a mask plane (mskHasMask) or a transparent colour (mskHasTransparentColor).
 * HAM and EHB pictures come out as their palette indices only (programs' icons and emoji are not).
 * Decoded to ARGB (big endian A,R,G,B bytes), as the PNG and JPEG decoders do.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

/* one row of all planes, ByteRun1 or not: 0 when the BODY ends early */
static int read_row(const uint8_t *body, size_t blen, size_t *pos, uint8_t *dst, size_t want, int packed)
{
    size_t got = 0;
    if (!packed) {
        if (*pos + want > blen)
            return 0;
        memcpy(dst, body + *pos, want);
        *pos += want;
        return 1;
    }
    while (got < want) {
        int8_t c;
        if (*pos >= blen)
            return 0;
        c = (int8_t)body[(*pos)++];
        if (c >= 0) {
            size_t k = (size_t)c + 1u;
            if (*pos + k > blen || got + k > want)
                return 0;
            memcpy(dst + got, body + *pos, k);
            *pos += k;
            got += k;
        } else if (c != -128) {
            size_t k = (size_t)(1 - c);
            if (*pos >= blen || got + k > want)
                return 0;
            memset(dst + got, body[(*pos)++], k);
            got += k;
        }
    }
    return 1;
}

uint8_t *qrx_os4_ilbm_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    const uint8_t *bmhd = NULL, *cmap = NULL, *body = NULL;
    uint32_t cmaplen = 0, blen = 0, width, height, y, x, p;
    unsigned planes, masking, comp, tcol, rowbytes, nplanes_in;
    size_t pos = 12, bp = 0;
    uint8_t *row, *out;
    if (n < 12 || memcmp(d, "FORM", 4) || memcmp(d + 8, "ILBM", 4))
        return NULL;
    while (pos + 8 <= n) {
        uint32_t len = be32(d + pos + 4);
        const uint8_t *c = d + pos + 8;
        if (pos + 8 + len > n)
            break;
        if (!memcmp(d + pos, "BMHD", 4) && len >= 20) bmhd = c;
        else if (!memcmp(d + pos, "CMAP", 4)) { cmap = c; cmaplen = len; }
        else if (!memcmp(d + pos, "BODY", 4)) { body = c; blen = len; }
        pos += 8 + len + (len & 1u);
    }
    if (!bmhd || !body)
        return NULL;
    width = be16(bmhd);
    height = be16(bmhd + 2);
    planes = bmhd[8];
    masking = bmhd[9];
    comp = bmhd[10];
    tcol = be16(bmhd + 12);
    if (!width || !height || width > 8192 || height > 8192 || !planes || planes > 32 || comp > 1)
        return NULL;
    rowbytes = ((width + 15u) / 16u) * 2u;
    nplanes_in = planes + (masking == 1 ? 1u : 0u);
    row = (uint8_t *)malloc((size_t)rowbytes * nplanes_in);
    out = (uint8_t *)malloc((size_t)width * height * 4u);
    if (!row || !out) {
        free(row);
        free(out);
        return NULL;
    }
    for (y = 0; y < height; y++) {
        if (!read_row(body, blen, &bp, row, (size_t)rowbytes * nplanes_in, comp == 1))
            memset(row, 0, (size_t)rowbytes * nplanes_in);
        for (x = 0; x < width; x++) {
            uint32_t v = 0, bit = 0x80u >> (x & 7u), byte = x >> 3;
            uint8_t *o = out + ((size_t)y * width + x) * 4u;
            for (p = 0; p < planes; p++)
                if (row[p * rowbytes + byte] & bit)
                    v |= 1u << p;
            if (planes >= 24) {
                /* true colour: planes 0-7 red, 8-15 green, 16-23 blue (24-31 alpha) */
                o[0] = planes == 32 ? (uint8_t)(v >> 24) : 255;
                o[1] = (uint8_t)v;
                o[2] = (uint8_t)(v >> 8);
                o[3] = (uint8_t)(v >> 16);
            } else {
                o[0] = 255;
                if (cmap && v * 3u + 2u < cmaplen) {
                    o[1] = cmap[v * 3u];
                    o[2] = cmap[v * 3u + 1u];
                    o[3] = cmap[v * 3u + 2u];
                } else {
                    /* no palette: grey levels */
                    o[1] = o[2] = o[3] = (uint8_t)(v * 255u / ((1u << planes) - 1u));
                }
                if (masking == 2 && v == tcol)
                    o[0] = 0;
            }
            if (masking == 1 && !(row[planes * rowbytes + byte] & bit))
                o[0] = 0;
        }
    }
    free(row);
    *w = width;
    *h = height;
    return out;
}
