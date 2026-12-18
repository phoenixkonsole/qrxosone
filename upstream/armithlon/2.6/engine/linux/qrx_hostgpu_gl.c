/* See qrx_hostgpu.h. Linux (Raspberry Pi) version of macos/qrx_hostgpu.m: OpenGL 2.1 on a
 * surfaceless EGL context (Mesa V3D on the Pi 4/5), drawing into an offscreen FBO.
 *
 * It keeps the Metal version's conventions so frames are byte-identical in layout:
 *  - row 0 of the target is the top row: the vertex shader flips y, and because that mirrors
 *    the triangles, the front-face winding is inverted;
 *  - clip-space z runs 0..w as in Metal: the shader maps it to GL's -w..w;
 *  - viewports count y from the top, which with the flip is GL's own row order.
 * Draw calls merge while the state stays the same. QRX_HG_CAPTURE=path and
 * QRX_HG_CAPTURE_FRAME=n write that frame as a PPM, as on the Mac. A window frontend reads
 * finished frames with qrx_hg_read_frame(). */
#define GL_GLEXT_PROTOTYPES 1
#include "qrx_hg_gamma.h"
#include "qrx_hostgpu.h"
#include "qrx_d3dsh_glsl.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_TEXTURES 16384u
#define BATCH_MAX (256u * 1024u)

typedef struct { GLuint tex; bool linear, wrap_s, wrap_t; unsigned w, h; uint8_t samp; } HGTex;
static EGLDisplay dpy = EGL_NO_DISPLAY;
static EGLContext ctx = EGL_NO_CONTEXT;
static GLuint prog, fbo, rb_color, rb_depth, white;
static GLint u_tex, u_env, u_afunc, u_aref, u_fog, u_frgb, u_fstart, u_fend, u_textured;
static unsigned tw, th;              /* the target's size: the screen's, or a texture's while drawn into */
static unsigned scr_w, scr_h;
static GLuint cur_fbo;               /* fbo, or rt_fbo while drawing into a texture */
static uint32_t target_tex;
static GLuint rt_fbo, rt_depth;
static unsigned rt_dw, rt_dh;
static QRXHGState cur;
static bool cur_valid;
static QRXHGVertex *batch;
static unsigned batch_n;
static HGTex textures[MAX_TEXTURES];
static uint32_t next_texture = 1;
static uint64_t frames;
static _Atomic uint64_t last_present_us;
static void *layer;
/* frames handed to the window's thread: the GL context belongs to the CPU thread */
static pthread_mutex_t frame_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *frame_px;
static unsigned frame_w, frame_h;

static const char *vs_src =
    "#version 120\n"
    "attribute vec4 p; attribute vec2 t; attribute vec4 c;\n"
    "varying vec2 vt; varying vec4 vc; varying float vdepth;\n"
    "void main(){ vt=t; vc=c; vdepth=p.w;\n"
    "  gl_Position=vec4(p.x,-p.y,2.0*p.z-p.w,p.w); }\n";
static const char *fs_src =
    "#version 120\n"
    "uniform sampler2D tex; uniform int env, afunc, fog, textured; uniform float aref;\n"
    "uniform vec3 frgb; uniform float fstart, fend;\n"
    "varying vec2 vt; varying vec4 vc; varying float vdepth;\n"
    "void main(){ vec4 c=vc;\n"
    "  if(textured!=0){ vec4 t=texture2D(tex,vt);\n"
    "    if(env==1) c=t; else if(env==2) c=vec4(mix(c.rgb,t.rgb,t.a),c.a); else c*=t; }\n"
    "  if(afunc==0) discard;\n"
    "  else if(afunc==1){ if(!(c.a<aref)) discard; }\n"
    "  else if(afunc==2){ if(c.a!=aref) discard; }\n"
    "  else if(afunc==3){ if(!(c.a<=aref)) discard; }\n"
    "  else if(afunc==4){ if(!(c.a>aref)) discard; }\n"
    "  else if(afunc==5){ if(c.a==aref) discard; }\n"
    "  else if(afunc==6){ if(!(c.a>=aref)) discard; }\n"
    "  if(fog!=0){ float f=clamp((fend-vdepth)/(fend-fstart),0.0,1.0); c.rgb=mix(frgb,c.rgb,f); }\n"
    "  gl_FragColor=c; }\n";

