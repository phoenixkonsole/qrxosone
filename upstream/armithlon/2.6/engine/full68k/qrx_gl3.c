/* OpenGL 3.3 core for QRX OS One 64: HOST_CALL service 13 runs the command stream of the guest library
 * tools/qrxgl68k/guest/qgl3.c on an OpenGL 3.3 core context of the host (EGL surfaceless on Linux,
 * CGL 3.2 core on the Mac, which gives 4.1). It is what WebRender draws with.
 *
 * Unlike the GL 2.1 door (qrx_gl68k.c) nothing is converted behind the program's back: buffer data is
 * passed through as bytes, so a program brings vertex, instance and index data in the host's byte
 * order (little endian; WebRender does on QRX OS One 64). Values in the stream and arrays given to
 * calls are swapped as they are read. Pixel transfers run with the swap-bytes pixel store on, which
 * makes texel data of every type big endian for the guest, from its memory and from pixel buffers.
 *
 * Framebuffer 0 of a context is a host framebuffer object of the size the guest asks for (OP_RESIZE);
 * OP_READFRAME puts it into guest memory as A R G B bytes, top row first.
 *
 * OpenGL ES 3.1 (else 3.0) contexts come from OP_CREATE's flags (Linux only; a Raspberry Pi 4 has
 * these but no desktop 3.3). ES has no swap-bytes pixel store, so the door swaps texels itself, and
 * for a big-endian guest that cannot bring buffers in the host's byte order (QRXOS4's mesa.library:
 * wgpu programs) CREATE_BE keeps a shadow of every buffer and converts it by how it is used (below).
 *
 * EGL lets a context be current on one thread only, and the guest's cores are host threads, so a
 * worker thread of its own owns every context: a call hands the request block over and waits. */
#define GL_SILENCE_DEPRECATION
#include "qrx_gl3.h"
#if defined(__APPLE__)
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#include <dlfcn.h>
typedef CGLContextObj QglNative;
#define QGL3_PROC(name) ((void *)dlsym(RTLD_DEFAULT, name))
#else
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
typedef EGLContext QglNative;
#define QGL3_PROC(name) ((void *)eglGetProcAddress(name))
#endif
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OP_CREATE = 1, OP_DESTROY, OP_RESIZE, OP_READFRAME, OP_GETSTRING, OP_SHADERSOURCE, OP_GETERROR, OP_BUFREAD };
#define MAX_CTX 32
/* OP_CREATE's flags (a second word; older guests send none) */
#define CREATE_ES 1u     /* an OpenGL ES 3.1 (else 3.0) context of the host instead of 3.3 core */
#define CREATE_BE 2u     /* buffer data comes in the guest's byte order: the door converts it (below) */

typedef struct {
    bool used, started, sized;  /* sized: the guest gave the window's size */
    bool es, be;
    QglNative nat;
    GLuint fbo, rb_color, rb_depth, vao;
    int w, h;
    int es_minor;               /* ES 3.x: x */
    GLint max_attribs;
} Ctx;

typedef struct QGL3 {
    uint8_t *ram;
    uint64_t ram_size;
    uint64_t ret;
    Ctx ctx[MAX_CTX];
    Ctx *cur;
    QglNative share, share_es;
    uint8_t *arena;
    size_t arena_size, arena_used;
    uint32_t error;          /* the first error the door itself raised since the last glGetError */
    bool resolved;
    bool warned[4096];
    uint64_t calls, streams;
} QGL3;
static QGL3 G3;

static inline uint32_t R32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline uint64_t R64(const uint8_t *p) { return ((uint64_t)R32(p) << 32) | R32(p + 4); }
static inline float RF(const uint8_t *p) { uint32_t u = R32(p); float f; memcpy(&f, &u, 4); return f; }
static inline double RD(const uint8_t *p) { uint64_t u = R64(p); double d; memcpy(&d, &u, 8); return d; }
static inline void W32(uint8_t *p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }

static void raise_error(QGL3 *g, uint32_t e) { if (!g->error) g->error = e; }

static void *arena_alloc(QGL3 *g, size_t n)
{
    n = (n + 15u) & ~(size_t)15u;
    if (g->arena_used + n > g->arena_size) {
        size_t want = g->arena_size ? g->arena_size : (size_t)4 << 20;
        while (want < g->arena_used + n)
            want *= 2;
        uint8_t *a = malloc(want);
        if (!a)
            return NULL;
        if (g->arena_used) {
            /* pointers handed out for this call stay valid: the old block lives on */
            static uint8_t *old[64];
            static unsigned nold;
            if (nold < 64) old[nold++] = g->arena;
        } else {
            free(g->arena);
        }
        g->arena = a;
        g->arena_size = want;
        g->arena_used = 0;
    }
    void *p = g->arena + g->arena_used;
    g->arena_used += n;
    return p;
}

static bool guest_ok(QGL3 *g, uint64_t a, uint64_t n) { return a && a <= g->ram_size && n <= g->ram_size - a; }

static void swap_copy(uint8_t *d, const uint8_t *s, size_t bytes, unsigned es)
{
    switch (es) {
    case 2: for (size_t i = 0; i + 2 <= bytes; i += 2) { d[i] = s[i + 1]; d[i + 1] = s[i]; } break;
    case 4: for (size_t i = 0; i + 4 <= bytes; i += 4) { uint32_t v; memcpy(&v, s + i, 4); v = __builtin_bswap32(v); memcpy(d + i, &v, 4); } break;
    case 8: for (size_t i = 0; i + 8 <= bytes; i += 8) { uint64_t v; memcpy(&v, s + i, 8); v = __builtin_bswap64(v); memcpy(d + i, &v, 8); } break;
    default: memcpy(d, s, bytes); break;
    }
}

/* an inline array from the stream, swapped, with spare zero bytes behind it */
static void *qgl3_take_in(QGL3 *g, const uint8_t **in, const uint8_t *end, unsigned es)
{
    if (*in + 4 > end)
        return NULL;
    uint32_t bytes = R32(*in);
    *in += 4;
    if (bytes == 0xFFFFFFFFu)
        return NULL;
    size_t w = (bytes + 3u) / 4u;
    if (*in + w * 4 > end) {
        *in = end;
        return NULL;
    }
    uint8_t *d = arena_alloc(g, bytes + 128);
    if (!d)
        return NULL;
    memset(d + bytes, 0, 128);
    swap_copy(d, *in, bytes, es);
    *in += w * 4;
    return d;
}

static void *qgl3_out(QGL3 *g, uint64_t ga, size_t n, unsigned es)
{
    if (!ga)
        return NULL;
    size_t bytes = n * es + 128;
    void *p = arena_alloc(g, bytes);
    if (p)
        memset(p, 0, bytes);
    return p;
}

static void qgl3_out_done(QGL3 *g, uint64_t ga, const void *p, size_t n, unsigned es)
{
    if (!ga || !p || !guest_ok(g, ga, n * es))
        return;
    swap_copy(g->ram + ga, p, n * es, es);
}

/* bytes in guest memory, used where they are (buffer data, names, info logs) */
static void *qgl3_raw(QGL3 *g, uint64_t ga) { return ga && ga < g->ram_size ? g->ram + ga : NULL; }

static void qgl3_bad_id(QGL3 *g, unsigned id)
{
    raise_error(g, GL_INVALID_OPERATION);
    if (id < 4096 && !g->warned[id]) {
        g->warned[id] = true;
        fprintf(stderr, "[QRX-GL3] call %u is not handled\n", id);
    }
}

#include "qrx_gl3_gen.inc"

/* ---- buffers of a CREATE_BE context. The guest writes them in its own byte order and the door
 * cannot know their layout when they are given, so it keeps the guest's bytes (a shadow) and gives
 * the host every 4-byte word swapped: right for floats, 32-bit integers, uniform and storage blocks
 * and indirect commands. What a draw or a pixel transfer then reads as bytes or 2-byte values (an
 * 8-bit colour attribute, 16-bit indices, half floats, 8-bit texels from a pixel buffer) is marked
 * byte by byte and given again in that form. Converting is its own inverse, so data the host wrote
 * (pixel pack buffers, compute shaders) comes back to the guest the same way (OP_BUFREAD). */
#ifndef GL_VERTEX_BINDING_OFFSET
#define GL_VERTEX_ATTRIB_BINDING 0x82D4
#define GL_VERTEX_ATTRIB_RELATIVE_OFFSET 0x82D5
#define GL_VERTEX_BINDING_OFFSET 0x82D7
#define GL_VERTEX_BINDING_STRIDE 0x82D8
#endif
#ifndef GL_DRAW_INDIRECT_BUFFER_BINDING
#define GL_DRAW_INDIRECT_BUFFER_BINDING 0x8F43
#endif
#ifndef GL_DISPATCH_INDIRECT_BUFFER_BINDING
#define GL_DISPATCH_INDIRECT_BUFFER_BINDING 0x90EF
#endif
#ifndef GL_SHADER_STORAGE_BUFFER_BINDING
#define GL_SHADER_STORAGE_BUFFER_BINDING 0x90D3
#endif
#ifndef GL_ATOMIC_COUNTER_BUFFER_BINDING
#define GL_ATOMIC_COUNTER_BUFFER_BINDING 0x92C1
#endif
enum { K_WORD = 0, K_BYTE = 1, K_HALF = 2 };
typedef struct { uint64_t off, stride, len, count; uint8_t kind; } Lay;
typedef struct {
    uint8_t *data, *kind;       /* the guest's bytes; per byte how the host gets it */
    uint64_t size;
    bool marked;                /* a byte is not K_WORD */
    unsigned epoch;             /* the host's copy was last known to match at this gpu_epoch */
    Lay seen[16];               /* layouts already marked since the data was given */
    unsigned nseen, nextseen;
} BBuf;
static BBuf **bbufs[2];         /* by buffer name, of the desktop and the ES share group */
static size_t nbbufs[2];
static unsigned gpu_epoch;      /* counts what may have written buffers on the host */

