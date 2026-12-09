/* qrx_ttf: a small TrueType reader and anti-aliased rasterizer (glyf outlines, cmap 4/12,
 * hmtx, kern format 0), for QRXMorphOS' ttengine.library. No hinting. */
#ifndef QRX_TTF_H
#define QRX_TTF_H

#include <stdint.h>

typedef struct qrx_ttf qrx_ttf_t;

/* a font from a file's bytes (copied); NULL if it is not a TrueType font with glyf outlines */
qrx_ttf_t *qrx_ttf_open(const uint8_t *data, uint32_t size);
qrx_ttf_t *qrx_ttf_open_file(const char *path);
void qrx_ttf_close(qrx_ttf_t *f);

/* font units per em, and the font's ascender/descender/line gap in font units (hhea, or OS/2's
 * Windows metrics where hhea has none); descender is negative */
int qrx_ttf_units(const qrx_ttf_t *f);
void qrx_ttf_vmetrics(const qrx_ttf_t *f, int *ascender, int *descender, int *linegap);

int qrx_ttf_glyph(const qrx_ttf_t *f, uint32_t codepoint);       /* 0: .notdef */
int qrx_ttf_advance(const qrx_ttf_t *f, int glyph);              /* font units */
int qrx_ttf_kern(const qrx_ttf_t *f, int left, int right);       /* font units */

/* the glyph as 8-bit coverage, scaled by `scale` (pixels per font unit), with an extra
 * horizontal shear (italic: x += shear * y above the baseline) and emboldening (pixels).
 * x0 and y0 are the bitmap's top left relative to the pen on the baseline (y down).
 * Returns a malloc'd w*h buffer, or NULL for an empty glyph (space). */
uint8_t *qrx_ttf_render(const qrx_ttf_t *f, int glyph, float scale, float shear, float bold,
                        int *w, int *h, int *x0, int *y0);

#endif
