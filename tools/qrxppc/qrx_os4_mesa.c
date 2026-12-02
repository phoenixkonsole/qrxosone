/* QRXOS4: AmigaOS 4's mesa.library in QRX OS One 64, on the GL door of the 68100EC64 board.
 *
 * The real mesa.library of AmigaOS 4 (OS4Depot development/library/graphics/mesa.lha) draws with
 * ogles2.library and warp3dnova.library on a Radeon, which QRX OS One has not. Here the library is
 * QRXOS4's own: its MesaIFace (slot order from the Mesa SDK, gen_os4_mesa.py) goes to the GL door of
 * tools/qrxgl68k, which draws with the host's OpenGL; a frame comes back as ARGB pixels at
 * MesaSwapBuffers and goes into the program's window with WritePixelArray.
 *
 * Arguments: SysV PowerPC, Self in r3, then integers and pointers in r4..r10 and floats and doubles
 * in f1..f8, the rest in the caller's parameter area (r1 + 8). Pointers are guest addresses, which
 * on QRX OS One are host memory at m->mem + address, in the same byte order: the door reads them
 * as they are. */
#include "qrx_os4.h"

#if defined(__AROS__) && defined(QRX_OS4_MESA)
#include "../qrxgl68k/guest/qgl.h"
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/cybergraphics.h>
#include <cybergraphx/cybergraphics.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

typedef struct {
    unsigned gi, fi;     /* next GPR (r4...) and FPR (f1...) */
    uint32_t stack;      /* next word of the parameter area */
} mesa_args_t;

static uint32_t mesa_i(qrx_mos_t *m, mesa_args_t *a)
{
    uint32_t v;
    if (a->gi <= 10)
        return m->ppc.cpu.gpr[a->gi++];
    v = qrx_mos_rd32(m, a->stack);
    a->stack += 4;
    return v;
}

static uint64_t mesa_l(qrx_mos_t *m, mesa_args_t *a)
{
    uint64_t v;
    if (!(a->gi & 1))
        a->gi++;                          /* a 64-bit value starts in an odd register */
    if (a->gi <= 9) {
        v = ((uint64_t)m->ppc.cpu.gpr[a->gi] << 32) | m->ppc.cpu.gpr[a->gi + 1];
        a->gi += 2;
        return v;
    }
    a->gi = 11;
    a->stack = (a->stack + 7u) & ~7u;
    v = ((uint64_t)qrx_mos_rd32(m, a->stack) << 32) | qrx_mos_rd32(m, a->stack + 4);
    a->stack += 8;
    return v;
}

static double mesa_f(qrx_mos_t *m, mesa_args_t *a)
{
    double d;
    uint64_t bits;
    if (a->fi <= 8) {
        memcpy(&d, &m->ppc.cpu.fpr[a->fi++], 8);
        return d;
    }
    a->stack = (a->stack + 7u) & ~7u;
    bits = ((uint64_t)qrx_mos_rd32(m, a->stack) << 32) | qrx_mos_rd32(m, a->stack + 4);
    a->stack += 8;
    memcpy(&d, &bits, 8);
    return d;
}

static void *mesa_p(qrx_mos_t *m, mesa_args_t *a)
{
    uint32_t g = mesa_i(m, a);
    return g ? (void *)(m->mem + g) : NULL;
}

/* glShaderSource's array of guest string pointers, as host pointers */
static void *mesa_strings(qrx_mos_t *m, uint32_t garr, uint32_t count)
{
    static const char *list[256];
    uint32_t i;
    if (!garr)
        return NULL;
    for (i = 0; i < count && i < 256; i++) {
        uint32_t s = qrx_mos_rd32(m, garr + 4u * i);
        list[i] = s ? (const char *)(m->mem + s) : NULL;
    }
    return (void *)list;
}

static void mesa_ret_f(qrx_mos_t *m, double d)
{
    memcpy(&m->ppc.cpu.fpr[1], &d, 8);
}

/* a pointer the door returns: inside guest memory it is a guest address; a string (glGetString)
 * is copied into guest memory once; anything else (a mapped buffer) is not reachable */
