/* QRXDarwin: OpenGL and AGL natively on the host (SDL2 window, desktop OpenGL compatibility context;
 * on the Raspberry Pi 4 the same code runs on Mesa's V3D driver).
 *
 * The program reaches OpenGL through its imports (_glClear, ...) and through the dispatch table of
 * the CGL context (CGLMacro.h): aglCreateContext returns an object in the PowerPC space whose first
 * word is the renderer and whose next 759 words are the dispatch slots (Mac OS X 10.5 order), each a
 * stub into qd_gl_gen.h. Most functions are generated; the ones with pointers are here:
 *   - pixel data stays as it is: GL_UNPACK_SWAP_BYTES/GL_PACK_SWAP_BYTES are kept on, which turns
 *     big-endian components into host order in the driver (the program's own setting is inverted),
 *   - vertex arrays are recorded per vertex array object and converted at draw time, buffer objects
 *     live in the PowerPC space (glMapBuffer returns their address there),
 *   - parameter vectors and glGet results are swapped element by element. */
#define _GNU_SOURCE
#include "qd.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL.h>
#include <SDL_opengl.h>

#define GL_UNPACK_CLIENT_STORAGE_APPLE 0x85B2
#define GL_TEXTURE_STORAGE_HINT_APPLE 0x85BC
#define GL_VERTEX_ARRAY_RANGE_APPLE 0x851D

/* ---- helpers used by the generated code ---- */
static void qd_gl_in(qd_t *q, void *dst, uint32_t src, int n, int size)
{
    if (!src)
        return;
    const uint8_t *s = qd_ptr(q, src);
    uint8_t *d = dst;
    for (int i = 0; i < n; i++, s += size, d += size)
        for (int b = 0; b < size; b++)
            d[b] = s[size - 1 - b];
}

static uint8_t reported[1024];
static const char *const *slot_names;
static void qd_gl_unhandled(qd_t *q, int slot)
{
    (void)q;
    if (!reported[slot]++)
        fprintf(stderr, "qrx-darwin: OpenGL %s is not bridged yet\n", slot_names[slot]);
}
static void qd_gl_missing(qd_t *q, int slot)
{
    (void)q;
    if (!reported[slot]++)
        fprintf(stderr, "qrx-darwin: host OpenGL has no %s\n", slot_names[slot]);
    qd_ret(q, 0);
}
static void qd_gl_unknown(qd_t *q, int slot)
{
    (void)q;
    if (!reported[slot]++)
        fprintf(stderr, "qrx-darwin: OpenGL dispatch slot %d called\n", slot);
    qd_ret(q, 0);
}

/* a direct import (_glClear(mask)) has no renderer argument in r3: shift the words up by one so the
 * dispatch wrapper finds them where it expects them. Word 8 then comes from r10's home slot, words
 * 9.. from the caller's parameter area one word lower (r1 is lowered by 4 during the call). */
static void qd_gl_direct(qd_t *q, qd_fn f)
{
    uint32_t *g = q->p.cpu.gpr, sp = g[1], save[8];
    memcpy(save, &g[3], sizeof save);
    qd_w32(q, sp + 24 + 28, g[10]);
    for (int i = 7; i >= 1; i--)
        g[3 + i] = save[i - 1];
    g[3] = 0;
    g[1] = sp - 4;
    f(q);
    g[1] = sp;
}

/* handlers: declared before the generated code includes them */
#define HANDLERS(X) \
    X(glEnableClientState) X(glDisableClientState) X(glClientActiveTexture) X(glVertexPointer) X(glNormalPointer) \
    X(glColorPointer) X(glTexCoordPointer) X(glSecondaryColorPointer) X(glFogCoordPointer) X(glIndexPointer) \
    X(glEdgeFlagPointer) X(glVertexAttribPointer) X(glEnableVertexAttribArray) X(glDisableVertexAttribArray) \
    X(glGetPointerv) X(glDrawArrays) X(glDrawElements) X(glDrawRangeElements) X(glMultiDrawArrays) \
    X(glMultiDrawElements) X(glArrayElement) X(glElementPointerAPPLE) X(glDrawElementArrayAPPLE) \
    X(glDrawRangeElementArrayAPPLE) X(glInterleavedArrays) \
    X(glGenVertexArraysAPPLE) X(glDeleteVertexArraysAPPLE) X(glBindVertexArrayAPPLE) X(glIsVertexArrayAPPLE) \
    X(glVertexArrayRangeAPPLE) X(glFlushVertexArrayRangeAPPLE) X(glVertexArrayParameteriAPPLE) \
    X(glGenBuffers) X(glDeleteBuffers) X(glBindBuffer) X(glBufferData) X(glBufferSubData) X(glGetBufferSubData) \
    X(glMapBuffer) X(glUnmapBuffer) X(glGetBufferParameteriv) X(glIsBuffer) X(glGetBufferPointerv) \
    X(glGenFencesAPPLE) X(glDeleteFencesAPPLE) X(glSetFenceAPPLE) X(glIsFenceAPPLE) X(glTestFenceAPPLE) \
    X(glFinishFenceAPPLE) X(glTestObjectAPPLE) X(glFinishObjectAPPLE) \
    X(glPixelStorei) X(glPixelStoref) X(glTexImage1D) X(glTexImage2D) X(glTexImage3D) X(glTexSubImage1D) \
    X(glTexSubImage2D) X(glTexSubImage3D) X(glDrawPixels) X(glReadPixels) X(glBitmap) X(glGetTexImage) \
    X(glCompressedTexImage1D) X(glCompressedTexImage2D) X(glCompressedTexImage3D) X(glCompressedTexSubImage1D) \
    X(glCompressedTexSubImage2D) X(glCompressedTexSubImage3D) X(glPolygonStipple) X(glGetPolygonStipple) \
    X(glTextureRangeAPPLE) X(glTexParameteri) X(glTexParameterf) X(glHint) \
    X(glGenTextures) X(glDeleteTextures) X(glGenQueries) X(glDeleteQueries) X(glGenProgramsARB) \
    X(glDeleteProgramsARB) X(glGenRenderbuffersEXT) X(glDeleteRenderbuffersEXT) X(glGenFramebuffersEXT) \
    X(glDeleteFramebuffersEXT) X(glAreTexturesResident) X(glPrioritizeTextures) \
    X(glLightfv) X(glLightiv) X(glMaterialfv) X(glMaterialiv) X(glFogfv) X(glFogiv) X(glTexEnvfv) X(glTexEnviv) \
    X(glTexParameterfv) X(glTexParameteriv) X(glLightModelfv) X(glLightModeliv) X(glTexGenfv) X(glTexGeniv) \
    X(glTexGendv) X(glPointParameterfv) X(glPointParameteriv) X(glClipPlane) \
    X(glGetBooleanv) X(glGetIntegerv) X(glGetFloatv) X(glGetDoublev) X(glGetLightfv) X(glGetLightiv) \
    X(glGetMaterialfv) X(glGetMaterialiv) X(glGetTexEnvfv) X(glGetTexEnviv) X(glGetTexParameterfv) \
    X(glGetTexParameteriv) X(glGetTexLevelParameterfv) X(glGetTexLevelParameteriv) X(glGetTexGenfv) \
    X(glGetTexGeniv) X(glGetTexGendv) X(glGetClipPlane) X(glGetString) X(glGetQueryiv) X(glGetQueryObjectiv) \
    X(glGetQueryObjectuiv) X(glCallLists) X(glIsEnabled) X(glEnable) X(glDisable) \
    X(glShaderSource) X(glGetUniformLocation) X(glGetAttribLocation) X(glBindAttribLocation) X(glUniform1fv) \
    X(glUniform2fv) X(glUniform3fv) X(glUniform4fv) X(glUniform1iv) X(glUniform2iv) X(glUniform3iv) \
    X(glUniform4iv) X(glUniformMatrix2fv) X(glUniformMatrix3fv) X(glUniformMatrix4fv) X(glGetShaderiv) \
    X(glGetProgramiv) X(glGetShaderInfoLog) X(glGetProgramInfoLog) X(glGetObjectParameterivARB) \
    X(glGetInfoLogARB) X(glProgramStringARB) X(glProgramEnvParameter4fvARB) X(glClear) X(glDrawBuffer) X(glReadBuffer) X(glCopyTexSubImage2D) X(glGetProgramivARB) X(glDrawBuffers) X(glGetError)

#define DECLARE(n) static void glh_##n(qd_t *q);
HANDLERS(DECLARE)
#define GLH_glEnableClientState
#define GLH_glDisableClientState
#define GLH_glClientActiveTexture
#define GLH_glVertexPointer
#define GLH_glNormalPointer
#define GLH_glColorPointer
#define GLH_glTexCoordPointer
#define GLH_glSecondaryColorPointer
#define GLH_glFogCoordPointer
#define GLH_glIndexPointer
#define GLH_glEdgeFlagPointer
#define GLH_glVertexAttribPointer
#define GLH_glEnableVertexAttribArray
#define GLH_glDisableVertexAttribArray
#define GLH_glGetPointerv
#define GLH_glDrawArrays
#define GLH_glDrawElements
#define GLH_glDrawRangeElements
#define GLH_glMultiDrawArrays
#define GLH_glMultiDrawElements
#define GLH_glArrayElement
#define GLH_glElementPointerAPPLE
#define GLH_glDrawElementArrayAPPLE
#define GLH_glDrawRangeElementArrayAPPLE
#define GLH_glInterleavedArrays
#define GLH_glGenVertexArraysAPPLE
#define GLH_glDeleteVertexArraysAPPLE
#define GLH_glBindVertexArrayAPPLE
#define GLH_glIsVertexArrayAPPLE
#define GLH_glVertexArrayRangeAPPLE
#define GLH_glFlushVertexArrayRangeAPPLE
#define GLH_glVertexArrayParameteriAPPLE
#define GLH_glGenBuffers
#define GLH_glDeleteBuffers
#define GLH_glBindBuffer
#define GLH_glBufferData
#define GLH_glBufferSubData
#define GLH_glGetBufferSubData
#define GLH_glMapBuffer
#define GLH_glUnmapBuffer
#define GLH_glGetBufferParameteriv
#define GLH_glIsBuffer
#define GLH_glGetBufferPointerv
#define GLH_glGenFencesAPPLE
#define GLH_glDeleteFencesAPPLE
#define GLH_glSetFenceAPPLE
#define GLH_glIsFenceAPPLE
#define GLH_glTestFenceAPPLE
#define GLH_glFinishFenceAPPLE
#define GLH_glTestObjectAPPLE
#define GLH_glFinishObjectAPPLE
#define GLH_glPixelStorei
#define GLH_glPixelStoref
#define GLH_glTexImage1D
#define GLH_glTexImage2D
#define GLH_glTexImage3D
#define GLH_glTexSubImage1D
#define GLH_glTexSubImage2D
#define GLH_glTexSubImage3D
#define GLH_glDrawPixels
#define GLH_glReadPixels
#define GLH_glBitmap
#define GLH_glGetTexImage
#define GLH_glCompressedTexImage1D
#define GLH_glCompressedTexImage2D
#define GLH_glCompressedTexImage3D
#define GLH_glCompressedTexSubImage1D
#define GLH_glCompressedTexSubImage2D
#define GLH_glCompressedTexSubImage3D
#define GLH_glPolygonStipple
#define GLH_glGetPolygonStipple
#define GLH_glTextureRangeAPPLE
#define GLH_glTexParameteri
#define GLH_glTexParameterf
#define GLH_glHint
#define GLH_glGenTextures
#define GLH_glDeleteTextures
#define GLH_glGenQueries
#define GLH_glDeleteQueries
#define GLH_glGenProgramsARB
#define GLH_glDeleteProgramsARB
#define GLH_glGenRenderbuffersEXT
#define GLH_glDeleteRenderbuffersEXT
#define GLH_glGenFramebuffersEXT
#define GLH_glDeleteFramebuffersEXT
#define GLH_glAreTexturesResident
#define GLH_glPrioritizeTextures
#define GLH_glLightfv
#define GLH_glLightiv
#define GLH_glMaterialfv
#define GLH_glMaterialiv
#define GLH_glFogfv
#define GLH_glFogiv
#define GLH_glTexEnvfv
#define GLH_glTexEnviv
#define GLH_glTexParameterfv
#define GLH_glTexParameteriv
#define GLH_glLightModelfv
#define GLH_glLightModeliv
#define GLH_glTexGenfv
#define GLH_glTexGeniv
#define GLH_glTexGendv
#define GLH_glPointParameterfv
#define GLH_glPointParameteriv
#define GLH_glClipPlane
#define GLH_glGetBooleanv
#define GLH_glGetIntegerv
#define GLH_glGetFloatv
#define GLH_glGetDoublev
#define GLH_glGetLightfv
#define GLH_glGetLightiv
#define GLH_glGetMaterialfv
#define GLH_glGetMaterialiv
#define GLH_glGetTexEnvfv
#define GLH_glGetTexEnviv
#define GLH_glGetTexParameterfv
#define GLH_glGetTexParameteriv
#define GLH_glGetTexLevelParameterfv
#define GLH_glGetTexLevelParameteriv
#define GLH_glGetTexGenfv
#define GLH_glGetTexGeniv
#define GLH_glGetTexGendv
#define GLH_glGetClipPlane
#define GLH_glGetString
#define GLH_glGetQueryiv
#define GLH_glGetQueryObjectiv
#define GLH_glGetQueryObjectuiv
#define GLH_glCallLists
#define GLH_glIsEnabled
#define GLH_glEnable
#define GLH_glDisable
#define GLH_glShaderSource
#define GLH_glGetUniformLocation
#define GLH_glGetAttribLocation
#define GLH_glBindAttribLocation
#define GLH_glUniform1fv
#define GLH_glUniform2fv
#define GLH_glUniform3fv
#define GLH_glUniform4fv
#define GLH_glUniform1iv
#define GLH_glUniform2iv
#define GLH_glUniform3iv
#define GLH_glUniform4iv
#define GLH_glUniformMatrix2fv
#define GLH_glUniformMatrix3fv
#define GLH_glUniformMatrix4fv
#define GLH_glGetShaderiv
#define GLH_glGetProgramiv
#define GLH_glGetShaderInfoLog
#define GLH_glGetProgramInfoLog
#define GLH_glGetObjectParameterivARB
#define GLH_glGetInfoLogARB
#define GLH_glProgramStringARB
#define GLH_glDrawBuffer
#define GLH_glCopyTexSubImage2D
#define GLH_glReadBuffer
#define GLH_glClear
#define GLH_glProgramEnvParameter4fvARB
#define GLH_glGetProgramivARB
#define GLH_glDrawBuffers
#define GLH_glGetError

#include "qd_gl_gen.h"

/* arguments of a dispatch call: word 0 is the renderer */
#define W(i) qd_arg(q, (i) + 1)
#define F(i) qd_farg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))
#define P(a) ((a) ? (void *)qd_ptr(q, a) : NULL)

static void out32(qd_t *q, uint32_t dst, const void *src, int n)
{
    const uint32_t *s = src;
    for (int i = 0; dst && i < n; i++)
        qd_w32(q, dst + 4 * i, s[i]);
}
static void out64(qd_t *q, uint32_t dst, const double *src, int n)
{
    for (int i = 0; dst && i < n; i++) {
        uint64_t v;
        memcpy(&v, &src[i], 8);
        qd_w32(q, dst + 8 * i, (uint32_t)(v >> 32));
        qd_w32(q, dst + 8 * i + 4, (uint32_t)v);
    }
}

/* ---- error state of our own (GL errors of emulated functions) ---- */
static GLenum own_error;
static void swallow_enum_error(void);
static void glh_glGetError(qd_t *q)
{
    GLenum e = own_error ? own_error : glp_glGetError ? glp_glGetError() : 0;
    own_error = 0;
    RET(e);
}

/* ---- client arrays per vertex array object ---- */
enum { A_VERTEX, A_NORMAL, A_COLOR, A_SECCOLOR, A_FOG, A_INDEX, A_EDGE, A_TEX0, A_ATTR0 = A_TEX0 + 8, A_N = A_ATTR0 + 16 };
typedef struct {
    uint8_t enabled, normalized;
    int size, stride;
    GLenum type;
    uint32_t ptr, buf;      /* guest pointer, or offset in buffer object buf */
} arr_t;
typedef struct {
    int used;
    arr_t a[A_N];
    uint32_t elem_buf, elem_ptr;
    GLenum elem_type;
} vao_t;
#define MAX_VAO 4096
static vao_t vaos[MAX_VAO];
static vao_t *vao = &vaos[0];
static int client_tex;

