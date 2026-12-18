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
/* the ES door's library (qgl3.h; not included: its ids clash with qgl's) */
typedef struct qgl3_context qgl3_context;
#define QGL3_CREATE_ES 1u
#define QGL3_CREATE_BE 2u
int qgl3_es_available(void);
qgl3_context *qgl3_create_context_flags(qgl3_context *share, unsigned flags);
void qgl3_destroy_context(qgl3_context *c);
int qgl3_make_current(qgl3_context *c);
int qgl3_resize(int width, int height);
void qgl3_read_frame(void *dst, int bytes_per_row, int width, int height);
void qgl3_buffer_read(unsigned name, unsigned long long offset, unsigned long long length, void *dst);
void *qgl3_GetProcAddress(const char *name);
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
    int stub;            /* called through a MesaGetProcAddress stub: the program's r3..r10 (below) */
} mesa_args_t;

/* A stub of MesaGetProcAddress (proc_stub) moves r3..r9 to r4..r10 for Self and keeps r10 here, then
 * calls slot + MESA_ALL (MESA_ALL more slots): such a call is decoded as the program made it, without
 * Self: from r3, 64-bit values in r3:r4, r5:r6, r7:r8 or r9:r10 */
static uint32_t stub_r10;            /* guest address of the kept r10 */
static uint32_t mesa_reg(qrx_mos_t *m, mesa_args_t *a, unsigned i)
{
    if (!a->stub)
        return m->ppc.cpu.gpr[i];
    return i <= 9 ? m->ppc.cpu.gpr[i + 1] : qrx_mos_rd32(m, stub_r10);
}

static uint32_t mesa_i(qrx_mos_t *m, mesa_args_t *a)
{
    uint32_t v;
    if (a->gi <= 10)
        return mesa_reg(m, a, a->gi++);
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
        v = ((uint64_t)mesa_reg(m, a, a->gi) << 32) | mesa_reg(m, a, a->gi + 1);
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

/* ------------------------------------------------------------ GLES 3 contexts on the door's service 13
 * A program that asks for GLES 3.x (wgpu's GL backend: the Craft programs) gets an OpenGL ES 3.1 (or
 * 3.0) context of the host through tools/qrxgl68k/guest/qgl3.c, with QGL3_CREATE_BE: buffers hold the
 * program's big-endian bytes and the host converts them by use. A Raspberry Pi 4 host has these
 * contexts too (ES 3.1 on V3D), where desktop OpenGL 3.3 is missing. Its calls go through
 * qrx_os4_gles_gen.h (gen_os4_gles.py), slots QRX_OS4_MESA_NSLOTS + k. */
typedef struct { qgl3_context *c; uint32_t pack, unpack; } es_ctx_t;
static es_ctx_t *es_cur;                 /* the current context, when it is one of these */

/* pixel data: an offset while a pixel buffer is bound, else guest memory */
static void *mesa_pix(qrx_mos_t *m, mesa_args_t *a, int pack)
{
    uint32_t g = mesa_i(m, a);
    if (es_cur && (pack ? es_cur->pack : es_cur->unpack))
        return (void *)(uintptr_t)g;
    return g ? (void *)(m->mem + g) : NULL;
}
/* GLsync: 64 bits on the host, a handle in the program */
static void *syncs[1024];
static uint32_t mesa_sync_put(void *p)
{
    unsigned i;
    if (!p) return 0;
    for (i = 0; i < 1024; i++)
        if (!syncs[i]) { syncs[i] = p; return i + 1u; }
    return 0;
}
static void *mesa_sync_get(uint32_t id) { return id && id <= 1024 ? syncs[id - 1] : NULL; }
static void mesa_sync_del(uint32_t id) { if (id && id <= 1024) syncs[id - 1] = NULL; }
/* a pointer the host gives back: an address in guest memory, or an offset */
static uint32_t mesa_ret_hostptr(qrx_mos_t *m, void *h)
{
    if ((uint8_t *)h >= m->mem && (uint8_t *)h < m->mem + m->mem_size)
        return (uint32_t)((uint8_t *)h - m->mem);
    return (uint32_t)(uintptr_t)h;
}
#include "qrx_os4_gles_gen.h"
#define MESA_ALL (QRX_OS4_MESA_NSLOTS + QRX_OS4_GLES_N)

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
static es_ctx_t es_ctxs[MAX_CTX];        /* .c set: context c is a GLES 3 one (ctxs[c] is 1) */
static uint32_t saved_fast_n;            /* the host's fast GL calls are for the GL 2.1 stream only */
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
    if (es_cur)
        qgl3_read_frame(draws[d].frame, w * 4, w, h);
    else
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
            if (es_cur)
                qgl3_resize(nw, nh);
            else
                qgl_make_current(ctxs[cur_ctx], nw, nh);
        }
    }
    return 0;
}