void qrx_hg_state_default(QRXHGState *s)
{
    memset(s, 0, sizeof(*s));
    s->src = HG_BLEND_ONE; s->dst = HG_BLEND_ZERO; s->depth_func = HG_CMP_LESS; s->depth_write = true;
    s->alpha_func = HG_CMP_ALWAYS; s->color_write = true; s->front_ccw = true;
}
static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u; }

/* The GL door uses its own contexts on the same thread: take ours back on every entry. */
static bool current(void)
{
    if (ctx == EGL_NO_CONTEXT) return false;
    if (eglGetCurrentContext() != ctx && !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
        /* current in another thread: the GL calls of this one would go nowhere */
        static int told;
        if (!told++) fprintf(stderr, "[HG] eglMakeCurrent failed (%#x): the context is current in another thread\n", (unsigned)eglGetError());
        return false;
    }
    return true;
}
static GLuint shader(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    GLint ok = 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[1024]; glGetShaderInfoLog(s, sizeof log, NULL, log); fprintf(stderr, "[HG] shader: %s\n", log); }
    return s;
}
static bool gl_init(void)
{
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLint major, minor, n = 0;
    EGLConfig cfg;
    dpy = gpd ? gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL) : EGL_NO_DISPLAY;
    if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &major, &minor)) {
        dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &major, &minor)) { fprintf(stderr, "[HG] no EGL display\n"); return false; }
    }
    const EGLint cat[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, 0, EGL_NONE};
    const EGLint xat[] = {EGL_CONTEXT_MAJOR_VERSION, 2, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE};
    if (!eglBindAPI(EGL_OPENGL_API) || !eglChooseConfig(dpy, cat, &cfg, 1, &n) || n < 1) { fprintf(stderr, "[HG] no OpenGL config\n"); return false; }
    ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, xat);
    if (ctx == EGL_NO_CONTEXT) { fprintf(stderr, "[HG] eglCreateContext: 0x%x\n", eglGetError()); return false; }
    current();
    prog = glCreateProgram();
    glAttachShader(prog, shader(GL_VERTEX_SHADER, vs_src));
    glAttachShader(prog, shader(GL_FRAGMENT_SHADER, fs_src));
    glBindAttribLocation(prog, 0, "p");
    glBindAttribLocation(prog, 1, "t");
    glBindAttribLocation(prog, 2, "c");
    glLinkProgram(prog);
    {
        GLint ok = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) { char log[1024]; glGetProgramInfoLog(prog, sizeof log, NULL, log); fprintf(stderr, "[HG] link: %s\n", log); return false; }
    }
    u_tex = glGetUniformLocation(prog, "tex"); u_env = glGetUniformLocation(prog, "env");
    u_afunc = glGetUniformLocation(prog, "afunc"); u_aref = glGetUniformLocation(prog, "aref");
    u_fog = glGetUniformLocation(prog, "fog"); u_frgb = glGetUniformLocation(prog, "frgb");
    u_fstart = glGetUniformLocation(prog, "fstart"); u_fend = glGetUniformLocation(prog, "fend");
    u_textured = glGetUniformLocation(prog, "textured");
    glGenTextures(1, &white);
    glBindTexture(GL_TEXTURE_2D, white);
    {
        uint32_t w = 0xFFFFFFFFu;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &w);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    batch = malloc(BATCH_MAX * sizeof(QRXHGVertex));
    return batch != NULL;
}

