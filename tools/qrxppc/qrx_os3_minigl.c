/* QRXOS3: minigl.library 29.1 for AmigaOS 3 programs, on the GL door of the 68100EC64 board.
 *
 * RadeonGL's minigl.library (Aminet driver/video/RadeonGL) draws with an ATI Radeon R200, which
 * QRX OS One has not; its clients (GLQuake RadeonGL edition, Quake 2, Heretic II, ioq3) open it
 * by name. Here the library is QRXOS3's own: its one public vector, LVO -30, returns a struct
 * MGLDispatchTable (dispatch ABI 5) whose function pointers are this library's further vectors
 * (gen_os3_minigl.py makes the slot table from the SDK's libraries/minigl_dispatch.h). The GL
 * calls go to the GL door of tools/qrxgl68k, which draws with the host's OpenGL; a frame comes
 * back as ARGB pixels at mglSwitchDisplay and goes into the context's window with
 * WritePixelArray, as QRXOS4's mesa.library does.
 *
 * Arguments: gcc's 68k stack (the return address at A7, then the arguments; a float is a long, a
 * double two). Pointers are guest addresses, host memory at m->mem + address in the same byte
 * order, which the door reads as they are.
 *
 * MiniGL's own tokens (0x70xx) are taken here: MGL_UBYTE_ARGB colour arrays are reordered at
 * draw time, the MGL_UNSIGNED_SHORT_* texture formats become GL's packed formats, MGL_Z_OFFSET is
 * a polygon offset, the hints and capabilities of its rasteriser are kept as state.
 * QRX_OS3_NOMINIGL=1 leaves minigl.library to the disk (a 68k one, such as Wazp3D's). */
#include "qrx_mos.h"

#if defined(__AROS__)
#include "../qrxgl68k/guest/qgl.h"
#include "../qrxgl68k/guest/qgl_api.h"
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/cybergraphics.h>
#include <cybergraphx/cybergraphics.h>
#include <intuition/intuition.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void gluPerspective(double fovy, double aspect, double zNear, double zFar);
void gluLookAt(double ex, double ey, double ez, double cx, double cy, double cz, double ux, double uy, double uz);
extern void *qrx_mos_gui_host_window(qrx_mos_t *m, uint32_t gw);
extern uint32_t qrx_mos_gui_open_window(qrx_mos_t *m, uint32_t tags);
extern void qrx_mos_gui_close_window(qrx_mos_t *m, uint32_t gw);
extern struct Library *CyberGfxBase;

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))