/* MesaGetProcAddress: a function to call without Self: a small PowerPC stub moves the arguments
 * one register up, puts the interface in r3 and jumps through its slot */
static uint32_t proc_stub(qrx_mos_t *m, uint32_t iface, unsigned slot)
{
    static uint32_t stubs[MESA_ALL];
    uint32_t s, k, off;
    int r, fast;
    if (slot >= MESA_ALL)
        return 0;
    if (stubs[slot])
        return stubs[slot];
    /* the host's fast GL calls take at most 7 arguments, all in registers: the move keeps them. Every
     * other function goes to its alias slot, with r10 kept */
    fast = slot < QRX_OS4_MESA_NSLOTS && qrx_os4_mesa_fast[slot][0];
    off = QRX_OS4_IFACE_DATA + 4u * (fast ? slot : slot + MESA_ALL);
    if (!stub_r10 && !(stub_r10 = qrx_mos_perm(m, 4u, 4)))
        return 0;
    s = qrx_mos_perm(m, 4u * 16u, 16);
    if (!s)
        return 0;
    k = 0;
    if (!fast) {
        qrx_mos_wr32(m, s + 4u * k++, 0x3D800000u | (((stub_r10 + 0x8000u) >> 16) & 0xFFFFu)); /* lis r12,@ha */
        qrx_mos_wr32(m, s + 4u * k++, 0x914C0000u | (stub_r10 & 0xFFFFu));                     /* stw r10,@l(r12) */
    }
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
    return qgl_available() || qgl3_es_available();
}

