/*
 * The ARMithlon host APIs (Direct3D 2-9, OpenGL, Glide) inside qrx-win32 itself, for host
 * builds that have no ARMithlon board and so no door: tests on Linux or macOS, and the 64-bit
 * reference build. Compiled only with -DQRX_INPROC_HOSTAPI and the engine's full68k/qrx_hostapi*.c
 * plus a qrx_hostgpu implementation (tools/qrx86/retrobench/qrx_hostgpu_soft.c draws in software).
 *
 * It does what full68k/qrx86_door.c does for these functions: a thunk the host knows is bound
 * on its first call and from then on runs here; host COM methods (qrx_d3d_thunks) are known by
 * their thunk number; a function that needs x86 memory asks for it, gets it from qw_alloc and is
 * called again with the same arguments.
 */
#ifdef QRX_INPROC_HOSTAPI
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "qrxwin.h"
#include "qrx_hostapi.h"

#define INPROC_THUNKS 4096u
static const QRXHostApi *g_bound[INPROC_THUNKS];
static uint32_t g_scratch;

/* Vulkan needs its headers and a loader: not part of this build. */
const QRXHostApi qrx_api_vk[] = { { NULL, 0, NULL } };
const QRXHostApi qrx_api_vk_procs[] = { { NULL, 0, NULL } };

/* For Direct3D: a window's client size, height << 16 | width (0 if it is no window) */
static qwin *g_inproc_w;
static uint32_t inproc_client_size(uint32_t hwnd)
{
    qwnd *x = g_inproc_w ? W(g_inproc_w, hwnd) : NULL;
    if (!x || x->cw <= 0 || x->ch <= 0) return 0;
    return (uint32_t)(x->ch & 0xFFFF) << 16 | (uint32_t)(x->cw & 0xFFFF);
}

int qw_inproc_api(qwin *w, uint32_t op, uint32_t idx, const char *name)
{
    const QRXHostApi *f = qrx_hostapi_find(name);
    {   extern uint32_t (*qrx_d3d_client_size)(uint32_t hwnd); g_inproc_w = w; qrx_d3d_client_size = inproc_client_size; }
    extern uint64_t qrx_hg_pixels(void);
    qw_gpu_pixels = qrx_hg_pixels;         /* the headless clock charges the GPU's work */
    {   extern uint64_t qrx_hg_frames(void); qw_gpu_frames = qrx_hg_frames; }
    if (!g_scratch) g_scratch = qw_alloc(w, 4096);
    qrx_hostapi_context(NULL, &w->cpu, g_scratch);
    if (f && op == 1 && idx < INPROC_THUNKS) {
        g_bound[idx] = f;
        if (w->verbose) qw_log(w, "host API %s runs in-process", name);
    }
    return f != NULL;
}

/* Called before each in-process host call with its name (DirectDraw puts back its pending copies
   onto the Direct3D frame before the next Direct3D call) */
extern void (*qw_inproc_pre)(qwin *w, const char *name);    /* dx.c */
int qw_inproc_call(qwin *w, x86cpu *c, uint32_t idx)
{
    static int log_on = -1;
    const QRXHostApi *f;
    uint32_t sp, ret, a[16], r = 0;
    int i, tries;
    if (idx >= INPROC_THUNKS) return 0;
    f = g_bound[idx] ? g_bound[idx] : qrx_d3d_thunks[idx];
    if (!f) return 0;
    sp = c->r[X86_ESP];
    ret = x86_rd32(c, sp);
    for (i = 0; i < 16; i++) a[i] = x86_rd32(c, sp + 4u + (uint32_t)i * 4u);
    if (qw_inproc_pre && f->name) qw_inproc_pre(w, f->name);
    for (tries = 0; tries < 16; tries++) {
        uint32_t size;
        r = qrx_hostapi_call(f, c, a);
        if (!qrx_hostapi_alloc_request) break;
        size = qrx_hostapi_alloc_request;
        qrx_hostapi_alloc_request = 0;
        qrx_hostapi_alloc_result(qw_alloc_video(w, size), size);   /* textures and buffers: video memory, outside the 512 MB heap */
    }
    if (log_on < 0) log_on = getenv("QRX_D3D_LOG") != NULL;
    if (log_on) {
        extern uint32_t qrx_d3d_unimpl(x86cpu *, const uint32_t *);
        if (f->fn == qrx_d3d_unimpl) qw_log(w, "[D3D] %s is not implemented", f->name ? f->name : "?");
        else if ((r >> 28) == 8u) qw_log(w, "[D3D] %s failed: %08x", f->name ? f->name : "?", r);
    }
    {   /* QRX_API_TRACE=prefix: the host API calls whose names start with it (e.g. "gr") */
        static const char *pre = (const char *)1;
        if (pre == (const char *)1) pre = getenv("QRX_API_TRACE");
        if (pre && f->name && !strncmp(f->name, pre, strlen(pre)))
            qw_log(w, "host %s(%08x, %08x, %08x, %08x, %08x, %08x) = %08x ret=%08x", f->name, a[0], a[1], a[2], a[3], a[4], a[5], r, ret);
    }
    {   /* the Direct3D calls of the frames QRX_D3D8_TRACE names */
        extern int qrx_d3d8_tracing(void);
        if (qrx_d3d8_tracing()) fprintf(stderr, "[D3DC] %s(%08x, %08x, %08x, %08x, %08x) = %08x\n", f->name ? f->name : "?", a[0], a[1], a[2], a[3], a[4], r);
    }
    if (w->trace && !getenv("QRX_TRACE_NOHOST")) qw_log(w, "host %s(%08x, %08x, %08x, %08x) = %08x", f->name ? f->name : "?", a[0], a[1], a[2], a[3], r);
    if (c->fault) return 1;
    c->r[X86_EAX] = r;
    c->r[X86_ESP] = sp + 4u + (f->nargs > 0 ? (uint32_t)f->nargs * 4u : 0u);
    c->eip = ret;
    return 1;
}
#endif