static BBuf *bb_get(QGL3 *g, GLuint name, bool make)
{
    unsigned t = g->cur && g->cur->es;
    if (!name) return NULL;
    if (name >= nbbufs[t]) {
        if (!make) return NULL;
        size_t n = nbbufs[t] ? nbbufs[t] : 256;
        while (n <= name) n *= 2;
        BBuf **nb = realloc(bbufs[t], n * sizeof *nb);
        if (!nb) return NULL;
        memset(nb + nbbufs[t], 0, (n - nbbufs[t]) * sizeof *nb);
        bbufs[t] = nb;
        nbbufs[t] = n;
    }
    if (!bbufs[t][name] && make)
        bbufs[t][name] = calloc(1, sizeof(BBuf));
    return bbufs[t][name];
}
static void bb_free(QGL3 *g, GLuint name)
{
    unsigned t = g->cur && g->cur->es;
    if (name && name < nbbufs[t] && bbufs[t][name]) {
        free(bbufs[t][name]->data);
        free(bbufs[t][name]->kind);
        free(bbufs[t][name]);
        bbufs[t][name] = NULL;
    }
}
/* the host's form of bytes [lo, hi) (also the guest's form of the host's bytes) */
static void bb_convert(const BBuf *b, const uint8_t *src, uint64_t base, uint64_t src_end, uint64_t lo, uint64_t hi, uint8_t *out)
{
    /* src holds the bytes [base, src_end); positions are of the whole buffer */
    for (uint64_t p = lo; p < hi; ) {
        if (!b->marked && !(p & 3) && p + 4 <= hi && p + 4 <= src_end) {
            uint32_t v;
            memcpy(&v, src + (p - base), 4);
            v = __builtin_bswap32(v);
            memcpy(out + (p - lo), &v, 4);
            p += 4;
            continue;
        }
        uint64_t q = p;
        switch (b->kind[p]) {
        case K_WORD: q = (p & ~(uint64_t)3) + 3 - (p & 3); break;
        case K_HALF: q = p ^ 1; break;
        default: break;
        }
        if (q < base || q >= src_end) q = p;
        out[p - lo] = src[q - base];
        p++;
    }
}
static GLenum binding_of(GLenum target)
{
    switch (target) {
    case GL_ARRAY_BUFFER: return GL_ARRAY_BUFFER_BINDING;
    case GL_ELEMENT_ARRAY_BUFFER: return GL_ELEMENT_ARRAY_BUFFER_BINDING;
    case GL_COPY_READ_BUFFER: return GL_COPY_READ_BUFFER_BINDING;
    case GL_COPY_WRITE_BUFFER: return GL_COPY_WRITE_BUFFER_BINDING;
    case GL_PIXEL_PACK_BUFFER: return GL_PIXEL_PACK_BUFFER_BINDING;
    case GL_PIXEL_UNPACK_BUFFER: return GL_PIXEL_UNPACK_BUFFER_BINDING;
    case GL_UNIFORM_BUFFER: return GL_UNIFORM_BUFFER_BINDING;
    case GL_TRANSFORM_FEEDBACK_BUFFER: return GL_TRANSFORM_FEEDBACK_BUFFER_BINDING;
    case GL_TEXTURE_BUFFER: return GL_TEXTURE_BUFFER_BINDING;
    case 0x8F3F: return GL_DRAW_INDIRECT_BUFFER_BINDING;      /* GL_DRAW_INDIRECT_BUFFER */
    case 0x90EE: return GL_DISPATCH_INDIRECT_BUFFER_BINDING;  /* GL_DISPATCH_INDIRECT_BUFFER */
    case 0x90D2: return GL_SHADER_STORAGE_BUFFER_BINDING;     /* GL_SHADER_STORAGE_BUFFER */
    case 0x92C0: return GL_ATOMIC_COUNTER_BUFFER_BINDING;     /* GL_ATOMIC_COUNTER_BUFFER */
    default: return 0;
    }
}
static GLuint bound_buffer(GLenum target)
{
    GLenum b = binding_of(target);
    GLint n = 0;
    if (b) glGetIntegerv(b, &n);
    return (GLuint)n;
}
/* the host's bytes [lo, hi) of buffer name back into the shadow */
static void bb_pull(QGL3 *g, BBuf *b, GLuint name, uint64_t lo, uint64_t hi)
{
    lo &= ~(uint64_t)3;
    hi = (hi + 3) & ~(uint64_t)3;
    if (hi > b->size) hi = b->size;
    if (lo >= hi) return;
    GLint old = 0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old);
    glBindBuffer(GL_COPY_READ_BUFFER, name);
    const uint8_t *m = glMapBufferRange(GL_COPY_READ_BUFFER, (GLintptr)lo, (GLsizeiptr)(hi - lo), GL_MAP_READ_BIT);
    if (m) {
        uint8_t *tmp = arena_alloc(g, (size_t)(hi - lo));
        if (tmp) {
            bb_convert(b, m, lo, hi, lo, hi, tmp);
            memcpy(b->data + lo, tmp, (size_t)(hi - lo));
        }
        glUnmapBuffer(GL_COPY_READ_BUFFER);
    }
    glBindBuffer(GL_COPY_READ_BUFFER, (GLuint)old);
}
static void bb_sync(QGL3 *g, BBuf *b, GLuint name)
{
    if (b->epoch != gpu_epoch) {
        bb_pull(g, b, name, 0, b->size);
        b->epoch = gpu_epoch;
    }
}
/* the shadow's bytes [lo, hi) to the host; target is bound to the buffer, or 0 */
static void bb_upload(QGL3 *g, BBuf *b, GLuint name, GLenum target, uint64_t lo, uint64_t hi)
{
    if (hi > b->size) hi = b->size;
    if (lo >= hi) return;
    uint8_t *tmp = arena_alloc(g, (size_t)(hi - lo));
    if (!tmp) return;
    bb_convert(b, b->data, 0, b->size, lo, hi, tmp);
    GLint old = 0;
    if (!target) {
        glGetIntegerv(GL_COPY_WRITE_BUFFER_BINDING, &old);
        glBindBuffer(GL_COPY_WRITE_BUFFER, name);
    }
    glBufferSubData(target ? target : GL_COPY_WRITE_BUFFER, (GLintptr)lo, (GLsizeiptr)(hi - lo), tmp);
    if (!target) glBindBuffer(GL_COPY_WRITE_BUFFER, (GLuint)old);
}
/* bytes the host reads in the form kind: count elements of len bytes stride apart from off (count 0:
 * as many as the buffer holds); upload: give the changed bytes to the host now */
static void bb_mark(QGL3 *g, GLuint name, uint64_t off, uint64_t stride, uint64_t len, uint64_t count, uint8_t kind, bool upload)
{
    BBuf *b = bb_get(g, name, false);
    if (!b || !b->size || !len || off >= b->size) return;
    if (kind == K_WORD && !b->marked) return;
    for (unsigned i = 0; i < b->nseen; i++) {
        const Lay *l = &b->seen[i];
        if (l->off == off && l->stride == stride && l->len == len && l->count == count && l->kind == kind) return;
    }
    Lay *l = &b->seen[b->nextseen];
    b->nextseen = (b->nextseen + 1) % 16;
    if (b->nseen < 16) b->nseen++;
    *l = (Lay){off, stride, len, count, kind};
    if (!b->kind) {
        b->kind = calloc(1, (size_t)b->size);
        if (!b->kind) return;
    }
    uint64_t n = count;
    if (!n) n = stride ? (b->size - off) / stride + 1 : 1;
    uint64_t lo = UINT64_MAX, hi = 0;
    bool synced = false;
    for (uint64_t v = 0; v < n; v++) {
        uint64_t s = off + v * stride, e2 = s + len;
        if (s >= b->size) break;
        if (e2 > b->size) e2 = b->size;
        for (uint64_t p = s; p < e2; p++) {
            if (b->kind[p] == kind) continue;
            if (!synced) {
                /* the host's copy may be newer: read it with the old marks first */
                if (upload) bb_sync(g, b, name);
                synced = true;
            }
            b->kind[p] = kind;
            if (p < lo) lo = p;
            if (p + 1 > hi) hi = p + 1;
        }
        if (!stride) break;
    }
    if (lo >= hi) return;
    /* bytes changed form: layouts seen before must be looked at again */
    Lay keep = *l;
    b->seen[0] = keep;
    b->nseen = b->nextseen = 1;
    if (kind != K_WORD) b->marked = true;
    if (upload) {
        /* whole words, so that a word that keeps K_WORD next to a changed byte is right too */
        lo &= ~(uint64_t)3;
        hi = (hi + 3) & ~(uint64_t)3;
        bb_upload(g, b, name, 0, lo, hi);
    }
}
static uint8_t kind_of_type(GLenum t)
{
    switch (t) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return K_BYTE;
    case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: case 0x8D61 /* GL_HALF_FLOAT_OES */:
    case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_5_5_5_1:
        return K_HALF;
    default: return K_WORD;
    }
}
static unsigned size_of_type(GLenum t)
{
    switch (kind_of_type(t)) {
    case K_BYTE: return 1;
    case K_HALF: return 2;
    default: return t == GL_DOUBLE ? 8 : 4;
    }
}