bool qrx_hg_open(unsigned width, unsigned height)
{
    if (ctx == EGL_NO_CONTEXT && !gl_init()) return false;
    current();
    if (target_tex) qrx_hg_render_target(0);
    if (width == tw && height == th && fbo) return true;
    if (!fbo) { glGenFramebuffers(1, &fbo); glGenRenderbuffers(1, &rb_color); glGenRenderbuffers(1, &rb_depth); }
    glBindRenderbuffer(GL_RENDERBUFFER, rb_color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, (GLsizei)width, (GLsizei)height);
    glBindRenderbuffer(GL_RENDERBUFFER, rb_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, (GLsizei)width, (GLsizei)height);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb_color);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb_depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { fprintf(stderr, "[HG] FBO incomplete\n"); return false; }
    tw = scr_w = width; th = scr_h = height; cur_fbo = fbo;
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, (GLsizei)tw, (GLsizei)th);
    glClearColor(0, 0, 0, 1); glClearDepth(1.0);
    glDepthMask(GL_TRUE); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    cur_valid = false;
    return true;
}

static void flush_batch(void)
{
    if (!batch_n) return;
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(QRXHGVertex), &batch[0].x);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(QRXHGVertex), &batch[0].u);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(QRXHGVertex), &batch[0].r);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)batch_n);
    batch_n = 0;
}
void qrx_hg_clear(bool color, bool depth, float r, float g, float b, float a, float z)
{
    if (!tw || !current()) return;
    flush_batch();
    GLbitfield m = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, cur_fbo);
    glDisable(GL_SCISSOR_TEST);
    if (color) { glClearColor(r, g, b, a); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); m |= GL_COLOR_BUFFER_BIT; }
    if (depth) { glClearDepth(z); glDepthMask(GL_TRUE); m |= GL_DEPTH_BUFFER_BIT; }
    if (m) glClear(m);
    cur_valid = false;      /* the masks changed */
}
void qrx_hg_clear_rect(bool color, bool depth, float r, float g, float b, float a, float z, int x, int y, int w, int h)
{
    if (!tw || !current() || w <= 0 || h <= 0) return;
    flush_batch();
    glBindFramebuffer(GL_FRAMEBUFFER, cur_fbo);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, (GLsizei)w, (GLsizei)h);                /* the same flipped rows as glViewport */
    {
        GLbitfield m = 0;
        if (color) { glClearColor(r, g, b, a); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); m |= GL_COLOR_BUFFER_BIT; }
        if (depth) { glClearDepth(z); glDepthMask(GL_TRUE); m |= GL_DEPTH_BUFFER_BIT; }
        if (m) glClear(m);
    }
    glDisable(GL_SCISSOR_TEST);
    cur_valid = false;
}
static GLenum factor(uint8_t f)
{
    static const GLenum t[] = {GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA,
                               GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR};
    return f < 10 ? t[f] : GL_ONE_MINUS_DST_COLOR;
}
/* the state both kinds of draws share: target, blending, depth, culling, viewport */
static void apply_fixed(const QRXHGState *s)
{
    static const GLenum cmp[] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
    glBindFramebuffer(GL_FRAMEBUFFER, cur_fbo);
    if (s->blend) { glEnable(GL_BLEND); glBlendFunc(factor(s->src), factor(s->dst)); } else glDisable(GL_BLEND);
    glColorMask(s->color_write, s->color_write, s->color_write, s->color_write);
    glEnable(GL_DEPTH_TEST);                                  /* off = ALWAYS, so the write mask still applies */
    glDepthFunc(s->depth_test ? cmp[s->depth_func & 7u] : GL_ALWAYS);
    glDepthMask(s->depth_test && s->depth_write);
    if (s->cull == HG_CULL_NONE) glDisable(GL_CULL_FACE);
    else { glEnable(GL_CULL_FACE); glCullFace(s->cull == HG_CULL_FRONT ? GL_FRONT : GL_BACK); }
    glFrontFace(s->front_ccw ? GL_CW : GL_CCW);               /* inverted: the y flip mirrors every triangle */
    if (s->vw > 0 && s->vh > 0) glViewport(s->vx, s->vy, s->vw, s->vh);
    else glViewport(0, 0, (GLsizei)tw, (GLsizei)th);
}
static void apply_state(const QRXHGState *s)
{
    glUseProgram(prog);
    glEnableVertexAttribArray(0); glEnableVertexAttribArray(1); glEnableVertexAttribArray(2);
    apply_fixed(s);
    bool textured = s->texture && s->texture < MAX_TEXTURES && textures[s->texture].tex;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, textured ? textures[s->texture].tex : white);
    glUniform1i(u_tex, 0);
    glUniform1i(u_textured, textured);
    glUniform1i(u_env, s->env);
    glUniform1i(u_afunc, s->alpha_test ? s->alpha_func : HG_CMP_ALWAYS);
    glUniform1f(u_aref, s->alpha_ref);
    glUniform1i(u_fog, s->fog);
    glUniform3fv(u_frgb, 1, s->fog_rgb);
    glUniform1f(u_fstart, s->fog_start);
    glUniform1f(u_fend, s->fog_end);
    cur = *s;
    cur_valid = true;
}
void qrx_hg_triangles(const QRXHGState *s, const QRXHGVertex *v, unsigned count)
{
    if (!tw || !count || !current()) return;
    if (!cur_valid || memcmp(&cur, s, sizeof(*s))) { flush_batch(); apply_state(s); }
    while (count) {
        unsigned room = BATCH_MAX - batch_n, k = count < room ? count : room;
        k -= k % 3u;
        if (!k) { flush_batch(); continue; }
        memcpy(batch + batch_n, v, (size_t)k * sizeof(QRXHGVertex));
        batch_n += k; v += k; count -= k;
        if (count) flush_batch();
    }
}