/* buffer objects in the PowerPC space */
typedef struct {
    int used;
    uint32_t addr, size;
    GLenum usage;
    int mapped;
} buf_t;
#define MAX_BUF 65536
static buf_t bufs[MAX_BUF];
static uint32_t bound_array, bound_elem;

static uint32_t buf_addr(uint32_t b, uint32_t off)
{
    if (!b)
        return off;
    if (b >= MAX_BUF || !bufs[b].addr)
        return 0;
    return bufs[b].addr + off;
}

static int client_index(GLenum cap)
{
    switch (cap) {
    case GL_VERTEX_ARRAY: return A_VERTEX;
    case GL_NORMAL_ARRAY: return A_NORMAL;
    case GL_COLOR_ARRAY: return A_COLOR;
    case GL_SECONDARY_COLOR_ARRAY: return A_SECCOLOR;
    case GL_FOG_COORDINATE_ARRAY: return A_FOG;
    case GL_INDEX_ARRAY: return A_INDEX;
    case GL_EDGE_FLAG_ARRAY: return A_EDGE;
    case GL_TEXTURE_COORD_ARRAY: return A_TEX0 + client_tex;
    default: return -1;
    }
}
static void glh_glEnableClientState(qd_t *q)
{
    int i = client_index(W(0));
    if (i >= 0)
        vao->a[i].enabled = 1;
    else if (W(0) != GL_VERTEX_ARRAY_RANGE_APPLE && glp_glEnableClientState)
        glp_glEnableClientState(W(0));
}
static void glh_glDisableClientState(qd_t *q)
{
    int i = client_index(W(0));
    if (i >= 0)
        vao->a[i].enabled = 0;
    else if (W(0) != GL_VERTEX_ARRAY_RANGE_APPLE && glp_glDisableClientState)
        glp_glDisableClientState(W(0));
}
static void glh_glClientActiveTexture(qd_t *q)
{
    client_tex = (W(0) - GL_TEXTURE0) & 7;
    if (glp_glClientActiveTexture)
        glp_glClientActiveTexture(W(0));
}
static void set_array(int i, int size, GLenum type, int stride, uint32_t ptr)
{
    arr_t *a = &vao->a[i];
    a->size = size;
    a->type = type;
    a->stride = stride;
    a->buf = bound_array;
    a->ptr = ptr;
}
static void glh_glVertexPointer(qd_t *q) { set_array(A_VERTEX, W(0), W(1), W(2), W(3)); }
static void glh_glNormalPointer(qd_t *q) { set_array(A_NORMAL, 3, W(0), W(1), W(2)); }
static void glh_glColorPointer(qd_t *q) { set_array(A_COLOR, W(0), W(1), W(2), W(3)); }
static void glh_glTexCoordPointer(qd_t *q) { set_array(A_TEX0 + client_tex, W(0), W(1), W(2), W(3)); }
static void glh_glSecondaryColorPointer(qd_t *q) { set_array(A_SECCOLOR, W(0), W(1), W(2), W(3)); }
static void glh_glFogCoordPointer(qd_t *q) { set_array(A_FOG, 1, W(0), W(1), W(2)); }
static void glh_glIndexPointer(qd_t *q) { set_array(A_INDEX, 1, W(0), W(1), W(2)); }
static void glh_glEdgeFlagPointer(qd_t *q) { set_array(A_EDGE, 1, GL_UNSIGNED_BYTE, W(0), W(1)); }
static void glh_glVertexAttribPointer(qd_t *q)
{
    uint32_t i = W(0);
    if (i < 16) {
        set_array(A_ATTR0 + i, W(1), W(2), W(4), W(5));
        vao->a[A_ATTR0 + i].normalized = (uint8_t)W(3);
    }
}
static void glh_glEnableVertexAttribArray(qd_t *q) { if (W(0) < 16) vao->a[A_ATTR0 + W(0)].enabled = 1; }
static void glh_glDisableVertexAttribArray(qd_t *q) { if (W(0) < 16) vao->a[A_ATTR0 + W(0)].enabled = 0; }
static void glh_glGetPointerv(qd_t *q)
{
    int i = -1;
    switch (W(0)) {
    case GL_VERTEX_ARRAY_POINTER: i = A_VERTEX; break;
    case GL_NORMAL_ARRAY_POINTER: i = A_NORMAL; break;
    case GL_COLOR_ARRAY_POINTER: i = A_COLOR; break;
    case GL_TEXTURE_COORD_ARRAY_POINTER: i = A_TEX0 + client_tex; break;
    case GL_SECONDARY_COLOR_ARRAY_POINTER: i = A_SECCOLOR; break;
    case GL_FOG_COORD_ARRAY_POINTER: i = A_FOG; break;
    case GL_INDEX_ARRAY_POINTER: i = A_INDEX; break;
    case GL_EDGE_FLAG_ARRAY_POINTER: i = A_EDGE; break;
    }
    if (W(1))
        qd_w32(q, W(1), i >= 0 ? vao->a[i].ptr : 0);
}

static int type_size(GLenum t)
{
    switch (t) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: return 2;
    case GL_DOUBLE: return 8;
    default: return 4;
    }
}

static int gl_debug(void);
/* QRX_DARWIN_GL_DEBUG: the host's errors after draws (the first few of each kind) */
static unsigned long frames;
static void draw_check(const char *what)
{
    if (!gl_debug()) return;
    static long at = -2;
    if (at == -2) at = getenv("QRX_DARWIN_GL_FRAME") ? atol(getenv("QRX_DARWIN_GL_FRAME")) : -1;
    if ((long)frames == at) {          /* that frame: what each draw leaves in the back buffer */
        static uint8_t px[640 * 480 * 3];
        static int ndraw;
        GLint vp = 0, fp = 0, tex = 0;
        glp_glGetProgramivARB(0x8620, 0x8677, &vp);
        glp_glGetProgramivARB(0x8804, 0x8677, &fp);
        glp_glReadPixels(0, 0, 640, 480, GL_RGB, GL_UNSIGNED_BYTE, px);
        long lit = 0, sum = 0;
        for (int k = 0; k < 640 * 480 * 3; k++) { sum += px[k]; if (px[k] > 40) lit++; }
        int pxx = 0, pxy = 0;              /* QRX_DARWIN_GL_PIXEL=x,y (top-left origin): that pixel instead */
        if (getenv("QRX_DARWIN_GL_PIXEL") && sscanf(getenv("QRX_DARWIN_GL_PIXEL"), "%d,%d", &pxx, &pxy) == 2) {
            uint8_t *c = px + ((size_t)(479 - pxy) * 640 + pxx) * 3;
            lit = c[0] << 16 | c[1] << 8 | c[2];
        }
        glp_glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        GLint view[4], dfunc, cm[4], afunc, sfunc, bsrc, bdst;
        GLfloat dr[2], cd, aref;
        glp_glGetIntegerv(GL_VIEWPORT, view); glp_glGetIntegerv(GL_DEPTH_FUNC, &dfunc); glp_glGetIntegerv(GL_COLOR_WRITEMASK, cm);
        glp_glGetIntegerv(GL_ALPHA_TEST_FUNC, &afunc); glp_glGetFloatv(GL_ALPHA_TEST_REF, &aref); glp_glGetIntegerv(GL_STENCIL_FUNC, &sfunc);
        glp_glGetFloatv(GL_DEPTH_RANGE, dr); glp_glGetFloatv(GL_DEPTH_CLEAR_VALUE, &cd);
        glp_glGetIntegerv(GL_BLEND_SRC, &bsrc); glp_glGetIntegerv(GL_BLEND_DST, &bdst);
        fprintf(stderr, "qrx-darwin: frame %lu draw %d (%s): programs %d/%d texture %d, lit %ld mean %.1f | vp %d %d %d %d "
                "depth %d:%x range %g-%g clear %g | mask %d%d%d%d | alpha %d:%x %g | stencil %d:%x | blend %d:%x/%x | vprog %d fprog %d\n",
                frames, ndraw++, what, vp, fp, tex, lit, sum / (640.0 * 480 * 3), view[0], view[1], view[2], view[3],
                glp_glIsEnabled(GL_DEPTH_TEST), dfunc, dr[0], dr[1], cd, cm[0], cm[1], cm[2], cm[3],
                glp_glIsEnabled(GL_ALPHA_TEST), afunc, aref, glp_glIsEnabled(GL_STENCIL_TEST), sfunc,
                glp_glIsEnabled(GL_BLEND), bsrc, bdst, glp_glIsEnabled(0x8620), glp_glIsEnabled(0x8804));
    }
    GLenum e = glp_glGetError();
    static int shown[8];
    if (e != GL_NO_ERROR && shown[e & 7]++ < 5)
        fprintf(stderr, "qrx-darwin: %s: GL error %x\n", what, e);
}
static int gl_debug(void) { static int d = -1; if (d < 0) d = getenv("QRX_DARWIN_GL_DEBUG") != NULL; return d; }
/* converted copies of the arrays for one draw */
static struct { uint8_t *p; size_t cap; } conv[A_N];
static uint32_t host_enabled;   /* bit per array: enabled on the host */

static void host_enable(int i, int on)
{
    if (!!(host_enabled & (1u << i)) == on)
        return;
    host_enabled ^= 1u << i;
    if (i >= A_ATTR0) {
        if (on && glp_glEnableVertexAttribArray) glp_glEnableVertexAttribArray(i - A_ATTR0);
        else if (!on && glp_glDisableVertexAttribArray) glp_glDisableVertexAttribArray(i - A_ATTR0);
        return;
    }
    GLenum cap;
    if (i >= A_TEX0) {
        glp_glClientActiveTexture(GL_TEXTURE0 + (i - A_TEX0));
        cap = GL_TEXTURE_COORD_ARRAY;
    } else {
        static const GLenum caps[] = { GL_VERTEX_ARRAY, GL_NORMAL_ARRAY, GL_COLOR_ARRAY, GL_SECONDARY_COLOR_ARRAY,
                                       GL_FOG_COORDINATE_ARRAY, GL_INDEX_ARRAY, GL_EDGE_FLAG_ARRAY };
        cap = caps[i];
    }
    if (on) glp_glEnableClientState(cap);
    else glp_glDisableClientState(cap);
    if (i >= A_TEX0)
        glp_glClientActiveTexture(GL_TEXTURE0 + client_tex);
}

/* convert elements lo..hi of every enabled array and point the host at the copies */
static void prepare_arrays(qd_t *q, uint32_t lo, uint32_t hi)
{
    for (int i = 0; i < A_N; i++) {
        arr_t *a = &vao->a[i];
        if (!a->enabled) {
            host_enable(i, 0);
            continue;
        }
        int ts = type_size(a->type), comps = a->size == GL_BGRA ? 4 : a->size;
        int es = ts * comps, stride = a->stride ? a->stride : es;
        uint32_t src = buf_addr(a->buf, a->ptr);
        if (!src) {
            host_enable(i, 0);
            continue;
        }
        size_t need = (size_t)(hi + 1) * es;
        if (need > conv[i].cap) {
            conv[i].cap = need + need / 2;
            conv[i].p = realloc(conv[i].p, conv[i].cap);
        }
        uint8_t *d = conv[i].p + (size_t)lo * es;
        const uint8_t *s = qd_ptr(q, src + lo * stride);
        if (ts == 1) {
            for (uint32_t e = lo; e <= hi; e++, s += stride, d += es)
                memcpy(d, s, es);
        } else if (ts == 2) {
            for (uint32_t e = lo; e <= hi; e++, s += stride)
                for (int c = 0; c < comps; c++, d += 2) {
                    uint16_t v; memcpy(&v, s + 2 * c, 2); v = __builtin_bswap16(v); memcpy(d, &v, 2);
                }
        } else if (ts == 4) {
            for (uint32_t e = lo; e <= hi; e++, s += stride)
                for (int c = 0; c < comps; c++, d += 4) {
                    uint32_t v; memcpy(&v, s + 4 * c, 4); v = __builtin_bswap32(v); memcpy(d, &v, 4);
                }
        } else {
            for (uint32_t e = lo; e <= hi; e++, s += stride)
                for (int c = 0; c < comps; c++, d += 8) {
                    uint64_t v; memcpy(&v, s + 8 * c, 8); v = __builtin_bswap64(v); memcpy(d, &v, 8);
                }
        }
        host_enable(i, 1);
        void *p = conv[i].p;
        static int ndbg;
        if (gl_debug() && ndbg < 400 && (vao != &vaos[0]) == (getenv("QRX_DARWIN_GL_DEBUG")[0] == 'v')) {   /* the first draws' arrays ("v": in vertex array objects) */
            ndbg++;
            fprintf(stderr, "qrx-darwin: array %d: %d x %x stride %d at %08x (buf %u) elems %u..%u first", i, a->size, a->type,
                    a->stride, src, a->buf, lo, hi);
            for (int c = 0; c < comps && c < 4; c++) {
                if (a->type == GL_FLOAT) fprintf(stderr, " %g", (double)((float *)(conv[i].p + (size_t)lo * es))[c]);
                else fprintf(stderr, " %d", ts == 1 ? (conv[i].p + (size_t)lo * es)[c] : ts == 2 ? ((int16_t *)(conv[i].p + (size_t)lo * es))[c] : ((int32_t *)(conv[i].p + (size_t)lo * es))[c]);
            }
            fprintf(stderr, "\n");
        }
        switch (i) {
        case A_VERTEX: glp_glVertexPointer(a->size, a->type, 0, p); break;
        case A_NORMAL: glp_glNormalPointer(a->type, 0, p); break;
        case A_COLOR: glp_glColorPointer(a->size, a->type, 0, p); break;
        case A_SECCOLOR: if (glp_glSecondaryColorPointer) glp_glSecondaryColorPointer(a->size, a->type, 0, p); break;
        case A_FOG: if (glp_glFogCoordPointer) glp_glFogCoordPointer(a->type, 0, p); break;
        case A_INDEX: glp_glIndexPointer(a->type, 0, p); break;
        case A_EDGE: glp_glEdgeFlagPointer(0, p); break;
        default:
            if (i < A_ATTR0) {
                glp_glClientActiveTexture(GL_TEXTURE0 + (i - A_TEX0));
                glp_glTexCoordPointer(a->size, a->type, 0, p);
                glp_glClientActiveTexture(GL_TEXTURE0 + client_tex);
            } else if (glp_glVertexAttribPointer) {
                glp_glVertexAttribPointer(i - A_ATTR0, a->size, a->type, a->normalized, 0, p);
            }
        }
    }
}

static void glh_glDrawArrays(qd_t *q)
{
    GLint first = (GLint)W(1);
    GLsizei count = (GLsizei)W(2);
    if (count <= 0)
        return;
    prepare_arrays(q, first, first + count - 1);
    glp_glDrawArrays(W(0), first, count);
    draw_check("glDrawArrays");
}
static void glh_glMultiDrawArrays(qd_t *q)
{
    uint32_t mode = W(0), firsts = W(1), counts = W(2);
    int n = W(3);
    for (int i = 0; i < n; i++) {
        GLint f = (GLint)qd_r32(q, firsts + 4 * i);
        GLsizei c = (GLsizei)qd_r32(q, counts + 4 * i);
        if (c > 0) {
            prepare_arrays(q, f, f + c - 1);
            glp_glDrawArrays(mode, f, c);
        }
    }
}