static float rdf(qrx_mos_t *m, uint32_t a)
{
    uint32_t u = RD32(a);
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static double rdd(qrx_mos_t *m, uint32_t a)
{
    uint64_t u = ((uint64_t)RD32(a) << 32) | RD32(a + 4u);
    double d;
    memcpy(&d, &u, 8);
    return d;
}
static void *gp(qrx_mos_t *m, uint32_t g)
{
    return g ? (void *)(m->mem + g) : NULL;
}
#define AI(o) RD32(sp + (o))
#define AF(o) rdf(m, sp + (o))
#define AD(o) rdd(m, sp + (o))
#define AP(o) gp(m, RD32(sp + (o)))

static uint32_t mg_slot(qrx_mos_t *m, unsigned slot);
static uint32_t mg_getdispatch(qrx_mos_t *m);
#include "qrx_os3_minigl_gen.h"     /* the door's prototypes, the slots, mg_call and mg_funcs */

/* GL's and MiniGL's tokens this file needs (MiniGL's: mgl/gl.h of the SDK) */
#define GL_TEXTURE_2D 0x0DE1
#define GL_FRONT 0x0404
#define GL_BACK 0x0405
#define GL_COLOR_ARRAY 0x8076
#define GL_UNSIGNED_BYTE 0x1401
#define GL_UNSIGNED_SHORT 0x1403
#define GL_UNSIGNED_INT 0x1405
#define GL_RGB 0x1907
#define GL_RGBA 0x1908
#define GL_RGB5 0x8050
#define GL_RGBA4 0x8056
#define GL_UNSIGNED_SHORT_4_4_4_4 0x8033
#define GL_UNSIGNED_SHORT_5_6_5 0x8363
#define GL_GENERATE_MIPMAP 0x8191
#define GL_POLYGON_OFFSET_FILL 0x8037
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_EXTENSIONS 0x1F03
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_DEPTH_BUFFER_BIT 0x0100
#define MGL_Z_OFFSET 0x7017
#define MGL_UBYTE_BGRA 0x7018
#define MGL_UBYTE_ARGB 0x7019
#define MGL_UNSIGNED_SHORT_5_6_5 0x701A
#define MGL_UNSIGNED_SHORT_4_4_4_4 0x701B
#define IS_MGL(t) ((t) >= 0x7000u && (t) < 0x7100u)

static struct {
    uint32_t table, ctxvar;        /* the guest dispatch table and its currentContext long */
    uint32_t ctx;                  /* the guest's GLcontext (a block of ours), 0 for none */
    unsigned host;                 /* the door's context */
    uint32_t gwin;                 /* the context's window */
    int own_window;
    int w, h;
    uint8_t *frame;
    size_t frame_size;
    int window_mode;
    float zoffset;
    uint8_t mgl_on[256];           /* MiniGL's capabilities, by token - 0x7000 */
    /* a colour array in MGL_UBYTE_ARGB/BGRA: reordered into argb_buf at each draw */
    uint32_t col_type, col_stride, col_ptr, col_size;
    int col_on;
    uint8_t *argb_buf;
    uint32_t argb_n;
    uint32_t s_vendor, s_renderer, s_version, s_ext, s_empty;
    unsigned long frames;
    uint32_t idle_fn, key_fn;      /* MGLMainLoop's callbacks (68k C functions) */
    int exit_loop;
} G;

static int debug(void)
{
    static int d = -1;
    if (d < 0)
        d = qrx_mos_env_on("QRX_OS3_MINIGLDEBUG");
    return d;
}

/* ------------------------------------------------------------ colours in MiniGL's byte orders */

static void argb_prepare(qrx_mos_t *m, uint32_t lo, uint32_t hi)
{
    uint32_t i, stride;
    if (!G.col_on || (G.col_type != MGL_UBYTE_ARGB && G.col_type != MGL_UBYTE_BGRA) || !G.col_ptr)
        return;
    if (hi > G.argb_n) {
        uint32_t n = hi + 1024u;
        uint8_t *b = (uint8_t *)realloc(G.argb_buf, (size_t)n * 4u);
        if (!b)
            return;
        G.argb_buf = b;
        G.argb_n = n;
    }
    stride = G.col_stride ? G.col_stride : 4u;
    for (i = lo; i < hi; i++) {
        uint32_t a = G.col_ptr + i * stride;
        uint8_t *d = G.argb_buf + 4u * i;
        if (!qrx_mos_valid(m, a, 4))
            break;
        if (G.col_type == MGL_UBYTE_ARGB) {
            d[0] = m->mem[a + 1]; d[1] = m->mem[a + 2]; d[2] = m->mem[a + 3]; d[3] = m->mem[a];
        } else {
            d[0] = m->mem[a + 2]; d[1] = m->mem[a + 1]; d[2] = m->mem[a]; d[3] = m->mem[a + 3];
        }
    }
    qgl_glColorPointer(4, GL_UNSIGNED_BYTE, 0, G.argb_buf);
}

static uint32_t H_GLColorPointer(qrx_mos_t *m, uint32_t sp)
{
    uint32_t size = AI(8), type = AI(12), stride = AI(16), ptr = AI(20);
    G.col_type = type;
    G.col_size = size;
    G.col_stride = stride;
    G.col_ptr = ptr;
    if (type != MGL_UBYTE_ARGB && type != MGL_UBYTE_BGRA)
        qgl_glColorPointer((int)size, type, (int)stride, gp(m, ptr));
    return 0;
}

static uint32_t H_GLEnableClientState(qrx_mos_t *m, uint32_t sp)
{
    if (AI(8) == GL_COLOR_ARRAY)
        G.col_on = 1;
    qgl_glEnableClientState(AI(8));
    return 0;
}

static uint32_t H_GLDisableClientState(qrx_mos_t *m, uint32_t sp)
{
    if (AI(8) == GL_COLOR_ARRAY)
        G.col_on = 0;
    qgl_glDisableClientState(AI(8));
    return 0;
}

static uint32_t H_GLDrawArrays(qrx_mos_t *m, uint32_t sp)
{
    uint32_t first = AI(12), count = AI(16);
    argb_prepare(m, first, first + count);
    qgl_glDrawArrays(AI(8), (int)first, (int)count);
    return 0;
}

static uint32_t H_GLDrawElements(qrx_mos_t *m, uint32_t sp)
{
    uint32_t mode = AI(8), count = AI(12), type = AI(16), idx = AI(20), i, hi = 0;
    if (G.col_on && (G.col_type == MGL_UBYTE_ARGB || G.col_type == MGL_UBYTE_BGRA) && idx) {
        unsigned sz = type == GL_UNSIGNED_BYTE ? 1u : type == GL_UNSIGNED_SHORT ? 2u : 4u;
        for (i = 0; i < count && qrx_mos_valid(m, idx + i * sz, sz); i++) {
            uint32_t v = sz == 1 ? m->mem[idx + i] : sz == 2 ? qrx_mos_rd16(m, idx + 2u * i) : RD32(idx + 4u * i);
            if (v + 1u > hi)
                hi = v + 1u;
        }
        argb_prepare(m, 0, hi);
    }
    qgl_glDrawElements(mode, (int)count, type, gp(m, idx));
    return 0;
}

static uint32_t H_GLArrayElement(qrx_mos_t *m, uint32_t sp)
{
    uint32_t i = AI(8);
    argb_prepare(m, i, i + 1u);
    qgl_glArrayElement((int)i);
    return 0;
}

static uint32_t H_GLLockArrays(qrx_mos_t *m, uint32_t sp)
{
    argb_prepare(m, AI(8), AI(8) + AI(12));
    qgl_glLockArraysEXT(AI(8), (int)AI(12));
    return 0;
}

static uint32_t H_GLUnlockArrays(qrx_mos_t *m, uint32_t sp)
{
    (void)m; (void)sp;
    qgl_glUnlockArraysEXT();
    return 0;
}

/* ------------------------------------------------------------ textures */

static void tex_formats(uint32_t *ifmt, uint32_t *fmt, uint32_t *type)
{
    if (*ifmt == MGL_UNSIGNED_SHORT_4_4_4_4) *ifmt = GL_RGBA4;
    else if (*ifmt == MGL_UNSIGNED_SHORT_5_6_5) *ifmt = GL_RGB5;
    if (fmt && *fmt == MGL_UNSIGNED_SHORT_4_4_4_4) {
        *fmt = GL_RGBA;
        *type = GL_UNSIGNED_SHORT_4_4_4_4;
    } else if (fmt && *fmt == MGL_UNSIGNED_SHORT_5_6_5) {
        *fmt = GL_RGB;
        *type = GL_UNSIGNED_SHORT_5_6_5;
    }
}

static uint32_t H_GLTexImage2D(qrx_mos_t *m, uint32_t sp)
{
    uint32_t ifmt = AI(16), fmt = AI(32), type = AI(36);
    tex_formats(&ifmt, &fmt, &type);
    qgl_glTexImage2D(AI(8), (int)AI(12), (int)ifmt, (int)AI(20), (int)AI(24), (int)AI(28), fmt, type, AP(40));
    return 0;
}

static uint32_t H_GLTexSubImage2D(qrx_mos_t *m, uint32_t sp)
{
    uint32_t ifmt = 0, fmt = AI(32), type = AI(36);
    tex_formats(&ifmt, &fmt, &type);
    qgl_glTexSubImage2D(AI(8), (int)AI(12), (int)AI(16), (int)AI(20), (int)AI(24), (int)AI(28), fmt, type, AP(40));
    return 0;
}

/* gluBuild2DMipmaps(ctx, target, internalFormat, width, height, format, type, data): GL makes them */
static uint32_t H_GLUBuild2DMipmaps(qrx_mos_t *m, uint32_t sp)
{
    uint32_t ifmt = AI(12), fmt = AI(24), type = AI(28);
    tex_formats(&ifmt, &fmt, &type);
    qgl_glTexParameteri(AI(8), GL_GENERATE_MIPMAP, 1);
    qgl_glTexImage2D(AI(8), 0, (int)ifmt, (int)AI(16), (int)AI(20), 0, fmt, type, AP(32));
    return 0;
}

static uint32_t H_GLColorTable(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; return 0; }

static uint32_t H_GLTexEnvi(qrx_mos_t *m, uint32_t sp)
{
    if (!IS_MGL(AI(16)))
        qgl_glTexEnvi(AI(8), AI(12), (int)AI(16));
    return 0;
}

/* ------------------------------------------------------------ state */

static uint32_t H_MGLSetState(qrx_mos_t *m, uint32_t sp)
{
    uint32_t cap = AI(8), on = AI(12) & 0xFFu;
    if (IS_MGL(cap)) {
        G.mgl_on[cap - 0x7000u] = (uint8_t)on;
        if (cap == MGL_Z_OFFSET) {
            if (on) {
                qgl_glPolygonOffset(-1.0f, -1.0f);
                qgl_glEnable(GL_POLYGON_OFFSET_FILL);
            } else
                qgl_glDisable(GL_POLYGON_OFFSET_FILL);
        }
        return 0;
    }
    if (on)
        qgl_glEnable(cap);
    else
        qgl_glDisable(cap);
    return 0;
}

static uint32_t H_GLIsEnabled(qrx_mos_t *m, uint32_t sp)
{
    uint32_t cap = AI(8);
    if (IS_MGL(cap))
        return G.mgl_on[cap - 0x7000u];
    return qgl_glIsEnabled(cap);
}

static uint32_t H_GLHint(qrx_mos_t *m, uint32_t sp)
{
    if (!IS_MGL(AI(8)))
        qgl_glHint(AI(8), AI(12));
    return 0;
}

static uint32_t H_GLGetError(qrx_mos_t *m, uint32_t sp)
{
    (void)m; (void)sp;
    /* the MiniGL tokens the door's GL does not know leave errors that are not the program's */
    return 0;
}

static uint32_t H_GLGetIntegerv(qrx_mos_t *m, uint32_t sp)
{
    if (IS_MGL(AI(8))) {
        if (AI(12))
            WR32(AI(12), 0);
        return 0;
    }
    qgl_glGetIntegerv(AI(8), (int *)AP(12));
    return 0;
}

static uint32_t H_GLGetFloatv(qrx_mos_t *m, uint32_t sp)
{
    if (IS_MGL(AI(8))) {
        if (AI(12))
            WR32(AI(12), 0);
        return 0;
    }
    qgl_glGetFloatv(AI(8), (float *)AP(12));
    return 0;
}

static uint32_t H_GLGetBooleanv(qrx_mos_t *m, uint32_t sp)
{
    if (IS_MGL(AI(8))) {
        if (AI(12))
            qrx_mos_wr8(m, AI(12), 0);
        return 0;
    }
    qgl_glGetBooleanv(AI(8), (unsigned char *)AP(12));
    return 0;
}

/* the door draws into its own framebuffer: front and back are the same one */
static uint32_t H_GLDrawBuffer(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; return 0; }
static uint32_t H_GLReadBuffer(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; return 0; }

static uint32_t H_GLGetString(qrx_mos_t *m, uint32_t sp)
{
    if (!G.s_vendor) {
        const unsigned char *r = qgl_glGetString(GL_RENDERER);
        char buf[200];
        G.s_vendor = qrx_mos_perm_str(m, "QRX OS One");
        snprintf(buf, sizeof(buf), "QRXOS3 minigl.library on the GL door (%s)", r ? (const char *)r : "host GL");
        G.s_renderer = qrx_mos_perm_str(m, buf);
        G.s_version = qrx_mos_perm_str(m, "1.3 MiniGL 29.1 (QRXOS3)");
        /* (not GL_MGL_ARB_multitexture: GLQuake then takes its single-pass fake multitexture, which
         * is plain GL) */
        G.s_ext = qrx_mos_perm_str(m, "GL_ARB_multitexture GL_EXT_texture_env_add GL_EXT_compiled_vertex_array ");
        G.s_empty = qrx_mos_perm_str(m, "");
    }
    switch (AI(8)) {
    case GL_VENDOR: return G.s_vendor;
    case GL_RENDERER: return G.s_renderer;
    case GL_VERSION: return G.s_version;
    case GL_EXTENSIONS: return G.s_ext;
    }
    return G.s_empty;
}

static uint32_t H_GLUErrorString(qrx_mos_t *m, uint32_t sp)
{
    (void)sp;
    if (!G.s_empty)
        G.s_empty = qrx_mos_perm_str(m, "");
    return G.s_empty;
}

static uint32_t H_GLRotatefEXT(qrx_mos_t *m, uint32_t sp)
{
    uint32_t xyz = AI(12);
    qgl_glRotatef(AF(8), (xyz & 0x2000u) ? 1.0f : 0.0f, (xyz & 0x1000u) ? 1.0f : 0.0f, (xyz & 0x0800u) ? 1.0f : 0.0f);
    return 0;
}

static uint32_t H_GLRotatefEXTs(qrx_mos_t *m, uint32_t sp)
{
    uint32_t xyz = AI(16);
    float deg = (float)(atan2(AF(8), AF(12)) * 180.0 / 3.14159265358979323846);
    qgl_glRotatef(deg, (xyz & 0x2000u) ? 1.0f : 0.0f, (xyz & 0x1000u) ? 1.0f : 0.0f, (xyz & 0x0800u) ? 1.0f : 0.0f);
    return 0;
}

/* gluLookAt and gluPerspective of MiniGL take floats, no context */
static uint32_t H_GLULookAt(qrx_mos_t *m, uint32_t sp)
{
    gluLookAt(AF(4), AF(8), AF(12), AF(16), AF(20), AF(24), AF(28), AF(32), AF(36));
    return 0;
}

static uint32_t H_GLUPerspective(qrx_mos_t *m, uint32_t sp)
{
    gluPerspective(AF(4), AF(8), AF(12), AF(16));
    return 0;
}

/* ------------------------------------------------------------ contexts, the window, frames */

static void inner_size(qrx_mos_t *m, int *w, int *h)
{
    struct Window *win = (struct Window *)qrx_mos_gui_host_window(m, G.gwin);
    if (!win)
        return;
    *w = win->Width - win->BorderLeft - win->BorderRight;
    *h = win->Height - win->BorderTop - win->BorderBottom;
    if (*w < 1) *w = 1;
    if (*h < 1) *h = 1;
}

static uint32_t make_context(qrx_mos_t *m, uint32_t gwin, int w, int h)
{
    if (G.ctx) {
        qrx_mos_log(m, "minigl: a second context (one at a time here)");
        return 0;
    }
    if (!gwin) {
        uint32_t tags = qrx_mos_alloc(m, 8u * 16u, 1u << 16), t = tags;
        if (!tags)
            return 0;
#define TAG(k, v) do { WR32(t, (k)); WR32(t + 4u, (v)); t += 8u; } while (0)
        TAG(WA_InnerWidth, (uint32_t)w);
        TAG(WA_InnerHeight, (uint32_t)h);
        TAG(WA_Title, qrx_mos_perm_str(m, "MiniGL"));
        TAG(WA_DragBar, 1);
        TAG(WA_DepthGadget, 1);
        TAG(WA_Activate, 1);
        TAG(WA_RMBTrap, 1);
        TAG(WA_ReportMouse, 1);
        TAG(WA_GimmeZeroZero, 0);
        TAG(0, 0);
#undef TAG
        gwin = qrx_mos_gui_open_window(m, tags);
        qrx_mos_dealloc(m, tags);
        if (!gwin) {
            qrx_mos_log(m, "minigl: no window of %dx%d", w, h);
            return 0;
        }
        G.own_window = 1;
    } else
        G.own_window = 0;
    G.gwin = gwin;
    G.w = w;
    G.h = h;
    inner_size(m, &G.w, &G.h);
    if (debug()) {
        struct Window *hw = (struct Window *)qrx_mos_gui_host_window(m, gwin);
        if (hw)
            qrx_mos_log(m, "minigl: window %dx%d, borders %d/%d/%d/%d", hw->Width, hw->Height, hw->BorderLeft,
                        hw->BorderRight, hw->BorderTop, hw->BorderBottom);
    }
    G.host = qgl_create_context(0);
    if (!G.host || !qgl_make_current(G.host, G.w, G.h)) {
        qrx_mos_log(m, "minigl: the GL door gave no context");
        if (G.own_window)
            qrx_mos_gui_close_window(m, G.gwin);
        G.gwin = 0;
        return 0;
    }
    qgl_glViewport(0, 0, G.w, G.h);
    G.ctx = qrx_mos_alloc(m, 1024, 1u << 16);
    WR32(G.ctxvar, G.ctx);
    if (debug() || m->trace)
        qrx_mos_log(m, "minigl: context %08x, window %08x, %dx%d (door context %u)", G.ctx, G.gwin, G.w, G.h, G.host);
    return G.ctx;
}

/* MGLCreateContext(offx, offy, w, h) */
static uint32_t H_MGLCreateContext(qrx_mos_t *m, uint32_t sp)
{
    if (debug())
        qrx_mos_log(m, "minigl: MGLCreateContext(%d, %d, %d, %d)", (int)AI(4), (int)AI(8), (int)AI(12), (int)AI(16));
    return make_context(m, 0, (int)AI(12), (int)AI(16));
}

/* MGLCreateContextFromID(ID, *w, *h) */
static uint32_t H_MGLCreateContextFromID(qrx_mos_t *m, uint32_t sp)
{
    int w = AI(8) ? (int)RD32(AI(8)) : 640, h = AI(12) ? (int)RD32(AI(12)) : 480;
    if (w < 16 || w > 4096) w = 640;
    if (h < 16 || h > 4096) h = 480;
    return make_context(m, 0, w, h);
}

static uint32_t H_MGLCreateContextFromWindow(qrx_mos_t *m, uint32_t sp)
{
    return make_context(m, AI(4), 640, 480);
}

static uint32_t H_MGLCreateContextFromBitMap(qrx_mos_t *m, uint32_t sp)
{
    (void)sp;
    qrx_mos_log(m, "minigl: MGLCreateContextFromBitMap is not supported");
    return 0;
}

static uint32_t H_MGLDeleteContext(qrx_mos_t *m, uint32_t sp)
{
    (void)sp;
    if (!G.ctx)
        return 0;
    qgl_make_current(0, 0, 0);
    qgl_destroy_context(G.host);
    if (G.own_window && G.gwin)
        qrx_mos_gui_close_window(m, G.gwin);
    qrx_mos_dealloc(m, G.ctx);
    G.ctx = 0;
    G.host = 0;
    G.gwin = 0;
    WR32(G.ctxvar, 0);
    return 0;
}

static uint32_t H_MGLSwitchDisplay(qrx_mos_t *m, uint32_t sp)
{
    struct Window *win;
    size_t need;
    (void)sp;
    if (!G.ctx || !(win = (struct Window *)qrx_mos_gui_host_window(m, G.gwin)))
        return 0;
    need = (size_t)G.w * (size_t)G.h * 4u;
    if (G.frame_size < need) {
        free(G.frame);
        G.frame = (uint8_t *)malloc(need);
        G.frame_size = G.frame ? need : 0;
    }
    if (!G.frame)
        return 0;
    qgl_read_frame(G.frame, G.w * 4, G.w, G.h);
    if (!CyberGfxBase)
        CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 0);
    if (CyberGfxBase)
        WritePixelArray(G.frame, 0, 0, G.w * 4, win->RPort, win->BorderLeft, win->BorderTop, G.w, G.h, RECTFMT_ARGB);
    G.frames++;
    if (debug() && (G.frames < 4 || G.frames % 100 == 0))
        qrx_mos_log(m, "minigl: frame %lu", G.frames);
    return 0;
}