/* BufferData, BufferSubData, CopyBufferSubData of a CREATE_BE context */
static void be_buffer_data(QGL3 *g, GLenum target, uint64_t size, uint64_t ga, GLenum usage)
{
    GLuint name = bound_buffer(target);
    BBuf *b = name ? bb_get(g, name, true) : NULL;
    if (!b || size > ((uint64_t)1 << 32) || (ga && !guest_ok(g, ga, size))) {
        glBufferData(target, (GLsizeiptr)size, ga ? qgl3_raw(g, ga) : NULL, usage);
        return;
    }
    uint8_t *d = realloc(b->data, size ? (size_t)size : 1);
    if (!d) { raise_error(g, GL_OUT_OF_MEMORY); return; }
    b->data = d;
    free(b->kind);
    b->kind = NULL;
    b->size = size;
    b->marked = false;
    b->nseen = b->nextseen = 0;
    b->epoch = gpu_epoch;
    if (ga) memcpy(d, g->ram + ga, (size_t)size);
    else memset(d, 0, (size_t)size);
    uint8_t *tmp = ga && size ? arena_alloc(g, (size_t)size) : NULL;
    if (tmp) bb_convert(b, b->data, 0, size, 0, size, tmp);
    glBufferData(target, (GLsizeiptr)size, tmp, usage);
}
static void be_buffer_subdata(QGL3 *g, GLenum target, uint64_t off, uint64_t size, uint64_t ga)
{
    GLuint name = bound_buffer(target);
    BBuf *b = bb_get(g, name, false);
    if (!b || !guest_ok(g, ga, size) || off > b->size || size > b->size - off) {
        glBufferSubData(target, (GLintptr)off, (GLsizeiptr)size, qgl3_raw(g, ga));
        return;
    }
    /* whole words: the words at the ends are converted together with bytes outside the range,
     * which the host may have written since */
    uint64_t lo = off & ~(uint64_t)3, hi = (off + size + 3) & ~(uint64_t)3;
    if (b->epoch != gpu_epoch && (lo != off || hi != off + size))
        bb_pull(g, b, name, lo, hi);
    memcpy(b->data + off, g->ram + ga, (size_t)size);
    bb_upload(g, b, name, target, lo, hi);
}
static void be_copy_subdata(QGL3 *g, GLenum rt, GLenum wt, uint64_t ro, uint64_t wo, uint64_t size)
{
    GLuint rn = bound_buffer(rt), wn = bound_buffer(wt);
    BBuf *rb = bb_get(g, rn, false), *wb = bb_get(g, wn, false);
    glCopyBufferSubData(rt, wt, (GLintptr)ro, (GLintptr)wo, (GLsizeiptr)size);
    if (!wb || wo > wb->size || size > wb->size - wo) return;
    bool src_ok = rb && rb->epoch == gpu_epoch && ro <= rb->size && size <= rb->size - ro && rn != wn;
    if (src_ok) {
        memcpy(wb->data + wo, rb->data + ro, (size_t)size);
        /* the host copied the bytes in the source's form: give them again where the marks differ */
        bool same = !rb->marked && !wb->marked;
        if (!same && rb->kind && wb->kind && !(ro & 3) && !(wo & 3))
            same = !memcmp(rb->kind + ro, wb->kind + wo, (size_t)size);
        if (!same || (ro & 3) != (wo & 3))
            bb_upload(g, wb, wn, wt, wo & ~(uint64_t)3, (wo + size + 3) & ~(uint64_t)3);
    } else {
        /* the source's shadow may be old: the destination is read back when it is needed */
        gpu_epoch++;
    }
}

/* what a draw reads: attributes of the vertex array, and the indices */
static void be_before_draw(QGL3 *g, GLenum itype, uint64_t ioff, int64_t icount)
{
    Ctx *c = g->cur;
    for (GLint i = 0; i < c->max_attribs && i < 64; i++) {
        GLint on = 0, type = 0, size = 0, buf = 0;
        glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &on);
        if (!on) continue;
        glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_TYPE, &type);
        uint8_t k = kind_of_type((GLenum)type);
        if (k == K_WORD) {
            /* still marked from an earlier layout? then it must be given as words again */
            glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buf);
            BBuf *b = bb_get(g, (GLuint)buf, false);
            if (!b || !b->marked) continue;
        }
        glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_SIZE, &size);
        if (!buf) glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buf);
        if (!buf || !bb_get(g, (GLuint)buf, false)) continue;
        if (size == GL_BGRA) size = 4;
        uint64_t off, stride, len = (uint64_t)(size > 0 ? size : 4) * size_of_type((GLenum)type);
        if (c->es_minor >= 1) {
            GLint bi = 0, rel = 0;
            GLint64 boff = 0, bstride = 0;
            glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_BINDING, &bi);
            glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_RELATIVE_OFFSET, &rel);
            glGetInteger64i_v(GL_VERTEX_BINDING_OFFSET, (GLuint)bi, &boff);
            glGetInteger64i_v(GL_VERTEX_BINDING_STRIDE, (GLuint)bi, &bstride);
            off = (uint64_t)boff + (uint64_t)rel;
            stride = (uint64_t)bstride;
        } else {
            void *ptr = NULL;
            GLint st = 0;
            glGetVertexAttribPointerv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_POINTER, &ptr);
            glGetVertexAttribiv((GLuint)i, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &st);
            off = (uint64_t)(uintptr_t)ptr;
            stride = st ? (uint64_t)st : len;
        }
        bb_mark(g, (GLuint)buf, off, stride, len, 0, k, true);
    }
    if (itype) {
        GLint eb = 0;
        glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &eb);
        if (!eb) return;
        uint64_t es = size_of_type(itype);
        bb_mark(g, (GLuint)eb, ioff, es, es, icount > 0 ? (uint64_t)icount : 0, kind_of_type(itype), true);
    }
}

/* ---- pixels: an offset into the bound pixel buffer, or guest memory */
static const void *pix(QGL3 *g, uint64_t ga, bool pack)
{
    GLint pb = 0;
    glGetIntegerv(pack ? GL_PIXEL_PACK_BUFFER_BINDING : GL_PIXEL_UNPACK_BUFFER_BINDING, &pb);
    if (pb)
        return (const void *)(uintptr_t)ga;
    return qgl3_raw(g, ga);
}

/* An ES context has no swap-bytes pixel store: the door swaps texel data itself, element by element,
 * over all the bytes the transfer touches */