/* indices into host order; returns their range */
static void *conv_indices(qd_t *q, GLenum type, GLsizei count, uint32_t addr, uint32_t *lo, uint32_t *hi)
{
    static uint8_t *ib;
    static size_t cap;
    int ts = type_size(type);
    if ((size_t)count * 4 > cap) {
        cap = (size_t)count * 4 + 1024;
        ib = realloc(ib, cap);
    }
    uint32_t mn = ~0u, mx = 0;
    const uint8_t *s = qd_ptr(q, addr);
    for (GLsizei i = 0; i < count; i++) {
        uint32_t v;
        if (ts == 1) { v = s[i]; ib[i] = (uint8_t)v; }
        else if (ts == 2) { v = (uint32_t)s[2 * i] << 8 | s[2 * i + 1]; ((uint16_t *)ib)[i] = (uint16_t)v; }
        else { v = (uint32_t)s[4 * i] << 24 | (uint32_t)s[4 * i + 1] << 16 | (uint32_t)s[4 * i + 2] << 8 | s[4 * i + 3]; ((uint32_t *)ib)[i] = v; }
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    *lo = mn;
    *hi = mx;
    return ib;
}
static void draw_elements(qd_t *q, GLenum mode, GLsizei count, GLenum type, uint32_t addr)
{
    if (count <= 0 || !addr)
        return;
    uint32_t lo, hi;
    void *ib = conv_indices(q, type, count, addr, &lo, &hi);
    prepare_arrays(q, lo, hi);
    glp_glDrawElements(mode, count, type, ib);
    draw_check("glDrawElements");
}
static void glh_glDrawElements(qd_t *q) { draw_elements(q, W(0), W(1), W(2), buf_addr(bound_elem, W(3))); }
static void glh_glDrawRangeElements(qd_t *q) { draw_elements(q, W(0), W(3), W(4), buf_addr(bound_elem, W(5))); }
static void glh_glMultiDrawElements(qd_t *q)
{
    uint32_t mode = W(0), counts = W(1), type = W(2), inds = W(3);
    int n = W(4);
    for (int i = 0; i < n; i++)
        draw_elements(q, mode, qd_r32(q, counts + 4 * i), type, buf_addr(bound_elem, qd_r32(q, inds + 4 * i)));
}
static void glh_glArrayElement(qd_t *q)
{
    GLint i = (GLint)W(0);
    prepare_arrays(q, i, i);
    glp_glArrayElement(i);
}
static void glh_glElementPointerAPPLE(qd_t *q)
{
    vao->elem_type = W(0);
    vao->elem_ptr = W(1);
    vao->elem_buf = bound_elem;
}
static void glh_glDrawElementArrayAPPLE(qd_t *q)
{
    int ts = type_size(vao->elem_type);
    draw_elements(q, W(0), W(2), vao->elem_type, buf_addr(vao->elem_buf, vao->elem_ptr) + W(1) * ts);
}
static void glh_glDrawRangeElementArrayAPPLE(qd_t *q)
{
    int ts = type_size(vao->elem_type);
    draw_elements(q, W(0), W(4), vao->elem_type, buf_addr(vao->elem_buf, vao->elem_ptr) + W(3) * ts);
}
static void glh_glInterleavedArrays(qd_t *q)
{
    GLenum format = W(0);
    int stride = W(1);
    uint32_t p = W(2);
    /* the common formats: [T2F] [C4UB|C3F] [N3F] V3F */
    int tc = 0, cc = 0, nc = 0, vc = 3, off = 0;
    GLenum ct = GL_FLOAT;
    switch (format) {
    case GL_V2F: vc = 2; break;
    case GL_V3F: break;
    case GL_C4UB_V2F: cc = 4; ct = GL_UNSIGNED_BYTE; vc = 2; break;
    case GL_C4UB_V3F: cc = 4; ct = GL_UNSIGNED_BYTE; break;
    case GL_C3F_V3F: cc = 3; break;
    case GL_N3F_V3F: nc = 3; break;
    case GL_C4F_N3F_V3F: cc = 4; nc = 3; break;
    case GL_T2F_V3F: tc = 2; break;
    case GL_T4F_V4F: tc = 4; vc = 4; break;
    case GL_T2F_C4UB_V3F: tc = 2; cc = 4; ct = GL_UNSIGNED_BYTE; break;
    case GL_T2F_C3F_V3F: tc = 2; cc = 3; break;
    case GL_T2F_N3F_V3F: tc = 2; nc = 3; break;
    case GL_T2F_C4F_N3F_V3F: tc = 2; cc = 4; nc = 3; break;
    default: own_error = GL_INVALID_ENUM; return;
    }
    int size = tc * 4 + (ct == GL_FLOAT ? cc * 4 : cc) + nc * 4 + vc * 4;
    if (!stride)
        stride = size;
    for (int i = 0; i < A_N; i++)
        if (i != A_TEX0 + client_tex && i < A_ATTR0)
            vao->a[i].enabled = 0;
    vao->a[A_TEX0 + client_tex].enabled = tc != 0;
    if (tc) { set_array(A_TEX0 + client_tex, tc, GL_FLOAT, stride, p); off += tc * 4; }
    if (cc) { vao->a[A_COLOR].enabled = 1; set_array(A_COLOR, cc, ct, stride, p + off); off += ct == GL_FLOAT ? cc * 4 : cc; }
    if (nc) { vao->a[A_NORMAL].enabled = 1; set_array(A_NORMAL, 3, GL_FLOAT, stride, p + off); off += 12; }
    vao->a[A_VERTEX].enabled = 1;
    set_array(A_VERTEX, vc, GL_FLOAT, stride, p + off);
}

static void glh_glGenVertexArraysAPPLE(qd_t *q)
{
    int n = W(0);
    uint32_t out = W(1);
    for (int i = 0, id = 1; i < n; i++) {
        while (id < MAX_VAO && vaos[id].used) id++;
        if (id >= MAX_VAO) { own_error = GL_OUT_OF_MEMORY; return; }
        memset(&vaos[id], 0, sizeof vaos[id]);
        vaos[id].used = 1;
        qd_w32(q, out + 4 * i, id);
    }
}
static void glh_glDeleteVertexArraysAPPLE(qd_t *q)
{
    for (int i = 0; i < (int)W(0); i++) {
        uint32_t id = qd_r32(q, W(1) + 4 * i);
        if (id && id < MAX_VAO) {
            if (vao == &vaos[id]) vao = &vaos[0];
            vaos[id].used = 0;
        }
    }
}
static void glh_glBindVertexArrayAPPLE(qd_t *q)
{
    uint32_t id = W(0);
    if (id >= MAX_VAO) { own_error = GL_INVALID_VALUE; return; }
    vaos[id].used = 1;
    vao = &vaos[id];
}
static void glh_glIsVertexArrayAPPLE(qd_t *q) { RET(W(0) && W(0) < MAX_VAO && vaos[W(0)].used); }
static void glh_glVertexArrayRangeAPPLE(qd_t *q) { (void)q; }
static void glh_glFlushVertexArrayRangeAPPLE(qd_t *q) { (void)q; }
static void glh_glVertexArrayParameteriAPPLE(qd_t *q) { (void)q; }

/* ---- buffer objects ---- */
static void glh_glGenBuffers(qd_t *q)
{
    int n = W(0);
    for (int i = 0, id = 1; i < n; i++) {
        while (id < MAX_BUF && bufs[id].used) id++;
        if (id >= MAX_BUF) { own_error = GL_OUT_OF_MEMORY; return; }
        memset(&bufs[id], 0, sizeof bufs[id]);
        bufs[id].used = 1;
        qd_w32(q, W(1) + 4 * i, id);
    }
}
static void glh_glDeleteBuffers(qd_t *q)
{
    for (int i = 0; i < (int)W(0); i++) {
        uint32_t id = qd_r32(q, W(1) + 4 * i);
        if (id && id < MAX_BUF && bufs[id].used) {
            if (bufs[id].addr) qd_free(q, bufs[id].addr);
            memset(&bufs[id], 0, sizeof bufs[id]);
            if (bound_array == id) bound_array = 0;
            if (bound_elem == id) bound_elem = 0;
        }
    }
}
static uint32_t *target_binding(GLenum t)
{
    if (t == GL_ARRAY_BUFFER) return &bound_array;
    if (t == GL_ELEMENT_ARRAY_BUFFER) return &bound_elem;
    return NULL;
}
static void glh_glBindBuffer(qd_t *q)
{
    uint32_t *b = target_binding(W(0)), id = W(1);
    if (!b || id >= MAX_BUF) { own_error = GL_INVALID_ENUM; return; }
    bufs[id].used = 1;
    *b = id;
}
static buf_t *target_buf(GLenum t)
{
    uint32_t *b = target_binding(t);
    return b && *b ? &bufs[*b] : NULL;
}
static void glh_glBufferData(qd_t *q)
{
    buf_t *b = target_buf(W(0));
    uint32_t size = W(1), data = W(2);
    if (!b) { own_error = GL_INVALID_OPERATION; return; }
    if (b->addr) qd_free(q, b->addr);
    b->addr = qd_malloc(q, size ? size : 4);
    b->size = size;
    b->usage = W(3);
    if (data) memcpy(qd_ptr(q, b->addr), qd_ptr(q, data), size);
    else memset(qd_ptr(q, b->addr), 0, size);
}
static void glh_glBufferSubData(qd_t *q)
{
    buf_t *b = target_buf(W(0));
    if (!b || W(1) + W(2) > b->size) { own_error = GL_INVALID_VALUE; return; }
    memcpy(qd_ptr(q, b->addr + W(1)), qd_ptr(q, W(3)), W(2));
}
static void glh_glGetBufferSubData(qd_t *q)
{
    buf_t *b = target_buf(W(0));
    if (!b || W(1) + W(2) > b->size) { own_error = GL_INVALID_VALUE; return; }
    memcpy(qd_ptr(q, W(3)), qd_ptr(q, b->addr + W(1)), W(2));
}
static void glh_glMapBuffer(qd_t *q)
{
    buf_t *b = target_buf(W(0));
    if (!b) { RET(0); return; }
    b->mapped = 1;
    RET(b->addr);
}
static void glh_glUnmapBuffer(qd_t *q)
{
    buf_t *b = target_buf(W(0));
    if (b) b->mapped = 0;
    RET(b != NULL);
}
static void glh_glGetBufferParameteriv(qd_t *q)
{
    buf_t *b = target_buf(W(0));
    uint32_t v = 0;
    if (b) switch (W(1)) {
        case GL_BUFFER_SIZE: v = b->size; break;
        case GL_BUFFER_USAGE: v = b->usage; break;
        case GL_BUFFER_ACCESS: v = GL_READ_WRITE; break;
        case GL_BUFFER_MAPPED: v = b->mapped; break;
        }
    if (W(2)) qd_w32(q, W(2), v);
}
static void glh_glGetBufferPointerv(qd_t *q)
{
    buf_t *b = target_buf(W(0));
    if (W(2)) qd_w32(q, W(2), b && b->mapped ? b->addr : 0);
}
static void glh_glIsBuffer(qd_t *q) { RET(W(0) && W(0) < MAX_BUF && bufs[W(0)].used); }

/* ---- fences: the host finishes in order, so a fence is done once glFinish ran ---- */
static uint8_t fences[65536];
static void glh_glGenFencesAPPLE(qd_t *q)
{
    for (int i = 0, id = 1; i < (int)W(0); i++) {
        while (id < 65536 && fences[id]) id++;
        if (id >= 65536) return;
        fences[id] = 1;
        qd_w32(q, W(1) + 4 * i, id);
    }
}
static void glh_glDeleteFencesAPPLE(qd_t *q)
{
    for (int i = 0; i < (int)W(0); i++) {
        uint32_t id = qd_r32(q, W(1) + 4 * i);
        if (id < 65536) fences[id] = 0;
    }
}
static void glh_glSetFenceAPPLE(qd_t *q) { if (W(0) < 65536) fences[W(0)] = 2; }
static void glh_glIsFenceAPPLE(qd_t *q) { RET(W(0) < 65536 && fences[W(0)]); }
static void glh_glTestFenceAPPLE(qd_t *q) { (void)q; glp_glFlush(); RET(1); }
static void glh_glFinishFenceAPPLE(qd_t *q) { (void)q; glp_glFinish(); }
static void glh_glTestObjectAPPLE(qd_t *q) { (void)q; RET(1); }
static void glh_glFinishObjectAPPLE(qd_t *q) { (void)q; glp_glFinish(); }

/* ---- pixels ---- */
static int prog_swap_unpack, prog_swap_pack;
static void glh_glPixelStorei(qd_t *q)
{
    GLenum p = W(0);
    GLint v = (GLint)W(1);
    if (p == GL_UNPACK_SWAP_BYTES) { prog_swap_unpack = v; glp_glPixelStorei(p, !v); }
    else if (p == GL_PACK_SWAP_BYTES) { prog_swap_pack = v; glp_glPixelStorei(p, !v); }
    else if (p == GL_UNPACK_CLIENT_STORAGE_APPLE) return;
    else { glp_glPixelStorei(p, v); swallow_enum_error(); }
}
static void glh_glPixelStoref(qd_t *q)
{
    GLenum p = W(0);
    GLint v = (GLint)F(0);
    if (p == GL_UNPACK_SWAP_BYTES) { prog_swap_unpack = v; glp_glPixelStorei(p, !v); }
    else if (p == GL_PACK_SWAP_BYTES) { prog_swap_pack = v; glp_glPixelStorei(p, !v); }
    else if (p != GL_UNPACK_CLIENT_STORAGE_APPLE) glp_glPixelStoref(p, F(0));
}
/* Apple formats the host lacks */
static GLenum fix_internal(GLenum f) { return f == 0x85B9 /* GL_YCBCR_422_APPLE */ ? GL_RGB : f; }
static void glh_glTexImage1D(qd_t *q) { glp_glTexImage1D(W(0), W(1), fix_internal(W(2)), W(3), W(4), W(5), W(6), P(W(7))); }
static void glh_glTexImage2D(qd_t *q)
{
    if (gl_debug())
    {
        GLint tex = 0;
        glp_glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        fprintf(stderr, "qrx-darwin: glTexImage2D %x level %d internal %x %dx%d format %x type %x data %08x swap %d (texture %d)\n",
                W(0), W(1), W(2), W(3), W(4), W(6), W(7), W(8), prog_swap_unpack, tex);
    }
    glp_glTexImage2D(W(0), W(1), fix_internal(W(2)), W(3), W(4), W(5), W(6), W(7), P(W(8)));
    /* a level 0 without data is a render target (filled by glCopyTexSubImage2D) that never gets mipmaps, yet Halo
     * leaves the default mipmapping min filter on it: Apple's drivers sample its base level, where Mesa's would call
     * it incomplete and draw the bare vertex colour. Limit it to level 0 until the program defines more levels */
    if (W(0) == GL_TEXTURE_2D)
        glp_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, W(1) == 0 && !W(8) ? 0 : 1000);
}
static void glh_glTexImage3D(qd_t *q) { if (glp_glTexImage3D) glp_glTexImage3D(W(0), W(1), fix_internal(W(2)), W(3), W(4), W(5), W(6), W(7), W(8), P(W(9))); }
static void glh_glTexSubImage1D(qd_t *q) { glp_glTexSubImage1D(W(0), W(1), W(2), W(3), W(4), W(5), P(W(6))); }
static void glh_glTexSubImage2D(qd_t *q)
{
    if (gl_debug())
        fprintf(stderr, "qrx-darwin: glTexSubImage2D %x level %d at %d,%d %dx%d format %x type %x data %08x swap %d\n",
                W(0), W(1), W(2), W(3), W(4), W(5), W(6), W(7), W(8), prog_swap_unpack);
    glp_glTexSubImage2D(W(0), W(1), W(2), W(3), W(4), W(5), W(6), W(7), P(W(8)));
}
static void glh_glTexSubImage3D(qd_t *q) { if (glp_glTexSubImage3D) glp_glTexSubImage3D(W(0), W(1), W(2), W(3), W(4), W(5), W(6), W(7), W(8), W(9), P(W(10))); }
static void glh_glDrawPixels(qd_t *q) { glp_glDrawPixels(W(0), W(1), W(2), W(3), P(W(4))); }
static void glh_glReadPixels(qd_t *q) { glp_glReadPixels(W(0), W(1), W(2), W(3), W(4), W(5), P(W(6))); }
static void glh_glBitmap(qd_t *q) { glp_glBitmap(W(0), W(1), F(0), F(1), F(2), F(3), P(W(6))); }
static void glh_glGetTexImage(qd_t *q) { glp_glGetTexImage(W(0), W(1), W(2), W(3), P(W(4))); }
static void glh_glCompressedTexImage1D(qd_t *q) { if (glp_glCompressedTexImage1D) glp_glCompressedTexImage1D(W(0), W(1), W(2), W(3), W(4), W(5), P(W(6))); }
static void glh_glCompressedTexImage2D(qd_t *q)
{
    if (gl_debug())
    {
        GLint tex = 0;
        glp_glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        fprintf(stderr, "qrx-darwin: glCompressedTexImage2D %x level %d internal %x %dx%d size %d data %08x (texture %d)\n",
                W(0), W(1), W(2), W(3), W(4), W(6), W(7), tex);
    }
    if (glp_glCompressedTexImage2D) glp_glCompressedTexImage2D(W(0), W(1), W(2), W(3), W(4), W(5), W(6), P(W(7))); }