static uint32_t mesa_ret_ptr(qrx_mos_t *m, unsigned slot, const void *p)
{
    /* the strings copied into PowerPC memory, kept by their pointer (GL promises it stays valid):
     * as many as there are (64 at most cut glGetStringi(GL_EXTENSIONS) off at the 64th of 310) */
    static struct { const void *host; uint32_t guest; } *kept;
    static unsigned nkept, cap;
    unsigned i;
    (void)slot;
    if (!p)
        return 0;
    if ((const uint8_t *)p >= m->mem && (const uint8_t *)p < m->mem + m->mem_size)
        return (uint32_t)((const uint8_t *)p - m->mem);
    for (i = 0; i < nkept; i++)
        if (kept[i].host == p)
            return kept[i].guest;
    if (nkept == cap) {
        unsigned ncap = cap ? cap * 2u : 256u;
        void *n = realloc(kept, ncap * sizeof(*kept));
        if (!n)
            return qrx_mos_perm_str(m, (const char *)p);
        kept = n;
        cap = ncap;
    }
    kept[nkept].host = p;
    kept[nkept].guest = qrx_mos_perm_str(m, (const char *)p);
    return kept[nkept++].guest;
}

#include "os4gen/qrx_os4_mesa_gen.h"

/* ------------------------------------------------------------ drawables, contexts, frames */

#define MAX_DRAW 8
#define MAX_CTX 8
static struct {
    uint32_t gwin;
    int w, h;
    uint8_t *frame;
    size_t frame_size;
} draws[MAX_DRAW];
static unsigned ctxs[MAX_CTX];
static int cur_ctx = -1, cur_draw = -1;
extern void *qrx_mos_gui_host_window(qrx_mos_t *m, uint32_t gw);
extern struct Library *CyberGfxBase;

static int inner_size(qrx_mos_t *m, int d, int *w, int *h)
{
    struct Window *win = (struct Window *)qrx_mos_gui_host_window(m, draws[d].gwin);
    if (!win)
        return 0;
    *w = win->Width - win->BorderLeft - win->BorderRight;
    *h = win->Height - win->BorderTop - win->BorderBottom;
    if (*w < 1) *w = 1;
    if (*h < 1) *h = 1;
    return 1;
}

static uint32_t swap_buffers(qrx_mos_t *m, int d)
{
    struct Window *win;
    int w, h;
    size_t need;
    if (d < 0 || d >= MAX_DRAW || !draws[d].gwin || cur_ctx < 0)
        return 1;                                            /* MESA_STATUS_BAD_ARGUMENT */
    win = (struct Window *)qrx_mos_gui_host_window(m, draws[d].gwin);
    if (!win)
        return 7;                                            /* NATIVE_QUERY_FAILED */
    {
        /* and the frames per second over the last hundred, from the time of day */
        static unsigned long swaps;
        static double t100;
        if (qrx_mos_env_on("QRX_OS4_MESADEBUG") && (++swaps < 4 || swaps % 100 == 0)) {
            struct timeval tv;
            double t;
            gettimeofday(&tv, NULL);
            t = (double)tv.tv_sec + (double)tv.tv_usec / 1e6;
            if (swaps % 100 == 0 && t100 > 0 && t > t100)
                qrx_mos_log(m, "mesa: frame %lu, %.1f per second", swaps, 100.0 / (t - t100));
            else
                qrx_mos_log(m, "mesa: frame %lu", swaps);
            if (swaps % 100 == 0)
                t100 = t;
        }
    }
    w = draws[d].w;
    h = draws[d].h;
    need = (size_t)w * (size_t)h * 4u;
    if (draws[d].frame_size < need) {
        free(draws[d].frame);
        draws[d].frame = (uint8_t *)malloc(need);
        draws[d].frame_size = draws[d].frame ? need : 0;
    }
    if (!draws[d].frame)
        return 2;
    qgl_read_frame(draws[d].frame, w * 4, w, h);
    if (!CyberGfxBase)
        CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 0);
    if (CyberGfxBase)
        WritePixelArray(draws[d].frame, 0, 0, w * 4, win->RPort, win->BorderLeft, win->BorderTop, w, h,
                        RECTFMT_ARGB);
    /* the window was resized: the next frame has its new size */
    {
        int nw, nh;
        if (inner_size(m, d, &nw, &nh) && (nw != w || nh != h)) {
            draws[d].w = nw;
            draws[d].h = nh;
            qgl_make_current(ctxs[cur_ctx], nw, nh);
        }
    }
    return 0;
}

/* MesaGetProcAddress: a function to call without Self: a small PowerPC stub moves the arguments
 * one register up, puts the interface in r3 and jumps through its slot */
