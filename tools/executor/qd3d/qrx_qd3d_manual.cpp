/* QuickDraw 3D bridge for Executor 2000: object handles, the library names, and the functions the
 * generator does not write (qrx_qd3d_rt.h explains the conventions).
 *
 * Mac draw contexts: QuickDraw 3D draws into a Mac window (Q3MacDrawContext_New, TQ3MacDrawContextData
 * with a CWindowPtr).  Here the window gets a 32-bit GWorld of its pane's size and Quesa a pixmap draw
 * context that renders straight into the GWorld's pixels (big-endian ARGB, the Mac's own 32-bit
 * format); Q3View_EndRendering then copies the GWorld into the window with CopyBits, so the picture
 * goes through Executor's QuickDraw like any other drawing and appears in the Executor window on the
 * host desktop (QRXDesktop on QRX OS One 64). */
#include "qrx_qd3d_rt.h"

#include <QuickDraw.h>
#include <CQuickDraw.h>
#include <MemoryMgr.h>
#include <FileMgr.h>
#include <quickdraw/cquick.h>

#include <map>
#include <mutex>

using namespace Executor;

namespace qrx_qd3d
{
namespace rt
{
namespace
{
std::vector<void *> objects{nullptr};               /* handle i <-> objects[i] */
std::unordered_map<void *, uint32_t> handles;
}

uint32_t handle(void *o)
{
    if(!o)
        return 0;
    auto it = handles.find(o);
    if(it != handles.end())
        return it->second;
    uint32_t h = (uint32_t)objects.size();
    objects.push_back(o);
    handles[o] = h;
    return h;
}

void *object(uint32_t h)
{
    return h < objects.size() ? objects[h] : nullptr;
}

void forget(uint32_t h)
{
    if(h && h < objects.size() && objects[h])
    {
        handles.erase(objects[h]);
        objects[h] = nullptr;
    }
}

void entry(const char *name, std::function<uint32_t(PowerCore &)> f)
{
    /* "QuickDraw(tm) 3D" with the MacRoman trademark sign, as the fragments name it, and the
       name of QuickDraw 3D 1.0's library */
    builtinlibs::addPPCEntrypoint("QuickDraw\xAA 3D", name, f);
    builtinlibs::addPPCEntrypoint("QD3DLib", name, f);
}
}

namespace
{
using namespace rt;

struct MacContext
{
    uint32_t window;            /* guest CWindowPtr */
    GWorldPtr gworld = nullptr;
    int width = 0, height = 0;
    int left = 0, top = 0;      /* pane origin in the window */
};
std::map<void *, MacContext> macContexts;       /* Quesa draw context -> window */

/* TQ3MacDrawContextData on the guest: TQ3DrawContextData (68 bytes), window, library, viewPort,
   grafPort */
uint32_t macDrawContextNew(PowerCore &cpu)
{
    uint32_t g = arg(cpu, 3);
    if(!g)
        return ret(cpu, 0);
    TQ3PixmapDrawContextData pd{};
    drawContextData(g, pd.drawContextData);
    MacContext mc;
    mc.window = field(g, 68);
    GrafPtr port = (GrafPtr)host(mc.window);
    Rect r = port ? (Rect)port->portRect : Rect{0, 0, 480, 640};
    int w = r.right - r.left, h = r.bottom - r.top;
    if(pd.drawContextData.paneState)
    {
        mc.left = (int)pd.drawContextData.pane.min.x;
        mc.top = (int)pd.drawContextData.pane.min.y;
        w = (int)(pd.drawContextData.pane.max.x - pd.drawContextData.pane.min.x);
        h = (int)(pd.drawContextData.pane.max.y - pd.drawContextData.pane.min.y);
        pd.drawContextData.paneState = kQ3False;    /* the pixmap is the pane */
    }
    if(w <= 0 || h <= 0)
        return ret(cpu, 0);
    mc.width = w;
    mc.height = h;
    Rect bounds{0, 0, (int16_t)h, (int16_t)w};
    GUEST<GWorldPtr> gw;
    if(NewGWorld(&gw, 32, &bounds, nullptr, nullptr, 0) != noErr)
        return ret(cpu, 0);
    mc.gworld = gw;
    PixMapHandle pm = GetGWorldPixMap(mc.gworld);
    LockPixels(pm);
    pd.pixmap.image = (void *)GetPixBaseAddr(pm);
    pd.pixmap.width = w;
    pd.pixmap.height = h;
    pd.pixmap.rowBytes = (*pm)->rowBytes & 0x3FFF;
    pd.pixmap.pixelSize = 32;
    pd.pixmap.pixelType = kQ3PixelTypeARGB32;
    pd.pixmap.bitOrder = kQ3EndianBig;
    pd.pixmap.byteOrder = kQ3EndianBig;
    TQ3DrawContextObject dc = Q3PixmapDrawContext_New(&pd);
    if(dc)
        macContexts[dc] = mc;
    return ret(cpu, handle(dc));
}

void present(TQ3ViewObject view)
{
    TQ3DrawContextObject dc = nullptr;
    if(Q3View_GetDrawContext(view, &dc) != kQ3Success || !dc)
        return;
    auto it = macContexts.find(dc);
    Q3Object_Dispose(dc);                       /* GetDrawContext added a reference */
    if(it == macContexts.end())
        return;
    MacContext &mc = it->second;
    GrafPtr port = (GrafPtr)host(mc.window);
    if(!port || !mc.gworld)
        return;
    GUEST<GrafPtr> save;
    GetPort(&save);
    SetPort(port);
    Rect src{0, 0, (int16_t)mc.height, (int16_t)mc.width};
    Rect dst{(int16_t)mc.top, (int16_t)mc.left, (int16_t)(mc.top + mc.height),
             (int16_t)(mc.left + mc.width)};
    PixMapHandle pm = GetGWorldPixMap(mc.gworld);
    CopyBits((BitMap *)*pm, PORT_BITS_FOR_COPY(port), &src, &dst, srcCopy, nullptr);
    SetPort(save);
}
}

void registerManual()
{
    entry("Q3MacDrawContext_New", macDrawContextNew);

    /* the generated Q3View_EndRendering, plus the copy into the Mac window */
    entry("Q3View_EndRendering", [](PowerCore &cpu) {
        TQ3ViewObject view = obj<TQ3ViewObject>(arg(cpu, 3));
        TQ3ViewStatus st = Q3View_EndRendering(view);
        if(st == kQ3ViewStatusDone)
            present(view);
        return ret(cpu, (uint32_t)st);
    });

    /* disposing an object whose last reference goes away frees its handle */
    entry("Q3Object_Dispose", [](PowerCore &cpu) {
        uint32_t h = arg(cpu, 3);
        TQ3Object o = obj<TQ3Object>(h);
        bool last = o && (!Q3Object_IsType(o, kQ3ObjectTypeShared) || Q3Shared_GetReferenceCount(o) <= 1);
        if(last)
            macContexts.erase(o);
        TQ3Status st = Q3Object_Dispose(o);
        if(last)
            forget(h);
        return ret(cpu, (uint32_t)st);
    });

    /* Q3FSSpecStorage_New(const FSSpec *): a path storage on the host file the FSSpec names */
    entry("Q3FSSpecStorage_New", [](PowerCore &cpu) {
        uint32_t g = arg(cpu, 3);
        if(!g)
            return ret(cpu, 0);
        /* FSSpec: vRefNum (2), parID (4), name (Str63) -> open it the Mac way and read it in */
        FSSpec *spec = (FSSpec *)host(g);
        GUEST<INTEGER> refNum;
        if(FSpOpenDF(spec, fsRdPerm, &refNum) != noErr)
            return ret(cpu, 0);
        GUEST<LONGINT> len;
        GetEOF(refNum, &len);
        std::vector<unsigned char> buf((size_t)(LONGINT)len);
        GUEST<LONGINT> count = (LONGINT)len;
        FSRead(refNum, &count, (Ptr)buf.data());
        FSClose(refNum);
        TQ3StorageObject s = Q3MemoryStorage_New(buf.data(), (TQ3Uns32)buf.size());
        return ret(cpu, handle(s));
    });

    /* Q3TriMesh_GetData: Quesa's arrays are host memory; the guest gets copies in its heap, which
       Q3TriMesh_EmptyData gives back */
    entry("Q3TriMesh_GetData", [](PowerCore &cpu) {
        TQ3GeometryObject geom = obj<TQ3GeometryObject>(arg(cpu, 3));
        uint32_t g = arg(cpu, 4);
        TQ3TriMeshData d{};
        TQ3Status st = Q3TriMesh_GetData(geom, &d);
        if(st != kQ3Success || !g)
            return ret(cpu, (uint32_t)st);
        auto copyWords = [](const void *src, size_t words) -> uint32_t {
            if(!src || !words)
                return 0;
            Ptr p = NewPtr((Size)(4 * words));
            if(!p)
                return 0;
            const uint32_t *s = (const uint32_t *)src;
            for(size_t i = 0; i < words; i++)
                store32((uint8_t *)p + 4 * i, s[i]);
            return guest(p);
        };
        auto copyAttrs = [&](const TQ3TriMeshAttributeData *a, uint32_t n, uint32_t count) -> uint32_t {
            if(!a || !n)
                return 0;
            Ptr p = NewPtr((Size)(12 * n));
            for(uint32_t i = 0; i < n; i++)
            {
                uint8_t *e = (uint8_t *)p + 12 * i;
                store32(e, a[i].attributeType);
                store32(e + 4, copyWords(a[i].data, attributeWords(a[i].attributeType) * count));
                uint32_t use = 0;
                if(a[i].attributeUseArray)
                {
                    Ptr u = NewPtr((Size)count);
                    std::memcpy(u, a[i].attributeUseArray, count);
                    use = guest(u);
                }
                store32(e + 8, use);
            }
            return guest(p);
        };
        uint8_t *o = host(g);
        store32(o + 0, handle(d.triMeshAttributeSet));
        store32(o + 4, d.numTriangles);
        store32(o + 8, copyWords(d.triangles, 3 * (size_t)d.numTriangles));
        store32(o + 12, d.numTriangleAttributeTypes);
        store32(o + 16, copyAttrs(d.triangleAttributeTypes, d.numTriangleAttributeTypes, d.numTriangles));
        store32(o + 20, d.numEdges);
        store32(o + 24, copyWords(d.edges, 4 * (size_t)d.numEdges));
        store32(o + 28, d.numEdgeAttributeTypes);
        store32(o + 32, copyAttrs(d.edgeAttributeTypes, d.numEdgeAttributeTypes, d.numEdges));
        store32(o + 36, d.numPoints);
        store32(o + 40, copyWords(d.points, 3 * (size_t)d.numPoints));
        store32(o + 44, d.numVertexAttributeTypes);
        store32(o + 48, copyAttrs(d.vertexAttributeTypes, d.numVertexAttributeTypes, d.numPoints));
        const uint32_t *bb = (const uint32_t *)&d.bBox;
        for(int i = 0; i < 7; i++)
            store32(o + 52 + 4 * i, bb[i]);
        Q3TriMesh_EmptyData(&d);
        return ret(cpu, (uint32_t)kQ3Success);
    });
    entry("Q3TriMesh_EmptyData", [](PowerCore &cpu) {
        uint32_t g = arg(cpu, 3);
        if(!g)
            return ret(cpu, (uint32_t)kQ3Failure);
        auto dispose = [](uint32_t p) { if(p) DisposePtr((Ptr)host(p)); };
        auto disposeAttrs = [&](uint32_t a, uint32_t n) {
            for(uint32_t i = 0; a && i < n; i++)
            {
                dispose(field(a + 12 * i, 4));
                dispose(field(a + 12 * i, 8));
            }
            dispose(a);
        };
        dispose(field(g, 8));
        disposeAttrs(field(g, 16), field(g, 12));
        dispose(field(g, 24));
        disposeAttrs(field(g, 32), field(g, 28));
        dispose(field(g, 40));
        disposeAttrs(field(g, 48), field(g, 44));
        std::memset(host(g), 0, 80);
        return ret(cpu, (uint32_t)kQ3Success);
    });

    /* Q3MemoryStorage_GetBuffer: the guest wants a pointer into the storage's memory */
    entry("Q3MemoryStorage_GetBuffer", [](PowerCore &cpu) {
        TQ3StorageObject s = obj<TQ3StorageObject>(arg(cpu, 3));
        TQ3Uns8 *buf = nullptr;
        TQ3Uns32 valid = 0, size = 0;
        TQ3Status st = Q3MemoryStorage_GetBuffer(s, &buf, &valid, &size);
        /* host memory outside the guest heap is not reachable from the guest: copy it there */
        uint32_t gbuf = 0;
        if(st == kQ3Success && buf && size)
        {
            Ptr p = NewPtr((Size)size);
            if(p)
            {
                std::memcpy(p, buf, size);
                gbuf = guest(p);
            }
        }
        if(uint8_t *p = host(arg(cpu, 4))) store32(p, gbuf);
        if(uint8_t *p = host(arg(cpu, 5))) store32(p, valid);
        if(uint8_t *p = host(arg(cpu, 6))) store32(p, size);
        return ret(cpu, (uint32_t)st);
    });

    /* RAVE: QuickDraw 3D's accelerator layer is not there; programs fall back to QD3D itself */
    entry("Q3InteractiveRenderer_GetRAVEDrawContexts", [](PowerCore &cpu) {
        if(uint8_t *p = host(arg(cpu, 6))) store32(p, 0);
        return ret(cpu, (uint32_t)kQ3Failure);
    });
    for(const char *n : {"QADeviceGetFirstEngine", "QADeviceGetNextEngine", "QAEngineGestalt"})
        builtinlibs::addPPCEntrypoint("QuickDraw\xAA 3D Accelerator", n, [](PowerCore &cpu) {
            cpu.r[3] = 0;
            return cpu.lr;
        });
}
}

namespace Executor
{
void qrx_register_qd3d()
{
    static bool once = false;
    if(once)
        return;
    once = true;
    qrx_qd3d::registerGenerated();
    qrx_qd3d::registerManual();
}
}