/* the target as tightly packed RGBA8, row 0 on top; CPU thread only */
static bool gl_read_fb(GLuint fb, unsigned w, unsigned h, void *rgba)
{
    if (!w || !current()) return false;
    flush_batch();
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glBindFramebuffer(GL_FRAMEBUFFER, cur_fbo);
    return true;
}
static bool gl_read(void *rgba) { return gl_read_fb(fbo, scr_w, scr_h, rgba); }   /* the screen */
bool qrx_hg_read_target(void *rgba, unsigned *w, unsigned *h)
{
    if (!tw) return false;
    *w = tw; *h = th;
    return rgba ? gl_read_fb(cur_fbo, tw, th, rgba) : true;
}
/* The last presented frame, from any thread (the window's) */
bool qrx_hg_read_frame(void *rgba, unsigned *w, unsigned *h)
{
    bool ok;
    pthread_mutex_lock(&frame_lock);
    ok = frame_px != NULL;
    if (ok) { *w = frame_w; *h = frame_h; if (rgba) memcpy(rgba, frame_px, (size_t)frame_w * frame_h * 4); }
    pthread_mutex_unlock(&frame_lock);
    return ok;
}
static void hand_over(void)
{
    static uint8_t *back;
    static size_t cap;
    size_t n = (size_t)scr_w * scr_h * 4;
    if (n > cap) { free(back); back = malloc(n); cap = back ? n : 0; }
    if (!back || !gl_read(back)) return;
    qrx_hg_gamma_apply(back, (size_t)scr_w * scr_h);
    pthread_mutex_lock(&frame_lock);
    uint8_t *t = frame_px;
    frame_px = back; frame_w = scr_w; frame_h = scr_h;
    pthread_mutex_unlock(&frame_lock);
    back = t;
    if (!back) cap = 0;
}
static void capture_frame(void)
{
    static int want = -2;
    if (want == -2) { const char *f = getenv("QRX_HG_CAPTURE_FRAME"); want = getenv("QRX_HG_CAPTURE") ? (f ? atoi(f) : 1) : -1; }
    if (want < 0 || frames != (uint64_t)want) return;
    uint8_t *px = malloc((size_t)scr_w * scr_h * 4);
    FILE *o = fopen(getenv("QRX_HG_CAPTURE"), "wb");
    if (o && px && gl_read(px)) {
        qrx_hg_gamma_apply(px, (size_t)scr_w * scr_h);
        fprintf(o, "P6\n%u %u\n255\n", scr_w, scr_h);
        for (size_t i = 0; i < (size_t)scr_w * scr_h; i++) fwrite(px + i * 4, 1, 3, o);
        fprintf(stderr, "[HG] captured frame %llu, %ux%u\n", (unsigned long long)frames, scr_w, scr_h);
    }
    if (o) fclose(o);
    free(px);
}
void qrx_hg_present(void)
{
    if (!tw || !current()) return;
    flush_batch();
    glFlush();
    if (layer) hand_over();
    frames++;
    last_present_us = now_us();
    capture_frame();
}
uint64_t qrx_hg_frames(void) { return frames; }
uint64_t qrx_hg_pixels(void) { return 0; }   /* not counted on a real GPU */
void qrx_hg_release(void)
{
    if (ctx == EGL_NO_CONTEXT || eglGetCurrentContext() != ctx) return;
    flush_batch();                            /* the batch is drawn with this context, before it goes */
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}
void qrx_hg_set_layer(void *l) { layer = l; }
bool qrx_hg_active(void) { uint64_t t = last_present_us; return t && now_us() - t < 500000u; }