static uint32_t proc_stub(qrx_mos_t *m, uint32_t iface, unsigned slot)
{
    static uint32_t stubs[QRX_OS4_MESA_NSLOTS];
    uint32_t s, k, off = QRX_OS4_IFACE_DATA + 4u * slot;
    int r;
    if (slot >= QRX_OS4_MESA_NSLOTS)
        return 0;
    if (stubs[slot])
        return stubs[slot];
    s = qrx_mos_perm(m, 4u * 14u, 16);
    if (!s)
        return 0;
    k = 0;
    for (r = 10; r >= 4; r--)                                 /* mr r(r),r(r-1) */
        qrx_mos_wr32(m, s + 4u * k++, 0x7C000378u | ((uint32_t)(r - 1) << 21) | ((uint32_t)r << 16) |
                                          ((uint32_t)(r - 1) << 11));
    qrx_mos_wr32(m, s + 4u * k++, 0x3C600000u | (iface >> 16));             /* lis r3,iface@h */
    qrx_mos_wr32(m, s + 4u * k++, 0x60630000u | (iface & 0xFFFFu));          /* ori r3,r3,iface@l */
    qrx_mos_wr32(m, s + 4u * k++, 0x81830000u | (off & 0xFFFFu));            /* lwz r12,off(r3) */
    qrx_mos_wr32(m, s + 4u * k++, 0x7D8903A6u);                              /* mtctr r12 */
    qrx_mos_wr32(m, s + 4u * k++, 0x4E800420u);                              /* bctr */
    stubs[slot] = s;
    return s;
}

int qrx_os4_mesa_available(void)
{
    return qgl_available();
}

/* glGetUniformLocation(ARB) asks the host and waits for its answer: Glide64 asks for the same
 * uniforms before every triangle batch (70000 times a minute). A location only changes when the
 * program is linked again or deleted, so the answers are kept until one of those calls. */
#define UNIFORMS 256
static struct { uint32_t prog; int32_t loc; char name[56]; } uniforms[UNIFORMS];
static unsigned nuniforms;

static unsigned mesa_slot_of(const char *name)
{
    unsigned i;
    for (i = 12; i < QRX_OS4_MESA_NSLOTS; i++)
        if (!strcmp(qrx_os4_mesa_names[i], name))
            return i;
    return ~0u;
}

static int uniform_cached(qrx_mos_t *m, uint32_t slot, uint32_t *r)
{
    static unsigned get1 = ~1u, get2, link1, link2, del1, del2;
    uint32_t prog, i;
    char name[64];
    size_t len;
    if (get1 == ~1u) {
        get1 = mesa_slot_of("glGetUniformLocation");
        get2 = mesa_slot_of("glGetUniformLocationARB");
        link1 = mesa_slot_of("glLinkProgram");
        link2 = mesa_slot_of("glLinkProgramARB");
        del1 = mesa_slot_of("glDeleteProgram");
        del2 = mesa_slot_of("glDeleteObjectARB");
    }
    if (slot == link1 || slot == link2 || slot == del1 || slot == del2) {
        nuniforms = 0;                      /* (and the call goes on to the host) */
        return 0;
    }
    if (slot != get1 && slot != get2)
        return 0;
    prog = m->ppc.cpu.gpr[4];
    qrx_mos_str(m, m->ppc.cpu.gpr[5], name, sizeof(name));
    len = strlen(name);
    if (len >= sizeof(uniforms[0].name))
        return 0;                           /* (long names: not kept) */
    for (i = 0; i < nuniforms; i++)
        if (uniforms[i].prog == prog && !strcmp(uniforms[i].name, name)) {
            *r = (uint32_t)uniforms[i].loc;
            return 1;
        }
    *r = (uint32_t)qgl_glGetUniformLocationARB(prog, name);
    if (nuniforms < UNIFORMS) {
        uniforms[nuniforms].prog = prog;
        uniforms[nuniforms].loc = (int32_t)*r;
        memcpy(uniforms[nuniforms].name, name, len + 1);
        nuniforms++;
    }
    return 1;
}

