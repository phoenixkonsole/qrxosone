/* QuickDraw 3D door test on the host: plays the guest.  A board RAM, Executor's region table in it
 * (Mac address = guest address), and the calls a QD3D program makes, each as a service-20 request
 * block through qrx_qd3d_service(): a pixmap draw context on a big-endian ARGB32 pixmap in that RAM,
 * a view with the Interactive renderer, a camera, a TriMesh triangle with NULL illumination.
 * Checks the background, the triangle and that the row padding stays untouched; writes a PPM. */
#include "qrx_qd3d_door.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
int qrx_qd3d_available(void);
void qrx_qd3d_service(uint8_t *ram, uint64_t ram_size, uint8_t *q);
}

namespace
{
std::vector<uint8_t> ram(64 << 20);
uint32_t brk = 0x1000;
uint32_t offsetsAt, sizesAt, req;

void w32(uint32_t a, uint32_t v) { ram[a] = v >> 24; ram[a + 1] = v >> 16; ram[a + 2] = v >> 8; ram[a + 3] = v; }
uint32_t r32(uint32_t a) { return (uint32_t)ram[a] << 24 | ram[a + 1] << 16 | ram[a + 2] << 8 | ram[a + 3]; }
void wf(uint32_t a, float f) { uint32_t u; std::memcpy(&u, &f, 4); w32(a, u); }
uint32_t alloc(uint32_t n) { uint32_t a = brk; brk += (n + 15) & ~15u; std::memset(&ram[a], 0, n); return a; }
uint32_t fourcc(const char *s) { return (uint32_t)s[0] << 24 | s[1] << 16 | s[2] << 8 | s[3]; }

int failures = 0;
void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
}

uint32_t lookup(const char *name)
{
    uint32_t s = alloc((uint32_t)std::strlen(name) + 1);
    std::memcpy(&ram[s], name, std::strlen(name) + 1);
    std::memset(&ram[req], 0, 4 * QRX_QD3D_WORDS);
    w32(req, QRX_QD3D_SERVICE); w32(req + 4, QRX_QD3D_VERSION); w32(req + 12, QRX_QD3D_LOOKUP);
    w32(req + 4 * QRX_QD3D_W_NAME, 0); w32(req + 4 * QRX_QD3D_W_NAME + 4, s);
    qrx_qd3d_service(ram.data(), ram.size(), &ram[req]);
    return r32(req + 4 * QRX_QD3D_W_ID_OUT);
}

uint32_t call(const char *name, std::vector<uint32_t> args)
{
    uint32_t id = lookup(name);
    if(!id)
    {
        std::printf("FAIL no %s\n", name);
        failures++;
        return 0;
    }
    std::memset(&ram[req], 0, 4 * QRX_QD3D_WORDS);
    w32(req, QRX_QD3D_SERVICE); w32(req + 4, QRX_QD3D_VERSION); w32(req + 12, QRX_QD3D_CALL);
    w32(req + 4 * QRX_QD3D_W_ID, id);
    w32(req + 4 * QRX_QD3D_W_OFFSETS + 4, offsetsAt);
    w32(req + 4 * QRX_QD3D_W_SIZES + 4, sizesAt);
    for(size_t i = 0; i < args.size() && i < 8; i++)
        w32(req + 4 * (QRX_QD3D_W_R3 + i), args[i]);
    qrx_qd3d_service(ram.data(), ram.size(), &ram[req]);
    if(r32(req + 4 * QRX_QD3D_W_STATUS))
    {
        std::printf("FAIL %s status %u\n", name, r32(req + 4 * QRX_QD3D_W_STATUS));
        failures++;
    }
    return r32(req + 4 * QRX_QD3D_W_R3_OUT);
}
}

