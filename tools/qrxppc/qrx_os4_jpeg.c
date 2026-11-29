/*
 * QRXOS4: JPEG decoding for the picture datatype, with the IJG libjpeg (build_jpeg.sh).
 * Without -DQRX_OS4_JPEG there is no JPEG support and the decoder returns NULL.
 */
#include "qrx_os4.h"

#include <stdlib.h>
#include <string.h>

#ifdef QRX_OS4_JPEG
#include <setjmp.h>
#include <stdio.h>
#include <jpeglib.h>

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf jb;
} jerr_t;

static void on_error(j_common_ptr c)
{
    longjmp(((jerr_t *)c->err)->jb, 1);
}

static void no_message(j_common_ptr c)
{
    (void)c;
}

/* ARGB (A,R,G,B bytes) of a JPEG file, or NULL. */
uint8_t *qrx_os4_jpeg_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    struct jpeg_decompress_struct ci;
    jerr_t je;
    uint8_t *volatile out = NULL, *volatile row = NULL;
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8)
        return NULL;
    ci.err = jpeg_std_error(&je.pub);
    je.pub.error_exit = on_error;
    je.pub.output_message = no_message;
    if (setjmp(je.jb)) {
        jpeg_destroy_decompress(&ci);
        free(out);
        free(row);
        return NULL;
    }
    jpeg_create_decompress(&ci);
    jpeg_mem_src(&ci, (unsigned char *)d, (unsigned long)n);
    jpeg_read_header(&ci, TRUE);
    ci.out_color_space = JCS_RGB;
    jpeg_start_decompress(&ci);
    if (ci.output_width > 16384 || ci.output_height > 16384 || ci.output_components != 3)
        longjmp(je.jb, 1);
    out = (uint8_t *)malloc((size_t)ci.output_width * ci.output_height * 4u);
    row = (uint8_t *)malloc((size_t)ci.output_width * 3u);
    if (!out || !row)
        longjmp(je.jb, 1);
    while (ci.output_scanline < ci.output_height) {
        JSAMPROW rp = row;
        uint32_t y = ci.output_scanline, x;
        uint8_t *o;
        jpeg_read_scanlines(&ci, &rp, 1);
        o = out + (size_t)y * ci.output_width * 4u;
        for (x = 0; x < ci.output_width; x++) {
            o[4 * x] = 255;
            o[4 * x + 1] = row[3 * x];
            o[4 * x + 2] = row[3 * x + 1];
            o[4 * x + 3] = row[3 * x + 2];
        }
    }
    *w = ci.output_width;
    *h = ci.output_height;
    jpeg_finish_decompress(&ci);
    jpeg_destroy_decompress(&ci);
    free(row);
    return out;
}
#else
uint8_t *qrx_os4_jpeg_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    (void)d; (void)n; (void)w; (void)h;
    return NULL;
}
#endif
