/* QRX OS One - qrx-win64: dwmapi for 64-bit programs, included by qrx_win64.c.
 *
 * There is no Desktop Window Manager: the HLE's windows are drawn straight. What programs ask it
 * must still come back with defined answers, not with S_OK and an out parameter nobody wrote:
 * Chromium's window occlusion tracker reads DWMWA_CLOAKED from DwmGetWindowAttribute and takes
 * whatever it finds there as "cloaked" (a hidden window draws nothing), and its vsync provider
 * reads the refresh period from DwmGetCompositionTimingInfo. */
static uint64_t dwm_GetWindowAttribute(qwin *w, x64cpu *c, uint64_t *a)   /* (hwnd, attribute, out, size) */
{
    uint32_t attr = (uint32_t)A(1), size = (uint32_t)A(3);
    if (!A(2)) return 0x80070057ull;                         /* E_INVALIDARG */
    if (attr == 14 || attr == 2 || attr == 5) {              /* DWMWA_CLOAKED, NCRENDERING_ENABLED (no), TRANSITIONS_FORCEDISABLED */
        if (size < 4) return 0x80070057ull;
        wr32(A(2), 0);
        return 0;
    }
    return 0x80070057ull;                                   /* the others (frame bounds, ...): the program asks GetWindowRect */
}
static uint64_t dwm_GetCompositionTimingInfo(qwin *w, x64cpu *c, uint64_t *a) { return 0x80263001ull; }   /* DWM_E_COMPOSITIONDISABLED: callers use 60 Hz */
static uint64_t dwm_IsCompositionEnabled(qwin *w, x64cpu *c, uint64_t *a) { if (A(0)) wr32(A(0), 0); return 0; }
static uint64_t dwm_ok(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t dwm_notimpl(qwin *w, x64cpu *c, uint64_t *a) { return 0x80004001ull; }