/* MGLResizeContext(ctx, w, h): the window takes the new inner size */
static uint32_t H_MGLResizeContext(qrx_mos_t *m, uint32_t sp)
{
    struct Window *win = (struct Window *)qrx_mos_gui_host_window(m, G.gwin);
    int w = (int)AI(8), h = (int)AI(12);
    if (!G.ctx || !win || w < 16 || h < 16 || w > 4096 || h > 4096)
        return 0;
    ChangeWindowBox(win, win->LeftEdge, win->TopEdge, w + win->BorderLeft + win->BorderRight,
                    h + win->BorderTop + win->BorderBottom);
    G.w = w;
    G.h = h;
    qgl_make_current(G.host, w, h);
    qgl_glViewport(0, 0, w, h);
    return 1;
}

static uint32_t H_MGLGetWindowHandle(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; return G.gwin; }
static uint32_t H_MGLGetInputWindowHandle(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; return G.gwin; }
static uint32_t H_MGLLockDisplay(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; return 1; }
static uint32_t H_MGLUnlockDisplay(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; return 0; }
static uint32_t H_MGLLockBack(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; return 0; }
static uint32_t H_MGLSetZOffset(qrx_mos_t *m, uint32_t sp) { G.zoffset = AF(8); return 0; }
static uint32_t H_mglChooseWindowMode(qrx_mos_t *m, uint32_t sp) { G.window_mode = AI(4) & 0xFF; return 0; }