uint32_t qrx_os4_mesa_method(qrx_mos_t *m, uint32_t iface, uint32_t slot)
{
    mesa_args_t a = { 4, 1, m->ppc.cpu.gpr[1] + 8u };
    uint32_t r = 0;
    static unsigned long unknown[QRX_OS4_MESA_NSLOTS / 32 + 1];
    if (slot < 4)
        return 0;
    switch (slot) {
    case 4: { /* MesaCreateWindowDrawable(window, tags, out) */
        uint32_t win = mesa_i(m, &a), tags = mesa_i(m, &a), out = mesa_i(m, &a);
        int d;
        (void)tags;
        for (d = 0; d < MAX_DRAW && draws[d].gwin; d++)
            ;
        if (d == MAX_DRAW || !win)
            return 1;
        draws[d].gwin = win;
        if (!inner_size(m, d, &draws[d].w, &draws[d].h)) {
            draws[d].gwin = 0;
            return 7;
        }
        if (out)
            qrx_mos_wr32(m, out, (uint32_t)d + 1u);
        if (m->trace || qrx_mos_env_on("QRX_OS4_MESADEBUG"))
            qrx_mos_log(m, "mesa: drawable %d on window %08x, %dx%d", d + 1, win, draws[d].w, draws[d].h);
        return 0;
    }
    case 5: { /* MesaDestroyDrawable */
        uint32_t d = mesa_i(m, &a) - 1u;
        if (d < MAX_DRAW) {
            free(draws[d].frame);
            memset(&draws[d], 0, sizeof(draws[d]));
        }
        return 0;
    }
    case 6: { /* MesaCreateContext(drawable, tags, out) */
        uint32_t d = mesa_i(m, &a), tags = mesa_i(m, &a), out = mesa_i(m, &a);
        int c;
        unsigned ctx;
        (void)d;
        (void)tags;
        {   /* what the program asks for (mesa_defs.h: MESA_TAG_BASE = TAG_USER + 0x4d5300): the GL door
             * gives an OpenGL 2.1 compatibility context (GLES 2.0 programs run on it too); a GLES 3.x or
             * desktop 3.x/core request is refused, as the SDK says, instead of handing out a context that
             * lacks what was asked for (DeckCraft's wgpu asked for GLES 3.1 and failed later) */
            uint32_t t, api = 1, profile = 1, major = 2, minor = 0;
            for (t = tags; t && qrx_mos_valid(m, t, 8) && qrx_mos_rd32(m, t); t += 8) {
                uint32_t tag = qrx_mos_rd32(m, t), v = qrx_mos_rd32(m, t + 4);
                if (tag == 0x804d5301u) api = v;
                else if (tag == 0x804d5302u) profile = v;
                else if (tag == 0x804d5303u) major = v;
                else if (tag == 0x804d5304u) minor = v;
            }
            if (major >= 3 || profile == 2 /* MESA_PROFILE_CORE */ || (api == 2 && major == 2 && minor > 1)) {
                qrx_mos_log(m, "mesa: a %s %u.%u%s context is asked for; the GL door has OpenGL 2.1 "
                            "(GLES 2.0): MESA_STATUS_UNSUPPORTED", api == 2 ? "OpenGL" : "GLES", major, minor,
                            profile == 2 ? " core" : "");
                return 5;                                    /* MESA_STATUS_UNSUPPORTED */
            }
        }
        for (c = 0; c < MAX_CTX && ctxs[c]; c++)
            ;
        if (c == MAX_CTX)
            return 2;
        ctx = qgl_create_context(c > 0 ? ctxs[0] : 0);
        if (!ctx)
            return 9;                                        /* CONTEXT_FAILED */
        ctxs[c] = ctx;
        if (out)
            qrx_mos_wr32(m, out, (uint32_t)c + 1u);
        if (m->trace || qrx_mos_env_on("QRX_OS4_MESADEBUG")) {
            uint32_t t;
            qrx_mos_log(m, "mesa: context %d (host %u), drawable %u", c + 1, ctx, d);
            for (t = tags; t && qrx_mos_valid(m, t, 8) && qrx_mos_rd32(m, t); t += 8)
                qrx_mos_log(m, "mesa:   tag %08x = %08x", qrx_mos_rd32(m, t), qrx_mos_rd32(m, t + 4));
        }
        return 0;
    }
    case 7: { /* MesaDestroyContext */
        uint32_t c = mesa_i(m, &a) - 1u;
        if (c < MAX_CTX && ctxs[c]) {
            if ((int)c == cur_ctx) {
                qgl_make_current(0, 0, 0);
                cur_ctx = -1;
            }
            qgl_destroy_context(ctxs[c]);
            ctxs[c] = 0;
        }
        return 0;
    }
    case 8: { /* MesaMakeCurrent(context, draw, read) */
        uint32_t c = mesa_i(m, &a) - 1u, d = mesa_i(m, &a) - 1u;
        if (c >= MAX_CTX || !ctxs[c] || d >= MAX_DRAW || !draws[d].gwin) {
            if (m->trace || qrx_mos_env_on("QRX_OS4_MESADEBUG"))
                qrx_mos_log(m, "mesa: MakeCurrent(%u, %u): no such context or drawable", c + 1, d + 1);
            return 1;
        }
        inner_size(m, (int)d, &draws[d].w, &draws[d].h);
        if (!qgl_make_current(ctxs[c], draws[d].w, draws[d].h)) {
            qrx_mos_log(m, "mesa: MakeCurrent(%u, %u) failed on the door", c + 1, d + 1);
            return 10;                                       /* MAKE_CURRENT_FAILED */
        }
        if (m->trace || qrx_mos_env_on("QRX_OS4_MESADEBUG"))
            qrx_mos_log(m, "mesa: context %u current on drawable %u, %dx%d", c + 1, d + 1, draws[d].w, draws[d].h);
        cur_ctx = (int)c;
        cur_draw = (int)d;
        return 0;
    }
    case 9: /* MesaUnbindCurrent */
        qgl_make_current(0, 0, 0);
        cur_ctx = cur_draw = -1;
        return 0;
    case 10: /* MesaSwapBuffers(drawable) */
        return swap_buffers(m, (int)mesa_i(m, &a) - 1);
    case 11: { /* MesaGetProcAddress(name) */
        char name[96];
        unsigned i;
        qrx_mos_str(m, mesa_i(m, &a), name, sizeof(name));
        for (i = 12; i < QRX_OS4_MESA_NSLOTS; i++)
            if (!strcmp(qrx_os4_mesa_names[i], name))
                return proc_stub(m, iface, i);
        return 0;
    }
    }
    if (uniform_cached(m, slot, &r))
        return r;
    {   /* QRX_OS4_MESADEBUG: the state queries and what they answered */
        static int dbg = -1;
        uint32_t a0 = m->ppc.cpu.gpr[4], a1 = m->ppc.cpu.gpr[5], a2 = m->ppc.cpu.gpr[6];
        if (dbg < 0)
            dbg = qrx_mos_env_on("QRX_OS4_MESADEBUG");
        if (dbg && slot < QRX_OS4_MESA_NSLOTS && (!strcmp(qrx_os4_mesa_names[slot], "glGetString") ||
                                                  !strcmp(qrx_os4_mesa_names[slot], "glGetStringi") ||
                                                  !strcmp(qrx_os4_mesa_names[slot], "glGetIntegerv"))) {
            int done = qrx_os4_mesa_gl(m, slot, &a, &r);
            static unsigned shown;
            if (shown++ < 200)
                qrx_mos_log(m, "mesa: %s(%x, %x) -> %08x%s", qrx_os4_mesa_names[slot], a0, a1, r,
                            !strcmp(qrx_os4_mesa_names[slot], "glGetIntegerv") && qrx_mos_valid(m, a1, 4) ? " (value)" : "");
            if (!strcmp(qrx_os4_mesa_names[slot], "glGetIntegerv") && qrx_mos_valid(m, a1, 4) && shown < 200)
                qrx_mos_log(m, "mesa:   = %d", (int32_t)qrx_mos_rd32(m, a1));
            (void)a2;
            if (done)
                return r;
        }
    }
    if (qrx_os4_mesa_gl(m, slot, &a, &r))
        return r;
    if (slot < QRX_OS4_MESA_NSLOTS && !(unknown[slot / 32] & (1UL << (slot % 32)))) {
        unknown[slot / 32] |= 1UL << (slot % 32);
        qrx_mos_log(m, "mesa: %s not on the GL door", qrx_os4_mesa_names[slot]);
    }
    return 0;
}