static unsigned px_comps(GLenum f)
{
    switch (f) {
    case GL_RG: case GL_RG_INTEGER: case 0x190A /* GL_LUMINANCE_ALPHA */: case GL_DEPTH_STENCIL: return 2;
    case GL_RGB: case GL_RGB_INTEGER: case GL_BGR: return 3;
    case GL_RGBA: case GL_RGBA_INTEGER: case GL_BGRA: return 4;
    default: return 1;
    }
}
/* bytes per pixel and per element (what is swapped) */
static void px_type(GLenum f, GLenum t, unsigned *psize, unsigned *es)
{
    switch (t) {
    case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_5_5_5_1:
        *psize = 2; *es = 2; return;
    case GL_UNSIGNED_INT_2_10_10_10_REV: case GL_UNSIGNED_INT_10F_11F_11F_REV: case GL_UNSIGNED_INT_5_9_9_9_REV:
    case GL_UNSIGNED_INT_24_8:
        *psize = 4; *es = 4; return;
    case GL_FLOAT_32_UNSIGNED_INT_24_8_REV:
        *psize = 8; *es = 4; return;
    default:
        *es = size_of_type(t);
        *psize = *es * px_comps(f);
        return;
    }
}
static uint64_t px_span(bool pack, int w, int h, int d, unsigned psize)
{
    GLint row = 0, img = 0, sp = 0, sr = 0, si = 0, al = 4;
    if (w <= 0 || h <= 0 || d <= 0) return 0;
    glGetIntegerv(pack ? GL_PACK_ROW_LENGTH : GL_UNPACK_ROW_LENGTH, &row);
    glGetIntegerv(pack ? GL_PACK_SKIP_PIXELS : GL_UNPACK_SKIP_PIXELS, &sp);
    glGetIntegerv(pack ? GL_PACK_SKIP_ROWS : GL_UNPACK_SKIP_ROWS, &sr);
    glGetIntegerv(pack ? GL_PACK_ALIGNMENT : GL_UNPACK_ALIGNMENT, &al);
    if (!pack && d > 1) {
        glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT, &img);
        glGetIntegerv(GL_UNPACK_SKIP_IMAGES, &si);
    }
    uint64_t rowpx = row > 0 ? (uint64_t)row : (uint64_t)w;
    uint64_t rb = rowpx * psize, a = al > 0 ? (uint64_t)al : 1;
    rb = (rb + a - 1) / a * a;
    uint64_t rows = img > 0 ? (uint64_t)img : (uint64_t)h;
    return ((uint64_t)(si + d - 1) * rows + (uint64_t)sr + (uint64_t)h - 1) * rb + ((uint64_t)sp + (uint64_t)w) * psize;
}
/* the texels of an upload: compressed is the size of compressed data, or 0 */
static const void *es_unpack(QGL3 *g, uint64_t ga, int w, int h, int d, GLenum f, GLenum t, uint64_t compressed)
{
    GLint pb = 0;
    unsigned psize = 1, es = 1;
    if (!compressed) px_type(f, t, &psize, &es);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &pb);
    if (pb) {
        if (g->cur->be) {
            uint64_t span = compressed ? compressed : px_span(false, w, h, d, psize);
            bb_mark(g, (GLuint)pb, ga, span, span, 1, compressed ? K_BYTE : es == 1 ? K_BYTE : es == 2 ? K_HALF : K_WORD, true);
        }
        return (const void *)(uintptr_t)ga;
    }
    if (!ga || compressed || es == 1) return qgl3_raw(g, ga);
    uint64_t span = px_span(false, w, h, d, psize);
    if (!guest_ok(g, ga, span)) return qgl3_raw(g, ga);
    uint8_t *tmp = arena_alloc(g, (size_t)span + 8);
    if (!tmp) return NULL;
    swap_copy(tmp, g->ram + ga, (size_t)span, es);
    return tmp;
}
#define UNPACK(p) pix(g, p, false)
#define PACK(p) ((void *)pix(g, p, true))
#define ESUP(p, w, h, d, f, t) (g->cur && g->cur->es ? es_unpack(g, p, w, h, d, f, t, 0) : UNPACK(p))
#define ESUPC(p, w, h, d, n) (g->cur && g->cur->es ? es_unpack(g, p, w, h, d, 0, 0, (uint64_t)(n) ? (uint64_t)(n) : 1) : UNPACK(p))
static void qgl3h_glTexImage1D(QGL3 *g, uint32_t t, int32_t l, int32_t i, int32_t w, int32_t b, uint32_t f, uint32_t ty, uint64_t p)
{ glTexImage1D(t, l, i, w, b, f, ty, UNPACK(p)); }
static void qgl3h_glTexImage2D(QGL3 *g, uint32_t t, int32_t l, int32_t i, int32_t w, int32_t h, int32_t b, uint32_t f, uint32_t ty, uint64_t p)
{ glTexImage2D(t, l, i, w, h, b, f, ty, ESUP(p, w, h, 1, f, ty)); }
static void qgl3h_glTexImage3D(QGL3 *g, uint32_t t, int32_t l, int32_t i, int32_t w, int32_t h, int32_t d, int32_t b, uint32_t f, uint32_t ty, uint64_t p)
{ glTexImage3D(t, l, i, w, h, d, b, f, ty, ESUP(p, w, h, d, f, ty)); }
static void qgl3h_glTexSubImage1D(QGL3 *g, uint32_t t, int32_t l, int32_t x, int32_t w, uint32_t f, uint32_t ty, uint64_t p)
{ glTexSubImage1D(t, l, x, w, f, ty, UNPACK(p)); }
static void qgl3h_glTexSubImage2D(QGL3 *g, uint32_t t, int32_t l, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t f, uint32_t ty, uint64_t p)
{ glTexSubImage2D(t, l, x, y, w, h, f, ty, ESUP(p, w, h, 1, f, ty)); }
static void qgl3h_glTexSubImage3D(QGL3 *g, uint32_t t, int32_t l, int32_t x, int32_t y, int32_t z, int32_t w, int32_t h, int32_t d, uint32_t f, uint32_t ty, uint64_t p)
{ glTexSubImage3D(t, l, x, y, z, w, h, d, f, ty, ESUP(p, w, h, d, f, ty)); }
static void qgl3h_glCompressedTexImage1D(QGL3 *g, uint32_t t, int32_t l, uint32_t i, int32_t w, int32_t b, int32_t n, uint64_t p)
{ glCompressedTexImage1D(t, l, i, w, b, n, UNPACK(p)); }
static void qgl3h_glCompressedTexImage2D(QGL3 *g, uint32_t t, int32_t l, uint32_t i, int32_t w, int32_t h, int32_t b, int32_t n, uint64_t p)
{ glCompressedTexImage2D(t, l, i, w, h, b, n, ESUPC(p, w, h, 1, n)); }
static void qgl3h_glCompressedTexImage3D(QGL3 *g, uint32_t t, int32_t l, uint32_t i, int32_t w, int32_t h, int32_t d, int32_t b, int32_t n, uint64_t p)
{ glCompressedTexImage3D(t, l, i, w, h, d, b, n, ESUPC(p, w, h, d, n)); }
static void qgl3h_glCompressedTexSubImage1D(QGL3 *g, uint32_t t, int32_t l, int32_t x, int32_t w, uint32_t f, int32_t n, uint64_t p)
{ glCompressedTexSubImage1D(t, l, x, w, f, n, UNPACK(p)); }
static void qgl3h_glCompressedTexSubImage2D(QGL3 *g, uint32_t t, int32_t l, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t f, int32_t n, uint64_t p)
{ glCompressedTexSubImage2D(t, l, x, y, w, h, f, n, ESUPC(p, w, h, 1, n)); }
static void qgl3h_glCompressedTexSubImage3D(QGL3 *g, uint32_t t, int32_t l, int32_t x, int32_t y, int32_t z, int32_t w, int32_t h, int32_t d, uint32_t f, int32_t n, uint64_t p)
{ glCompressedTexSubImage3D(t, l, x, y, z, w, h, d, f, n, ESUPC(p, w, h, d, n)); }
static void qgl3h_glReadPixels(QGL3 *g, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t f, uint32_t ty, uint64_t p)
{
    if (!g->cur || !g->cur->es) { glReadPixels(x, y, w, h, f, ty, PACK(p)); return; }
    unsigned psize, es;
    px_type(f, ty, &psize, &es);
    uint64_t span = px_span(true, w, h, 1, psize);
    GLint pb = 0;
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pb);
    if (pb) {
        if (g->cur->be) {
            BBuf *b = bb_get(g, (GLuint)pb, false);
            if (b) bb_sync(g, b, (GLuint)pb);
            bb_mark(g, (GLuint)pb, p, span, span, 1, es == 1 ? K_BYTE : es == 2 ? K_HALF : K_WORD, false);
        }
        glReadPixels(x, y, w, h, f, ty, (void *)(uintptr_t)p);
        gpu_epoch++;
        return;
    }
    if (es == 1 || !guest_ok(g, p, span)) { glReadPixels(x, y, w, h, f, ty, qgl3_raw(g, p)); return; }
    uint8_t *tmp = arena_alloc(g, (size_t)span + 8);
    if (!tmp) return;
    swap_copy(tmp, g->ram + p, (size_t)span, es);   /* the bytes between rows stay as they were */
    glReadPixels(x, y, w, h, f, ty, tmp);
    swap_copy(g->ram + p, tmp, (size_t)span, es);
}
static void qgl3h_glGetTexImage(QGL3 *g, uint32_t t, int32_t l, uint32_t f, uint32_t ty, uint64_t p)
{ glGetTexImage(t, l, f, ty, PACK(p)); }
static void qgl3h_glGetCompressedTexImage(QGL3 *g, uint32_t t, int32_t l, uint64_t p)
{ glGetCompressedTexImage(t, l, PACK(p)); }

