/* Display gamma for the host GPU's finished frames, like a monitor's brightness control:
 * QRX_GAMMA (e.g. 1.6 brightens the dark parts; 1.0 or unset leaves the frame alone). Read
 * at every frame, so qrx-win32 can set it for programs that were made for brighter CRTs
 * (Tomb Raider II). Only the picture changes, never what the program sees. */
#ifndef QRX_HG_GAMMA_H
#define QRX_HG_GAMMA_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stddef.h>
static inline const uint8_t *qrx_hg_gamma_lut(void)
{
    static uint8_t lut[256];
    static float have = -1.f;
    const char *e = getenv("QRX_GAMMA");
    float g = e ? (float)atof(e) : 1.f;
    if (!(g > 0.2f && g < 5.f)) g = 1.f;
    if (g != have) {
        have = g;
        for (int i = 0; i < 256; i++) lut[i] = (uint8_t)(255.f * powf((float)i / 255.f, 1.f / g) + 0.5f);
    }
    return g == 1.f ? NULL : lut;
}
/* RGBA bytes, n pixels */
static inline void qrx_hg_gamma_apply(uint8_t *px, size_t n)
{
    const uint8_t *l = qrx_hg_gamma_lut();
    if (!l) return;
    for (size_t i = 0; i < n; i++, px += 4) { px[0] = l[px[0]]; px[1] = l[px[1]]; px[2] = l[px[2]]; }
}
#endif