unsigned qrx_os4_mesa_nslots(void)
{
    return QRX_OS4_MESA_NSLOTS;
}

/* The GL calls that only put their arguments into the GL stream: the door's host does them itself
 * (qrx_mos_fast.h), with the table of gen_os4_mesa.py and the stream's qgl_cur and qgl_lim, and the
 * PowerPC code runs on. QRX_OS4_NOFASTGL leaves them all to qrx_os4_mesa_gl. */
void qrx_os4_mesa_fast_setup(qrx_mos_t *m, uint32_t window)
{
    if (getenv("QRX_OS4_NOFASTGL"))
        return;
    m->fast_gl_pc = window;
    m->fast_gl_n = QRX_OS4_MESA_NSLOTS;
    m->fast_gl_tab = (uint64_t)(uintptr_t)qrx_os4_mesa_fast;
    m->fast_gl_cur = (uint64_t)(uintptr_t)&qgl_cur;
    m->fast_gl_lim = (uint64_t)(uintptr_t)&qgl_lim;
}
#else
int qrx_os4_mesa_available(void) { return 0; }
uint32_t qrx_os4_mesa_method(qrx_mos_t *m, uint32_t iface, uint32_t slot) { (void)m; (void)iface; (void)slot; return 0; }
unsigned qrx_os4_mesa_nslots(void) { return 0; }
void qrx_os4_mesa_fast_setup(qrx_mos_t *m, uint32_t window) { (void)m; (void)window; }
#endif