static uint32_t H_MGLTexMemStat(qrx_mos_t *m, uint32_t sp)
{
    if (AI(8)) WR32(AI(8), 0);
    if (AI(12)) WR32(AI(12), 0);
    return 0;
}

/* a 68k C function of the program with one stack argument (gcc's ABI): call_m68 puts its return
 * address at ((A7 - 64) & ~3) - 4, so the argument goes right above it */
static void call_c(qrx_mos_t *m, uint32_t fn, int nargs, uint32_t arg)
{
    uint32_t regs[15] = { 0 }, a7 = m->ppc.cpu.gpr[QRX_M68_A(7)];
    if (nargs)
        WR32((a7 - 64u) & ~3u, arg);
    regs[14] = m->sysbase;
    qrx_mos_call_68k(m, fn, regs);
}
static uint32_t libcall(qrx_mos_t *m, const char *lib, int32_t lvo, uint32_t a0, uint32_t a1, uint32_t d0)
{
    uint32_t i;
    for (i = 0; i < m->nlibs; i++)
        if (!strcmp(m->libs[i].def->name, lib)) {
            qrx_mos_setreg(m, QRX_MOS_EH_A(6), m->libs[i].base);
            qrx_mos_setreg(m, QRX_MOS_EH_A(0), a0);
            qrx_mos_setreg(m, QRX_MOS_EH_A(1), a1);
            qrx_mos_setreg(m, QRX_MOS_EH_D(0), d0);
            return qrx_mos_lib_call(m, i, lvo);
        }
    return 0;
}