static void sampler(HGTex *t)
{
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, t->linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, t->linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, t->wrap_s ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, t->wrap_t ? GL_REPEAT : GL_CLAMP_TO_EDGE);
}
uint32_t qrx_hg_texture(uint32_t id, unsigned w, unsigned h, const void *rgba, bool linear, bool wrap_s, bool wrap_t)
{
    if (ctx == EGL_NO_CONTEXT && !qrx_hg_open(640, 480)) return 0;
    if (!current()) return 0;
    if (!id) {
        if (next_texture < MAX_TEXTURES) id = next_texture++;
        else { for (id = 1; id < MAX_TEXTURES && textures[id].tex; id++) ; if (id >= MAX_TEXTURES) return 0; }   /* a freed one */
    }
    if (id >= MAX_TEXTURES || !w || !h) return 0;
    flush_batch();
    HGTex *t = &textures[id];
    if (!t->tex) glGenTextures(1, &t->tex);
    glBindTexture(GL_TEXTURE_2D, t->tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    t->linear = linear; t->wrap_s = wrap_s; t->wrap_t = wrap_t; t->w = w; t->h = h; t->samp = 0xFF;
    if (id == target_tex) { target_tex = 0; qrx_hg_render_target(id); }   /* the size may have changed */
    sampler(t);
    cur_valid = false;
    return id;
}
void qrx_hg_texture_sub(uint32_t id, unsigned x, unsigned y, unsigned w, unsigned h, const void *rgba)
{
    if (id >= MAX_TEXTURES || !textures[id].tex || !w || !h || !current()) return;
    flush_batch();
    glBindTexture(GL_TEXTURE_2D, textures[id].tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, (GLint)x, (GLint)y, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    cur_valid = false;
}
void qrx_hg_texture_sampler(uint32_t id, bool linear, bool wrap_s, bool wrap_t)
{
    if (id >= MAX_TEXTURES || !textures[id].tex || !current()) return;
    flush_batch();
    HGTex *t = &textures[id];
    t->linear = linear; t->wrap_s = wrap_s; t->wrap_t = wrap_t; t->samp = 0xFF;
    glBindTexture(GL_TEXTURE_2D, t->tex);
    sampler(t);
    cur_valid = false;
}
void qrx_hg_texture_free(uint32_t id)
{
    if (id >= MAX_TEXTURES || !textures[id].tex || !current()) return;
    flush_batch();
    if (id == target_tex) qrx_hg_render_target(0);
    glDeleteTextures(1, &textures[id].tex);
    memset(&textures[id], 0, sizeof textures[id]);
    cur_valid = false;
}

/* ---------------------------------------------------------------- render to texture
 * The texture becomes the colour attachment of a second FBO with a depth buffer of its own
 * (cleared on the way in, as the software renderer does). Rows keep the screen's order: the
 * y flip puts the picture's top in the texture's first row, where uploads put it too. */
bool qrx_hg_render_target(uint32_t id)
{
    if (!current()) return false;
    if (id && (id >= MAX_TEXTURES || !textures[id].tex)) return false;
    if (id == target_tex && (id || cur_fbo == fbo)) return true;
    flush_batch();
    cur_valid = false;
    if (!id) {
        target_tex = 0; cur_fbo = fbo; tw = scr_w; th = scr_h;
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        return true;
    }
    HGTex *t = &textures[id];
    if (!rt_fbo) { glGenFramebuffers(1, &rt_fbo); glGenRenderbuffers(1, &rt_depth); }
    if (t->w > rt_dw || t->h > rt_dh) {
        rt_dw = t->w > rt_dw ? t->w : rt_dw; rt_dh = t->h > rt_dh ? t->h : rt_dh;
        glBindRenderbuffer(GL_RENDERBUFFER, rt_depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, (GLsizei)rt_dw, (GLsizei)rt_dh);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, rt_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rt_depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glBindFramebuffer(GL_FRAMEBUFFER, cur_fbo);
        return false;
    }
    target_tex = id; cur_fbo = rt_fbo; tw = t->w; th = t->h;
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE); glClearDepth(1.0); glClear(GL_DEPTH_BUFFER_BIT);
    return true;
}

/* ---------------------------------------------------------------- programmable pixels
 * Direct3D 9 pixel programs translated to GLSL (qrx_d3dsh_glsl.h); the vertex shader only passes
 * the inputs on. Constants are uniforms; each draw is drawn at once. */
#define MAX_PROGRAMS 4096u
typedef struct { GLuint prog; GLint u_c, u_ci, u_cb, u_afunc, u_aref, u_s[16]; int maxc; QShader sh; } HGProg;
static HGProg *programs[MAX_PROGRAMS];
uint32_t qrx_hg_program(const uint32_t *tokens, unsigned count)
{
    if (ctx == EGL_NO_CONTEXT && !qrx_hg_open(640, 480)) return 0;
    if (!current()) return 0;
    uint32_t id;
    for (id = 1; id < MAX_PROGRAMS && programs[id]; id++) ;
    if (id >= MAX_PROGRAMS) return 0;
    HGProg *p = calloc(1, sizeof *p);
    char *fs = malloc(262144), vs[4096];
    if (!p || !fs) { free(p); free(fs); return 0; }
    if (!qsh_parse(&p->sh, tokens, count) || !p->sh.ps || !qsh_glsl_fs(&p->sh, fs, 262144)) {
        fprintf(stderr, "[HG] pixel program not translated: %s\n", p->sh.err[0] ? p->sh.err : "an instruction GLSL lacks here");
        qsh_free(&p->sh); free(p); free(fs); return 0;
    }
    p->maxc = qg_maxc;
    {
        size_t L = 0;
        L += (size_t)snprintf(vs + L, sizeof vs - L, "#version 120\nattribute vec4 p;\n");
        for (unsigned k = 0; k < p->sh.nin; k++) L += (size_t)snprintf(vs + L, sizeof vs - L, "attribute vec4 a%u; varying vec4 v%u;\n", k, k);
        L += (size_t)snprintf(vs + L, sizeof vs - L, "void main(){\n");
        for (unsigned k = 0; k < p->sh.nin; k++) L += (size_t)snprintf(vs + L, sizeof vs - L, "  v%u=a%u;\n", k, k);
        snprintf(vs + L, sizeof vs - L, "  gl_Position=vec4(p.x,-p.y,2.0*p.z-p.w,p.w);\n}\n");
    }
    flush_batch();
    p->prog = glCreateProgram();
    glAttachShader(p->prog, shader(GL_VERTEX_SHADER, vs));
    glAttachShader(p->prog, shader(GL_FRAGMENT_SHADER, fs));
    glBindAttribLocation(p->prog, 0, "p");
    for (unsigned k = 0; k < p->sh.nin; k++) { char n[16]; snprintf(n, sizeof n, "a%u", k); glBindAttribLocation(p->prog, k + 1, n); }
    glLinkProgram(p->prog);
    {
        GLint ok = 0;
        glGetProgramiv(p->prog, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[1024]; glGetProgramInfoLog(p->prog, sizeof log, NULL, log);
            fprintf(stderr, "[HG] pixel program link: %s\n", log);
            if (getenv("QRX_HG_SHADER_LOG")) fprintf(stderr, "%s\n", fs);
            glDeleteProgram(p->prog); qsh_free(&p->sh); free(p); free(fs); return 0;
        }
    }
    if (getenv("QRX_HG_SHADER_LOG")) fprintf(stderr, "[HG] pixel program %u:\n%s\n", (unsigned)id, fs);
    free(fs);
    p->u_c = glGetUniformLocation(p->prog, "c"); p->u_ci = glGetUniformLocation(p->prog, "ci"); p->u_cb = glGetUniformLocation(p->prog, "cb");
    p->u_afunc = glGetUniformLocation(p->prog, "afunc"); p->u_aref = glGetUniformLocation(p->prog, "aref");
    for (int k = 0; k < 16; k++) { char n[16]; snprintf(n, sizeof n, "s%d", k); p->u_s[k] = glGetUniformLocation(p->prog, n); }
    programs[id] = p;
    cur_valid = false;
    return id;
}
void qrx_hg_program_free(uint32_t id)
{
    if (id >= MAX_PROGRAMS || !programs[id] || !current()) return;
    flush_batch();
    glDeleteProgram(programs[id]->prog);
    qsh_free(&programs[id]->sh);
    free(programs[id]); programs[id] = NULL;
    cur_valid = false;
}
void qrx_hg_triangles_prog(const QRXHGProgState *s, const float *v, unsigned count)
{
    if (!tw || !count || s->program >= MAX_PROGRAMS || !programs[s->program] || !current()) return;
    HGProg *p = programs[s->program];
    unsigned nv = s->nvary, nf = 4 + 4 * nv;
    if (nv != p->sh.nin) return;
    flush_batch();
    cur_valid = false;
    apply_fixed(&s->s);
    glUseProgram(p->prog);
    if (p->u_c >= 0 && p->maxc > 0) {
        static float cc[224][4];
        memcpy(cc, s->c, (size_t)p->maxc * 16);
        for (int k = 0; k < p->maxc; k++) if (p->sh.defc_set[k]) memcpy(cc[k], p->sh.defc[k], 16);
        glUniform4fv(p->u_c, p->maxc, &cc[0][0]);
    }
    if (p->u_ci >= 0) glUniform4iv(p->u_ci, 16, &s->ci[0][0]);
    if (p->u_cb >= 0) glUniform1i(p->u_cb, (GLint)(s->cb & 0xFFFFu));
    glUniform1i(p->u_afunc, s->s.alpha_test ? s->s.alpha_func : HG_CMP_ALWAYS);
    glUniform1f(p->u_aref, s->s.alpha_ref);
    for (int k = 0; k < 16; k++) {
        if (p->u_s[k] < 0) continue;
        glActiveTexture(GL_TEXTURE0 + (GLenum)k);
        uint32_t id = s->tex[k];
        HGTex *t = id && id < MAX_TEXTURES && textures[id].tex && id != target_tex ? &textures[id] : NULL;
        glBindTexture(GL_TEXTURE_2D, t ? t->tex : white);
        if (t && t->samp != s->samp[k]) {
            uint8_t f = s->samp[k];
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f & HG_SAMP_LINEAR ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f & HG_SAMP_LINEAR ? GL_LINEAR : GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, f & HG_SAMP_MIRROR_S ? GL_MIRRORED_REPEAT : f & HG_SAMP_WRAP_S ? GL_REPEAT : GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, f & HG_SAMP_MIRROR_T ? GL_MIRRORED_REPEAT : f & HG_SAMP_WRAP_T ? GL_REPEAT : GL_CLAMP_TO_EDGE);
            t->samp = f;
            t->linear = (f & HG_SAMP_LINEAR) != 0; t->wrap_s = (f & (HG_SAMP_WRAP_S | HG_SAMP_MIRROR_S)) != 0; t->wrap_t = (f & (HG_SAMP_WRAP_T | HG_SAMP_MIRROR_T)) != 0;
        }
        glUniform1i(p->u_s[k], k);
    }
    glActiveTexture(GL_TEXTURE0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, (GLsizei)(nf * 4), v);
    for (unsigned k = 0; k < nv; k++) { glEnableVertexAttribArray(k + 1); glVertexAttribPointer(k + 1, 4, GL_FLOAT, GL_FALSE, (GLsizei)(nf * 4), v + 4 + 4 * k); }
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(count - count % 3u));
    for (unsigned k = 3; k <= nv; k++) glDisableVertexAttribArray(k);
}