static void glh_glCompressedTexImage3D(qd_t *q) { if (glp_glCompressedTexImage3D) glp_glCompressedTexImage3D(W(0), W(1), W(2), W(3), W(4), W(5), W(6), W(7), P(W(8))); }
static void glh_glCompressedTexSubImage1D(qd_t *q) { if (glp_glCompressedTexSubImage1D) glp_glCompressedTexSubImage1D(W(0), W(1), W(2), W(3), W(4), W(5), P(W(6))); }
static void glh_glCompressedTexSubImage2D(qd_t *q) { if (glp_glCompressedTexSubImage2D) glp_glCompressedTexSubImage2D(W(0), W(1), W(2), W(3), W(4), W(5), W(6), W(7), P(W(8))); }
static void glh_glCompressedTexSubImage3D(qd_t *q) { if (glp_glCompressedTexSubImage3D) glp_glCompressedTexSubImage3D(W(0), W(1), W(2), W(3), W(4), W(5), W(6), W(7), W(8), W(9), P(W(10))); }
static void glh_glPolygonStipple(qd_t *q) { glp_glPolygonStipple(P(W(0))); }
static void glh_glGetPolygonStipple(qd_t *q) { glp_glGetPolygonStipple(P(W(0))); }
static void glh_glTextureRangeAPPLE(qd_t *q) { (void)q; }
static int apple_texparam(GLenum p) { return p == GL_TEXTURE_STORAGE_HINT_APPLE || p == 0x85B1 /* client storage */; }
static void glh_glTexParameteri(qd_t *q) { if (!apple_texparam(W(1))) { glp_glTexParameteri(W(0), W(1), W(2)); swallow_enum_error(); } }
static void glh_glTexParameterf(qd_t *q) { if (!apple_texparam(W(1))) { glp_glTexParameterf(W(0), W(1), F(0)); swallow_enum_error(); } }
/* Apple-only enums: the host rejects them; the error must not reach the program */
static void swallow_enum_error(void)
{
    GLenum e = glp_glGetError();
    if (e != GL_NO_ERROR && e != GL_INVALID_ENUM && !own_error)
        own_error = e;
}
static void glh_glHint(qd_t *q)
{
    GLenum t = W(0);
    if ((t >= 0x85B0 && t <= 0x85BF) || t == 0x8536)
        return;
    glp_glHint(t, W(1));
    swallow_enum_error();
}