/* MGLMainLoop(ctx): MiniGL's GLUT-like loop until MGLExit, the close gadget or Esc (with no key
 * function): the window's keys go to the key function, then the idle function draws a frame */
static uint32_t H_MGLMainLoop(qrx_mos_t *m, uint32_t sp)
{
    (void)sp;
    if (!G.ctx || !G.gwin)
        return 0;
    libcall(m, "intuition.library", -150, G.gwin, 0, 0x00000200u | 0x00200000u);   /* ModifyIDCMP */
    G.exit_loop = 0;
    while (!G.exit_loop && !m->exited) {
        uint32_t port = RD32(G.gwin + 86u), msg;
        qrx_mos_gui_pump(m);
        if (m->deadline_ms && qrx_mos_now_ms() >= m->deadline_ms) {
            qrx_mos_stop(m, "time limit (--seconds)");
            break;
        }
        while (port && (msg = libcall(m, "exec.library", -372, port, 0, 0))) {   /* GetMsg */
            uint32_t cls = RD32(msg + 20u), code = qrx_mos_rd16(m, msg + 24u);
            libcall(m, "exec.library", -378, 0, msg, 0);                        /* ReplyMsg */
            if (cls == 0x00000200u)
                G.exit_loop = 1;
            else if (cls == 0x00200000u) {
                if (G.key_fn)
                    call_c(m, G.key_fn, 1, code & 0xFFu);
                else if (code == 27)
                    G.exit_loop = 1;
            }
        }
        if (G.exit_loop || m->exited)
            break;
        if (G.idle_fn)
            call_c(m, G.idle_fn, 0, 0);
        else
            usleep(10000);
    }
    return 0;
}
static uint32_t H_MGLIdleFunc(qrx_mos_t *m, uint32_t sp) { G.idle_fn = AI(8); return 0; }
static uint32_t H_MGLKeyFunc(qrx_mos_t *m, uint32_t sp) { G.key_fn = AI(8); return 0; }
static uint32_t H_MGLExit(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; G.exit_loop = 1; return 0; }