/* ---- framebuffer 0 is the context's own */
static bool on_window(GLenum binding)
{
    GLint fb = 0;
    glGetIntegerv(binding, &fb);
    return G3.cur && (GLuint)fb == G3.cur->fbo;
}
static GLenum window_buffer(GLenum b)
{
    switch (b) {
    case GL_FRONT: case GL_BACK: case GL_FRONT_LEFT: case GL_BACK_LEFT: case GL_LEFT: case GL_FRONT_AND_BACK:
        return GL_COLOR_ATTACHMENT0;
    default:
        return b;
    }
}
static void qgl3h_glBindFramebuffer(QGL3 *g, uint32_t target, uint32_t fb)
{
    glBindFramebuffer(target, fb || !g->cur ? fb : g->cur->fbo);
}
static void qgl3h_glDrawBuffer(QGL3 *g, uint32_t b)
{
    GLenum x = on_window(GL_DRAW_FRAMEBUFFER_BINDING) ? window_buffer(b) : b;
    if (g->cur && g->cur->es) glDrawBuffers(1, &x);    /* ES has only this */
    else glDrawBuffer(x);
}
static void qgl3h_glReadBuffer(QGL3 *g, uint32_t b)
{
    (void)g;
    glReadBuffer(on_window(GL_READ_FRAMEBUFFER_BINDING) ? window_buffer(b) : b);
}
static void qgl3h_glDrawBuffers(QGL3 *g, int32_t n, uint64_t ga)
{
    GLenum b[16];
    if (n < 0 || n > 16 || !guest_ok(g, ga, (uint64_t)n * 4)) { raise_error(g, GL_INVALID_VALUE); return; }
    bool win = on_window(GL_DRAW_FRAMEBUFFER_BINDING);
    for (int32_t i = 0; i < n; i++) {
        b[i] = R32(g->ram + ga + (uint64_t)i * 4);
        if (win) b[i] = window_buffer(b[i]);
    }
    glDrawBuffers(n, b);
}

/* ---- extensions: only those whose calls the door carries (or that bring none). A program that
 * found GL_ARB_texture_storage in the list would call glTexStorage2D, which it cannot have. */
static const char *const carried_ext[] = {
    "GL_ARB_blend_func_extended", "GL_ARB_color_buffer_float", "GL_ARB_depth_buffer_float", "GL_ARB_depth_clamp",
    "GL_ARB_depth_texture", "GL_ARB_draw_buffers", "GL_ARB_draw_elements_base_vertex", "GL_ARB_draw_instanced",
    "GL_ARB_explicit_attrib_location", "GL_ARB_fragment_coord_conventions", "GL_ARB_framebuffer_object",
    "GL_ARB_framebuffer_sRGB", "GL_ARB_half_float_pixel", "GL_ARB_half_float_vertex", "GL_ARB_instanced_arrays",
    "GL_ARB_occlusion_query", "GL_ARB_occlusion_query2", "GL_ARB_pixel_buffer_object", "GL_ARB_provoking_vertex",
    "GL_ARB_sampler_objects", "GL_ARB_seamless_cube_map", "GL_ARB_shader_bit_encoding", "GL_ARB_shader_texture_lod",
    "GL_ARB_sync", "GL_ARB_texture_float", "GL_ARB_texture_multisample", "GL_ARB_texture_non_power_of_two",
    "GL_ARB_texture_rectangle", "GL_ARB_texture_rg", "GL_ARB_texture_rgb10_a2ui", "GL_ARB_texture_swizzle",
    "GL_ARB_timer_query", "GL_ARB_uniform_buffer_object", "GL_ARB_vertex_array_bgra", "GL_ARB_vertex_array_object",
    "GL_ARB_vertex_type_2_10_10_10_rev", "GL_EXT_bgra", "GL_EXT_framebuffer_blit", "GL_EXT_framebuffer_multisample",
    "GL_EXT_packed_depth_stencil", "GL_EXT_packed_float", "GL_EXT_texture_compression_rgtc",
    "GL_EXT_texture_compression_s3tc", "GL_EXT_texture_filter_anisotropic", "GL_EXT_texture_integer",
    "GL_EXT_texture_shared_exponent", "GL_EXT_texture_snorm", "GL_EXT_texture_sRGB", "GL_EXT_texture_swizzle",
    "GL_ARB_texture_compression_rgtc",
    /* only a texture parameter, no calls: OBS Studio (PawCast, tools/obs) requires it */
    "GL_EXT_texture_sRGB_decode",
};
/* of an ES context: those that bring no calls */
static const char *const carried_ext_es[] = {
    "GL_EXT_color_buffer_float", "GL_EXT_color_buffer_half_float", "GL_EXT_float_blend",
    "GL_EXT_texture_filter_anisotropic", "GL_OES_texture_float_linear", "GL_OES_texture_half_float_linear",
    "GL_EXT_texture_compression_s3tc", "GL_EXT_texture_compression_rgtc", "GL_EXT_texture_compression_bptc",
    "GL_KHR_texture_compression_astc_ldr", "GL_OES_texture_compression_astc", "GL_EXT_texture_norm16",
    "GL_OES_texture_stencil8", "GL_EXT_texture_format_BGRA8888", "GL_EXT_sRGB_write_control",
    "GL_OES_element_index_uint", "GL_OES_depth_texture", "GL_OES_rgb8_rgba8", "GL_OES_standard_derivatives",
    "GL_EXT_shader_texture_lod", "GL_OES_texture_npot", "GL_EXT_texture_sRGB_decode",
    "GL_OES_shader_image_atomic", "GL_OES_texture_storage_multisample_2d_array", "GL_EXT_texture_border_clamp",
    "GL_OES_sample_variables", "GL_OES_shader_multisample_interpolation", "GL_EXT_shader_framebuffer_fetch",
};
static const char **ext_list[2];
static GLint ext_n[2] = {-1, -1};
static void ext_build(void)
{
    unsigned t = G3.cur && G3.cur->es;
    if (ext_n[t] >= 0) return;
    const char *const *carried = t ? carried_ext_es : carried_ext;
    size_t ncarried = t ? sizeof carried_ext_es / sizeof *carried_ext_es : sizeof carried_ext / sizeof *carried_ext;
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    ext_list[t] = calloc(n > 0 ? (size_t)n : 1, sizeof *ext_list[t]);
    ext_n[t] = 0;
    for (GLint i = 0; i < n; i++) {
        const char *e = (const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i);
        for (size_t k = 0; e && k < ncarried; k++)
            if (!strcmp(e, carried[k])) { ext_list[t][ext_n[t]++] = e; break; }
    }
}

/* ---- state: what the guest must see differently, then the host's answer */
static bool own_state(QGL3 *g, uint32_t pname, int64_t *v)
{
    Ctx *c = g->cur;
    GLint x = 0;
    if (!c) return false;
    switch (pname) {
    case GL_DRAW_FRAMEBUFFER_BINDING: case GL_READ_FRAMEBUFFER_BINDING:
        glGetIntegerv(pname, &x);
        *v = (GLuint)x == c->fbo ? 0 : x;
        return true;
    case GL_DRAW_BUFFER: case GL_DRAW_BUFFER0: case GL_READ_BUFFER:
        if (!on_window(pname == GL_READ_BUFFER ? GL_READ_FRAMEBUFFER_BINDING : GL_DRAW_FRAMEBUFFER_BINDING))
            return false;
        glGetIntegerv(pname, &x);
        *v = x == GL_COLOR_ATTACHMENT0 ? GL_BACK : x;
        return true;
    case GL_UNPACK_SWAP_BYTES: case GL_PACK_SWAP_BYTES:
        *v = 0;
        return true;
    case GL_DOUBLEBUFFER:
        *v = 1;
        return true;
    case GL_NUM_EXTENSIONS:
        ext_build();
        *v = ext_n[c->es];
        return true;
    default:
        return false;
    }
}
static unsigned state_count(uint32_t pname)
{
    GLint n = 0;
    switch (pname) {
    case GL_COMPRESSED_TEXTURE_FORMATS:
        glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &n);
        return n > 0 ? (unsigned)n : 1;
    case GL_VIEWPORT: case GL_SCISSOR_BOX: case GL_COLOR_WRITEMASK: case GL_COLOR_CLEAR_VALUE: case GL_BLEND_COLOR:
        return 4;
    case GL_DEPTH_RANGE: case GL_MAX_VIEWPORT_DIMS: case GL_ALIASED_LINE_WIDTH_RANGE: case GL_SMOOTH_LINE_WIDTH_RANGE:
    case GL_POINT_SIZE_RANGE:
        return 2;
    default:
        return qgl_pn(pname);
    }
}
/* kind: 0 int, 1 float, 2 double, 3 boolean, 4 int64; indexed when idx >= 0 */
static void get_state(QGL3 *g, uint32_t pname, int64_t idx, uint64_t ga, int kind)
{
    static const unsigned es_of[5] = {4, 4, 8, 1, 8};
    unsigned es = es_of[kind];
    int64_t own;
    if (idx < 0 && own_state(g, pname, &own)) {
        if (!guest_ok(g, ga, es)) return;
        uint8_t *p = g->ram + ga;
        if (kind == 0) W32(p, (uint32_t)(int32_t)own);
        else if (kind == 1) { float f = (float)own; uint32_t u; memcpy(&u, &f, 4); W32(p, u); }
        else if (kind == 2) { double d = (double)own; uint64_t u; memcpy(&u, &d, 8); u = __builtin_bswap64(u); memcpy(p, &u, 8); }
        else if (kind == 3) *p = own != 0;
        else { uint64_t u = __builtin_bswap64((uint64_t)own); memcpy(p, &u, 8); }
        return;
    }
    unsigned n = idx < 0 ? state_count(pname) : (pname == GL_VIEWPORT || pname == GL_SCISSOR_BOX || pname == GL_COLOR_WRITEMASK ? 4 : 1);
    uint8_t *tmp = arena_alloc(g, (size_t)n * 8 + 128);
    if (!tmp) return;
    memset(tmp, 0, (size_t)n * 8 + 128);
    GLuint i = (GLuint)idx;
    switch (kind) {
    case 0: if (idx < 0) glGetIntegerv(pname, (GLint *)tmp); else glGetIntegeri_v(pname, i, (GLint *)tmp); break;
    case 1: glGetFloatv(pname, (GLfloat *)tmp); break;
    case 2: glGetDoublev(pname, (GLdouble *)tmp); break;
    case 3: if (idx < 0) glGetBooleanv(pname, (GLboolean *)tmp); else glGetBooleani_v(pname, i, (GLboolean *)tmp); break;
    default: if (idx < 0) glGetInteger64v(pname, (GLint64 *)tmp); else glGetInteger64i_v(pname, i, (GLint64 *)tmp); break;
    }
    qgl3_out_done(g, ga, tmp, n, es);
}
static void qgl3h_glGetIntegerv(QGL3 *g, uint32_t p, uint64_t a) { get_state(g, p, -1, a, 0); }
static void qgl3h_glGetFloatv(QGL3 *g, uint32_t p, uint64_t a) { get_state(g, p, -1, a, 1); }
static void qgl3h_glGetDoublev(QGL3 *g, uint32_t p, uint64_t a) { get_state(g, p, -1, a, 2); }
static void qgl3h_glGetBooleanv(QGL3 *g, uint32_t p, uint64_t a) { get_state(g, p, -1, a, 3); }
static void qgl3h_glGetInteger64v(QGL3 *g, uint32_t p, uint64_t a) { get_state(g, p, -1, a, 4); }
static void qgl3h_glGetIntegeri_v(QGL3 *g, uint32_t p, uint32_t i, uint64_t a) { get_state(g, p, i, a, 0); }
static void qgl3h_glGetBooleani_v(QGL3 *g, uint32_t p, uint32_t i, uint64_t a) { get_state(g, p, i, a, 3); }
static void qgl3h_glGetInteger64i_v(QGL3 *g, uint32_t p, uint32_t i, uint64_t a) { get_state(g, p, i, a, 4); }