/* ---- names ---- */
#define GENDEL(gen, del) \
    static void glh_##gen(qd_t *q) \
    { \
        int n = W(0); \
        if (n <= 0 || !glp_##gen) return; \
        GLuint *t = malloc(n * sizeof *t); \
        glp_##gen(n, t); \
        out32(q, W(1), t, n); \
        free(t); \
    } \
    static void glh_##del(qd_t *q) \
    { \
        int n = W(0); \
        if (n <= 0 || !glp_##del) return; \
        GLuint *t = malloc(n * sizeof *t); \
        qd_gl_in(q, t, W(1), n, 4); \
        glp_##del(n, t); \
        free(t); \
    }
GENDEL(glGenTextures, glDeleteTextures)
GENDEL(glGenQueries, glDeleteQueries)
GENDEL(glGenProgramsARB, glDeleteProgramsARB)
GENDEL(glGenRenderbuffersEXT, glDeleteRenderbuffersEXT)
GENDEL(glGenFramebuffersEXT, glDeleteFramebuffersEXT)
static void glh_glAreTexturesResident(qd_t *q)
{
    for (int i = 0; i < (int)W(0); i++)
        if (W(2)) *qd_ptr(q, W(2) + i) = 1;
    RET(1);
}
static void glh_glPrioritizeTextures(qd_t *q) { (void)q; }

/* ---- parameter vectors ---- */
static int pname_count(GLenum p)
{
    switch (p) {
    case GL_MODELVIEW_MATRIX: case GL_PROJECTION_MATRIX: case GL_TEXTURE_MATRIX: case GL_COLOR_MATRIX:
    case GL_TRANSPOSE_MODELVIEW_MATRIX: case GL_TRANSPOSE_PROJECTION_MATRIX: case GL_TRANSPOSE_TEXTURE_MATRIX:
        return 16;
    case GL_AMBIENT: case GL_DIFFUSE: case GL_SPECULAR: case GL_POSITION: case GL_EMISSION: case GL_AMBIENT_AND_DIFFUSE:
    case GL_TEXTURE_ENV_COLOR: case GL_TEXTURE_BORDER_COLOR: case GL_FOG_COLOR: case GL_OBJECT_PLANE: case GL_EYE_PLANE:
    case GL_LIGHT_MODEL_AMBIENT: case GL_VIEWPORT: case GL_SCISSOR_BOX: case GL_COLOR_CLEAR_VALUE: case GL_CURRENT_COLOR:
    case GL_COLOR_WRITEMASK: case GL_CURRENT_TEXTURE_COORDS: case GL_CURRENT_RASTER_POSITION:
    case GL_CURRENT_RASTER_COLOR: case GL_CURRENT_RASTER_TEXTURE_COORDS: case GL_ACCUM_CLEAR_VALUE:
    case GL_BLEND_COLOR: case GL_CURRENT_SECONDARY_COLOR:
        return 4;
    case GL_SPOT_DIRECTION: case GL_COLOR_INDEXES: case GL_CURRENT_NORMAL: case GL_POINT_DISTANCE_ATTENUATION:
        return 3;
    case GL_DEPTH_RANGE: case GL_MAX_VIEWPORT_DIMS: case GL_POINT_SIZE_RANGE: case GL_LINE_WIDTH_RANGE:
    case GL_ALIASED_POINT_SIZE_RANGE: case GL_ALIASED_LINE_WIDTH_RANGE: case GL_POLYGON_MODE:
        return 2;
    default:
        return 1;
    }
}
#define SETV(name, T, sz, call) \
    static void glh_##name(qd_t *q) \
    { \
        T v[16] = { 0 }; \
        qd_gl_in(q, v, W(npre), pname_count(W(npre - 1)), sz); \
        call; \
    }
#define npre 2
SETV(glLightfv, GLfloat, 4, glp_glLightfv(W(0), W(1), v))
SETV(glLightiv, GLint, 4, glp_glLightiv(W(0), W(1), v))
SETV(glMaterialfv, GLfloat, 4, glp_glMaterialfv(W(0), W(1), v))
SETV(glMaterialiv, GLint, 4, glp_glMaterialiv(W(0), W(1), v))
SETV(glTexEnvfv, GLfloat, 4, glp_glTexEnvfv(W(0), W(1), v))
SETV(glTexEnviv, GLint, 4, glp_glTexEnviv(W(0), W(1), v))
SETV(glTexParameterfv, GLfloat, 4, if (!apple_texparam(W(1))) glp_glTexParameterfv(W(0), W(1), v))
SETV(glTexParameteriv, GLint, 4, if (!apple_texparam(W(1))) glp_glTexParameteriv(W(0), W(1), v))
SETV(glTexGenfv, GLfloat, 4, glp_glTexGenfv(W(0), W(1), v))
SETV(glTexGeniv, GLint, 4, glp_glTexGeniv(W(0), W(1), v))
SETV(glTexGendv, GLdouble, 8, glp_glTexGendv(W(0), W(1), v))
#undef npre
#define npre 1
SETV(glFogfv, GLfloat, 4, glp_glFogfv(W(0), v))
SETV(glFogiv, GLint, 4, glp_glFogiv(W(0), v))
SETV(glLightModelfv, GLfloat, 4, glp_glLightModelfv(W(0), v))
SETV(glLightModeliv, GLint, 4, glp_glLightModeliv(W(0), v))
SETV(glPointParameterfv, GLfloat, 4, if (glp_glPointParameterfv) glp_glPointParameterfv(W(0), v))
SETV(glPointParameteriv, GLint, 4, if (glp_glPointParameteriv) glp_glPointParameteriv(W(0), v))
#undef npre
static void glh_glClipPlane(qd_t *q)
{
    GLdouble v[4];
    qd_gl_in(q, v, W(1), 4, 8);
    glp_glClipPlane(W(0), v);
}

/* ---- queries ---- */
static GLint special_int(GLenum p, int *ok)
{
    *ok = 1;
    switch (p) {
    case GL_UNPACK_SWAP_BYTES: return prog_swap_unpack;
    case GL_PACK_SWAP_BYTES: return prog_swap_pack;
    case GL_ARRAY_BUFFER_BINDING: return bound_array;
    case GL_ELEMENT_ARRAY_BUFFER_BINDING: return bound_elem;
    case 0x85B5: /* GL_VERTEX_ARRAY_BINDING_APPLE */ return (GLint)(vao - vaos);
    case GL_CLIENT_ACTIVE_TEXTURE: return GL_TEXTURE0 + client_tex;
    case GL_VERTEX_ARRAY: return vao->a[A_VERTEX].enabled;
    case GL_NORMAL_ARRAY: return vao->a[A_NORMAL].enabled;
    case GL_COLOR_ARRAY: return vao->a[A_COLOR].enabled;
    case GL_TEXTURE_COORD_ARRAY: return vao->a[A_TEX0 + client_tex].enabled;
    case GL_VERTEX_ARRAY_SIZE: return vao->a[A_VERTEX].size;
    case GL_VERTEX_ARRAY_TYPE: return vao->a[A_VERTEX].type;
    case GL_VERTEX_ARRAY_STRIDE: return vao->a[A_VERTEX].stride;
    }
    *ok = 0;
    return 0;
}
static void glh_glGetIntegerv(qd_t *q)
{
    GLint v[64] = { 0 };
    int ok;
    v[0] = special_int(W(0), &ok);
    if (!ok) glp_glGetIntegerv(W(0), v);
    int n = W(0) == GL_COMPRESSED_TEXTURE_FORMATS ? 0 : pname_count(W(0));
    out32(q, W(1), v, n);
}
static void glh_glGetBooleanv(qd_t *q)
{
    GLboolean v[64] = { 0 };
    int ok;
    GLint s = special_int(W(0), &ok);
    if (ok) v[0] = s != 0;
    else glp_glGetBooleanv(W(0), v);
    if (W(1)) memcpy(qd_ptr(q, W(1)), v, pname_count(W(0)));
}
static void glh_glGetFloatv(qd_t *q)
{
    GLfloat v[64] = { 0 };
    int ok;
    GLint s = special_int(W(0), &ok);
    if (ok) v[0] = (GLfloat)s;
    else glp_glGetFloatv(W(0), v);
    out32(q, W(1), v, pname_count(W(0)));
}
static void glh_glGetDoublev(qd_t *q)
{
    GLdouble v[64] = { 0 };
    int ok;
    GLint s = special_int(W(0), &ok);
    if (ok) v[0] = s;
    else glp_glGetDoublev(W(0), v);
    out64(q, W(1), v, pname_count(W(0)));
}
#define GETV(name, T, args) \
    static void glh_##name(qd_t *q) \
    { \
        T v[64] = { 0 }; \
        glp_##name args; \
        out32(q, W(npost), v, pname_count(W(npost - 1))); \
    }
#define npost 2
GETV(glGetLightfv, GLfloat, (W(0), W(1), v))
GETV(glGetLightiv, GLint, (W(0), W(1), v))
GETV(glGetMaterialfv, GLfloat, (W(0), W(1), v))
GETV(glGetMaterialiv, GLint, (W(0), W(1), v))
GETV(glGetTexEnvfv, GLfloat, (W(0), W(1), v))
GETV(glGetTexEnviv, GLint, (W(0), W(1), v))
GETV(glGetTexParameterfv, GLfloat, (W(0), W(1), v))
GETV(glGetTexParameteriv, GLint, (W(0), W(1), v))
GETV(glGetTexGenfv, GLfloat, (W(0), W(1), v))
GETV(glGetTexGeniv, GLint, (W(0), W(1), v))
GETV(glGetQueryiv, GLint, (W(0), W(1), v))
GETV(glGetQueryObjectiv, GLint, (W(0), W(1), v))
GETV(glGetQueryObjectuiv, GLuint, (W(0), W(1), v))
#undef npost
#define npost 3
GETV(glGetTexLevelParameterfv, GLfloat, (W(0), W(1), W(2), v))
GETV(glGetTexLevelParameteriv, GLint, (W(0), W(1), W(2), v))
#undef npost
static void glh_glGetTexGendv(qd_t *q)
{
    GLdouble v[4] = { 0 };
    glp_glGetTexGendv(W(0), W(1), v);
    out64(q, W(2), v, pname_count(W(1)));
}
static void glh_glGetClipPlane(qd_t *q)
{
    GLdouble v[4] = { 0 };
    glp_glGetClipPlane(W(0), v);
    out64(q, W(1), v, 4);
}
static void glh_glIsEnabled(qd_t *q)
{
    int ok;
    GLint s = special_int(W(0), &ok);
    RET(ok ? s != 0 : glp_glIsEnabled(W(0)));
}
static void glh_glEnable(qd_t *q)
{
    int i = client_index(W(0));
    if (i >= 0 && W(0) != GL_TEXTURE_COORD_ARRAY) { vao->a[i].enabled = 1; return; }   /* some programs do this */
    static const char *off = (const char *)1;
    if (off == (const char *)1) off = getenv("QRX_DARWIN_GL_OFF");   /* debugging: capabilities left off, "8804,de1" */
    if (off) {
        char hex[16];
        snprintf(hex, sizeof hex, "%x", W(0));
        for (const char *t = off; t && *t; t = strchr(t, ',') ? strchr(t, ',') + 1 : NULL)
            if (!strncmp(t, hex, strlen(hex)) && (t[strlen(hex)] == ',' || !t[strlen(hex)])) return;
    }
    if (W(0) != GL_VERTEX_ARRAY_RANGE_APPLE && W(0) != 0x8A12 /* multithreaded */) { glp_glEnable(W(0)); swallow_enum_error(); }
}
static void glh_glDisable(qd_t *q)
{
    if (W(0) != GL_VERTEX_ARRAY_RANGE_APPLE && W(0) != 0x8A12) { glp_glDisable(W(0)); swallow_enum_error(); }
}

/* strings live in the PowerPC space once each */
static void glh_glGetString(qd_t *q)
{
    static uint32_t cache[8];
    GLenum n = W(0);
    int i = n == GL_VENDOR ? 0 : n == GL_RENDERER ? 1 : n == GL_VERSION ? 2 : n == GL_EXTENSIONS ? 3 : n == GL_SHADING_LANGUAGE_VERSION ? 4 : -1;
    if (i < 0) { RET(0); return; }
    if (!cache[i]) {
        const char *h = (const char *)glp_glGetString(n);
        char buf[16384];
        if (i == 1) {
            snprintf(buf, sizeof buf, "QRXDarwin on %s", h ? h : "host OpenGL");
        } else if (i == 2) {
            snprintf(buf, sizeof buf, "2.1 QRXDarwin");     /* what Leopard's drivers offered */
        } else if (i == 4) {
            snprintf(buf, sizeof buf, "1.20");
        } else if (i == 3) {
            /* the host's extensions the bridge passes through, plus the Apple ones it emulates */
            static const char *const keep[] = {
                "GL_ARB_multitexture", "GL_ARB_texture_env_combine", "GL_ARB_texture_env_dot3", "GL_ARB_texture_env_add",
                "GL_ARB_texture_cube_map", "GL_ARB_texture_compression", "GL_EXT_texture_compression_s3tc",
                "GL_ARB_texture_border_clamp", "GL_ARB_texture_mirrored_repeat", "GL_ARB_depth_texture", "GL_ARB_shadow",
                "GL_ARB_vertex_program", "GL_ARB_fragment_program", "GL_ARB_vertex_buffer_object",
                "GL_ARB_shader_objects", "GL_ARB_vertex_shader", "GL_ARB_fragment_shader", "GL_ARB_shading_language_100",
                "GL_ARB_point_sprite", "GL_ARB_texture_non_power_of_two", "GL_ARB_occlusion_query",
                "GL_ARB_texture_rectangle", "GL_EXT_texture_rectangle", "GL_EXT_texture_filter_anisotropic",
                "GL_EXT_texture_lod_bias", "GL_EXT_blend_color", "GL_EXT_blend_minmax", "GL_EXT_blend_subtract",
                "GL_EXT_blend_func_separate", "GL_EXT_bgra", "GL_EXT_abgr", "GL_EXT_packed_pixels", "GL_EXT_draw_range_elements",
                "GL_EXT_secondary_color", "GL_EXT_fog_coord", "GL_EXT_stencil_wrap", "GL_EXT_separate_specular_color",
                "GL_EXT_rescale_normal", "GL_EXT_texture_edge_clamp", "GL_SGIS_texture_edge_clamp", "GL_SGIS_generate_mipmap",
                "GL_SGIS_texture_lod", "GL_EXT_framebuffer_object", "GL_EXT_multi_draw_arrays", "GL_NV_blend_square",
                "GL_ARB_texture_env_crossbar", "GL_ARB_transpose_matrix", "GL_ARB_window_pos", "GL_ARB_point_parameters",
                NULL };
            const char *all = (const char *)glp_glGetString(GL_EXTENSIONS);
            size_t o = 0;
            buf[0] = 0;
            for (int k = 0; keep[k]; k++) {
                const char *f = all ? strstr(all, keep[k]) : NULL;
                size_t l = strlen(keep[k]);
                if (f && (f[l] == ' ' || !f[l]))
                    o += snprintf(buf + o, sizeof buf - o, "%s ", keep[k]);
            }
            snprintf(buf + o, sizeof buf - o, "GL_APPLE_vertex_array_object GL_APPLE_vertex_array_range GL_APPLE_fence "
                     "GL_APPLE_client_storage GL_APPLE_texture_range GL_APPLE_element_array GL_APPLE_packed_pixels");
        } else {
            snprintf(buf, sizeof buf, "%s", h ? h : "QRX");
        }
        cache[i] = qd_strdup(q, buf);
    }
    RET(cache[i]);
}

static void glh_glCallLists(qd_t *q)
{
    int n = W(0);
    GLenum type = W(1);
    if (n <= 0) return;
    int ts = type == GL_2_BYTES ? 2 : type == GL_3_BYTES ? 3 : type == GL_4_BYTES ? 4 : type_size(type);
    if (ts == 1 || type == GL_2_BYTES || type == GL_3_BYTES || type == GL_4_BYTES) {
        glp_glCallLists(n, type, P(W(2)));
        return;
    }
    void *t = malloc((size_t)n * ts);
    qd_gl_in(q, t, W(2), n, ts);
    glp_glCallLists(n, type, t);
    free(t);
}

/* ---- shaders and programs ---- */
static void glh_glShaderSource(qd_t *q)
{
    int n = W(1);
    uint32_t strs = W(2), lens = W(3);
    const GLchar **s = calloc(n ? n : 1, sizeof *s);
    GLint *l = calloc(n ? n : 1, sizeof *l);
    for (int i = 0; i < n; i++) {
        s[i] = (const GLchar *)qd_ptr(q, qd_r32(q, strs + 4 * i));
        l[i] = lens ? (GLint)qd_r32(q, lens + 4 * i) : -1;
    }
    if (glp_glShaderSource) glp_glShaderSource(W(0), n, s, l);
    free(s);
    free(l);
}
static void glh_glGetUniformLocation(qd_t *q) { RET(glp_glGetUniformLocation ? glp_glGetUniformLocation(W(0), P(W(1))) : -1); }
static void glh_glGetAttribLocation(qd_t *q) { RET(glp_glGetAttribLocation ? glp_glGetAttribLocation(W(0), P(W(1))) : -1); }
static void glh_glBindAttribLocation(qd_t *q) { if (glp_glBindAttribLocation) glp_glBindAttribLocation(W(0), W(1), P(W(2))); }
#define UNIV(name, T, k, call) \
    static void glh_##name(qd_t *q) \
    { \
        int n = W(1); \
        if (n <= 0 || !glp_##name) return; \
        T *v = malloc((size_t)n * k * sizeof *v); \
        qd_gl_in(q, v, W(npre), n * k, 4); \
        call; \
        free(v); \
    }
#define npre 2
UNIV(glUniform1fv, GLfloat, 1, glp_glUniform1fv(W(0), n, v))
UNIV(glUniform2fv, GLfloat, 2, glp_glUniform2fv(W(0), n, v))
UNIV(glUniform3fv, GLfloat, 3, glp_glUniform3fv(W(0), n, v))
UNIV(glUniform4fv, GLfloat, 4, glp_glUniform4fv(W(0), n, v))
UNIV(glUniform1iv, GLint, 1, glp_glUniform1iv(W(0), n, v))
UNIV(glUniform2iv, GLint, 2, glp_glUniform2iv(W(0), n, v))
UNIV(glUniform3iv, GLint, 3, glp_glUniform3iv(W(0), n, v))
UNIV(glUniform4iv, GLint, 4, glp_glUniform4iv(W(0), n, v))
#undef npre
#define npre 3
UNIV(glUniformMatrix2fv, GLfloat, 4, glp_glUniformMatrix2fv(W(0), n, W(2), v))
UNIV(glUniformMatrix3fv, GLfloat, 9, glp_glUniformMatrix3fv(W(0), n, W(2), v))
UNIV(glUniformMatrix4fv, GLfloat, 16, glp_glUniformMatrix4fv(W(0), n, W(2), v))
#undef npre
#define GETI(name) \
    static void glh_##name(qd_t *q) \
    { \
        GLint v[4] = { 0 }; \
        if (glp_##name) glp_##name(W(0), W(1), v); \
        if (W(2)) qd_w32(q, W(2), v[0]); \
    }
GETI(glGetShaderiv)
GETI(glGetProgramiv)
GETI(glGetObjectParameterivARB)
GETI(glGetProgramivARB)
#define LOG(name) \
    static void glh_##name(qd_t *q) \
    { \
        GLsizei len = 0; \
        if (glp_##name && W(1) > 0) glp_##name(W(0), W(1), &len, P(W(3))); \
        if (W(2)) qd_w32(q, W(2), len); \
    }
LOG(glGetShaderInfoLog)
LOG(glGetProgramInfoLog)
LOG(glGetInfoLogARB)
/* auxiliary buffers (GL_AUX0..3: Halo renders its effect textures there and copies them out):
 * the host window has none, so each is a framebuffer object of the window's size */
#define GL_AUX0_ 0x0409
static GLuint aux_fbo[4], aux_tex[4], aux_depth[4];
static int aux_w[4], aux_h[4], aux_draw = -1, aux_read = -1;
static int win_w_(void);
static int win_h_(void);
static void aux_bind(GLenum target, int i)
{
    if (i >= 0 && (!aux_fbo[i] || aux_w[i] != win_w_() || aux_h[i] != win_h_())) {
        if (!aux_fbo[i]) {
            glp_glGenFramebuffersEXT(1, &aux_fbo[i]);
            glp_glGenTextures(1, &aux_tex[i]);
            glp_glGenRenderbuffersEXT(1, &aux_depth[i]);
        }
        aux_w[i] = win_w_();
        aux_h[i] = win_h_();
        GLint tex = 0, rb = 0, df = 0, rf = 0;
        glp_glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        glp_glGetIntegerv(0x8CA7 /* GL_RENDERBUFFER_BINDING */, &rb);
        glp_glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &df);
        glp_glGetIntegerv(0x8CAA /* GL_READ_FRAMEBUFFER_BINDING */, &rf);
        glp_glBindTexture(GL_TEXTURE_2D, aux_tex[i]);
        glp_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, aux_w[i], aux_h[i], 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glp_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glp_glBindTexture(GL_TEXTURE_2D, tex);
        glp_glBindRenderbufferEXT(0x8D41, aux_depth[i]);
        glp_glRenderbufferStorageEXT(0x8D41, 0x88F0 /* GL_DEPTH24_STENCIL8 */, aux_w[i], aux_h[i]);
        glp_glBindRenderbufferEXT(0x8D41, rb);
        glp_glBindFramebufferEXT(0x8D40, aux_fbo[i]);
        glp_glFramebufferTexture2DEXT(0x8D40, 0x8CE0, GL_TEXTURE_2D, aux_tex[i], 0);
        glp_glFramebufferRenderbufferEXT(0x8D40, 0x8D00 /* depth */, 0x8D41, aux_depth[i]);
        glp_glFramebufferRenderbufferEXT(0x8D40, 0x8D20 /* stencil */, 0x8D41, aux_depth[i]);
        glp_glBindFramebufferEXT(0x8CA9, df);
        glp_glBindFramebufferEXT(0x8CA8, rf);
    }
    glp_glBindFramebufferEXT(target, i >= 0 ? aux_fbo[i] : 0);
}
static void glh_glCopyTexSubImage2D(qd_t *q)
{
    if (gl_debug()) {
        static int n;
        GLint tex = 0, rf = 0;
        glp_glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
        glp_glGetIntegerv(0x8CAA, &rf);
        if (n++ < 40)
            fprintf(stderr, "qrx-darwin: glCopyTexSubImage2D %x level %d to %d,%d from %d,%d %dx%d: texture %d, read fb %d (aux %d)\n",
                    W(0), W(1), W(2), W(3), W(4), W(5), W(6), W(7), tex, rf, aux_read);
    }
    glp_glCopyTexSubImage2D(W(0), W(1), W(2), W(3), W(4), W(5), W(6), W(7));
}
static void glh_glDrawBuffer(qd_t *q)
{
    GLenum m = W(0);
    if (m >= GL_AUX0_ && m < GL_AUX0_ + 4 && glp_glBindFramebufferEXT) {
        aux_draw = (int)(m - GL_AUX0_);
        aux_bind(0x8CA9 /* GL_DRAW_FRAMEBUFFER */, aux_draw);
        glp_glDrawBuffer(0x8CE0 /* GL_COLOR_ATTACHMENT0 */);
        return;
    }
    if (aux_draw >= 0) { aux_draw = -1; aux_bind(0x8CA9, -1); }
    glp_glDrawBuffer(m);
}
static void glh_glReadBuffer(qd_t *q)
{
    GLenum m = W(0);
    if (m >= GL_AUX0_ && m < GL_AUX0_ + 4 && glp_glBindFramebufferEXT) {
        aux_read = (int)(m - GL_AUX0_);
        aux_bind(0x8CA8 /* GL_READ_FRAMEBUFFER */, aux_read);
        glp_glReadBuffer(0x8CE0);
        return;
    }
    if (aux_read >= 0) { aux_read = -1; aux_bind(0x8CA8, -1); }
    glp_glReadBuffer(m);
}
static void glh_glClear(qd_t *q)
{
    if (getenv("QRX_DARWIN_GL_GREY")) glp_glClearColor(0.5f, 0.5f, 0.5f, 1);   /* debugging: black drawing shows */
    if (gl_debug() && aux_draw >= 0) {
        static int n;
        GLfloat cc[4]; GLint sc[4];
        glp_glGetFloatv(GL_COLOR_CLEAR_VALUE, cc);
        glp_glGetIntegerv(GL_SCISSOR_BOX, sc);
        if (n++ < 20)
            fprintf(stderr, "qrx-darwin: aux %d clear %x to %g %g %g %g, scissor %d (%d %d %d %d)\n", aux_draw, W(0), cc[0], cc[1], cc[2],
                    cc[3], glp_glIsEnabled(GL_SCISSOR_TEST), sc[0], sc[1], sc[2], sc[3]);
    }
    glp_glClear(W(0));
}
static void glh_glProgramEnvParameter4fvARB(qd_t *q)
{
    GLfloat v[4] = { 0, 0, 0, 0 };
    qd_gl_in(q, v, W(2), 4, 4);
    static int n;
    if (getenv("QRX_DARWIN_GL_FRAME") && (long)frames == atol(getenv("QRX_DARWIN_GL_FRAME")) && n++ < 3000)
        fprintf(stderr, "qrx-darwin: env %x[%u] = %g %g %g %g\n", W(0), W(1), v[0], v[1], v[2], v[3]);
    if (glp_glProgramEnvParameter4fvARB) glp_glProgramEnvParameter4fvARB(W(0), W(1), v);
}
static void glh_glProgramStringARB(qd_t *q)
{
    if (!glp_glProgramStringARB) return;
    /* Apple's parser accepts "ALIAS name = result.x;", which the specification (and Mesa) spells
     * "OUTPUT name = result.x;": the text is passed on with that changed */
    uint32_t len = W(2);
    const char *src = (const char *)P(W(3));
    char *txt = malloc((size_t)len * 2 + 1);    /* room for the longer keyword */
    if (!txt) return;
    memcpy(txt, src, len);
    txt[len] = 0;
    for (char *a = txt; (a = strstr(a, "ALIAS")) != NULL; a += 5) {
        char *e = a + 5;
        while (*e == ' ' || *e == '\t') e++;
        while (*e && *e != '=' && *e != ';' && *e != '\n') e++;
        if (*e != '=') continue;
        e++;
        while (*e == ' ' || *e == '\t') e++;
        if (!strncmp(e, "result.", 7) && (a == txt || a[-1] == '\n' || a[-1] == ' ' || a[-1] == '\t'))
            memmove(a + 6, a + 5, strlen(a + 5) + 1), memcpy(a, "OUTPUT", 6), len++;
    }
    glp_glProgramStringARB(W(0), W(1), len, txt);
    if (getenv("QRX_DARWIN_GL_DEBUG") && getenv("QRX_DARWIN_GL_DEBUG")[0] == 'p') {
        GLint id = 0;
        glp_glGetProgramivARB(W(0), 0x8677 /* GL_PROGRAM_BINDING_ARB */, &id);
        fprintf(stderr, "qrx-darwin: program %x #%d\n%s\n=====\n", W(0), id, txt);
    }
    static int dbg = -1;
    if (dbg < 0) dbg = getenv("QRX_DARWIN_GL_DEBUG") != NULL;
    if (dbg) {                          /* the host's verdict on the program, for debugging */
        GLint pos = -1;
        glp_glGetIntegerv(0x864B /* GL_PROGRAM_ERROR_POSITION_ARB */, &pos);
        if (pos >= 0) {
            const char *msg = (const char *)glp_glGetString(0x8874 /* GL_PROGRAM_ERROR_STRING_ARB */);
            fprintf(stderr, "qrx-darwin: program error at %d: %s\n---\n%s\n---\n", pos, msg ? msg : "?", txt);
        }
    }
    free(txt);
}
static void glh_glDrawBuffers(qd_t *q)
{
    GLenum v[16];
    int n = W(0) > 16 ? 16 : W(0);
    qd_gl_in(q, v, W(1), n, 4);
    if (glp_glDrawBuffers) glp_glDrawBuffers(n, v);
}

/* ======================================================================================== */
/* host window, context and input                                                            */
/* ======================================================================================== */
static SDL_Window *win;
static SDL_GLContext glctx;
static int win_w = 640, win_h = 480;
static uint32_t start_ms;
static uint8_t keymap[16];          /* Mac KeyMap: bit k%8 of byte k/8 */
static int mouse_x, mouse_y, mouse_down;
static int quit_requested;

/* key events for the Event Manager */
#define KQ 64
static struct { uint8_t down, code; uint16_t ch, mods; } kq[KQ];
static uint16_t kq_last_mods;
static int kq_head, kq_tail;

static void *get_proc(const char *n) { return SDL_GL_GetProcAddress(n); }

static void screen_env(void);
static void host_window(int w, int h)
{
    screen_env();
    /* tiny drawables are renderer probes (Halo checks the renderer in a 10x10 window): they do not
     * size the window, whose surface does not follow every later resize (SDL's offscreen driver) */
    if (w > 0 && h > 0 && (w >= 64 || h >= 64)) {
        win_w = w;
        win_h = h;
    }
    if (win) {
        int cw, ch;
        SDL_GetWindowSize(win, &cw, &ch);
        if (cw != win_w || ch != win_h)
            SDL_SetWindowSize(win, win_w, win_h);
        return;
    }
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");      /* SIGTERM/SIGINT end the process, as for any Unix program */
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) < 0) {
        fprintf(stderr, "qrx-darwin: SDL: %s\n", SDL_GetError());
        exit(1);
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);     /* destination alpha (masks such as Halo's motion tracker) */
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    const char *title = getenv("QRX_DARWIN_TITLE");
    win = SDL_CreateWindow(title ? title : "QRXDarwin", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h,
                           SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
    if (!win || !(glctx = SDL_GL_CreateContext(win))) {
        fprintf(stderr, "qrx-darwin: no OpenGL window: %s\n", SDL_GetError());
        exit(1);
    }
    SDL_GL_SetSwapInterval(getenv("QRX_DARWIN_VSYNC") ? 1 : 0);
    qd_gl_load(get_proc);
    /* big-endian pixel data from the program */
    glp_glPixelStorei(GL_UNPACK_SWAP_BYTES, 1);
    glp_glPixelStorei(GL_PACK_SWAP_BYTES, 1);
    if (getenv("QRX_DARWIN_TRACE_GL"))
        fprintf(stderr, "qrx-darwin: OpenGL %s | %s | %s\n", glp_glGetString(GL_VENDOR), glp_glGetString(GL_RENDERER),
                glp_glGetString(GL_VERSION));
}

/* Mac virtual key codes for SDL scancodes */
static int mac_key(SDL_Scancode s)
{
    static const struct { SDL_Scancode s; uint8_t k; } m[] = {
        { SDL_SCANCODE_A, 0x00 }, { SDL_SCANCODE_S, 0x01 }, { SDL_SCANCODE_D, 0x02 }, { SDL_SCANCODE_F, 0x03 },
        { SDL_SCANCODE_H, 0x04 }, { SDL_SCANCODE_G, 0x05 }, { SDL_SCANCODE_Z, 0x06 }, { SDL_SCANCODE_X, 0x07 },
        { SDL_SCANCODE_C, 0x08 }, { SDL_SCANCODE_V, 0x09 }, { SDL_SCANCODE_B, 0x0B }, { SDL_SCANCODE_Q, 0x0C },
        { SDL_SCANCODE_W, 0x0D }, { SDL_SCANCODE_E, 0x0E }, { SDL_SCANCODE_R, 0x0F }, { SDL_SCANCODE_Y, 0x10 },
        { SDL_SCANCODE_T, 0x11 }, { SDL_SCANCODE_1, 0x12 }, { SDL_SCANCODE_2, 0x13 }, { SDL_SCANCODE_3, 0x14 },
        { SDL_SCANCODE_4, 0x15 }, { SDL_SCANCODE_6, 0x16 }, { SDL_SCANCODE_5, 0x17 }, { SDL_SCANCODE_EQUALS, 0x18 },
        { SDL_SCANCODE_9, 0x19 }, { SDL_SCANCODE_7, 0x1A }, { SDL_SCANCODE_MINUS, 0x1B }, { SDL_SCANCODE_8, 0x1C },
        { SDL_SCANCODE_0, 0x1D }, { SDL_SCANCODE_RIGHTBRACKET, 0x1E }, { SDL_SCANCODE_O, 0x1F }, { SDL_SCANCODE_U, 0x20 },
        { SDL_SCANCODE_LEFTBRACKET, 0x21 }, { SDL_SCANCODE_I, 0x22 }, { SDL_SCANCODE_P, 0x23 }, { SDL_SCANCODE_RETURN, 0x24 },
        { SDL_SCANCODE_L, 0x25 }, { SDL_SCANCODE_J, 0x26 }, { SDL_SCANCODE_APOSTROPHE, 0x27 }, { SDL_SCANCODE_K, 0x28 },
        { SDL_SCANCODE_SEMICOLON, 0x29 }, { SDL_SCANCODE_BACKSLASH, 0x2A }, { SDL_SCANCODE_COMMA, 0x2B },
        { SDL_SCANCODE_SLASH, 0x2C }, { SDL_SCANCODE_N, 0x2D }, { SDL_SCANCODE_M, 0x2E }, { SDL_SCANCODE_PERIOD, 0x2F },
        { SDL_SCANCODE_TAB, 0x30 }, { SDL_SCANCODE_SPACE, 0x31 }, { SDL_SCANCODE_GRAVE, 0x32 },
        { SDL_SCANCODE_BACKSPACE, 0x33 }, { SDL_SCANCODE_ESCAPE, 0x35 }, { SDL_SCANCODE_LGUI, 0x37 },
        { SDL_SCANCODE_RGUI, 0x37 }, { SDL_SCANCODE_LSHIFT, 0x38 }, { SDL_SCANCODE_RSHIFT, 0x38 },
        { SDL_SCANCODE_CAPSLOCK, 0x39 }, { SDL_SCANCODE_LALT, 0x3A }, { SDL_SCANCODE_RALT, 0x3A },
        { SDL_SCANCODE_LCTRL, 0x3B }, { SDL_SCANCODE_RCTRL, 0x3B }, { SDL_SCANCODE_F1, 0x7A }, { SDL_SCANCODE_F2, 0x78 },
        { SDL_SCANCODE_F3, 0x63 }, { SDL_SCANCODE_F4, 0x76 }, { SDL_SCANCODE_F5, 0x60 }, { SDL_SCANCODE_F6, 0x61 },
        { SDL_SCANCODE_F7, 0x62 }, { SDL_SCANCODE_F8, 0x64 }, { SDL_SCANCODE_F9, 0x65 }, { SDL_SCANCODE_F10, 0x6D },
        { SDL_SCANCODE_F11, 0x67 }, { SDL_SCANCODE_F12, 0x6F }, { SDL_SCANCODE_LEFT, 0x7B }, { SDL_SCANCODE_RIGHT, 0x7C },
        { SDL_SCANCODE_DOWN, 0x7D }, { SDL_SCANCODE_UP, 0x7E }, { SDL_SCANCODE_DELETE, 0x75 }, { SDL_SCANCODE_HOME, 0x73 },
        { SDL_SCANCODE_END, 0x77 }, { SDL_SCANCODE_PAGEUP, 0x74 }, { SDL_SCANCODE_PAGEDOWN, 0x79 },
        { SDL_SCANCODE_KP_ENTER, 0x4C },
    };
    for (size_t i = 0; i < sizeof m / sizeof *m; i++)
        if (m[i].s == s)
            return m[i].k;
    return -1;
}
static uint16_t mac_char(int k)
{
    static const char *const ch = "asdfhgzxcv\0bqweryt123465=97-80]ou[ip\rlj'k;\\,/nm.\t `";
    static const char *const sh = "ASDFHGZXCV\0BQWERYT!@#$^%+(&_*)}OU{IP\rLJ\"K:|<?NM>\t ~";
    if (k >= 0 && k <= 0x32) return (uint8_t)((keymap[0x38 >> 3] & (1 << (0x38 & 7))) ? sh[k] : ch[k]);
    switch (k) {
    case 0x33: return 8;
    case 0x35: return 27;
    case 0x4C: return 3;
    case 0x7B: return 28;
    case 0x7C: return 29;
    case 0x7E: return 30;
    case 0x7D: return 31;
    case 0x75: return 127;
    }
    return 0;
}
static void key_event(int k, int down)
{
    if (k < 0) return;
    if (down) keymap[k >> 3] |= 1 << (k & 7);
    else keymap[k >> 3] &= ~(1 << (k & 7));
    int n = (kq_head + 1) % KQ;
    if (n != kq_tail) {
        kq[kq_head].down = (uint8_t)down;
        kq[kq_head].code = (uint8_t)k;
        kq[kq_head].ch = mac_char(k);
        /* the modifiers as they were for this key (a busy program may read the queue after they are released) */
        uint16_t m = 0;
        if (keymap[0x38 >> 3] & (1 << (0x38 & 7))) m |= 0x200;
        if (keymap[0x37 >> 3] & (1 << (0x37 & 7))) m |= 0x100;
        if (keymap[0x3A >> 3] & (1 << (0x3A & 7))) m |= 0x800;
        if (keymap[0x3B >> 3] & (1 << (0x3B & 7))) m |= 0x1000;
        kq[kq_head].mods = m;
        kq_head = n;
    }
}

static uint32_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* scripted input for unattended runs: QRX_DARWIN_KEYS="3000:space,6500:return" (ms since start,
 * a key is held for 150 ms); names as in mac_key's table, or a hex Mac key code */
static void scripted_keys(void)
{
    static int idx;
    static struct { uint32_t t; int k, down, x, y; } ev[256];
    static int nev = -1;
    if (nev < 0) {
        nev = 0;
        const char *s = getenv("QRX_DARWIN_KEYS");
        while (s && *s && nev < 254) {
            char name[160];
            unsigned t;
            int len;
            if (sscanf(s, "%u:%159[^,]%n", &t, name, &len) != 2) break;
            int k = -1, mx = 0, my = 0;
            unsigned hold = 150;
            char *star = strchr(name, '*');                         /* key*ms holds the key */
            if (star) { hold = (unsigned)atoi(star + 1); *star = 0; }
            if (!strncmp(name, "type@", 5)) {                          /* type@text: one key per character, 250 ms apart */
                static const char *const pl = "asdfhgzxcv\0bqweryt123465=97-80]ou[ip\rlj'k;\\,/nm.\t `";
                static const char *const sh = "ASDFHGZXCV\0BQWERYT!@#$^%+(&_*)}OU{IP\rLJ\"K:|<?NM>\t ~";
                unsigned tt = t;
                for (const char *c = name + 5; *c && nev < 250; c++, tt += 250) {
                    int kk = -1, shf = 0;
                    for (int i = 0; i <= 0x32 && kk < 0; i++) {
                        if (i != 10 && pl[i] == *c) kk = i;
                        else if (i != 10 && sh[i] == *c) { kk = i; shf = 1; }
                    }
                    if (kk < 0) continue;
                    if (shf) { ev[nev].t = tt; ev[nev].k = 0x38; ev[nev++].down = 1; }
                    ev[nev].t = tt + 10; ev[nev].k = kk; ev[nev++].down = 1;
                    ev[nev].t = tt + 60; ev[nev].k = kk; ev[nev++].down = 0;
                    if (shf) { ev[nev].t = tt + 80; ev[nev].k = 0x38; ev[nev++].down = 0; }
                }
                s += len;
                if (*s == ',') s++;
                continue;
            }
            /* modifier prefixes: cmd+t, shift+cmd+z, opt+x, ctrl+a hold the modifiers around the key */
            int mods[4], nm = 0;
            char *nm_p = name;
            for (;;) {
                if (!strncmp(nm_p, "cmd+", 4)) { mods[nm++] = 0x37; nm_p += 4; }
                else if (!strncmp(nm_p, "shift+", 6)) { mods[nm++] = 0x38; nm_p += 6; }
                else if (!strncmp(nm_p, "opt+", 4)) { mods[nm++] = 0x3A; nm_p += 4; }
                else if (!strncmp(nm_p, "ctrl+", 5)) { mods[nm++] = 0x3B; nm_p += 5; }
                else break;
                if (nm == 4) break;
            }
            if (nm) {
                memmove(name, nm_p, strlen(nm_p) + 1);
                for (int i = 0; i < nm && nev < 250; i++) { ev[nev].t = t; ev[nev].k = mods[i]; ev[nev++].down = 1; }
                for (int i = 0; i < nm && nev < 250; i++) { ev[nev].t = t + 30 + hold + 60; ev[nev].k = mods[i]; ev[nev++].down = 0; }
                t += 30;
            }
            if (sscanf(name, "click@%d;%d", &mx, &my) == 2) k = -2;      /* mouse click at x;y */
            else if (sscanf(name, "move@%d;%d", &mx, &my) == 2) k = -3;  /* mouse move */
            else if (!strcmp(name, "space")) k = 0x31;
            else if (!strcmp(name, "return")) k = 0x24;
            else if (!strcmp(name, "esc")) k = 0x35;
            else if (!strcmp(name, "up")) k = 0x7E;
            else if (!strcmp(name, "down")) k = 0x7D;
            else if (!strcmp(name, "left")) k = 0x7B;
            else if (!strcmp(name, "right")) k = 0x7C;
            else if (!strcmp(name, "tab")) k = 0x30;
            else if (strlen(name) == 1) {
                SDL_Scancode sc = SDL_GetScancodeFromName(name);
                k = mac_key(sc);
            } else k = (int)strtol(name, NULL, 16);
            ev[nev].t = t; ev[nev].k = k; ev[nev].x = mx; ev[nev].y = my; ev[nev++].down = 1;
            if (k != -3) { ev[nev].t = t + hold; ev[nev].k = k; ev[nev].x = mx; ev[nev].y = my; ev[nev++].down = 0; }
            s += len;
            if (*s == ',') s++;
        }
    }
    static int sorted;
    if (!sorted) {                                   /* held keys release after later presses */
        sorted = 1;
        for (int i = 1; i < nev; i++)
            for (int j = i; j > 0 && ev[j].t < ev[j - 1].t; j--) {
                __typeof__(ev[0]) tmp = ev[j]; ev[j] = ev[j - 1]; ev[j - 1] = tmp;
            }
    }
    uint32_t now = mono_ms() - start_ms;
    while (idx < nev && ev[idx].t <= now) {
        if (getenv("QRX_DARWIN_TRACE_KEYS")) fprintf(stderr, "qrx-darwin: key %02x %s at %u ms\n", ev[idx].k, ev[idx].down ? "down" : "up", now);
        if (ev[idx].k <= -2) {
            mouse_x = ev[idx].x;
            mouse_y = ev[idx].y;
            if (ev[idx].k == -2) mouse_down = ev[idx].down;
        } else
            key_event(ev[idx].k, ev[idx].down);
        /* the key is held 150 ms from when it was really pressed (the program may have been busy) */
        if (ev[idx].down && ev[idx].k >= 0)
            for (int j = idx + 1; j < nev; j++)
                if (!ev[j].down && ev[j].k == ev[idx].k) {
                    if (ev[j].t < now + 150) ev[j].t = now + 150;
                    break;
                }
        /* keep the rest in time order */
        for (int i = idx + 2; i < nev; i++)
            for (int j = i; j > idx + 1 && ev[j].t < ev[j - 1].t; j--) {
                __typeof__(ev[0]) tmp = ev[j]; ev[j] = ev[j - 1]; ev[j - 1] = tmp;
            }
        idx++;
    }
}

/* ======== the 2D screen: windows of Carbon programs without OpenGL ======== */
/* their ports' pixels are composited (bottom to top, at their global bounds) onto a desktop and
 * shown in the host window; programs with an AGL context draw the screen themselves */
static int dirty_2d;
static uint32_t last_2d_ms;
static void screenshot(void);
static uint32_t current_ctx;
static int gl_program;              /* made an AGL context: it draws the screen itself */
static int win_2d;                  /* the host window was made for 2D windows only */
int qd_window_list(qd_t *q, uint32_t *out, int max);
void qd_window_bounds(qd_t *q, uint32_t w, int *t, int *l, int *b, int *r);
int qd_window_title_height(qd_t *q, uint32_t w);
/* ---- the menu bar (programs that put menus into it): drawn over the screen's top 22 pixels ---- */
#define MB_H 22
#define MI_H 19
#define MB_PX 14.0
static struct { uint32_t menu; int x, y, w, h, hover; } mopen[4];   /* the open menu and its open submenus */
static int nmopen, mb_title, mb_sticky;
static int mb_layout(qd_t *q, uint32_t *refs, int *tx, int *tw, const char **titles)
{
    int n = qd_menu_bar(q, refs, titles, 32), x = 10;
    static char app[64];
    if (!app[0] && q->exe_path) { const char *b = strrchr(q->exe_path, '/'); snprintf(app, sizeof app, "%s", b ? b + 1 : q->exe_path); }
    for (int i = 0; i < n; i++) {
        if (i == 0 && (!titles[i][0] || (uint8_t)titles[i][0] == 0x14)) titles[i] = app;   /* the application menu */
        tx[i] = x;
        tw[i] = qd_text_host_draw(NULL, 0, 0, 0, 0, titles[i], MB_PX, 0, i == 0) + 20;
        x += tw[i];
    }
    return n;
}
static void mb_key_text(char *o, size_t n, int key, int mods)
{
    if (!key) { o[0] = 0; return; }
    snprintf(o, n, "%s%s%s%s%c", mods & 4 ? "\xE2\x8C\x83" : "", mods & 2 ? "\xE2\x8C\xA5" : "", mods & 1 ? "\xE2\x87\xA7" : "",
             mods & 8 ? "" : "\xE2\x8C\x98", key);
}
/* opens a menu panel at x,y as level k */
static void mb_close(qd_t *q)
{
    for (int k = nmopen - 1; k >= 0; k--) qd_menu_event(q, 5, mopen[k].menu, k ? 0x401 : 0x101);   /* kEventMenuClosed */
    if (nmopen) qd_menu_event(q, 2, 0, 1);                                                       /* kEventMenuEndTracking */
    nmopen = 0;
    dirty_2d = 1;
}
static void mb_open_panel(qd_t *q, int k, uint32_t menu, int x, int y)
{
    int w = 120, h = 8, i = 1, en, key, mods;
    const char *t;
    uint32_t sub, cmd;
    if (!k && !nmopen) qd_menu_event(q, 1, menu, 1);                     /* kEventMenuBeginTracking (menu bar) */
    for (int j = nmopen - 1; j >= k; j--) qd_menu_event(q, 5, mopen[j].menu, j ? 0x401 : 0x101);
    nmopen = k;
    uint32_t ctx = 1 | (k ? 0x400 : 0x100);                               /* kMenuContextMenuBar | PullDown / Submenu */
    qd_menu_event(q, 9, menu, ctx);                                       /* kEventMenuPopulate */
    qd_menu_event(q, 4, menu, ctx);                                       /* kEventMenuOpening */
    for (int j = 1; qd_menu_item(q, menu, j, &t, &en, &key, &mods, &sub, &cmd); j++)
        if (t[0] != '-' || t[1]) qd_menu_update_status(q, cmd, menu, j);  /* kEventCommandUpdateStatus */
    while (qd_menu_item(q, menu, i++, &t, &en, &key, &mods, &sub, &cmd)) {
        char kt[32];
        mb_key_text(kt, sizeof kt, key, mods);
        int tw = qd_text_host_draw(NULL, 0, 0, 0, 0, t, MB_PX, 0, 0) + 40 + (kt[0] || sub ? qd_text_host_draw(NULL, 0, 0, 0, 0, kt, MB_PX, 0, 0) + 30 : 0);
        if (tw > w) w = tw;
        h += t[0] == '-' && !t[1] ? 10 : MI_H;
    }
    if (x + w > win_w) x = win_w - w > 0 ? win_w - w : 0;
    mopen[k].menu = menu; mopen[k].x = x; mopen[k].y = y; mopen[k].w = w; mopen[k].h = h; mopen[k].hover = 0;
    nmopen = k + 1;
    dirty_2d = 1;
}
/* the item of an open panel under y, its top in *top */
static int mb_item_at(qd_t *q, int k, int y, int *top)
{
    int yy = mopen[k].y + 4, i = 1, en, key, mods;
    const char *t;
    uint32_t sub, cmd;
    while (qd_menu_item(q, mopen[k].menu, i, &t, &en, &key, &mods, &sub, &cmd)) {
        int ih = t[0] == '-' && !t[1] ? 10 : MI_H;
        if (y >= yy && y < yy + ih) { if (top) *top = yy; return i; }
        yy += ih;
        i++;
    }
    return 0;
}
/* the mouse in the menu bar or an open menu: 0 not ours, 1 taken, 2 an item was chosen */
int qd_host_menu_mouse(qd_t *q, int x, int y, int down, int changed, uint32_t *cmd, uint32_t *menu, int *index)
{
    uint32_t refs[32];
    int tx[32], tw[32];
    const char *titles[32];
    int n = mb_layout(q, refs, tx, tw, titles);
    if (!n) return 0;
    int title = -1;
    if (y >= 0 && y < MB_H)
        for (int i = 0; i < n; i++) if (x >= tx[i] - 10 && x < tx[i] + tw[i] - 10) title = i;
    if (!nmopen) {
        if (y >= MB_H || y < 0) return 0;
        if (changed && down && title >= 0) {
            mb_title = title; mb_sticky = 0;
            mb_open_panel(q, 0, refs[title], tx[title] - 10, MB_H);
        }
        return 1;
    }
    /* follow the mouse: the deepest panel under it */
    int lvl = -1;
    for (int k = nmopen - 1; k >= 0 && lvl < 0; k--)
        if (x >= mopen[k].x && x < mopen[k].x + mopen[k].w && y >= mopen[k].y && y < mopen[k].y + mopen[k].h) lvl = k;
    int it = 0;
    if (lvl >= 0) {
        int top = 0;
        it = mb_item_at(q, lvl, y, &top);
        if (mopen[lvl].hover != it) { mopen[lvl].hover = it; dirty_2d = 1; }
        const char *t; int en, key, mods; uint32_t sub, c;
        if (it && qd_menu_item(q, mopen[lvl].menu, it, &t, &en, &key, &mods, &sub, &c) && sub && en && lvl < 3) {
            if (nmopen <= lvl + 1 || mopen[lvl + 1].menu != sub) mb_open_panel(q, lvl + 1, sub, mopen[lvl].x + mopen[lvl].w - 4, top - 4);
        } else if (nmopen > lvl + 1) {
            for (int j = nmopen - 1; j > lvl; j--) qd_menu_event(q, 5, mopen[j].menu, 0x401);
            nmopen = lvl + 1; dirty_2d = 1;
        }
    } else if (nmopen && mopen[nmopen - 1].hover) { mopen[nmopen - 1].hover = 0; dirty_2d = 1; }
    if (title >= 0 && title != mb_title && (down || mb_sticky)) {      /* sliding along the bar */
        mb_title = title;
        mb_open_panel(q, 0, refs[title], tx[title] - 10, MB_H);
        return 1;
    }
    if (changed && !down) {                                            /* release */
        const char *t; int en, key, mods; uint32_t sub, c;
        if (lvl >= 0 && it && qd_menu_item(q, mopen[lvl].menu, it, &t, &en, &key, &mods, &sub, &c) && en && !sub) {
            *cmd = c; *menu = mopen[lvl].menu; *index = it;
            mb_close(q);
            return 2;
        }
        if (title >= 0 || lvl >= 0) { mb_sticky = 1; return 1; }     /* clicked: the menu stays open */
        mb_close(q);
        return 1;
    }
    if (changed && down && lvl < 0) {                                  /* a click outside (or on the title) closes */
        if (title < 0 || title == mb_title) { mb_close(q); return 1; }
    }
    return 1;
}
static void mb_fill(uint32_t *desk, int W, int H, int x0, int y0, int x1, int y1, uint32_t c)
{
    for (int y = y0 < 0 ? 0 : y0; y < y1 && y < H; y++)
        for (int x = x0 < 0 ? 0 : x0; x < x1 && x < W; x++) desk[(size_t)y * W + x] = c;
}
static void mb_draw(qd_t *q, uint32_t *desk, int W, int H)
{
    uint32_t refs[32];
    int tx[32], tw[32];
    const char *titles[32];
    int n = mb_layout(q, refs, tx, tw, titles);
    if (!n) return;
    for (int y = 0; y < MB_H; y++) {
        int g = 0xF4 - y * 0x1C / MB_H;
        mb_fill(desk, W, H, 0, y, W, y + 1, y == MB_H - 1 ? 0xFF8A8A8Au : 0xFF000000u | (uint32_t)g << 16 | (uint32_t)g << 8 | (uint32_t)g);
    }
    for (int i = 0; i < n; i++) {
        int sel = nmopen && i == mb_title;
        if (sel) mb_fill(desk, W, H, tx[i] - 10, 0, tx[i] + tw[i] - 10, MB_H - 1, 0xFFD96A2Fu);
        qd_text_host_draw(desk, W, H, tx[i], 16, titles[i], MB_PX, sel ? 0xFFFFFFFFu : 0xFF000000u, i == 0);
    }
    for (int k = 0; k < nmopen; k++) {
        int x0 = mopen[k].x, y0 = mopen[k].y, x1 = x0 + mopen[k].w, y1 = y0 + mopen[k].h;
        mb_fill(desk, W, H, x0 + 3, y0 + 3, x1 + 3, y1 + 3, 0xFF707070u);          /* shadow */
        mb_fill(desk, W, H, x0, y0, x1, y1, 0xFFF6F6F6u);
        mb_fill(desk, W, H, x0, y1 - 1, x1, y1, 0xFFB0B0B0u);
        mb_fill(desk, W, H, x0, y0, x0 + 1, y1, 0xFFC8C8C8u);
        mb_fill(desk, W, H, x1 - 1, y0, x1, y1, 0xFFC8C8C8u);
        int yy = y0 + 4, i = 1, en, key, mods;
        const char *t;
        uint32_t sub, cmd;
        while (qd_menu_item(q, mopen[k].menu, i, &t, &en, &key, &mods, &sub, &cmd)) {
            if (t[0] == '-' && !t[1]) { mb_fill(desk, W, H, x0 + 1, yy + 5, x1 - 1, yy + 6, 0xFFD8D8D8u); yy += 10; i++; continue; }
            int hi = mopen[k].hover == i && en;
            if (hi) mb_fill(desk, W, H, x0 + 1, yy, x1 - 1, yy + MI_H, 0xFFD96A2Fu);
            uint32_t col = hi ? 0xFFFFFFFFu : en ? 0xFF000000u : 0xFFA0A0A0u;
            qd_text_host_draw(desk, W, H, x0 + 20, yy + 14, t, MB_PX, col, 0);
            char kt[32];
            mb_key_text(kt, sizeof kt, key, mods);
            if (sub) snprintf(kt, sizeof kt, "\xE2\x96\xB6");
            if (kt[0]) qd_text_host_draw(desk, W, H, x1 - 12 - qd_text_host_draw(NULL, 0, 0, 0, 0, kt, MB_PX, 0, 0), yy + 14, kt, MB_PX, col, 0);
            yy += MI_H;
            i++;
        }
    }
}

void qd_host_mark_2d(void) { dirty_2d = 1; if (getenv("QRX_DARWIN_DEBUG_2D")) fprintf(stderr, "qrx-darwin: 2d dirty\n"); }
/* debugging: QRX_DARWIN_SHOT_LAST=file keeps the newest 2D screen; written at most every 500 ms, a skipped frame is caught up later */
static const uint32_t *last_desk;
static int last_w, last_h, last_pending;
static void dump_last(uint32_t now)
{
    static uint32_t last_dump;
    if (!last_pending || !last_desk || now - last_dump < 500) return;
    last_dump = now;
    last_pending = 0;
    FILE *f = fopen(getenv("QRX_DARWIN_SHOT_LAST"), "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", last_w, last_h);
    for (int i = 0; i < last_w * last_h; i++) { uint8_t c[3] = { (uint8_t)last_desk[i], (uint8_t)(last_desk[i] >> 8), (uint8_t)(last_desk[i] >> 16) }; fwrite(c, 1, 3, f); }
    fclose(f);
}
static void show_2d(qd_t *q)
{
    uint32_t now = mono_ms();
    if (now - last_2d_ms < 15) return;
    last_2d_ms = now;
    dirty_2d = 0;
    if (getenv("QRX_DARWIN_DEBUG_2D")) fprintf(stderr, "qrx-darwin: 2d compose\n");
    if (!win) win_2d = 1;
    host_window(0, 0);
    int W = win_w, H = win_h;
    static uint32_t *desk;
    static int dw, dh;
    if (dw != W || dh != H) { free(desk); desk = malloc((size_t)W * H * 4); dw = W; dh = H; }
    for (int i = 0; i < W * H; i++) desk[i] = 0xFF997F6Eu;             /* desktop: blue-grey 6E7F99 (R is the low byte) */
    uint32_t ws[256];
    int n = qd_window_list(q, ws, 256);
    for (int k = 0; k < n; k++) {
        uint32_t port = qd_window_port(q, ws[k]);
        int t, l, b, r;
        qd_window_bounds(q, ws[k], &t, &l, &b, &r);
        if (getenv("QRX_DARWIN_2D_SKIP") && atoi(getenv("QRX_DARWIN_2D_SKIP")) == n - k) continue;   /* debugging: leave out the n-th window from the top (1 = front) */
        int th = qd_window_title_height(q, ws[k]);
        if (getenv("QRX_DARWIN_DEBUG_2D")) fprintf(stderr, "qrx-darwin: 2d window %08x %d,%d-%d,%d title %d\n", ws[k], l, t, r, b, th);
        /* the frame: a grey gradient title bar with close/minimize/zoom buttons (the program never draws it) */
        for (int y = t - th; y < t; y++) {
            if (y < 0 || y >= H) continue;
            int g = 0xEE - (y - (t - th)) * 0x30 / (th ? th : 1);
            uint32_t c = 0xFF000000u | (uint32_t)g << 16 | (uint32_t)g << 8 | (uint32_t)g;
            if (y == t - 1) c = 0xFF808080u;
            for (int x = l; x < r; x++) if (x >= 0 && x < W) desk[(size_t)y * W + x] = c;
        }
        if (th >= 16) {
            static const uint32_t btn[3] = { 0xFF3C50E0u, 0xFF2CB4F0u, 0xFF40C040u };   /* red, yellow, green (ABGR) */
            int cy = t - th / 2, rad = th >= 22 ? 6 : 4;
            for (int i = 0; i < 3; i++) {
                int cx = l + 14 + i * 21;
                for (int y = cy - rad; y <= cy + rad; y++)
                    for (int x = cx - rad; x <= cx + rad; x++)
                        if (y >= 0 && y < H && x >= 0 && x < W && (x - cx) * (x - cx) + (y - cy) * (y - cy) <= rad * rad)
                            desk[(size_t)y * W + x] = btn[i];
            }
        }
        uint32_t pm = qd_r32(q, qd_r32(q, port + 4));
        uint32_t base = qd_r32(q, pm);
        int bpr = qd_r16(q, pm + 4) & 0x3FFF, depth = qd_r16(q, pm + 32);
        for (int y = t; y < b; y++) {
            if (y < 0 || y >= H) continue;
            const uint8_t *src = qd_ptr(q, base + (uint32_t)(y - t) * bpr);
            uint32_t *dst = desk + (size_t)y * W;
            for (int x = l; x < r; x++) {
                if (x < 0 || x >= W) continue;
                uint8_t R, G, B;
                if (depth == 16) {
                    unsigned v = (unsigned)src[2 * (x - l)] << 8 | src[2 * (x - l) + 1];
                    R = (uint8_t)(((v >> 10) & 31) * 255 / 31); G = (uint8_t)(((v >> 5) & 31) * 255 / 31); B = (uint8_t)((v & 31) * 255 / 31);
                } else {
                    const uint8_t *p = src + 4 * (x - l);
                    R = p[1]; G = p[2]; B = p[3];
                }
                dst[x] = 0xFF000000u | (uint32_t)B << 16 | (uint32_t)G << 8 | R;
            }
        }
    }
    mb_draw(q, desk, W, H);
    /* draw it into the back buffer, rows bottom up */
    glp_glViewport(0, 0, W, H);
    glp_glMatrixMode(GL_PROJECTION); glp_glLoadIdentity();
    glp_glMatrixMode(GL_MODELVIEW); glp_glLoadIdentity();
    glp_glDisable(GL_DEPTH_TEST); glp_glDisable(GL_BLEND); glp_glDisable(GL_TEXTURE_2D);
    glp_glPixelStorei(GL_UNPACK_SWAP_BYTES, 0);
    glp_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glp_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glp_glPixelZoom(1, -1);
    glp_glRasterPos2f(-1, 1);
    glp_glDrawPixels(W, H, GL_RGBA, GL_UNSIGNED_BYTE, desk);
    glp_glPixelZoom(1, 1);
    glp_glPixelStorei(GL_UNPACK_SWAP_BYTES, 1);
    frames++;
    screenshot();
    if (getenv("QRX_DARWIN_SHOT_LAST")) { last_desk = desk; last_w = W; last_h = H; last_pending = 1; dump_last(now); }
    SDL_GL_SwapWindow(win);
}

void qd_host_pump(qd_t *q)
{
    if (!start_ms) start_ms = mono_ms() ? mono_ms() : 1;
    if (getenv("QRX_DARWIN_DEBUG_2D")) {
        static unsigned n;
        if (++n % 2000 == 0) fprintf(stderr, "qrx-darwin: pump %u dirty %d ctx %x prog %d t %u last %u\n", n, dirty_2d, current_ctx, gl_program, mono_ms(), last_2d_ms);
    }
    scripted_keys();
    qd_sound_pump(q);
    qd_classic_pump(q);
    if (dirty_2d && (current_ctx || gl_program) && getenv("QRX_DARWIN_DEBUG_2D")) {
        static int told;
        if (!told++) fprintf(stderr, "qrx-darwin: 2d compose blocked: gl context %08x, gl program %d\n", current_ctx, gl_program);
    }
    if (dirty_2d && !current_ctx && !gl_program) show_2d(q);
    if (last_pending) dump_last(mono_ms());
    if (!win) return;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_QUIT: quit_requested = 1; break;
        case SDL_KEYDOWN: if (!e.key.repeat) key_event(mac_key(e.key.keysym.scancode), 1); break;
        case SDL_KEYUP: key_event(mac_key(e.key.keysym.scancode), 0); break;
        case SDL_MOUSEMOTION: mouse_x = e.motion.x; mouse_y = e.motion.y; break;
        case SDL_MOUSEBUTTONDOWN: mouse_down = 1; break;
        case SDL_MOUSEBUTTONUP: mouse_down = 0; break;
        }
    }
}
void qd_host_keymap(uint8_t out[16]) { memcpy(out, keymap, 16); }
void qd_host_mouse(int *x, int *y, int *down) { *x = mouse_x; *y = mouse_y; *down = mouse_down; }
/* the program moves the pointer (CGWarpMouseCursorPosition): games read deltas and warp back */
void qd_host_warp(int x, int y)
{
    mouse_x = x;
    mouse_y = y;
    if (win && (SDL_GetWindowFlags(win) & SDL_WINDOW_INPUT_FOCUS)) SDL_WarpMouseInWindow(win, x, y);
}
int qd_host_quit_requested(void) { return quit_requested; }
/* the Carbon modifier bits (shift 0x200, cmd 0x100, option 0x800, control 0x1000) of the last key taken */
uint32_t qd_host_key_mods(void) { return kq_last_mods; }
int qd_host_next_key(int *down, int *code, int *ch)
{
    if (kq_tail == kq_head) return 0;
    *down = kq[kq_tail].down;
    *code = kq[kq_tail].code;
    *ch = kq[kq_tail].ch;
    kq_last_mods = kq[kq_tail].mods;
    kq_tail = (kq_tail + 1) % KQ;
    return 1;
}
/* QRX_DARWIN_SCREEN=WxH: the screen size programs see before they choose one (default 640x480) */
static void screen_env(void)
{
    static int done;
    if (done) return;
    done = 1;
    const char *e = getenv("QRX_DARWIN_SCREEN");
    int w, h;
    if (e && sscanf(e, "%dx%d", &w, &h) == 2 && w >= 320 && h >= 200) { win_w = w; win_h = h; }
}
void qd_host_screen(int *w, int *h) { screen_env(); *w = win_w; *h = win_h; }
static int win_w_(void) { return win_w; }
static int win_h_(void) { return win_h; }
void qd_host_set_screen(int w, int h) { win_w = w; win_h = h; }

/* screenshots: QRX_DARWIN_SHOTS=dir, every QRX_DARWIN_SHOT_EVERY frames (default 60), PPM */
static void screenshot(void)
{
    const char *dir = getenv("QRX_DARWIN_SHOTS");
    if (!dir) return;
    const char *ev = getenv("QRX_DARWIN_SHOT_EVERY");
    unsigned long every = ev ? strtoul(ev, NULL, 0) : 60;
    if (!every || frames % every) return;
    int w = win_w, h = win_h;
    uint8_t *px = malloc((size_t)w * h * 3);
    glp_glPixelStorei(GL_PACK_SWAP_BYTES, 0);
    glp_glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if (aux_read >= 0) glp_glBindFramebufferEXT(0x8CA8, 0);
    glp_glReadBuffer(GL_BACK);
    glp_glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px);
    if (aux_read >= 0) { glp_glBindFramebufferEXT(0x8CA8, aux_fbo[aux_read]); glp_glReadBuffer(0x8CE0); }
    glp_glPixelStorei(GL_PACK_SWAP_BYTES, !prog_swap_pack);
    glp_glPixelStorei(GL_PACK_ALIGNMENT, 4);
    char path[1024];
    snprintf(path, sizeof path, "%s/frame%06lu.ppm", dir, frames);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; y--)
            fwrite(px + (size_t)y * w * 3, 1, (size_t)w * 3, f);
        fclose(f);
    }
    free(px);
}

