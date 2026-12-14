/* The GL door's OpenGL ES 3 contexts (OP_CREATE with CREATE_ES | CREATE_BE, full68k/qrx_gl3.c) from
 * the host side, as a big-endian guest (QRXOS4's mesa.library, wgpu programs) uses them: every buffer
 * holds the guest's bytes. Draws with 32-bit float positions next to 8-bit colours in one vertex
 * buffer, 16-bit indices, a uniform block, a texture from a pixel unpack buffer and one from 16-bit
 * texels in guest memory, a second vertex layout through vertex binding points (ES 3.1), reads pixels
 * into a pack buffer and a compute shader's storage buffer back with OP_BUFREAD. Skips (exit 77)
 * when the host has no OpenGL ES 3 context. */
#include "../full68k/qrx_gl3.h"
#include "../../../../../tools/qrxgl68k/guest/qgl3_ids.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { OP_CREATE = 1, OP_DESTROY, OP_RESIZE, OP_READFRAME, OP_GETSTRING, OP_SHADERSOURCE, OP_GETERROR, OP_BUFREAD };
#define RAM_SIZE (8u << 20)
static uint8_t *ram;
static uint32_t ctx;
#define BLOCK 0x1000u
#define STREAM 0x10000u
static uint32_t sw;
static uint64_t data_top = 0x100000;

static void put(uint32_t v) { uint32_t b = __builtin_bswap32(v); memcpy(ram + STREAM + sw++ * 4, &b, 4); }
static void put64(uint64_t v) { put((uint32_t)(v >> 32)); put((uint32_t)v); }
static void putf(float f) { uint32_t u; memcpy(&u, &f, 4); put(u); }
static void call(unsigned id, unsigned nw) { put(id << 20 | nw); }
static uint64_t galloc(size_t n) { uint64_t a = data_top; data_top = (data_top + n + 15) & ~15ull; return a; }
static uint64_t gdata(const void *p, size_t n) { uint64_t a = galloc(n); memcpy(ram + a, p, n); return a; }
static uint32_t rd32(uint64_t a) { uint32_t v; memcpy(&v, ram + a, 4); return __builtin_bswap32(v); }
static void wr32(uint64_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(ram + a, &v, 4); }
static uint64_t run(void)
{
    uint8_t *q = ram + BLOCK;
    memset(q, 0, 64);
    wr32(BLOCK + 0, 13); wr32(BLOCK + 12, 1); wr32(BLOCK + 16, 0); wr32(BLOCK + 20, STREAM);
    wr32(BLOCK + 24, sw * 4); wr32(BLOCK + 28, ctx);
    qrx_gl3_service(ram, RAM_SIZE, q);
    sw = 0;
    return (uint64_t)rd32(BLOCK + 32) << 32 | rd32(BLOCK + 36);
}
static uint32_t err(void) { call(OP_GETERROR, 0); return (uint32_t)run(); }

/* big-endian guest data */
static void be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void bef(uint8_t *p, float f) { uint32_t u; memcpy(&u, &f, 4); be32(p, u); }
static void be16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }

static void source(uint32_t sh, const char *s)
{
    uint32_t n = (uint32_t)strlen(s), w = (n + 3) / 4;
    call(OP_SHADERSOURCE, 2 + w);
    put(sh); put(n);
    memcpy(ram + STREAM + sw * 4, s, n);
    memset(ram + STREAM + sw * 4 + n, 0, w * 4 - n);
    sw += w;
}
static uint32_t shader(uint32_t type, const char *s)
{
    call(QGL3_ID_glCreateShader, 1); put(type);
    uint32_t sh = (uint32_t)run();
    source(sh, s);
    call(QGL3_ID_glCompileShader, 1); put(sh);
    uint64_t st = galloc(16);
    call(QGL3_ID_glGetShaderiv, 4); put(sh); put(0x8B81); put64(st);
    run();
    if (rd32(st) != 1) {
        uint64_t log = galloc(4096);
        call(QGL3_ID_glGetShaderInfoLog, 6); put(sh); put(4096); put64(0); put64(log);
        run();
        fprintf(stderr, "shader: %s\n", (char *)ram + log);
        exit(1);
    }
    return sh;
}
static uint32_t program(uint32_t a, uint32_t b)
{
    call(QGL3_ID_glCreateProgram, 0);
    uint32_t p = (uint32_t)run();
    call(QGL3_ID_glAttachShader, 2); put(p); put(a);
    if (b) { call(QGL3_ID_glAttachShader, 2); put(p); put(b); }
    call(QGL3_ID_glLinkProgram, 1); put(p);
    uint64_t st = galloc(16);
    call(QGL3_ID_glGetProgramiv, 4); put(p); put(0x8B82); put64(st);
    run();
    assert(rd32(st) == 1);
    return p;
}
static uint32_t gen(unsigned id)
{
    uint64_t iv = galloc(16);
    call(id, 3); put(1); put64(iv);
    run();
    return rd32(iv);
}
static void buffer(uint32_t target, uint32_t name, const void *p, size_t n)
{
    call(QGL3_ID_glBindBuffer, 2); put(target); put(name);
    call(QGL3_ID_glBufferData, 6); put(target); put64(n); put64(p ? gdata(p, n) : 0); put(0x88E4);
}
static void bufread(uint32_t name, uint64_t off, uint64_t len, uint64_t dst)
{
    call(OP_BUFREAD, 7); put(name); put64(off); put64(len); put64(dst);
    run();
}
static uint32_t pixel(uint64_t frame, int w, int x, int y) { return rd32(frame + ((uint64_t)y * w + x) * 4); }