/* ---- native contexts */
#if defined(__APPLE__)
static QglNative native_create(QglNative share)
{
    CGLPixelFormatAttribute at[] = {kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
                                    kCGLPFAAccelerated, kCGLPFAColorSize, 24, kCGLPFAAlphaSize, 8, 0};
    CGLPixelFormatObj pf;
    GLint npf = 0;
    if (CGLChoosePixelFormat(at, &pf, &npf) != kCGLNoError || !pf) {
        fprintf(stderr, "[QRX-GL3] no OpenGL core pixel format\n");
        return NULL;
    }
    CGLContextObj c = NULL;
    CGLError e = CGLCreateContext(pf, share, &c);
    CGLReleasePixelFormat(pf);
    if (e != kCGLNoError) {
        fprintf(stderr, "[QRX-GL3] CGLCreateContext: %d\n", e);
        return NULL;
    }
    return c;
}
/* the Mac's OpenGL has no ES contexts */
static QglNative native_create_es(QglNative share, int *minor) { (void)share; (void)minor; return NULL; }
static void native_current(QglNative c, bool es) { (void)es; CGLSetCurrentContext(c); }
static void native_destroy(QglNative c) { CGLDestroyContext(c); }
#else
static EGLDisplay dpy = EGL_NO_DISPLAY;
static EGLConfig cfg, cfg_es;
static bool have_cfg, have_cfg_es;
static int cur_api = -1;        /* 0 desktop, 1 ES: what the thread's current context is */
static bool egl_init(void)
{
    if (dpy != EGL_NO_DISPLAY) return true;
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay d = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
    EGLint major, minor, n = 0;
    if (d == EGL_NO_DISPLAY || !eglInitialize(d, &major, &minor)) {
        d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (d == EGL_NO_DISPLAY || !eglInitialize(d, &major, &minor)) {
            fprintf(stderr, "[QRX-GL3] no EGL display\n");
            return false;
        }
    }
    /* desktop OpenGL and OpenGL ES 3 (a Raspberry Pi 4 has ES 3.1 but desktop OpenGL 2.1 only) */
    const EGLint at[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, 0, EGL_NONE};
    have_cfg = eglChooseConfig(d, at, &cfg, 1, &n) && n >= 1;
    const EGLint at_es[] = {EGL_RENDERABLE_TYPE, 0x40 /* EGL_OPENGL_ES3_BIT */, EGL_SURFACE_TYPE, 0, EGL_NONE};
    n = 0;
    have_cfg_es = eglChooseConfig(d, at_es, &cfg_es, 1, &n) && n >= 1;
    if (!have_cfg && !have_cfg_es) {
        fprintf(stderr, "[QRX-GL3] no EGL config for OpenGL or OpenGL ES 3\n");
        return false;
    }
    dpy = d;
    return true;
}
static QglNative native_create(QglNative share)
{
    if (!egl_init() || !have_cfg) return NULL;
    if (!eglBindAPI(EGL_OPENGL_API)) {
        fprintf(stderr, "[QRX-GL3] EGL has no desktop OpenGL\n");
        return NULL;
    }
    const EGLint at[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                         EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    EGLContext c = eglCreateContext(dpy, cfg, share ? share : EGL_NO_CONTEXT, at);
    if (c == EGL_NO_CONTEXT) {
        fprintf(stderr, "[QRX-GL3] eglCreateContext (3.3 core): 0x%x\n", eglGetError());
        return NULL;
    }
    return c;
}
/* OpenGL ES 3.1, else 3.0 */
static QglNative native_create_es(QglNative share, int *minor)
{
    if (!egl_init() || !have_cfg_es) return NULL;
    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        fprintf(stderr, "[QRX-GL3] EGL has no OpenGL ES\n");
        return NULL;
    }
    EGLContext c = EGL_NO_CONTEXT;
    for (int m = 1; m >= 0 && c == EGL_NO_CONTEXT; m--) {
        const EGLint at[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, m, EGL_NONE};
        c = eglCreateContext(dpy, cfg_es, share ? share : EGL_NO_CONTEXT, at);
        *minor = m;
    }
    if (c == EGL_NO_CONTEXT)
        fprintf(stderr, "[QRX-GL3] eglCreateContext (ES 3): 0x%x\n", eglGetError());
    eglBindAPI(EGL_OPENGL_API);
    return c == EGL_NO_CONTEXT ? NULL : c;
}
/* EGL keeps a current context per client API: the other API's one is let go first */
static void native_current(QglNative c, bool es)
{
    if (dpy == EGL_NO_DISPLAY) return;
    int api = c ? (int)es : -1;
    if (cur_api >= 0 && cur_api != api) {
        eglBindAPI(cur_api ? EGL_OPENGL_ES_API : EGL_OPENGL_API);
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
    if (c) {
        eglBindAPI(es ? EGL_OPENGL_ES_API : EGL_OPENGL_API);
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, c);
    }
    cur_api = api;
}
static void native_destroy(QglNative c) { eglDestroyContext(dpy, c); }
#endif

static void make_current(QGL3 *g, Ctx *c)
{
    if (g->cur == c) return;
    native_current(c ? c->nat : NULL, c && c->es);
    g->cur = c;
}

static bool fbo_size(Ctx *c, int w, int h)
{
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > 16384 || h > 16384) return false;
    if (c->fbo && c->w == w && c->h == h) return true;
    if (!c->fbo) {
        glGenFramebuffers(1, &c->fbo);
        glGenRenderbuffers(1, &c->rb_color);
        glGenRenderbuffers(1, &c->rb_depth);
    }
    GLint old_rb = 0, old_draw = 0, old_read = 0;
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &old_rb);
    glBindRenderbuffer(GL_RENDERBUFFER, c->rb_color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, c->rb_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, (GLuint)old_rb);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &old_draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old_read);
    glBindFramebuffer(GL_FRAMEBUFFER, c->fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, c->rb_color);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, c->rb_depth);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE)
        fprintf(stderr, "[QRX-GL3] window framebuffer %dx%d incomplete: 0x%x\n", w, h, st);
    if (!c->started) {
        /* a new context starts on its window, as a drawable would */
        c->started = true;
        GLenum att = GL_COLOR_ATTACHMENT0;
        glDrawBuffers(1, &att);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        if (!c->es) {
            /* ES has no swap-bytes store: the door swaps texels itself there */
            glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_TRUE);
            glPixelStorei(GL_PACK_SWAP_BYTES, GL_TRUE);
        }
    } else {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)old_draw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)old_read);
    }
    c->w = w;
    c->h = h;
    return st == GL_FRAMEBUFFER_COMPLETE;
}
/* OP_RESIZE: the first size sets the viewport and scissor box, as a drawable's first use would */
static bool op_resize(Ctx *c, int w, int h)
{
    bool ok = fbo_size(c, w, h);
    if (ok && !c->sized) {
        c->sized = true;
        glViewport(0, 0, c->w, c->h);
        glScissor(0, 0, c->w, c->h);
    }
    return ok;
}