/* ---- the GLES calls */
static unsigned gles_index(const char *name)
{
    unsigned lo = 0, hi = QRX_OS4_GLES_N;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        int c = strcmp(name, qrx_os4_gles_names[mid]);
        if (!c) return mid;
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return ~0u;
}
/* also glFooOES, glFooEXT, glFooKHR as glFoo */
static unsigned gles_lookup(const char *name)
{
    char base[96];
    size_t n = strlen(name);
    unsigned k = gles_index(name);
    if (k != ~0u || n < 4 || n >= sizeof(base)) return k;
    if (strcmp(name + n - 3, "OES") && strcmp(name + n - 3, "EXT") && strcmp(name + n - 3, "KHR")) return k;
    memcpy(base, name, n - 3);
    base[n - 3] = 0;
    return gles_index(base);
}
static void *gles_fn(unsigned k)
{
    static void *fns[QRX_OS4_GLES_N];
    if (!fns[k])
        fns[k] = qgl3_GetProcAddress(qrx_os4_gles_names[k]);
    return fns[k];
}
static uint32_t es_bound(unsigned target)
{
    int n = 0;
    unsigned b = target == 0x8892 ? 0x8894 : target == 0x8893 ? 0x8895 : target == 0x88EB ? 0x88ED :
                 target == 0x88EC ? 0x88EF : target == 0x8A11 ? 0x8A28 : target == 0x8F36 ? 0x8F36 :
                 target == 0x8F37 ? 0x8F37 : target == 0x90D2 ? 0x90D3 : target == 0x8F3F ? 0x8F43 :
                 target == 0x90EE ? 0x90EF : target == 0x8C8E ? 0x8C8F : target == 0x92C0 ? 0x92C1 : 0;
    if (b) ((void (*)(unsigned, int *))gles_fn(gles_index("glGetIntegerv")))(b, &n);
    return (uint32_t)n;
}
/* mapped buffers: memory of the program's own, filled from the host and given back at unmap */
static struct { es_ctx_t *ctx; uint32_t name, target, g, access; int32_t off, len; } es_maps[64];
static int es_map_of(uint32_t target)
{
    uint32_t name = es_bound(target);
    int i;
    for (i = 0; name && i < 64; i++)
        if (es_maps[i].g && es_maps[i].ctx == es_cur && es_maps[i].name == name)
            return i;
    return -1;
}
static void es_subdata(qrx_mos_t *m, uint32_t target, int32_t off, int32_t len, uint32_t g)
{
    ((void (*)(unsigned, long, long, const void *))gles_fn(gles_index("glBufferSubData")))(target, off, len, m->mem + g);
}
static uint32_t es_map(qrx_mos_t *m, uint32_t target, int32_t off, int32_t len, uint32_t access)
{
    uint32_t name = es_bound(target), g;
    int i;
    if (!name || len <= 0 || off < 0 || !(access & 3u) || es_map_of(target) >= 0)
        return 0;
    for (i = 0; i < 64 && es_maps[i].g; i++)
        ;
    if (i == 64 || !(g = qrx_mos_alloc(m, (uint32_t)len, 0)))
        return 0;
    /* what is not invalidated keeps the buffer's bytes (MAP_READ, or no MAP_INVALIDATE_*) */
    if ((access & 1u) || !(access & 0xCu))
        qgl3_buffer_read(name, (unsigned long long)off, (unsigned long long)len, m->mem + g);
    es_maps[i].ctx = es_cur;
    es_maps[i].name = name;
    es_maps[i].target = target;
    es_maps[i].g = g;
    es_maps[i].access = access;
    es_maps[i].off = off;
    es_maps[i].len = len;
    return g;
}
static int es_call(qrx_mos_t *m, unsigned k, mesa_args_t *a, uint32_t *r)
{
    static unsigned k_map = ~1u, k_mapb, k_mapoes, k_unmap, k_unmapoes, k_flush, k_ptr, k_bind, k_del, k_size;
    void *fp;
    if (k_map == ~1u) {
        k_map = gles_index("glMapBufferRange"); k_mapb = gles_index("glMapBuffer"); k_mapoes = ~0u;
        k_unmap = gles_index("glUnmapBuffer"); k_unmapoes = ~0u; k_flush = gles_index("glFlushMappedBufferRange");
        k_ptr = gles_index("glGetBufferPointerv"); k_bind = gles_index("glBindBuffer");
        k_del = gles_index("glDeleteBuffers"); k_size = gles_index("glGetBufferParameteriv");
    }
    (void)k_mapoes; (void)k_unmapoes;
    *r = 0;
    if (k == k_map) {
        uint32_t t = mesa_i(m, a);
        int32_t off = (int32_t)mesa_i(m, a), len = (int32_t)mesa_i(m, a);
        *r = es_map(m, t, off, len, mesa_i(m, a));
        return 1;
    }
    if (k == k_mapb) {
        uint32_t t = mesa_i(m, a), acc = mesa_i(m, a);
        int size = 0;
        ((void (*)(unsigned, unsigned, int *))gles_fn(k_size))(t, 0x8764, &size);
        *r = es_map(m, t, 0, size, acc == 0x88B8 ? 1u : acc == 0x88B9 ? 2u : 3u);
        return 1;
    }
    if (k == k_unmap) {
        uint32_t t = mesa_i(m, a);
        int i = es_map_of(t);
        if (i < 0)
            return 1;
        if ((es_maps[i].access & 2u) && !(es_maps[i].access & 0x10u))
            es_subdata(m, t, es_maps[i].off, es_maps[i].len, es_maps[i].g);
        qrx_mos_dealloc(m, es_maps[i].g);
        es_maps[i].g = 0;
        *r = 1;
        return 1;
    }
    if (k == k_flush) {
        uint32_t t = mesa_i(m, a);
        int32_t off = (int32_t)mesa_i(m, a), len = (int32_t)mesa_i(m, a);
        int i = es_map_of(t);
        if (i >= 0 && off >= 0 && len >= 0 && off + len <= es_maps[i].len && (es_maps[i].access & 2u))
            es_subdata(m, t, es_maps[i].off + off, len, es_maps[i].g + (uint32_t)off);
        return 1;
    }
    if (k == k_ptr) {
        uint32_t t = mesa_i(m, a), pname = mesa_i(m, a), out = mesa_i(m, a);
        int i = pname == 0x88BD ? es_map_of(t) : -1;
        if (out)
            qrx_mos_wr32(m, out, i >= 0 ? es_maps[i].g : 0);
        return 1;
    }
    fp = gles_fn(k);
    if (!fp)
        return 0;
    if (k == k_bind) {
        uint32_t t = mesa_reg(m, a, a->gi), name = mesa_reg(m, a, a->gi + 1);
        if (t == 0x88EB) es_cur->pack = name;
        if (t == 0x88EC) es_cur->unpack = name;
    } else if (k == k_del) {
        uint32_t n = mesa_reg(m, a, a->gi), arr = mesa_reg(m, a, a->gi + 1), i;
        for (i = 0; i < n && i < 4096 && qrx_mos_valid(m, arr + 4u * i, 4); i++) {
            uint32_t b = qrx_mos_rd32(m, arr + 4u * i);
            if (b && b == es_cur->pack) es_cur->pack = 0;
            if (b && b == es_cur->unpack) es_cur->unpack = 0;
        }
    }
    return qrx_os4_gles_call(m, k, fp, a, r);
}