/* ======================================================================================== */
/* AGL                                                                                       */
/* ======================================================================================== */
#define AGL_MAGIC 0x51414743u        /* "QAGC" in the word before the context */
static uint32_t slot_stubs[QD_GL_SLOTS];
static uint32_t current_ctx;
static int fullscreen;

static void a_ChoosePixelFormat(qd_t *q)
{
    uint32_t pf = qd_data_alloc(q, 64, 16);
    uint32_t attr = qd_arg(q, 2);
    for (int i = 0; attr && i < 15; i++) {
        uint32_t a = qd_r32(q, attr + 4 * i);
        qd_w32(q, pf + 4 * i, a);
        if (!a) break;
    }
    RET(pf);
}
static void a_noop(qd_t *q) { (void)q; }
static void a_true(qd_t *q) { RET(1); }
static void a_zero(qd_t *q) { RET(0); }

static void a_CreateContext(qd_t *q)
{
    if (!slot_stubs[0])
        for (int i = 0; i < QD_GL_SLOTS; i++)
            slot_stubs[i] = qd_stub_for(q, qd_gl_slot_name[i], qd_gl_slot_fn[i]);
    /* "QAGC", then the CGL context object: renderer word, dispatch slots, private words */
    uint32_t base = qd_data_alloc(q, 8 + 4 * (QD_GL_SLOTS + 1) + 256, 16);
    qd_w32(q, base, AGL_MAGIC);
    uint32_t ctx = base + 8;
    gl_program = 1;
    if (win && win_2d) {          /* a window made for a dialog: the program's GL window gets its own size */
        SDL_GL_DeleteContext(glctx);
        SDL_DestroyWindow(win);
        win = NULL;
        glctx = NULL;
        win_2d = 0;
    }
    qd_w32(q, ctx, ctx);                         /* rend: passed back to us as the first argument */
    for (int i = 0; i < QD_GL_SLOTS; i++)
        qd_w32(q, ctx + 4 + 4 * i, slot_stubs[i]);
    RET(ctx);
}
static void a_SetCurrentContext(qd_t *q)
{
    current_ctx = qd_arg(q, 0);
    if (current_ctx)
        host_window(0, 0);
    RET(1);
}
static void a_GetCurrentContext(qd_t *q) { RET(current_ctx); }
int qd_port_size(qd_t *q, uint32_t port, int *w, int *h);   /* qd_toolbox.c */
static void a_SetDrawable(qd_t *q)
{
    int w = 0, h = 0;
    if (qd_arg(q, 1) && !qd_port_size(q, qd_arg(q, 1), &w, &h))
        w = h = 0;
    if (qd_arg(q, 1))
        host_window(w, h);
    fullscreen = 0;
    RET(1);
}
static void a_SetFullScreen(qd_t *q)
{
    host_window((int)qd_arg(q, 1), (int)qd_arg(q, 2));
    fullscreen = 1;
    RET(1);
}
static void a_SwapBuffers(qd_t *q)
{
    if (!win) return;
    frames++;
    if (getenv("QRX_DARWIN_PEEK") && frames % 100 == 0) {
        /* debugging: QRX_DARWIN_PEEK=addr[,addr..]: words there (as hex and float), '*' = through a pointer */
        char b[256];
        snprintf(b, sizeof b, "%s", getenv("QRX_DARWIN_PEEK"));
        for (char *t = strtok(b, ","); t; t = strtok(NULL, ",")) {
            uint32_t a = (uint32_t)strtoul(t + (*t == '*'), NULL, 16);
            if (*t == '*') a = qd_r32(q, a);
            uint32_t v = qd_r32(q, a);
            float f;
            memcpy(&f, &v, 4);
            fprintf(stderr, "[%lu %u peek %08x = %08x %g] ", frames, SDL_GetTicks(), a, v, f);
        }
        fprintf(stderr, "\n");
    }
    screenshot();
    if (aux_draw >= 0) glp_glBindFramebufferEXT(0x8CA9, 0);
    SDL_GL_SwapWindow(win);
    if (aux_draw >= 0) glp_glBindFramebufferEXT(0x8CA9, aux_fbo[aux_draw]);
    qd_host_pump(q);
    qd_yield(q, 0);
    if (getenv("QRX_DARWIN_FRAMES") && frames >= strtoul(getenv("QRX_DARWIN_FRAMES"), NULL, 0))
        qd_exit(q, 0);
}
static void a_DescribePixelFormat(qd_t *q)
{
    uint32_t attr = qd_arg(q, 1), out = qd_arg(q, 2), v = 0;
    switch (attr) {
    case 5: /* AGL_DOUBLEBUFFER */ case 4: /* AGL_RGBA */ case 73: /* AGL_ACCELERATED */ v = 1; break;
    case 2: /* AGL_BUFFER_SIZE */ v = 32; break;
    case 8: case 9: case 10: case 11: v = 8; break;
    case 12: /* AGL_DEPTH_SIZE */ v = 24; break;
    case 13: /* AGL_STENCIL_SIZE */ v = 8; break;
    }
    if (out) qd_w32(q, out, v);
    RET(1);
}
static void a_GetInteger(qd_t *q)
{
    uint32_t out = qd_arg(q, 2);
    if (out && qd_arg(q, 1) == 222 /* AGL_SWAP_INTERVAL */) qd_w32(q, out, 0);
    else if (out && qd_arg(q, 1) == 104 /* AGL_BUFFER_RECT */) { qd_w32(q, out, 0); qd_w32(q, out + 4, 0); qd_w32(q, out + 8, win_w); qd_w32(q, out + 12, win_h); }
    RET(1);
}
static void a_ErrorString(qd_t *q)
{
    static uint32_t s;
    if (!s) s = qd_strdup(q, "no error");
    RET(s);
}
/* aglUseFont: display lists base..base+count-1 that draw nothing yet, so text calls are harmless */
static void a_UseFont(qd_t *q)
{
    int first = qd_arg(q, 4), count = qd_arg(q, 5);
    uint32_t base = qd_arg(q, 6);
    (void)first;
    if (glp_glNewList)
        for (int i = 0; i < count; i++) {
            glp_glNewList(base + i, GL_COMPILE);
            glp_glBitmap(0, 0, 0, 0, 8, 0, NULL);
            glp_glEndList();
        }
    RET(1);
}

