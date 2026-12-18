/* QuickDraw 3D for Executor 2000: the Mac side of the bridge.
 *
 * Registers the PowerPC libraries "QuickDraw\xAA 3D" and "QD3DLib" (and an empty "QuickDraw\xAA 3D
 * Accelerator": RAVE engines, none) with every function of the bridge (qrx_qd3d_names.inc).  A call
 * hands the PowerPC registers to the bridge, which runs on Quesa
 *   - in this process (QRX_QD3D_INPROCESS: the Linux reference build links Quesa and the bridge), or
 *   - on the host behind board service 20 (QRX_QD3D_DOOR: QRX OS One 64; qrx_qd3d_door.h), which
 *     reaches the Mac's memory through Executor's region table (ROMlib_offsets/ROMlib_sizes).
 * The bridge never calls the Toolbox; what needs it is done here:
 *   - Mac draw contexts: QuickDraw 3D draws into a window (TQ3MacDrawContextData with a CWindowPtr).
 *     The window gets a 32-bit GWorld of its pane's size and the bridge a pixmap draw context on the
 *     GWorld's pixels (big-endian ARGB, the Mac's own 32-bit format); after Q3View_EndRendering the
 *     GWorld is copied into the window with CopyBits, so the picture goes through Executor's QuickDraw
 *     and appears in Executor's window on QRXDesktop;
 *   - Q3FSSpecStorage_New: the file is read through the File Manager into a memory storage;
 *   - Q3TriMesh_GetData, Q3MemoryStorage_GetBuffer: the data goes into blocks of the Mac heap. */
#include "qrx_qd3d_door.h"

#include <base/common.h>
#include <base/builtinlibs.h>
#include <QuickDraw.h>
#include <CQuickDraw.h>
#include <MemoryMgr.h>
#include <FileMgr.h>
#include <quickdraw/cquick.h>
#include <PowerCore.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#if QRX_QD3D_INPROCESS
#include "qrx_qd3d_rt.h"
#endif

using namespace Executor;