#define NOP(name) static uint32_t H_##name(qrx_mos_t *m, uint32_t sp) { (void)m; (void)sp; return 0; }
NOP(MGLClearPointer) NOP(MGLDrawMultitexBuffer) NOP(MGLEnableSync)
NOP(MGLLockMode) NOP(MGLMinTriArea) NOP(MGLMouseFunc) NOP(MGLPrintMatrix)
NOP(MGLPrintMatrixStack) NOP(MGLSetPointer) NOP(MGLSpecialFunc) NOP(MGLWriteShotPPM)
NOP(mglChooseGuardBand) NOP(mglChooseMtexBufferSize) NOP(mglChooseNumberOfBuffers) NOP(mglChoosePixelDepth)
NOP(mglChooseTextureBufferSize) NOP(mglChooseVertexBufferSize) NOP(mglGetSupportedScreenModes)
NOP(mglProhibitAlphaFallback) NOP(mglProhibitMipMapping) NOP(mglProposeCloseDesktop) NOP(mglChooseZBufferDepth)
/* GLU's quadrics and GLUT: not here (no client of the list needs them) */
NOP(GLUNewQuadric) NOP(GLUDeleteQuadric) NOP(GLUQuadricNormals) NOP(GLUQuadricTexture) NOP(GLUQuadricDrawStyle)
NOP(GLUQuadricOrientation) NOP(GLUCylinder) NOP(GLUSphere) NOP(GLUDisk) NOP(GLUQuadricCallback)
NOP(GLUTInit) NOP(GLUTInitDisplayMode) NOP(GLUTInitWindowSize) NOP(GLUTInitWindowPosition) NOP(GLUTCreateWindow)
NOP(GLUTMainLoop) NOP(GLUTDisplayFunc) NOP(GLUTIdleFunc) NOP(GLUTKeyboardFunc) NOP(GLUTReshapeFunc)
NOP(GLUTSwapBuffers) NOP(GLUTPostRedisplay) NOP(GLUTGet) NOP(GLUTGameModeString) NOP(GLUTEnterGameMode)
NOP(GLUTLeaveGameMode) NOP(GLUTGameModeGet) NOP(GLUTSolidCube) NOP(GLUTSolidSphere) NOP(GLUTSolidCone)
NOP(GLUTSolidTorus) NOP(GLUTSolidDodecahedron)