int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    const char *ppm = argc > 1 ? argv[1] : "qd3d_door.ppm";
    req = alloc(4 * QRX_QD3D_WORDS);
    offsetsAt = alloc(32);
    sizesAt = alloc(32);
    w32(sizesAt + 4, (uint32_t)ram.size());     /* region 0: the whole RAM, offset 0 */
    check(qrx_qd3d_available(), "door available (Quesa initialised)");
    check(lookup("Q3View_New") != 0 && lookup("Q3NoSuchFunction") == 0, "lookup");

    uint32_t ver = alloc(8);
    call("Q3GetVersion", {ver, ver + 4});
    std::printf("Q3GetVersion %u.%u\n", r32(ver), r32(ver + 4));
    check(r32(ver) > 1 || (r32(ver) == 1 && r32(ver + 4) >= 5), "Q3GetVersion >= 1.5");

    const int W = 160, H = 120, RB = 4 * W + 16;
    uint32_t pix = alloc(RB * H);
    std::memset(&ram[pix], 0xAB, RB * H);       /* padding pattern */

    /* TQ3PixmapDrawContextData: TQ3DrawContextData (68) + TQ3Pixmap (32) */
    uint32_t dcd = alloc(100);
    w32(dcd + 0, 1);                            /* kQ3ClearMethodWithColor */
    wf(dcd + 4, 1); wf(dcd + 8, 1); wf(dcd + 12, 0.5f); wf(dcd + 16, 0);   /* ARGB: orange */
    w32(dcd + 68 + 0, pix); w32(dcd + 68 + 4, W); w32(dcd + 68 + 8, H); w32(dcd + 68 + 12, RB);
    w32(dcd + 68 + 16, 32); w32(dcd + 68 + 20, 1 /* kQ3PixelTypeARGB32 */);
    w32(dcd + 68 + 24, 0 /* kQ3EndianBig */); w32(dcd + 68 + 28, 0 /* kQ3EndianBig */);
    uint32_t dc = call("Q3PixmapDrawContext_New", {dcd});
    check(dc != 0, "Q3PixmapDrawContext_New");

    /* TQ3ViewAngleAspectCameraData: placement (36), range (8), viewPort (16), fov, aspect */
    uint32_t cam = alloc(68);
    wf(cam + 8, 5); wf(cam + 28, 1);            /* from (0,0,5) to (0,0,0), up (0,1,0) */
    wf(cam + 36, 0.1f); wf(cam + 40, 100);
    wf(cam + 44, -1); wf(cam + 48, 1); wf(cam + 52, 2); wf(cam + 56, 2);
    wf(cam + 60, 1.0f); wf(cam + 64, (float)W / H);
    uint32_t camera = call("Q3ViewAngleAspectCamera_New", {cam});
    check(camera != 0, "Q3ViewAngleAspectCamera_New");

    uint32_t renderer = call("Q3Renderer_NewFromType", {fourcc("ctwn")});
    check(renderer != 0, "Q3Renderer_NewFromType(Interactive)");
    uint32_t view = call("Q3View_New", {});
    call("Q3View_SetRenderer", {view, renderer});
    call("Q3View_SetCamera", {view, camera});
    call("Q3View_SetDrawContext", {view, dc});
    uint32_t illum = call("Q3NULLIllumination_New", {});

    /* TQ3TriMeshData: one triangle */
    uint32_t pts = alloc(36), tri = alloc(12), tm = alloc(80);
    wf(pts + 0, -1); wf(pts + 4, -1); wf(pts + 12, 1); wf(pts + 16, -1); wf(pts + 28, 1);
    w32(tri + 4, 1); w32(tri + 8, 2);
    w32(tm + 4, 1); w32(tm + 8, tri); w32(tm + 36, 3); w32(tm + 40, pts);
    wf(tm + 52, -1); wf(tm + 56, -1); wf(tm + 64, 1); wf(tm + 68, 1);
    uint32_t mesh = call("Q3TriMesh_New", {tm});
    check(mesh != 0, "Q3TriMesh_New");

    call("Q3View_StartRendering", {view});
    uint32_t st;
    int passes = 0;
    do {
        call("Q3Shader_Submit", {illum, view});
        call("Q3Object_Submit", {mesh, view});
        st = call("Q3View_EndRendering", {view});
    } while(st == 1 /* kQ3ViewStatusRetraverse */ && ++passes < 4);
    check(st == 0 /* kQ3ViewStatusDone */, "Q3View_EndRendering done");

    int blue = 0, white = 0, pad = 0;
    FILE *f = std::fopen(ppm, "wb");
    std::fprintf(f, "P6\n%d %d\n255\n", W, H);
    for(int y = 0; y < H; y++)
    {
        for(int x = 0; x < W; x++)
        {
            const uint8_t *p = &ram[pix + y * RB + 4 * x];   /* A R G B */
            blue += p[0] > 230 && p[1] > 230 && p[2] > 110 && p[2] < 145 && p[3] < 20;   /* A R G B: orange */
            white += p[1] > 230 && p[2] > 230 && p[3] > 230;
            std::fputc(p[1], f); std::fputc(p[2], f); std::fputc(p[3], f);
        }
        for(int i = 4 * W; i < RB; i++)
            pad += ram[pix + y * RB + i] == 0xAB;
    }
    std::fclose(f);
    std::printf("orange %d white %d of %d\n", blue, white, W * H);
    check(blue > W * H / 2, "background is the clear colour (orange, A R G B in memory)");
    check(white > 500, "triangle drawn");
    check(pad == (RB - 4 * W) * H, "row padding untouched");

    /* the Mac side's TriMesh_GetData steps */
    uint32_t need = call("qrx.TriMeshDataSize", {mesh});
    uint32_t block = alloc(need), out = alloc(80);
    check(need >= 48 && call("qrx.TriMeshDataInto", {mesh, out, block, need}) == 1 /* kQ3Success */
          && r32(out + 4) == 1 && r32(out + 36) == 3 && r32(r32(out + 8) + 4) == 1,
          "qrx.TriMeshDataInto");

    call("Q3Object_Dispose", {mesh});
    call("Q3Object_Dispose", {view});
    std::printf("%s\n", failures ? "FAILED" : "PASS");
    return failures != 0;
}