static void es_make_current(qrx_mos_t *m, es_ctx_t *e)
{
    if (e && !es_cur) {
        saved_fast_n = m->fast_gl_n;
        m->fast_gl_n = 0;
    } else if (!e && es_cur) {
        m->fast_gl_n = saved_fast_n;
    }
    es_cur = e;
    qgl3_make_current(e ? e->c : NULL);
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
    mesa_args_t a = { 4, 1, m->ppc.cpu.gpr[1] + 8u, 0 };
    uint32_t r = 0;
    if (slot >= MESA_ALL && slot < 2u * MESA_ALL) {
        a.stub = 1;
        a.gi = 3;
        slot -= MESA_ALL;
    }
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
            if (api != 2 && major == 3 && minor <= 1 && qgl3_es_available()) {
                /* GLES 3.0/3.1: an ES context of the host (service 13) */
                es_ctx_t *share = NULL;
                qgl3_context *e;
                for (c = 0; c < MAX_CTX && ctxs[c]; c++)
                    ;
                if (c == MAX_CTX)
                    return 2;
                for (t = 0; t < MAX_CTX; t++)
                    if (es_ctxs[t].c) { share = &es_ctxs[t]; break; }
                e = qgl3_create_context_flags(share ? share->c : NULL, QGL3_CREATE_ES | QGL3_CREATE_BE);
                if (!e) {
                    qrx_mos_log(m, "mesa: the host made no OpenGL ES 3 context: CONTEXT_FAILED");
                    return 9;
                }
                ctxs[c] = 1;
                memset(&es_ctxs[c], 0, sizeof(es_ctxs[c]));
                es_ctxs[c].c = e;
                if (out)
                    qrx_mos_wr32(m, out, (uint32_t)c + 1u);
                if (m->trace || qrx_mos_env_on("QRX_OS4_MESADEBUG"))
                    qrx_mos_log(m, "mesa: context %d: GLES %u.%u on the host's OpenGL ES", c + 1, major, minor);
                return 0;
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
        if (c < MAX_CTX && es_ctxs[c].c) {
            if ((int)c == cur_ctx) {
                es_make_current(m, NULL);
                cur_ctx = -1;
            }
            qgl3_destroy_context(es_ctxs[c].c);
            memset(&es_ctxs[c], 0, sizeof(es_ctxs[c]));
            ctxs[c] = 0;
        } else if (c < MAX_CTX && ctxs[c]) {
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
        if (es_ctxs[c].c) {
            if (cur_ctx >= 0 && !es_cur)
                qgl_make_current(0, 0, 0);
            es_make_current(m, &es_ctxs[c]);
            if (!qgl3_resize(draws[d].w, draws[d].h)) {
                qrx_mos_log(m, "mesa: MakeCurrent(%u, %u): no %dx%d frame on the host", c + 1, d + 1, draws[d].w, draws[d].h);
                return 10;
            }
        } else {
            if (es_cur)
                es_make_current(m, NULL);
        }
        if (!es_ctxs[c].c && !qgl_make_current(ctxs[c], draws[d].w, draws[d].h)) {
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
        if (es_cur)
            es_make_current(m, NULL);
        else
            qgl_make_current(0, 0, 0);
        cur_ctx = cur_draw = -1;
        return 0;
    case 10: /* MesaSwapBuffers(drawable) */
        return swap_buffers(m, (int)mesa_i(m, &a) - 1);
    case 11: { /* MesaGetProcAddress(name) */
        char name[96];
        unsigned i;
        qrx_mos_str(m, mesa_i(m, &a), name, sizeof(name));
        for (i = 0; i < MAX_CTX; i++)
            if (es_ctxs[i].c) {
                /* a GLES 3 program: every function of the ES door, also those without a slot */
                unsigned k = gles_lookup(name);
                if (k != ~0u)
                    return proc_stub(m, iface, QRX_OS4_MESA_NSLOTS + k);
                if (qrx_mos_env_on("QRX_OS4_MESADEBUG"))
                    qrx_mos_log(m, "mesa: GetProcAddress(%s): not on the ES door", name);
                break;
            }
        for (i = 12; i < QRX_OS4_MESA_NSLOTS; i++)
            if (!strcmp(qrx_os4_mesa_names[i], name))
                return proc_stub(m, iface, i);
        return 0;
    }
    }
    if (slot >= QRX_OS4_MESA_NSLOTS || es_cur) {
        /* a GLES 3 context: its own slots, and the SDK's slots by name */
        static unsigned short *of_slot;
        static unsigned long gles_unknown[(QRX_OS4_MESA_NSLOTS + QRX_OS4_GLES_N) / 32 + 1];
        unsigned k = ~0u;
        if (slot >= QRX_OS4_MESA_NSLOTS) {
            k = slot - QRX_OS4_MESA_NSLOTS;
        } else {
            if (!of_slot) {
                unsigned i;
                of_slot = (unsigned short *)malloc(sizeof(*of_slot) * QRX_OS4_MESA_NSLOTS);
                for (i = 0; of_slot && i < QRX_OS4_MESA_NSLOTS; i++) {
                    unsigned kk = gles_lookup(qrx_os4_mesa_names[i]);
                    of_slot[i] = kk == ~0u ? 0xFFFFu : (unsigned short)kk;
                }
            }
            if (of_slot && of_slot[slot] != 0xFFFFu)
                k = of_slot[slot];
        }
        if (k < QRX_OS4_GLES_N && es_cur && es_call(m, k, &a, &r))
            return r;
        if (slot < QRX_OS4_MESA_NSLOTS + QRX_OS4_GLES_N && !(gles_unknown[slot / 32] & (1UL << (slot % 32)))) {
            gles_unknown[slot / 32] |= 1UL << (slot % 32);
            qrx_mos_log(m, "mesa: %s not on the ES door%s", slot >= QRX_OS4_MESA_NSLOTS ? qrx_os4_gles_names[k] :
                        qrx_os4_mesa_names[slot], es_cur ? "" : " (no ES context is current)");
        }
        return 0;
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
    return 2u * MESA_ALL;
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
