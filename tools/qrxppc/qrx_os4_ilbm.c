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

/* GIF (87a/89a) for the picture datatype: the first image of the file on its logical screen,
 * global or local colour table, interlaced or not, the transparent colour of its Graphic Control
 * Extension as alpha 0. Decoded to ARGB like the others. NULL: not a GIF, or broken. */
uint8_t *qrx_os4_gif_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    uint32_t sw, sh, gct = 0, ix, iy, iw, ih, x, y, k;
    int trans = -1, lace;
    uint8_t pal[256 * 3], bg = 0;
    size_t pos = 13;
    uint8_t *out;
    if (n < 13 || memcmp(d, "GIF8", 4) || (d[4] != '7' && d[4] != '9') || d[5] != 'a')
        return NULL;
    sw = (uint32_t)(d[6] | d[7] << 8);
    sh = (uint32_t)(d[8] | d[9] << 8);
    if (!sw || !sh || sw > 16384 || sh > 16384)
        return NULL;
    memset(pal, 0, sizeof pal);
    if (d[10] & 0x80) {
        gct = 2u << (d[10] & 7);
        if (pos + gct * 3 > n)
            return NULL;
        memcpy(pal, d + pos, gct * 3);
        pos += gct * 3;
        bg = d[11];
    }
    (void)bg;
    for (;;) {                                   /* extensions up to the first image */
        if (pos >= n)
            return NULL;
        if (d[pos] == 0x21) {
            if (pos + 2 >= n)
                return NULL;
            if (d[pos + 1] == 0xF9 && pos + 7 < n && d[pos + 2] >= 4 && (d[pos + 3] & 1))
                trans = d[pos + 6];
            pos += 2;
            while (pos < n && d[pos]) pos += 1u + d[pos];
            pos++;
            continue;
        }
        if (d[pos] == 0x2C)
            break;
        return NULL;                             /* trailer (0x3B) or garbage before any image */
    }
    if (pos + 10 > n)
        return NULL;
    ix = (uint32_t)(d[pos + 1] | d[pos + 2] << 8);
    iy = (uint32_t)(d[pos + 3] | d[pos + 4] << 8);
    iw = (uint32_t)(d[pos + 5] | d[pos + 6] << 8);
    ih = (uint32_t)(d[pos + 7] | d[pos + 8] << 8);
    lace = (d[pos + 9] & 0x40) != 0;
    if (d[pos + 9] & 0x80) {
        uint32_t lct = 2u << (d[pos + 9] & 7);
        pos += 10;
        if (pos + lct * 3 > n)
            return NULL;
        memcpy(pal, d + pos, lct * 3);
        pos += lct * 3;
    } else
        pos += 10;
    if (pos >= n || !iw || !ih)
        return NULL;
    out = (uint8_t *)calloc((size_t)sw * sh, 4);
    if (!out)
        return NULL;
    if (trans < 0)                               /* no transparency: the screen is opaque black */
        for (k = 0; k < sw * sh; k++)
            out[k * 4] = 0xFF;
    {
        /* LZW over the data sub-blocks */
        unsigned minsz = d[pos++], clear, eoi, size, next, prev = 4096u, first = 0, nb = 0;
        uint32_t acc = 0, npix = iw * ih, done = 0, pass = 0, row = 0, col = 0;
        static uint16_t prefix[4096];
        static uint8_t suffix[4096], stack[4097];
        size_t blk = 0;
        if (minsz < 1 || minsz > 11) { free(out); return NULL; }
        clear = 1u << minsz;
        eoi = clear + 1;
        size = minsz + 1;
        next = clear + 2;
        for (k = 0; k < clear; k++) { prefix[k] = 4096; suffix[k] = (uint8_t)k; }
        while (done < npix) {
            unsigned code, c, sp = 0;
            (void)c;
            while (nb < size) {
                if (!blk) {
                    if (pos >= n || !d[pos]) goto end;
                    blk = d[pos++];
                }
                if (pos >= n) goto end;
                acc |= (uint32_t)d[pos++] << nb;
                nb += 8;
                blk--;
            }
            code = acc & ((1u << size) - 1u);
            acc >>= size;
            nb -= size;
            if (code == clear) {
                size = minsz + 1;
                next = clear + 2;
                prev = 4096u;
                continue;
            }
            if (code == eoi)
                break;
            {
                unsigned in = code;
                if (prev == 4096u) {             /* the first code after a clear: one byte */
                    if (code >= clear) break;
                    stack[sp++] = (uint8_t)code;
                    first = code;
                } else {
                    if (code > next) break;
                    if (code == next) {          /* KwKwK: prev's string and its first byte */
                        stack[sp++] = (uint8_t)first;
                        c = prev;
                    } else
                        c = code;
                    while (c >= clear && sp < 4096u) {
                        stack[sp++] = suffix[c];
                        c = prefix[c];
                    }
                    stack[sp++] = (uint8_t)c;
                    first = c;
                    if (next < 4096u) {
                        prefix[next] = (uint16_t)prev;
                        suffix[next] = (uint8_t)first;
                        next++;
                        if (next == (1u << size) && size < 12) size++;
                    }
                }
                code = in;
            }
            while (sp && done < npix) {
                uint8_t p = stack[--sp];
                x = ix + col;
                y = iy + row;
                if (x < sw && y < sh && (int)p != trans) {
                    uint8_t *o = out + ((size_t)y * sw + x) * 4;
                    o[0] = 0xFF; o[1] = pal[p * 3]; o[2] = pal[p * 3 + 1]; o[3] = pal[p * 3 + 2];
                }
                done++;
                if (++col == iw) {
                    col = 0;
                    if (!lace)
                        row++;
                    else {
                        static const uint8_t st[4] = { 0, 4, 2, 1 }, inc[4] = { 8, 8, 4, 2 };
                        row += inc[pass];
                        while (row >= ih && pass < 3) { pass++; row = st[pass]; }
                    }
                }
            }
            prev = code;
        }
    }
end:
    *w = sw;
    *h = sh;
    return out;
}