/* GLU, natively (it is a client library on Mac OS X too) */
static void u_Perspective(qd_t *q)
{
    double fovy = qd_farg(q, 0), aspect = qd_farg(q, 1), zn = qd_farg(q, 2), zf = qd_farg(q, 3);
    double ymax = zn * tan(fovy * M_PI / 360.0), xmax = ymax * aspect;
    glp_glFrustum(-xmax, xmax, -ymax, ymax, zn, zf);
}
static void u_LookAt(qd_t *q)
{
    double e[3], c[3], u[3];
    for (int i = 0; i < 3; i++) { e[i] = qd_farg(q, i); c[i] = qd_farg(q, 3 + i); u[i] = qd_farg(q, 6 + i); }
    double f[3] = { c[0] - e[0], c[1] - e[1], c[2] - e[2] };
    double l = sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (int i = 0; i < 3; i++) f[i] /= l;
    double s[3] = { f[1] * u[2] - f[2] * u[1], f[2] * u[0] - f[0] * u[2], f[0] * u[1] - f[1] * u[0] };
    l = sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (int i = 0; i < 3; i++) s[i] /= l;
    double v[3] = { s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0] };
    GLdouble m[16] = { s[0], v[0], -f[0], 0, s[1], v[1], -f[1], 0, s[2], v[2], -f[2], 0, 0, 0, 0, 1 };
    glp_glMultMatrixd(m);
    glp_glTranslated(-e[0], -e[1], -e[2]);
}
static void u_Ortho2D(qd_t *q) { glp_glOrtho(qd_farg(q, 0), qd_farg(q, 1), qd_farg(q, 2), qd_farg(q, 3), -1, 1); }
static void u_ErrorString(qd_t *q) { a_ErrorString(q); }
static void u_Build2DMipmaps(qd_t *q)
{
    /* target, internal, w, h, format, type, data: the driver generates the levels */
    glp_glTexParameteri(qd_arg(q, 0), GL_GENERATE_MIPMAP, GL_TRUE);
    glp_glTexImage2D(qd_arg(q, 0), 0, fix_internal(qd_arg(q, 1)), qd_arg(q, 2), qd_arg(q, 3), 0, qd_arg(q, 4),
                     qd_arg(q, 5), P(qd_arg(q, 6)));
    RET(0);
}