static uint32_t op_create(QGL3 *g, uint32_t share, uint32_t flags)
{
    unsigned i;
    bool es = flags & CREATE_ES;
    for (i = 1; i < MAX_CTX && g->ctx[i].used; i++) {}
    if (i == MAX_CTX) return 0;
    bool sh_ok = share && share < MAX_CTX && g->ctx[share].used && g->ctx[share].es == es;
    QglNative sh = sh_ok ? g->ctx[share].nat : es ? g->share_es : g->share;
    int minor = 3;
    QglNative n = es ? native_create_es(sh, &minor) : native_create(sh);
    if (!n) return 0;
    if (es && !g->share_es) g->share_es = n;
    if (!es && !g->share) g->share = n;
    Ctx *c = &g->ctx[i];
    memset(c, 0, sizeof *c);
    c->used = true;
    c->nat = n;
    c->es = es;
    c->be = (flags & CREATE_BE) != 0;
    c->es_minor = es ? minor : 0;
    g->cur = NULL;
    make_current(g, c);
    if (!g->resolved) {
        /* the entry points of Mesa and of the Mac's OpenGL serve every API */
        qgl3_resolve();
        g->resolved = true;
    }
    glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &c->max_attribs);
    fbo_size(c, 1, 1);
    return i;
}

static void op_destroy(QGL3 *g, uint32_t id)
{
    if (!id || id >= MAX_CTX || !g->ctx[id].used) return;
    Ctx *c = &g->ctx[id];
    g->cur = NULL;
    make_current(g, c);
    glDeleteFramebuffers(1, &c->fbo);
    glDeleteRenderbuffers(1, &c->rb_color);
    glDeleteRenderbuffers(1, &c->rb_depth);
    make_current(g, NULL);
    if (c->nat != g->share && c->nat != g->share_es)
        native_destroy(c->nat);
    memset(c, 0, sizeof *c);
}

/* QRX_GL3_CAPTURE=path: every read frame as path.NNNN (PPM), up to QRX_GL3_CAPTURE_MAX (50) */
static void capture_frame(QGL3 *g, uint64_t src, uint32_t bpr, int w, int h)
{
    static unsigned n;
    const char *path = getenv("QRX_GL3_CAPTURE");
    const char *mx = getenv("QRX_GL3_CAPTURE_MAX");
    if (!path || n >= (mx ? (unsigned)atoi(mx) : 50u))
        return;
    char name[1024];
    snprintf(name, sizeof name, "%s.%04u", path, n++);
    FILE *f = fopen(name, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++) {
        const uint8_t *row = g->ram + src + (uint64_t)y * bpr;
        for (int x = 0; x < w; x++)
            fwrite(row + x * 4 + 1, 1, 3, f);
    }
    fclose(f);
}

/* the window's frame into guest memory, top row first, A R G B bytes (order 0) or B G R A (1);
 * the guest's state is kept */
static void op_readframe(QGL3 *g, uint64_t dst, uint32_t bpr, int w, int h, uint32_t order)
{
    Ctx *c = g->cur;
    if (!c || w <= 0 || h <= 0 || w > c->w || h > c->h || bpr < (uint32_t)w * 4) return;
    if (!guest_ok(g, dst, (uint64_t)bpr * (uint64_t)(h - 1) + (uint64_t)w * 4)) return;
    GLint read_fb = 0, read_buf = 0, align, row, skip_r, skip_p, pack_buf = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fb);
    glGetIntegerv(GL_READ_BUFFER, &read_buf);
    glGetIntegerv(GL_PACK_ALIGNMENT, &align);
    glGetIntegerv(GL_PACK_ROW_LENGTH, &row);
    glGetIntegerv(GL_PACK_SKIP_ROWS, &skip_r);
    glGetIntegerv(GL_PACK_SKIP_PIXELS, &skip_p);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack_buf);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, c->fbo);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
    if (!c->es) glPixelStorei(GL_PACK_SWAP_BYTES, GL_FALSE);
    if (pack_buf) glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    uint8_t *tmp = arena_alloc(g, (size_t)w * (size_t)h * 4);
    if (tmp && c->es) {
        /* ES reads R G B A bytes only */
        glReadPixels(0, c->h - h, w, h, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
        for (size_t k = 0, nb = (size_t)w * (size_t)h * 4; k < nb; k += 4) {
            uint8_t r = tmp[k], gg = tmp[k + 1], b = tmp[k + 2], al = tmp[k + 3];
            if (order) { tmp[k] = b; tmp[k + 1] = gg; tmp[k + 2] = r; tmp[k + 3] = al; }
            else { tmp[k] = al; tmp[k + 1] = r; tmp[k + 2] = gg; tmp[k + 3] = b; }
        }
    } else if (tmp) {
        /* BGRA with 8_8_8_8 is A R G B in memory on a little-endian host, with bytes B G R A */
        glReadPixels(0, c->h - h, w, h, GL_BGRA, order ? GL_UNSIGNED_BYTE : GL_UNSIGNED_INT_8_8_8_8, tmp);
    }
    if (tmp) {
        for (int y = 0; y < h; y++)
            memcpy(g->ram + dst + (uint64_t)y * bpr, tmp + (size_t)(h - 1 - y) * (size_t)w * 4, (size_t)w * 4);
        if (!order) capture_frame(g, dst, bpr, w, h);
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read_fb);
    glReadBuffer((GLenum)read_buf);
    glPixelStorei(GL_PACK_ALIGNMENT, align);
    glPixelStorei(GL_PACK_ROW_LENGTH, row);
    glPixelStorei(GL_PACK_SKIP_ROWS, skip_r);
    glPixelStorei(GL_PACK_SKIP_PIXELS, skip_p);
    if (!c->es) glPixelStorei(GL_PACK_SWAP_BYTES, GL_TRUE);
    if (pack_buf) glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pack_buf);
}

/* bytes [off, off + len) of buffer name into guest memory at dst, in the guest's form for a CREATE_BE
 * context: how a program maps a buffer for reading */
static void op_bufread(QGL3 *g, GLuint name, uint64_t off, uint64_t len, uint64_t dst)
{
    if (!len || !guest_ok(g, dst, len)) return;
    BBuf *b = g->cur->be ? bb_get(g, name, false) : NULL;
    if (b && (off > b->size || len > b->size - off)) { raise_error(g, GL_INVALID_VALUE); return; }
    if (b && b->epoch == gpu_epoch) {
        memcpy(g->ram + dst, b->data + off, (size_t)len);
        return;
    }
    if (b) {
        /* the whole buffer: the shadow is the host's copy again */
        bb_pull(g, b, name, 0, b->size);
        b->epoch = gpu_epoch;
        memcpy(g->ram + dst, b->data + off, (size_t)len);
        return;
    }
    GLint old = 0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old);
    glBindBuffer(GL_COPY_READ_BUFFER, name);
    const void *m = glMapBufferRange(GL_COPY_READ_BUFFER, (GLintptr)off, (GLsizeiptr)len, GL_MAP_READ_BIT);
    if (m) {
        memcpy(g->ram + dst, m, (size_t)len);
        glUnmapBuffer(GL_COPY_READ_BUFFER);
    } else {
        raise_error(g, GL_INVALID_OPERATION);
    }
    glBindBuffer(GL_COPY_READ_BUFFER, (GLuint)old);
}

/* glGetString (index 0xFFFFFFFF) and glGetStringi: the length, the text into dst if it fits */
static uint32_t op_getstring(QGL3 *g, uint32_t name, uint32_t index, uint64_t dst, uint32_t size)
{
    const char *s;
    if (name == GL_EXTENSIONS && index != 0xFFFFFFFFu) {
        ext_build();
        unsigned t = g->cur && g->cur->es;
        s = (GLint)index < ext_n[t] ? ext_list[t][index] : NULL;
    } else {
        s = index == 0xFFFFFFFFu ? (const char *)glGetString(name) : (const char *)glGetStringi(name, index);
    }
    if (!s) { glGetError(); return 0xFFFFFFFFu; }
    size_t len = strlen(s);
    if (size && guest_ok(g, dst, size)) {
        size_t n = len < size - 1 ? len : size - 1;
        memcpy(g->ram + dst, s, n);
        g->ram[dst + n] = 0;
    }
    return (uint32_t)len;
}