static const char *VS =
    "layout(location = 0) in vec2 pos;\n"
    "layout(location = 1) in vec4 col;\n"
    "out vec4 c;\n"
    "void main() { c = col; gl_Position = vec4(pos, 0.0, 1.0); }\n";
static const char *FS =
    "precision mediump float;\n"
    "in vec4 c;\n"
    "layout(std140) uniform Tint { vec4 tint; };\n"
    "uniform sampler2D tex;\n"
    "out vec4 o;\n"
    "void main() { o = c * tint * texture(tex, vec2(0.5)); }\n";
static const char *CS =
    "layout(local_size_x = 4) in;\n"
    "layout(std430, binding = 0) buffer Out { uint v[]; };\n"
    "void main() { v[gl_GlobalInvocationID.x] = 0x01020300u + gl_GlobalInvocationID.x; }\n";

int main(void)
{
    if (!qrx_gl3_es_available()) {
        printf("no GL door on this host: skipped\n");
        return 77;
    }
    ram = calloc(1, RAM_SIZE);
    call(OP_CREATE, 2); put(0); put(3 /* CREATE_ES | CREATE_BE */);
    ctx = (uint32_t)run();
    if (!ctx) {
        printf("no OpenGL ES 3 context on this host: skipped\n");
        return 77;
    }
    call(OP_RESIZE, 2); put(64); put(64);
    assert(run() == 1);
    uint64_t sbuf = galloc(1024);
    call(OP_GETSTRING, 5); put(0x1F02); put(0xFFFFFFFFu); put64(sbuf); put(1024);
    run();
    printf("GL_VERSION %s\n", (char *)ram + sbuf);
    assert(!strncmp((char *)ram + sbuf, "OpenGL ES 3.", 12));
    int es31 = ((char *)ram + sbuf)[12] >= '1';
    const char *ver = es31 ? "#version 310 es\n" : "#version 300 es\n";
    uint64_t ne = galloc(16);
    call(QGL3_ID_glGetIntegerv, 3); put(0x821D); put64(ne);
    run();
    printf("%u extensions carried\n", rd32(ne));

    /* the frame: a clear, read as A R G B */
    uint64_t frame = galloc(64 * 64 * 4);
    call(QGL3_ID_glClearColor, 4); putf(0.0f); putf(0.0f); putf(1.0f); putf(1.0f);
    call(QGL3_ID_glClearDepth, 2); put64(0x3FF0000000000000ull);   /* a double: 1.0 */
    call(QGL3_ID_glClear, 1); put(0x4100);
    call(OP_READFRAME, 5); put64(frame); put(64 * 4); put(64); put(64);
    run();
    printf("clear: %08x\n", pixel(frame, 64, 10, 10));
    assert(pixel(frame, 64, 10, 10) == 0xFF0000FFu);
    assert(err() == 0);

    char vs_s[512], fs_s[512];
    snprintf(vs_s, sizeof vs_s, "%s%s", ver, VS);
    snprintf(fs_s, sizeof fs_s, "%s%s", ver, FS);
    uint32_t prog = program(shader(0x8B31, vs_s), shader(0x8B30, fs_s));
    call(QGL3_ID_glUseProgram, 1); put(prog);

    /* a uniform block of big-endian floats */
    uint8_t ubo_d[16];
    bef(ubo_d, 1.0f); bef(ubo_d + 4, 1.0f); bef(ubo_d + 8, 1.0f); bef(ubo_d + 12, 1.0f);
    uint32_t ubo = gen(QGL3_ID_glGenBuffers);
    buffer(0x8A11, ubo, ubo_d, sizeof ubo_d);
    uint64_t bname = gdata("Tint", 5);
    call(QGL3_ID_glGetUniformBlockIndex, 3); put(prog); put64(bname);
    uint32_t bi = (uint32_t)run();
    call(QGL3_ID_glUniformBlockBinding, 3); put(prog); put(bi); put(0);
    call(QGL3_ID_glBindBufferBase, 3); put(0x8A11); put(0); put(ubo);

    /* a 1x1 texture from a pixel unpack buffer: R G B A bytes (1, 1, 0, 1) */
    uint8_t texel[4] = {255, 255, 0, 255};
    uint32_t pbo = gen(QGL3_ID_glGenBuffers);
    buffer(0x88EC, pbo, texel, 4);
    uint32_t tex = gen(QGL3_ID_glGenTextures);
    call(QGL3_ID_glBindTexture, 2); put(0x0DE1); put(tex);
    call(QGL3_ID_glTexParameteri, 3); put(0x0DE1); put(0x2801); put(0x2600);
    call(QGL3_ID_glTexParameteri, 3); put(0x0DE1); put(0x2800); put(0x2600);
    call(QGL3_ID_glTexImage2D, 10); put(0x0DE1); put(0); put(0x8058); put(1); put(1); put(0); put(0x1908); put(0x1401); put64(0);
    call(QGL3_ID_glBindBuffer, 2); put(0x88EC); put(0);

    /* the left half: float positions and 8-bit colours in one buffer, 16-bit indices */
    uint8_t vtx[4 * 12];
    float pos[] = {-1, -1, 0, -1, -1, 1, 0, 1};
    for (int i = 0; i < 4; i++) {
        bef(vtx + i * 12, pos[i * 2]); bef(vtx + i * 12 + 4, pos[i * 2 + 1]);
        vtx[i * 12 + 8] = 255; vtx[i * 12 + 9] = 128; vtx[i * 12 + 10] = 0; vtx[i * 12 + 11] = 255;
    }
    uint8_t idx[12];
    uint16_t ix[6] = {0, 1, 2, 2, 1, 3};
    for (int i = 0; i < 6; i++) be16(idx + i * 2, ix[i]);
    uint32_t vao = gen(QGL3_ID_glGenVertexArrays);
    call(QGL3_ID_glBindVertexArray, 1); put(vao);
    uint32_t vb = gen(QGL3_ID_glGenBuffers), eb = gen(QGL3_ID_glGenBuffers);
    buffer(0x8892, vb, vtx, sizeof vtx);
    call(QGL3_ID_glVertexAttribPointer, 7); put(0); put(2); put(0x1406); put(0); put(12); put64(0);
    call(QGL3_ID_glEnableVertexAttribArray, 1); put(0);
    call(QGL3_ID_glVertexAttribPointer, 7); put(1); put(4); put(0x1401); put(1); put(12); put64(8);
    call(QGL3_ID_glEnableVertexAttribArray, 1); put(1);
    buffer(0x8893, eb, idx, sizeof idx);
    call(QGL3_ID_glClear, 1); put(0x4000);
    call(QGL3_ID_glDrawElements, 5); put(4); put(6); put(0x1403); put64(0);
    call(OP_READFRAME, 5); put64(frame); put(64 * 4); put(64); put(64);
    run();
    uint32_t left = pixel(frame, 64, 16, 32);
    printf("left half: %08x (u8 colour x tint x texel from a PBO)\n", left);
    assert(left == 0xFFFF8000u || left == 0xFFFF8100u);
    assert(pixel(frame, 64, 48, 32) == 0xFF0000FFu);
    assert(err() == 0);

    /* a later sub-range of the vertex buffer: positions moved, colours stay bytes */
    uint8_t moved[8];
    bef(moved, -1.0f); bef(moved + 4, -0.5f);    /* vertex 0's position */
    call(QGL3_ID_glBufferSubData, 7); put(0x8892); put64(0); put64(8); put64(gdata(moved, 8));
    call(QGL3_ID_glClear, 1); put(0x4000);
    call(QGL3_ID_glDrawElements, 5); put(4); put(6); put(0x1403); put64(0);
    call(OP_READFRAME, 5); put64(frame); put(64 * 4); put(64); put(64);
    run();
    assert(pixel(frame, 64, 16, 32) == left);
    assert(err() == 0);

    if (es31) {
        /* the right half through a vertex binding point: 16-bit normalized colours (1, 0, 1, 1) */
        uint8_t v2[4 * 16];
        float p2[] = {0, -1, 1, -1, 0, 1, 1, 1};
        for (int i = 0; i < 4; i++) {
            bef(v2 + i * 16, p2[i * 2]); bef(v2 + i * 16 + 4, p2[i * 2 + 1]);
            be16(v2 + i * 16 + 8, 65535); be16(v2 + i * 16 + 10, 0); be16(v2 + i * 16 + 12, 65535); be16(v2 + i * 16 + 14, 65535);
        }
        uint32_t vao2 = gen(QGL3_ID_glGenVertexArrays), vb2 = gen(QGL3_ID_glGenBuffers);
        call(QGL3_ID_glBindVertexArray, 1); put(vao2);
        buffer(0x8892, vb2, v2, sizeof v2);
        call(QGL3_ID_glVertexAttribFormat, 5); put(0); put(2); put(0x1406); put(0); put(0);
        call(QGL3_ID_glVertexAttribFormat, 5); put(1); put(4); put(0x1403); put(1); put(8);
        call(QGL3_ID_glVertexAttribBinding, 2); put(0); put(0);
        call(QGL3_ID_glVertexAttribBinding, 2); put(1); put(0);
        call(QGL3_ID_glBindVertexBuffer, 5); put(0); put(vb2); put64(0); put(16);
        call(QGL3_ID_glEnableVertexAttribArray, 1); put(0);
        call(QGL3_ID_glEnableVertexAttribArray, 1); put(1);
        call(QGL3_ID_glDrawArrays, 3); put(5); put(0); put(4);
        call(OP_READFRAME, 5); put64(frame); put(64 * 4); put(64); put(64);
        run();
        uint32_t right = pixel(frame, 64, 48, 32);
        printf("right half: %08x (u16 colour, vertex binding)\n", right);
        assert(right == 0xFFFF0000u);   /* (1, 0, 1, 1) x tint x texel (1, 1, 0, 1) */
        assert(err() == 0);
    }

    /* a 2x1 texture of big-endian 5_6_5 texels from guest memory, drawn by a blit */
    uint8_t t565[4];
    be16(t565, 0xF800); be16(t565 + 2, 0x07E0);   /* red, green */
    uint32_t tex2 = gen(QGL3_ID_glGenTextures);
    call(QGL3_ID_glBindTexture, 2); put(0x0DE1); put(tex2);
    call(QGL3_ID_glTexImage2D, 10); put(0x0DE1); put(0); put(0x8D62 /* RGB565 */); put(2); put(1); put(0); put(0x1907); put(0x8363);
    put64(gdata(t565, 4));
    uint32_t fbo = gen(QGL3_ID_glGenFramebuffers);
    call(QGL3_ID_glBindFramebuffer, 2); put(0x8CA8 /* READ */); put(fbo);
    call(QGL3_ID_glFramebufferTexture2D, 5); put(0x8CA8); put(0x8CE0); put(0x0DE1); put(tex2); put(0);
    /* read it back as R G B A bytes into a pack buffer, then to the guest */
    uint32_t pack = gen(QGL3_ID_glGenBuffers);
    buffer(0x88EB, pack, NULL, 8);
    call(QGL3_ID_glReadPixels, 8); put(0); put(0); put(2); put(1); put(0x1908); put(0x1401); put64(0);
    call(QGL3_ID_glBindBuffer, 2); put(0x88EB); put(0);
    call(QGL3_ID_glBindFramebuffer, 2); put(0x8CA8); put(0);
    uint64_t rb = galloc(16);
    bufread(pack, 0, 8, rb);
    printf("565 texels via a pack buffer: %08x %08x\n", rd32(rb), rd32(rb + 4));
    assert(rd32(rb) == 0xFF0000FFu && rd32(rb + 4) == 0x00FF00FFu);
    assert(err() == 0);

    if (es31) {
        /* a compute shader writes 32-bit values; the guest reads them big endian */
        char cs_s[512];
        snprintf(cs_s, sizeof cs_s, "%s%s", ver, CS);
        uint32_t cp = program(shader(0x91B9, cs_s), 0);
        uint32_t ssbo = gen(QGL3_ID_glGenBuffers);
        buffer(0x90D2, ssbo, NULL, 16);
        call(QGL3_ID_glBindBufferBase, 3); put(0x90D2); put(0); put(ssbo);
        call(QGL3_ID_glUseProgram, 1); put(cp);
        call(QGL3_ID_glDispatchCompute, 3); put(1); put(1); put(1);
        call(QGL3_ID_glMemoryBarrier, 1); put(0xFFFFFFFFu);
        uint64_t out = galloc(16);
        bufread(ssbo, 0, 16, out);
        printf("compute: %08x %08x %08x %08x\n", rd32(out), rd32(out + 4), rd32(out + 8), rd32(out + 12));
        for (int i = 0; i < 4; i++) assert(rd32(out + i * 4) == 0x01020300u + (uint32_t)i);
        assert(err() == 0);
    }

    call(OP_DESTROY, 1); put(ctx);
    run();
    qrx_gl3_report();
    printf("gles door: ok\n");
    return 0;
}