static const qd_export_t agl_exports[] = {
    { "_aglChoosePixelFormat", a_ChoosePixelFormat }, { "_aglDestroyPixelFormat", a_noop },
    { "_aglCreateContext", a_CreateContext }, { "_aglDestroyContext", a_true },
    { "_aglSetCurrentContext", a_SetCurrentContext }, { "_aglGetCurrentContext", a_GetCurrentContext },
    { "_aglSetDrawable", a_SetDrawable }, { "_aglSetFullScreen", a_SetFullScreen }, { "_aglSwapBuffers", a_SwapBuffers },
    { "_aglEnable", a_true }, { "_aglDisable", a_true }, { "_aglIsEnabled", a_zero }, { "_aglSetInteger", a_true },
    { "_aglGetInteger", a_GetInteger }, { "_aglGetError", a_zero }, { "_aglErrorString", a_ErrorString },
    { "_aglUpdateContext", a_true }, { "_aglDescribePixelFormat", a_DescribePixelFormat }, { "_aglUseFont", a_UseFont },
    { "_aglNextPixelFormat", a_zero }, { "_aglCopyContext", a_true }, { "_aglGetDrawable", a_zero },
    { "_aglConfigure", a_true }, { "_aglResetLibrary", a_noop }, { "_aglGetVersion", a_noop },
    { "_aglDestroyRendererInfo", a_noop }, { "_aglSurfaceTexture", a_noop },
    { "_gluPerspective", u_Perspective }, { "_gluLookAt", u_LookAt }, { "_gluOrtho2D", u_Ortho2D },
    { "_gluErrorString", u_ErrorString }, { "_gluBuild2DMipmaps", u_Build2DMipmaps },
    { NULL, NULL },
};

/* the import table: AGL, GLU and every gl* function of the dispatch table */
qd_export_t qd_opengl[QD_GL_SLOTS + sizeof agl_exports / sizeof *agl_exports];
__attribute__((constructor)) static void build_exports(void)
{
    int n = 0;
    slot_names = qd_gl_slot_name;
    for (const qd_export_t *e = agl_exports; e->name; e++)
        qd_opengl[n++] = *e;
    for (int i = 0; i < QD_GL_SLOTS; i++) {
        if (!qd_gl_direct_fn[i] || qd_gl_slot_name[i][2] == '?')
            continue;
        char *s = malloc(strlen(qd_gl_slot_name[i]) + 2);
        s[0] = '_';
        strcpy(s + 1, qd_gl_slot_name[i]);
        qd_opengl[n].name = s;
        qd_opengl[n++].fn = qd_gl_direct_fn[i];
    }
    qd_opengl[n].name = NULL;
}