namespace
{
const char *const kNames[] = {
#include "qrx_qd3d_names.inc"
    "qrx.TriMeshDataSize", "qrx.TriMeshDataInto", "qrx.MemoryStorageSize", "qrx.MemoryStorageInto",
    "qrx.RaveNew", "qrx.RaveDispose", "qrx.RaveSetInt", "qrx.RaveGetInt", "qrx.RaveSetFloat", "qrx.RaveGetFloat",
};

uint8_t *mac(uint32_t a) { return a ? (uint8_t *)SYN68K_TO_US(a) : nullptr; }
uint32_t guestAddr(const void *p) { return p ? US_TO_SYN68K(p) : 0; }
uint32_t ld(uint32_t a) { const uint8_t *p = mac(a); return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
void st(uint32_t a, uint32_t v) { if(uint8_t *p = mac(a)) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; } }

/* one call's registers */
struct Regs
{
    uint32_t r[11] = {0};
    double f[14] = {0};
    uint32_t sp = 0, r3 = 0;
    double f1 = 0;
};

#if QRX_QD3D_DOOR
/* ---- the door (QRX OS One 64) */
#define BOARD_Q(off) (*(volatile uint64_t *)(0xFFFFFFFF00000000ull + (off)))
#define BOARD_L(off) (*(volatile uint32_t *)(0xFFFFFFFF00000000ull + (off)))
constexpr uint32_t kHostCall = 0x400, kHostFeatures = 0x408, kFeatureQD3D = 2048;

alignas(8) uint32_t block[QRX_QD3D_WORDS];      /* the machine is big-endian: words as they are */

void door(void)
{
    __asm__ volatile("" ::: "memory");
    BOARD_Q(kHostCall) = (uint64_t)(uintptr_t)block;
    __asm__ volatile("" ::: "memory");
}

bool available()
{
    static int a = -1;
    if(a < 0)
        a = !std::getenv("EXECUTOR_NO_QD3D") && (BOARD_L(kHostFeatures) & kFeatureQD3D) != 0;
    return a;
}

uint32_t lookupId(const char *name)
{
    std::memset(block, 0, sizeof block);
    block[0] = QRX_QD3D_SERVICE;
    block[1] = QRX_QD3D_VERSION;
    block[QRX_QD3D_W_OP] = QRX_QD3D_LOOKUP;
    uint64_t a = (uint64_t)(uintptr_t)name;
    block[QRX_QD3D_W_NAME] = (uint32_t)(a >> 32);
    block[QRX_QD3D_W_NAME + 1] = (uint32_t)a;
    door();
    return block[QRX_QD3D_W_ID_OUT];
}

bool transport(const char *name, Regs &c)
{
    static std::unordered_map<std::string, uint32_t> ids;
    auto it = ids.find(name);
    uint32_t id = it != ids.end() ? it->second : (ids[name] = lookupId(name));
    if(!id)
        return false;
    std::memset(block, 0, sizeof block);
    block[0] = QRX_QD3D_SERVICE;
    block[1] = QRX_QD3D_VERSION;
    block[QRX_QD3D_W_OP] = QRX_QD3D_CALL;
    block[QRX_QD3D_W_ID] = id;
    uint64_t o = (uint64_t)(uintptr_t)&ROMlib_offsets[0], s = (uint64_t)(uintptr_t)&ROMlib_sizes[0];
    block[QRX_QD3D_W_OFFSETS] = (uint32_t)(o >> 32);
    block[QRX_QD3D_W_OFFSETS + 1] = (uint32_t)o;
    block[QRX_QD3D_W_SIZES] = (uint32_t)(s >> 32);
    block[QRX_QD3D_W_SIZES + 1] = (uint32_t)s;
    block[QRX_QD3D_W_SP] = c.sp;
    for(int r = 3; r <= 10; r++)
        block[QRX_QD3D_W_R3 + r - 3] = c.r[r];
    std::memcpy(&block[QRX_QD3D_W_F1], &c.f[1], 13 * sizeof(double));
    door();
    if(block[QRX_QD3D_W_STATUS] != QRX_QD3D_ST_DONE && std::getenv("EXECUTOR_QD3D_DEBUG"))
        std::fprintf(stderr, "qd3d: %s status %u\n", name, block[QRX_QD3D_W_STATUS]);
    c.r3 = block[QRX_QD3D_W_R3_OUT];
    std::memcpy(&c.f1, &block[QRX_QD3D_W_F1_OUT], sizeof(double));
    return true;
}
#elif QRX_QD3D_INPROCESS
/* ---- Quesa in this process (Linux reference build) */
bool available()
{
    static int a = -1;
    if(a < 0)
    {
        a = !std::getenv("EXECUTOR_NO_QD3D") && Q3Initialize() == kQ3Success;
        if(a)
        {
            qrx_qd3d::rt::mem.host = [](uint32_t m) { return mac(m); };
            qrx_qd3d::init();
        }
    }
    return a;
}

bool transport(const char *name, Regs &r)
{
    qrx_qd3d::rt::Call c;
    std::memcpy(c.r, r.r, sizeof c.r);
    std::memcpy(c.f, r.f, sizeof c.f);
    c.sp = r.sp;
    if(!qrx_qd3d::rt::call(name, c))
        return false;
    r.r3 = c.r3;
    r.f1 = c.f1;
    return true;
}
#else
#error "QRX_QD3D_DOOR or QRX_QD3D_INPROCESS"
#endif

uint32_t remote(const char *name, std::initializer_list<uint32_t> args)
{
    Regs c;
    int n = 3;
    for(uint32_t a : args)
        c.r[n++] = a;
    if(!transport(name, c) && std::getenv("EXECUTOR_QD3D_DEBUG"))
        std::fprintf(stderr, "qd3d: no %s\n", name);
    return c.r3;
}

/* a call with one double in f1; the result's f1 in *f1Out */
uint32_t remoteF(const char *name, std::initializer_list<uint32_t> args, double f1, double *f1Out = nullptr)
{
    Regs c;
    int n = 3;
    for(uint32_t a : args)
        c.r[n++] = a;
    c.f[1] = f1;
    transport(name, c);
    if(f1Out)
        *f1Out = c.f1;
    return c.r3;
}

uint32_t forward(const char *name, PowerCore &cpu)
{
    static const bool trace = std::getenv("EXECUTOR_QD3D_TRACE") != nullptr;
    if(trace)
        std::fprintf(stderr, "qd3d: %s(%08x, %08x, %08x)\n", name, cpu.r[3], cpu.r[4], cpu.r[5]);
    Regs c;
    for(int r = 3; r <= 10; r++)
        c.r[r] = cpu.r[r];
    for(int f = 1; f <= 13; f++)
        c.f[f] = cpu.f[f];
    c.sp = cpu.r[1];
    if(!transport(name, c))
    {
        if(std::getenv("EXECUTOR_QD3D_DEBUG"))
            std::fprintf(stderr, "qd3d: no %s\n", name);
        c.r3 = 0;
    }
    cpu.r[3] = c.r3;
    cpu.f[1] = c.f1;
    return cpu.lr;
}

/* ---- Mac draw contexts */
struct MacContext
{
    uint32_t window;            /* guest CWindowPtr */
    GWorldPtr gworld = nullptr;
    int width = 0, height = 0, left = 0, top = 0;
};
std::map<uint32_t, MacContext> macContexts;      /* draw context handle -> window */
std::map<uint32_t, uint32_t> viewContexts;       /* view handle -> draw context handle */

/* TQ3MacDrawContextData: TQ3DrawContextData (68 bytes), window, library, viewPort, grafPort */
uint32_t macDrawContextNew(PowerCore &cpu)
{
    uint32_t g = cpu.r[3];
    cpu.r[3] = 0;
    if(!g)
        return cpu.lr;
    auto f32 = [](uint32_t a) { uint32_t u = ld(a); float f; std::memcpy(&f, &u, 4); return f; };
    MacContext mc;
    mc.window = ld(g + 68);
    GrafPtr port = (GrafPtr)mac(mc.window);
    Rect r = port ? (Rect)port->portRect : Rect{0, 0, 480, 640};
    int w = r.right - r.left, h = r.bottom - r.top;
    bool pane = ld(g + 36) != 0;
    if(pane)
    {
        mc.left = (int)f32(g + 20);
        mc.top = (int)f32(g + 24);
        w = (int)(f32(g + 28) - f32(g + 20));
        h = (int)(f32(g + 32) - f32(g + 24));
    }
    if(w <= 0 || h <= 0)
        return cpu.lr;
    mc.width = w;
    mc.height = h;
    Rect bounds{0, 0, (int16_t)h, (int16_t)w};
    GUEST<GWorldPtr> gw;
    if(NewGWorld(&gw, 32, &bounds, nullptr, nullptr, 0) != noErr)
        return cpu.lr;
    mc.gworld = gw;
    PixMapHandle pm = GetGWorldPixMap(mc.gworld);
    LockPixels(pm);
    /* TQ3PixmapDrawContextData in the Mac heap: the program's TQ3DrawContextData, then the pixmap */
    Ptr p = NewPtrClear(100);
    uint32_t d = guestAddr(p);
    std::memcpy(p, mac(g), 68);
    if(pane)
        st(d + 36, 0);                          /* the pixmap is the pane */
    st(d + 68, guestAddr(GetPixBaseAddr(pm)));
    st(d + 72, w);
    st(d + 76, h);
    st(d + 80, (*pm)->rowBytes & 0x3FFF);
    st(d + 84, 32);
    st(d + 88, 0);                              /* kQ3PixelTypeRGB32: xRGB, the GWorld's 32-bit format */
    st(d + 92, 0);                              /* bitOrder kQ3EndianBig (0) */
    st(d + 96, 0);                              /* byteOrder kQ3EndianBig: A/x R G B in memory */
    uint32_t dc = remote("Q3PixmapDrawContext_New", {d});
    if(std::getenv("EXECUTOR_QD3D_DEBUG"))
        std::fprintf(stderr, "qd3d: Mac draw context on window %08x: %dx%d at %d,%d%s -> %08x\n", mc.window, w, h,
                     mc.left, mc.top, pane ? " (pane)" : "", dc);
    DisposePtr(p);
    if(dc)
        macContexts[dc] = mc;
    else
        DisposeGWorld(mc.gworld);
    cpu.r[3] = dc;
    return cpu.lr;
}

void present(uint32_t view)
{
    auto v = viewContexts.find(view);
    if(v == viewContexts.end())
        return;
    auto it = macContexts.find(v->second);
    if(it == macContexts.end())
        return;
    MacContext &mc = it->second;
    GrafPtr port = (GrafPtr)mac(mc.window);
    if(!port || !mc.gworld)
        return;
    GUEST<GrafPtr> save;
    GetPort(&save);
    SetPort(port);
    Rect src{0, 0, (int16_t)mc.height, (int16_t)mc.width};
    Rect dst{(int16_t)mc.top, (int16_t)mc.left, (int16_t)(mc.top + mc.height), (int16_t)(mc.left + mc.width)};
    PixMapHandle pm = GetGWorldPixMap(mc.gworld);
    static int frames = 0;
    if(std::getenv("EXECUTOR_QD3D_DEBUG") && (frames++ % 500) == 0)
    {
        const uint8_t *px = (const uint8_t *)GetPixBaseAddr(pm);
        std::fprintf(stderr, "qd3d: frame %d to window %08x, pixel(%d,%d) = %02x%02x%02x%02x\n", frames, mc.window,
                     mc.width / 2, mc.height / 2,
                     px[(mc.height / 2) * ((*pm)->rowBytes & 0x3FFF) + 4 * (mc.width / 2)],
                     px[(mc.height / 2) * ((*pm)->rowBytes & 0x3FFF) + 4 * (mc.width / 2) + 1],
                     px[(mc.height / 2) * ((*pm)->rowBytes & 0x3FFF) + 4 * (mc.width / 2) + 2],
                     px[(mc.height / 2) * ((*pm)->rowBytes & 0x3FFF) + 4 * (mc.width / 2) + 3]);
    }
    RGBColor black{0, 0, 0}, white{0xFFFF, 0xFFFF, 0xFFFF};
    RGBForeColor(&black);                       /* CopyBits colourises with the port's colours */
    RGBBackColor(&white);
    CopyBits((BitMap *)*pm, PORT_BITS_FOR_COPY(port), &src, &dst, srcCopy, nullptr);
    SetPort(save);
}

/* ---- RAVE: the TQADrawContext a program gets from Q3InteractiveRenderer_GetRAVEDrawContexts.
 * RAVE 1.6's TQADrawContext: drawPrivate, version, then 35 function pointers (TVectors) the program
 * calls through (QASetInt(ctx, tag, v) is ctx->setInt(ctx, tag, v)).  Each slot is a PowerPC stub;
 * the state functions go to the bridge's RAVE context (qrx.Rave*, behind the door on QRX OS One 64),
 * the drawing functions draw nothing: Quesa renders the QuickDraw 3D scene itself. */
enum RaveSlot
{
    kSetFloat, kSetInt, kSetPtr, kGetFloat, kGetInt, kGetPtr, kDrawPoint, kDrawLine, kDrawTriGouraud,
    kDrawTriTexture, kDrawVGouraud, kDrawVTexture, kDrawBitmap, kRenderStart, kRenderEnd, kRenderAbort,
    kFlush, kSync, kSubmitVerticesGouraud, kSubmitVerticesTexture, kDrawTriMeshGouraud, kDrawTriMeshTexture,
    kSetNoticeMethod, kGetNoticeMethod, kSubmitMultiTextureParams, kAccessDrawBuffer, kAccessDrawBufferEnd,
    kAccessZBuffer, kAccessZBufferEnd, kClearDrawBuffer, kClearZBuffer, kTextureNewFromDrawContext,
    kBitmapNewFromDrawContext, kGetBufferInfo, kSwapBuffers, kRaveSlots
};
const char *const kRaveSlotNames[kRaveSlots] = {
    "setFloat", "setInt", "setPtr", "getFloat", "getInt", "getPtr", "drawPoint", "drawLine", "drawTriGouraud",
    "drawTriTexture", "drawVGouraud", "drawVTexture", "drawBitmap", "renderStart", "renderEnd", "renderAbort",
    "flush", "sync", "submitVerticesGouraud", "submitVerticesTexture", "drawTriMeshGouraud", "drawTriMeshTexture",
    "setNoticeMethod", "getNoticeMethod", "submitMultiTextureParams", "accessDrawBuffer", "accessDrawBufferEnd",
    "accessZBuffer", "accessZBufferEnd", "clearDrawBuffer", "clearZBuffer", "textureNewFromDrawContext",
    "bitmapNewFromDrawContext", "getBufferInfo", "swapBuffers",
};
constexpr uint32_t kQANoErr = 0, kQANotSupported = 3, kQAVersion_1_6 = 4;
constexpr uint32_t kRaveContextSize = 8 + 4 * kRaveSlots;

struct RaveContext
{
    uint32_t id = 0;            /* the bridge's context */
    Ptr block = nullptr;        /* TQADrawContext + a TQAEngine stand-in */
};
std::map<uint32_t, RaveContext> raveByRenderer;  /* renderer handle -> its context */
std::map<uint32_t, uint32_t> raveIds;            /* TQADrawContext guest address -> bridge id */

uint32_t raveSlot(int slot, PowerCore &cpu)
{
    auto it = raveIds.find(cpu.r[3]);
    uint32_t id = it != raveIds.end() ? it->second : 0;
    switch(slot)
    {
        case kSetFloat: remoteF("qrx.RaveSetFloat", {id, cpu.r[4]}, cpu.f[1]); return cpu.lr;
        case kSetInt: remote("qrx.RaveSetInt", {id, cpu.r[4], cpu.r[5]}); return cpu.lr;
        case kGetFloat: remoteF("qrx.RaveGetFloat", {id, cpu.r[4]}, 0, &cpu.f[1]); return cpu.lr;
        case kGetInt: cpu.r[3] = remote("qrx.RaveGetInt", {id, cpu.r[4]}); return cpu.lr;
        case kSetPtr: return cpu.lr;
        case kGetPtr: cpu.r[3] = 0; return cpu.lr;
        case kRenderStart: case kRenderEnd: case kRenderAbort: case kFlush: case kSync:
        case kSetNoticeMethod: case kSwapBuffers:
            cpu.r[3] = kQANoErr;
            return cpu.lr;
        case kGetNoticeMethod:
            st(cpu.r[5], 0);
            st(cpu.r[6], 0);
            cpu.r[3] = kQANoErr;
            return cpu.lr;
        case kAccessDrawBuffer: case kAccessDrawBufferEnd: case kAccessZBuffer: case kAccessZBufferEnd:
        case kClearDrawBuffer: case kClearZBuffer: case kTextureNewFromDrawContext:
        case kBitmapNewFromDrawContext: case kGetBufferInfo: case kSubmitMultiTextureParams:
            cpu.r[3] = kQANotSupported;
            return cpu.lr;
        default:
        {
            static bool told[kRaveSlots];
            if(!told[slot] && std::getenv("EXECUTOR_QD3D_DEBUG"))
                std::fprintf(stderr, "qd3d: RAVE %s: not drawn\n", kRaveSlotNames[slot]);
            told[slot] = true;
            cpu.r[3] = kQANoErr;
            return cpu.lr;
        }
    }
}

/* one set of stubs for all contexts: each finds its context by r3 */
uint32_t raveStub(int slot)
{
    static uint32_t stubs[kRaveSlots];
    if(!stubs[slot])
        stubs[slot] = guestAddr(builtinlibs::makeStub(kRaveSlotNames[slot],
                                                      [slot](PowerCore &cpu) { return raveSlot(slot, cpu); }));
    return stubs[slot];
}

RaveContext &raveFor(uint32_t renderer)
{
    RaveContext &rc = raveByRenderer[renderer];
    if(!rc.block)
    {
        rc.id = remote("qrx.RaveNew", {renderer});
        rc.block = NewPtrClear(kRaveContextSize + 64);
        uint32_t g = guestAddr(rc.block);
        st(g + 4, kQAVersion_1_6);
        for(int i = 0; i < kRaveSlots; i++)
            st(g + 8 + 4 * i, raveStub(i));
        raveIds[g] = rc.id;
    }
    return rc;
}

std::map<uint32_t, Ptr> triMeshBlocks;           /* TQ3TriMeshData guest address -> its arrays */
std::map<uint32_t, Ptr> storageBuffers;
struct ClientBuffer { uint32_t buf, valid, size; };
std::map<uint32_t, ClientBuffer> clientBuffers;  /* storage handle -> the program's buffer it uses */          /* memory storage handle -> copy for the Mac */

void add(const char *name, std::function<uint32_t(PowerCore &)> f)
{
    builtinlibs::addPPCEntrypoint("QuickDraw\xAA 3D", name, f);
    builtinlibs::addPPCEntrypoint("QD3DLib", name, f);
}

void registerMacSide()
{
    add("Q3MacDrawContext_New", macDrawContextNew);

    add("Q3View_SetDrawContext", [](PowerCore &cpu) {
        uint32_t view = cpu.r[3], dc = cpu.r[4];
        uint32_t lr = forward("Q3View_SetDrawContext", cpu);
        viewContexts[view] = dc;
        return lr;
    });
    add("Q3View_EndRendering", [](PowerCore &cpu) {
        uint32_t view = cpu.r[3];
        uint32_t lr = forward("Q3View_EndRendering", cpu);
        if(cpu.r[3] == 0)                       /* kQ3ViewStatusDone */
            present(view);
        return lr;
    });
    add("Q3Object_Dispose", [](PowerCore &cpu) {
        uint32_t h = cpu.r[3];
        uint32_t lr = forward("Q3Object_Dispose", cpu);
        /* the bridge freed the handle when this was the last reference; a later object may reuse
           the number, so whatever the Mac side kept for it goes when the program disposes it */
        auto m = macContexts.find(h);
        if(m != macContexts.end())
        {
            if(m->second.gworld)
                DisposeGWorld(m->second.gworld);
            macContexts.erase(m);
        }
        viewContexts.erase(h);
        clientBuffers.erase(h);
        auto s = storageBuffers.find(h);
        if(s != storageBuffers.end())
        {
            DisposePtr(s->second);
            storageBuffers.erase(s);
        }
        return lr;
    });

    /* Q3FSSpecStorage_New(const FSSpec *): the file's data fork, read the Mac way, in a memory storage */
    add("Q3FSSpecStorage_New", [](PowerCore &cpu) {
        FSSpec *spec = (FSSpec *)mac(cpu.r[3]);
        cpu.r[3] = 0;
        GUEST<INTEGER> refNum;
        OSErr err = spec ? FSpOpenDF(spec, fsRdPerm, &refNum) : paramErr;
        if(std::getenv("EXECUTOR_QD3D_DEBUG") && spec)
            std::fprintf(stderr, "qd3d: Q3FSSpecStorage_New(vRef %d, dir %d, \"%.*s\") -> %d\n", (int)(INTEGER)spec->vRefNum,
                         (int)(LONGINT)spec->parID, spec->name[0], (const char *)spec->name + 1, err);
        if(err != noErr)
            return cpu.lr;
        GUEST<LONGINT> len;
        GetEOF(refNum, &len);
        Ptr buf = NewPtr(std::max<LONGINT>(len, 1));
        if(buf)
        {
            GUEST<LONGINT> count = len;
            FSRead(refNum, &count, buf);
            cpu.r[3] = remote("Q3MemoryStorage_New", {guestAddr(buf), (uint32_t)(LONGINT)count});
            DisposePtr(buf);                    /* Q3MemoryStorage_New copied it */
        }
        if(std::getenv("EXECUTOR_QD3D_DEBUG"))
            std::fprintf(stderr, "qd3d:   %d bytes, buffer %s -> storage %08x\n", (int)(LONGINT)len,
                         buf ? "ok" : "FAILED (NewPtr)", cpu.r[3]);
        FSClose(refNum);
        return cpu.lr;
    });

    /* Q3TriMesh_GetData: the arrays in one block of the Mac heap, which Q3TriMesh_EmptyData frees */
    add("Q3TriMesh_GetData", [](PowerCore &cpu) {
        uint32_t geom = cpu.r[3], out = cpu.r[4];
        cpu.r[3] = 0;                           /* kQ3Failure */
        if(!out)
            return cpu.lr;
        uint32_t need = remote("qrx.TriMeshDataSize", {geom});
        Ptr block = need ? NewPtr(need) : nullptr;
        if(need && !block)
            return cpu.lr;
        cpu.r[3] = remote("qrx.TriMeshDataInto", {geom, out, guestAddr(block), need});
        if(cpu.r[3] == 1)
            triMeshBlocks[out] = block;
        else if(block)
            DisposePtr(block);
        return cpu.lr;
    });
    add("Q3TriMesh_EmptyData", [](PowerCore &cpu) {
        uint32_t g = cpu.r[3];
        auto it = triMeshBlocks.find(g);
        if(it != triMeshBlocks.end())
        {
            if(it->second)
                DisposePtr(it->second);
            triMeshBlocks.erase(it);
        }
        if(g && ld(g))                          /* the reference qrx.TriMeshDataInto kept */
            remote("Q3Object_Dispose", {ld(g)});
        if(g)
            std::memset(mac(g), 0, 80);
        cpu.r[3] = g ? 1 : 0;
        return cpu.lr;
    });

    /* Q3MemoryStorage_GetBuffer(storage, &buffer, &validSize, &bufferSize): a copy in the Mac heap (the program
       writes into it and hands it back with SetBuffer, which copies) */
    if(std::getenv("EXECUTOR_QD3D_TMDEBUG"))
        add("Q3TriMesh_SetData", [](PowerCore &cpu) {
            static int n = 0;
            uint32_t d = cpu.r[4];
            auto f = [](uint32_t a) { uint32_t u = ld(a); float v; std::memcpy(&v, &u, 4); return v; };
            if(n++ < 6 && d)
            {
                uint32_t pts = ld(d + 40), tri = ld(d + 8);
                std::fprintf(stderr, "qd3d: SetData mesh %08x set %08x tris %u pts %u nva %u bbox (%g %g %g)-(%g %g %g)\n", cpu.r[3], ld(d),
                             ld(d + 4), ld(d + 36), ld(d + 44), f(d + 52), f(d + 56), f(d + 60), f(d + 64), f(d + 68), f(d + 72));
                for(uint32_t i = 0; i < ld(d + 36) && i < 12; i++)
                    std::fprintf(stderr, "qd3d:   p%u (%g %g %g)\n", i, f(pts + 12 * i), f(pts + 12 * i + 4), f(pts + 12 * i + 8));
                for(uint32_t i = 0; i < ld(d + 4) && i < 4; i++)
                    std::fprintf(stderr, "qd3d:   t%u %u %u %u\n", i, ld(tri + 12 * i), ld(tri + 12 * i + 4), ld(tri + 12 * i + 8));
            }
            return forward("Q3TriMesh_SetData", cpu);
        });
    if(std::getenv("EXECUTOR_QD3D_TMDEBUG"))
        add("Q3TriMesh_Submit", [](PowerCore &cpu) {
            static int n = 0;
            uint32_t d = cpu.r[3];
            if(++n % 4000 < 40 && d)
            {
                auto f = [](uint32_t a) { uint32_t u = ld(a); float v; std::memcpy(&v, &u, 4); return v; };
                uint32_t pts = ld(d + 40), va = ld(d + 48);
                std::fprintf(stderr, "qd3d: TriMesh_Submit #%d set %08x tris %u pts %u p0 (%g %g %g) nva %u", n, ld(d), ld(d + 4),
                             ld(d + 36), pts ? f(pts) : 0, pts ? f(pts + 4) : 0, pts ? f(pts + 8) : 0, ld(d + 44));
                if(va && ld(d + 44))
                    std::fprintf(stderr, " va0 type %u uv0 (%g %g) use %08x", ld(va), f(ld(va + 4)), f(ld(va + 4) + 4), ld(va + 8));
                std::fprintf(stderr, " bbox (%g %g %g)-(%g %g %g) empty %u\n", f(d + 52), f(d + 56), f(d + 60), f(d + 64), f(d + 68),
                             f(d + 72), ld(d + 76));
            }
            return forward("Q3TriMesh_Submit", cpu);
        });
    if(std::getenv("EXECUTOR_QD3D_CULLDEBUG"))
    {
        auto fl = [](uint32_t a) { uint32_t u = ld(a); float v; std::memcpy(&v, &u, 4); return v; };
        add("Q3Point3D_To4DTransformArray", [fl](PowerCore &cpu) {
            static int n = 0;
            uint32_t in = cpu.r[3], m = cpu.r[4], out = cpu.r[5], cnt = cpu.r[6], is = cpu.r[7], os = cpu.r[8];
            uint32_t r = forward("Q3Point3D_To4DTransformArray", cpu);
            if(++n > 30000 && n < 30030)
            {
                std::fprintf(stderr, "qd3d: To4D n %u strides %u %u M", cnt, is, os);
                for(int i = 0; i < 16; i++) std::fprintf(stderr, " %.4g", fl(m + 4 * i));
                std::fprintf(stderr, "\n");
                for(uint32_t i = 0; i < cnt && i < 9; i++)
                    std::fprintf(stderr, "qd3d:   (%g %g %g) -> (%g %g %g %g)\n", fl(in + i * is), fl(in + i * is + 4), fl(in + i * is + 8),
                                 fl(out + i * os), fl(out + i * os + 4), fl(out + i * os + 8), fl(out + i * os + 12));
            }
            return r;
        });
        add("Q3FogStyle_Submit", [fl](PowerCore &cpu) {
            static int n = 0;
            uint32_t p = cpu.r[3];
            if(++n % 500 == 0)
            {
                std::fprintf(stderr, "qd3d: FogStyle state %u mode %u start %g end %g density %g ARGB %g %g %g %g\n", ld(p), ld(p + 4),
                             fl(p + 8), fl(p + 12), fl(p + 16), fl(p + 20), fl(p + 24), fl(p + 28), fl(p + 32));
            }
            return forward("Q3FogStyle_Submit", cpu);
        });
        add("Q3Camera_SetPlacement", [fl](PowerCore &cpu) {
            static int n = 0;
            uint32_t p = cpu.r[4];
            if(++n % 500 == 0)
            {
                std::fprintf(stderr, "qd3d: SetPlacement");
                for(int i = 0; i < 9; i++) std::fprintf(stderr, " %.4g", fl(p + 4 * i));
                std::fprintf(stderr, "\n");
            }
            return forward("Q3Camera_SetPlacement", cpu);
        });
        static int counts[2];
        for(int k = 0; k < 2; k++)
            add(k ? "Q3Camera_GetViewToFrustum" : "Q3Camera_GetWorldToView", [fl, k](PowerCore &cpu) {
                const char *nm = k ? "Q3Camera_GetViewToFrustum" : "Q3Camera_GetWorldToView";
                uint32_t m = cpu.r[4];
                uint32_t r = forward(nm, cpu);
                if(++counts[k] % 500 == 0)
                {
                    std::fprintf(stderr, "qd3d: %s", nm);
                    for(int i = 0; i < 16; i++) std::fprintf(stderr, " %.4g", fl(m + 4 * i));
                    std::fprintf(stderr, "\n");
                }
                return r;
            });
    }
    /* Q3MemoryStorage_NewBuffer/SetBuffer: a storage on the program's own buffer stays on it (the bridge
       copies into the others), and GetBuffer gives that buffer back */
    add("Q3MemoryStorage_NewBuffer", [](PowerCore &cpu) {
        uint32_t buf = cpu.r[3], valid = cpu.r[4], size = cpu.r[5];
        uint32_t r = forward("Q3MemoryStorage_NewBuffer", cpu);
        if(cpu.r[3] && buf)
            clientBuffers[cpu.r[3]] = {buf, valid, size};
        return r;
    });
    add("Q3MemoryStorage_SetBuffer", [](PowerCore &cpu) {
        uint32_t s = cpu.r[3], buf = cpu.r[4], valid = cpu.r[5], size = cpu.r[6];
        uint32_t r = forward("Q3MemoryStorage_SetBuffer", cpu);
        auto it = clientBuffers.find(s);
        if(it != clientBuffers.end() && cpu.r[3] == 1 && buf)
            it->second = {buf, valid, size};
        return r;
    });
    add("Q3MemoryStorage_GetBuffer", [](PowerCore &cpu) {
        uint32_t s = cpu.r[3], pbuf = cpu.r[4], pvalid = cpu.r[5], psize = cpu.r[6];
        auto cb = clientBuffers.find(s);
        if(cb != clientBuffers.end())
        {
            st(pbuf, cb->second.buf);
            st(pvalid, cb->second.valid);
            st(psize, cb->second.size);
            cpu.r[3] = 1;
            return cpu.lr;
        }
        uint32_t n = remote("qrx.MemoryStorageSize", {s});
        Ptr p = NewPtr(std::max<uint32_t>(n, 1));
        uint32_t ok = p ? remote("qrx.MemoryStorageInto", {s, guestAddr(p), n}) : 0;
        if(ok == 1)
        {
            auto old = storageBuffers.find(s);
            if(old != storageBuffers.end())
                DisposePtr(old->second);
            storageBuffers[s] = p;
        }
        else if(p)
            DisposePtr(p);
        st(pbuf, ok == 1 ? guestAddr(p) : 0);
        st(pvalid, ok == 1 ? n : 0);
        st(psize, ok == 1 ? n : 0);
        cpu.r[3] = ok;
        return cpu.lr;
    });

    /* Q3InteractiveRenderer_GetRAVEDrawContexts(renderer, TQADrawContext **list, TQAEngine **engines,
       TQ3Uns32 *count, destroyCallback): the renderer's one RAVE context */
    add("Q3InteractiveRenderer_GetRAVEDrawContexts", [](PowerCore &cpu) {
        RaveContext &rc = raveFor(cpu.r[3]);
        uint32_t g = guestAddr(rc.block);
        if(std::getenv("EXECUTOR_QD3D_TRACE"))
            std::fprintf(stderr, "qd3d: Q3InteractiveRenderer_GetRAVEDrawContexts(%08x, %08x, %08x, %08x) -> context %08x\n",
                         cpu.r[3], cpu.r[4], cpu.r[5], cpu.r[6], g);
        st(cpu.r[4], g);
        st(cpu.r[5], g + kRaveContextSize);     /* the engine: an opaque, non-null reference */
        st(cpu.r[6], 1);
        cpu.r[3] = 1;                           /* kQ3Success */
        return cpu.lr;
    });

    /* RAVE engines: none to choose from (the renderer's context above is the one there is) */
    for(const char *n : {"QADeviceGetFirstEngine", "QADeviceGetNextEngine"})
        builtinlibs::addPPCEntrypoint("QuickDraw\xAA 3D Accelerator", n, [](PowerCore &cpu) {
            cpu.r[3] = 0;
            return cpu.lr;
        });
    /* QAEngineGestalt(engine, selector, void *response): no optional or fast features, version 1.6 */
    builtinlibs::addPPCEntrypoint("QuickDraw\xAA 3D Accelerator", "QAEngineGestalt", [](PowerCore &cpu) {
        uint32_t v = 0;
        switch(cpu.r[4])
        {
            case 6: v = kQAVersion_1_6; break;  /* kQAGestalt_Revision */
            default: break;
        }
        st(cpu.r[5], v);
        cpu.r[3] = kQANoErr;
        return cpu.lr;
    });
}
}

namespace Executor
{
void qrx_gestalt_set(OSType selector, intptr_t value);

/* from traps::init() after the other PowerPC libraries; without Quesa (in process or on the host)
   the libraries are not there and programs see that QuickDraw 3D is not installed */
void qrx_register_qd3d()
{
    static bool once = false;
    if(once)
        return;
    once = true;
    bool on = available();
    if(std::getenv("EXECUTOR_QD3D_DEBUG"))
        std::fprintf(stderr, "qd3d: QuickDraw 3D %s\n", on ? "on Quesa" : "not available");
    if(!on)
        return;
    for(const char *n : kNames)
    {
        std::string name = n;
        if(name.rfind("qrx.", 0) == 0)
            continue;
        add(n, [name](PowerCore &cpu) { return forward(name.c_str(), cpu); });
    }
    registerMacSide();
    qrx_gestalt_set(0x71643364u, 1);             /* gestaltQD3DPresent */
    qrx_gestalt_set(0x71337620u, 0x01608000);    /* gestaltQD3DVersion: 1.6 */
}
}