static uint32_t mg_slot(qrx_mos_t *m, unsigned slot)
{
    if (m->trace > 1 || debug() > 1)
        qrx_mos_log(m, "minigl: %s", mg_names[slot]);
    /* (QRXOS3 has popped the return address already: the arguments start at A7; sp is where
     * the return address was, as the offsets of the slot table count) */
    return mg_call(m, slot, QRX_A(7) - 4u);
}

/* GetDispatch: the table, its function pointers this library's vectors */
static uint32_t mg_getdispatch(qrx_mos_t *m)
{
    uint32_t base = QRX_A(6), i;
    if (G.table)
        return G.table;
    if (!qgl_available()) {
        qrx_mos_log(m, "minigl: the board has no GL door");
        return 0;
    }
    G.table = qrx_mos_perm(m, 20u + 4u * MG_NSLOTS, 4);
    G.ctxvar = qrx_mos_perm(m, 4, 4);
    if (!G.table || !G.ctxvar)
        return G.table = 0;
    WR32(G.ctxvar, 0);
    WR32(G.table + 0, 5);                         /* MINIGL_DISPATCH_ABI_VERSION */
    WR32(G.table + 4, 20u + 4u * MG_NSLOTS);      /* structSize */
    WR32(G.table + 8, 0);                         /* backendFlags */
    WR32(G.table + 12, 0);
    WR32(G.table + 16, G.ctxvar);                 /* currentContext */
    for (i = 0; i < MG_NSLOTS; i++)
        WR32(G.table + 20u + 4u * i, base - (36u + 6u * i));
    if (debug() || m->trace)
        qrx_mos_log(m, "minigl: dispatch table at %08x, %u slots", G.table, (unsigned)MG_NSLOTS);
    return G.table;
}

const qrx_mos_libdef_t qrx_os3_minigl_lib = {
    "minigl.library", 29, 1, 0, mg_funcs, MG_NSLOTS + 1
};

int qrx_os3_minigl_available(void)
{
    return !qrx_mos_env_on("QRX_OS3_NOMINIGL") && qgl_available();
}

#else
int qrx_os3_minigl_available(void)
{
    return 0;
}
#endif