static void run_op(QGL3 *g, unsigned id, const uint8_t *a, const uint8_t *end)
{
    size_t n = (size_t)(end - a);
    switch (id) {
    case OP_CREATE: if (n >= 4) g->ret = op_create(g, R32(a), n >= 8 ? R32(a + 4) : 0); break;
    case OP_BUFREAD: if (n >= 28 && g->cur) op_bufread(g, R32(a), R64(a + 4), R64(a + 12), R64(a + 20)); break;
    case OP_DESTROY: if (n >= 4) op_destroy(g, R32(a)); break;
    case OP_RESIZE: if (n >= 8 && g->cur) g->ret = op_resize(g->cur, (int)R32(a), (int)R32(a + 4)); break;
    case OP_READFRAME: if (n >= 20) op_readframe(g, R64(a), R32(a + 8), (int)R32(a + 12), (int)R32(a + 16), n >= 24 ? R32(a + 20) : 0); break;
    case OP_GETSTRING: if (n >= 20 && g->cur) g->ret = op_getstring(g, R32(a), R32(a + 4), R64(a + 8), R32(a + 16)); break;
    case OP_SHADERSOURCE:
        if (n >= 8 && g->cur) {
            uint32_t len = R32(a + 4);
            if (len <= n - 8) {
                const GLchar *s = (const GLchar *)(a + 8);
                GLint l = (GLint)len;
                glShaderSource(R32(a), 1, &s, &l);
            }
        }
        break;
    case OP_GETERROR:
        if (g->cur) {
            uint32_t e = glGetError();
            g->ret = g->error ? g->error : e;
            g->error = 0;
        }
        break;
    default: qgl3_bad_id(g, id); break;
    }
}

/* calls an ES context, or one with big-endian buffers, takes differently; true: done here */
enum {
    ID_ClearDepth = 33, ID_DepthRange = 62, ID_DrawArrays = 64, ID_DrawElements = 65, ID_DrawRangeElements = 78,
    ID_DeleteBuffers = 109, ID_BufferData = 112, ID_BufferSubData = 113, ID_EndTransformFeedback = 225,
    ID_DrawArraysInstanced = 302, ID_DrawElementsInstanced = 303, ID_CopyBufferSubData = 306,
    ID_DrawElementsBaseVertex = 314, ID_DrawRangeElementsBaseVertex = 315, ID_DrawElementsInstancedBaseVertex = 316,
    ID_DrawArraysIndirect = 361, ID_DrawElementsIndirect = 362, ID_DispatchCompute = 421, ID_DispatchComputeIndirect = 422,
};
static bool es_call(QGL3 *g, unsigned id, const uint8_t *a, const uint8_t *e)
{
    size_t n = (size_t)(e - a);
    switch (id) {
    case ID_ClearDepth: if (n >= 8) p_glClearDepthf((float)RD(a)); return true;
    case ID_DepthRange: if (n >= 16) p_glDepthRangef((float)RD(a), (float)RD(a + 8)); return true;
    case ID_DispatchCompute: case ID_DispatchComputeIndirect: case ID_EndTransformFeedback:
        /* may write buffers: their shadows are read back before they are converted again */
        qgl3_dispatch(g, id, a, e);
        gpu_epoch++;
        return true;
    default: break;
    }
    if (!g->cur->be) return false;
    switch (id) {
    case ID_BufferData: if (n >= 24) be_buffer_data(g, R32(a), R64(a + 4), R64(a + 12), R32(a + 20)); return true;
    case ID_BufferSubData: if (n >= 28) be_buffer_subdata(g, R32(a), R64(a + 4), R64(a + 12), R64(a + 20)); return true;
    case ID_CopyBufferSubData: if (n >= 32) be_copy_subdata(g, R32(a), R32(a + 4), R64(a + 8), R64(a + 16), R64(a + 24)); return true;
    case ID_DeleteBuffers: {
        int32_t cnt = (int32_t)R32(a);
        const uint8_t *in = a + 12;
        if (n >= 16 && cnt > 0 && R32(in) != 0xFFFFFFFFu && (size_t)cnt * 4 <= (size_t)(e - in - 4))
            for (int32_t k = 0; k < cnt; k++) bb_free(g, R32(in + 4 + (size_t)k * 4));
        return false;
    }
    case ID_DrawArrays: case ID_DrawArraysInstanced: case ID_DrawArraysIndirect:
        be_before_draw(g, 0, 0, 0);
        return false;
    case ID_DrawElements: case ID_DrawElementsInstanced: case ID_DrawElementsBaseVertex: case ID_DrawElementsInstancedBaseVertex:
        if (n >= 20) be_before_draw(g, R32(a + 8), R64(a + 12), (int32_t)R32(a + 4));
        return false;
    case ID_DrawRangeElements: case ID_DrawRangeElementsBaseVertex:
        if (n >= 28) be_before_draw(g, R32(a + 16), R64(a + 20), (int32_t)R32(a + 12));
        return false;
    case ID_DrawElementsIndirect:
        /* where the indices are is in the command: all of the index buffer */
        if (n >= 8) be_before_draw(g, R32(a + 4), 0, 0);
        return false;
    default:
        return false;
    }
}

/* QRX_GL3_TRACE=n: the first n calls on stderr */
static void run_stream(QGL3 *g, uint8_t *q)
{
    g->ret = 0;
    uint64_t addr = ((uint64_t)R32(q + 16) << 32) | R32(q + 20);
    uint32_t bytes = R32(q + 24), ctx = R32(q + 28);
    if (R32(q + 12) != 1 || !guest_ok(g, addr, bytes))
        return;
    if (ctx && ctx < MAX_CTX && g->ctx[ctx].used)
        make_current(g, &g->ctx[ctx]);
    const uint8_t *p = g->ram + addr, *end = p + bytes;
    static long trace = -1;
    if (trace < 0) { const char *t = getenv("QRX_GL3_TRACE"); trace = t ? atol(t) : 0; }
    g->streams++;
    while (p + 4 <= end) {
        uint32_t h = R32(p);
        unsigned id = h >> 20, nw = h & 0xFFFFFu;
        const uint8_t *a = p + 4, *e = a + (size_t)nw * 4;
        if (e > end)
            break;
        g->arena_used = 0;
        g->calls++;
        if (trace > 0) {
            trace--;
            fprintf(stderr, "[GL3] %s", id >= 16 && id < QGL3_NFUNCS && qgl3_id_names[id] ? qgl3_id_names[id] : "op");
            for (unsigned i = 0; i < nw && i < 8; i++) fprintf(stderr, " %x", R32(a + i * 4));
            fprintf(stderr, "\n");
        }
        if (id < 16)
            run_op(g, id, a, e);
        else if (g->cur && g->ctx[ctx].used && g->cur == &g->ctx[ctx]) {
            if (!g->cur->es || !es_call(g, id, a, e))
                qgl3_dispatch(g, id, a, e);
        }
        else
            raise_error(g, GL_INVALID_OPERATION);
        p = e;
    }
    g->arena_used = 0;
    W32(q + 32, (uint32_t)(g->ret >> 32));
    W32(q + 36, (uint32_t)g->ret);
}

/* ---- the GL thread */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER, done = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t callers = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *pending;
static int probe_state;      /* 0 not yet, 1 probed */
static bool have_core, have_es;  /* a 3.3 core context, an ES 3 context can be made */
static bool probe_ask;

static void *gl_thread(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&lock);
    for (;;) {
        while (!pending && !probe_ask)
            pthread_cond_wait(&wake, &lock);
        if (probe_ask) {
            /* kept: they become the share groups of every context */
            QglNative n = native_create(NULL);
            int minor = 0;
            if (n) G3.share = n;
            have_core = n != NULL;
            n = native_create_es(NULL, &minor);
            if (n) G3.share_es = n;
            have_es = n != NULL;
            if (have_es && !have_core)
                /* a Raspberry Pi 4: desktop OpenGL 2.1/3.1 only */
                fprintf(stderr, "[QRX-GL3] no OpenGL 3.3 core: OpenGL ES 3.%d contexts only\n", minor);
            probe_state = 1;
            probe_ask = false;
        }
        if (pending) {
            run_stream(&G3, pending);
            pending = NULL;
        }
        pthread_cond_broadcast(&done);
    }
    return NULL;
}

static void start(void)
{
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, (size_t)8 << 20);
    pthread_create(&t, &at, gl_thread, NULL);
    pthread_attr_destroy(&at);
}
static void start_thread(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, start);
}

static void probe(void)
{
    start_thread();
    pthread_mutex_lock(&lock);
    if (!probe_state) {
        probe_ask = true;
        pthread_cond_signal(&wake);
        while (probe_ask)
            pthread_cond_wait(&done, &lock);
    }
    pthread_mutex_unlock(&lock);
}
static bool door_off(void)
{
    const char *e = getenv("QRX_EC64_GL3");
    return e && *e == '0';
}
bool qrx_gl3_available(void)
{
    if (door_off()) return false;
    probe();
    return have_core;
}
bool qrx_gl3_es_available(void)
{
    if (door_off()) return false;
    probe();
    return have_es;
}

void qrx_gl3_service(uint8_t *ram, uint64_t ram_size, uint8_t *q)
{
    if (door_off()) return;
    probe();
    if (!have_core && !have_es) return;
    pthread_mutex_lock(&callers);      /* one request at a time */
    pthread_mutex_lock(&lock);
    G3.ram = ram;
    G3.ram_size = ram_size;
    pending = q;
    pthread_cond_signal(&wake);
    while (pending)
        pthread_cond_wait(&done, &lock);
    pthread_mutex_unlock(&lock);
    pthread_mutex_unlock(&callers);
}

void qrx_gl3_report(void)
{
    if (G3.streams)
        fprintf(stderr, "[QRX-GL3] streams=%llu calls=%llu\n", (unsigned long long)G3.streams, (unsigned long long)G3.calls);
}
