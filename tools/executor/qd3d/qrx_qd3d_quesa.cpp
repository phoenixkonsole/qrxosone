/* QuickDraw 3D bridge, Quesa side: the handle table, the function registry and the functions the
 * generator does not write.  Runs wherever Quesa runs (inside Executor on Linux, on the host behind
 * board service 20 on QRX OS One 64), so it never calls Executor: what needs the Mac side (memory the
 * guest allocates, the window) is split into steps the Mac side drives (qrx_qd3d_executor.cpp).
 *
 * Bridge-only functions (names start with "qrx."), used by the Mac side:
 *   qrx.TriMeshDataSize(geometry)           -> r3 bytes a guest block needs for the mesh's data
 *   qrx.TriMeshDataInto(geometry, out, block, blockSize)
 *                                           -> the TQ3TriMeshData at `out` with its arrays laid out
 *                                              in the guest block (one block: DisposePtr frees all)
 *   qrx.MemoryStorageSize(storage)          -> r3 the valid size of a memory storage
 *   qrx.MemoryStorageInto(storage, buffer, size) -> copies its bytes to the guest buffer */
#include "qrx_qd3d_rt.h"

#include <mutex>

namespace qrx_qd3d
{
namespace rt
{
Memory mem;

namespace
{
std::vector<void *> objects{nullptr};               /* handle i <-> objects[i] */
std::unordered_map<void *, uint32_t> handles;
std::unordered_map<std::string, Fn> &registry()
{
    static std::unordered_map<std::string, Fn> r;
    return r;
}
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

void entry(const char *name, Fn f)
{
    registry()[name] = std::move(f);
}

const std::unordered_map<std::string, Fn> &functions()
{
    return registry();
}

bool call(const std::string &name, Call &c)
{
    auto it = registry().find(name);
    if(it == registry().end())
        return false;
    it->second(c);
    return true;
}
}

namespace
{
using namespace rt;
constexpr TQ3ObjectType kClientBufferProperty = 0x71627566;   /* 'qbuf': storage uses the program's buffer */

/* the words of one TriMesh array in the guest block, at `at`, advancing it */
uint32_t putWords(uint8_t *block, uint32_t blockGuest, uint32_t &at, const void *src, size_t words)
{
    if(!src || !words)
        return 0;
    const uint32_t *s = (const uint32_t *)src;
    for(size_t i = 0; i < words; i++)
        store32(block + at + 4 * i, s[i]);
    uint32_t g = blockGuest + at;
    at += (uint32_t)(4 * words);
    return g;
}

size_t attrBytes(const TQ3TriMeshAttributeData *a, uint32_t n, uint32_t count)
{
    size_t b = 12 * (size_t)n;
    for(uint32_t i = 0; a && i < n; i++)
        b += 4 * attributeWords(a[i].attributeType) * count + (a[i].attributeUseArray ? (count + 3) & ~3u : 0);
    return b;
}

uint32_t putAttrs(uint8_t *block, uint32_t blockGuest, uint32_t &at, const TQ3TriMeshAttributeData *a,
                  uint32_t n, uint32_t count)
{
    if(!a || !n)
        return 0;
    uint32_t table = at;
    at += 12 * n;
    for(uint32_t i = 0; i < n; i++)
    {
        uint8_t *e = block + table + 12 * i;
        store32(e, a[i].attributeType);
        store32(e + 4, putWords(block, blockGuest, at, a[i].data, attributeWords(a[i].attributeType) * count));
        uint32_t use = 0;
        if(a[i].attributeUseArray)
        {
            std::memcpy(block + at, a[i].attributeUseArray, count);
            use = blockGuest + at;
            at += (count + 3) & ~3u;
        }
        store32(e + 8, use);
    }
    return blockGuest + table;
}

/* one attribute value in guest memory: the built-in types are 32-bit words (floats, a state) or a
   surface shader (an object: a handle on the guest); custom types are passed as they are */
struct AttrValue
{
    TQ3AttributeType type;
    uint32_t g;
    uint32_t words[8] = {0};
    TQ3Object object = nullptr;
    AttrValue(TQ3AttributeType t, uint32_t guestAddr, bool in) : type(t), g(guestAddr)
    {
        if(!g || !in)
            return;
        if(type == kQ3AttributeTypeSurfaceShader)
            object = obj<TQ3Object>(load32(host(g)));
        else if(builtin())
            for(size_t i = 0; i < attributeWords(type); i++)
                words[i] = load32(host(g + 4 * i));
    }
    bool builtin() const { return type >= kQ3AttributeTypeSurfaceUV && type <= kQ3AttributeTypeHighlightState; }
    void *ptr()
    {
        if(!g)
            return nullptr;
        if(type == kQ3AttributeTypeSurfaceShader)
            return &object;
        return builtin() ? (void *)words : (void *)host(g);
    }
    void writeBack()
    {
        if(!g)
            return;
        if(type == kQ3AttributeTypeSurfaceShader)
            store32(host(g), handle(object));
        else if(builtin())
            for(size_t i = 0; i < attributeWords(type); i++)
                store32(host(g + 4 * i), words[i]);
    }
};

/* RAVE contexts (registerQuesa) */
constexpr uint32_t kRaveTagTextureFilter = 11;     /* kQATag_TextureFilter */
struct Rave
{
    TQ3RendererObject renderer = nullptr;
    std::unordered_map<uint32_t, uint32_t> ints;
    std::unordered_map<uint32_t, float> floats;
};
std::unordered_map<uint32_t, Rave> &raves()
{
    static std::unordered_map<uint32_t, Rave> r;
    return r;
}

size_t triMeshBytes(const TQ3TriMeshData &d)
{
    return 4 * (3 * (size_t)d.numTriangles + 4 * (size_t)d.numEdges + 3 * (size_t)d.numPoints)
        + attrBytes(d.triangleAttributeTypes, d.numTriangleAttributeTypes, d.numTriangles)
        + attrBytes(d.edgeAttributeTypes, d.numEdgeAttributeTypes, d.numEdges)
        + attrBytes(d.vertexAttributeTypes, d.numVertexAttributeTypes, d.numPoints);
}
}

void registerQuesa()
{
    /* disposing an object whose last reference goes away frees its handle */
    entry("Q3Object_Dispose", [](Call &c) {
        uint32_t h = arg(c, 3);
        TQ3Object o = obj<TQ3Object>(h);
        bool last = o && (!Q3Object_IsType(o, kQ3ObjectTypeShared) || Q3Shared_GetReferenceCount(o) <= 1);
        c.r3 = (uint32_t)Q3Object_Dispose(o);
        if(last)
            forget(h);
    });

    /* attribute values (AttrValue) */
    entry("Q3AttributeSet_Add", [](Call &c) {
        AttrValue v((TQ3AttributeType)arg(c, 4), arg(c, 5), true);
        c.r3 = (uint32_t)Q3AttributeSet_Add(obj<TQ3AttributeSet>(arg(c, 3)), v.type, v.ptr());
    });
    entry("Q3AttributeSet_Get", [](Call &c) {
        AttrValue v((TQ3AttributeType)arg(c, 4), arg(c, 5), false);
        c.r3 = (uint32_t)Q3AttributeSet_Get(obj<TQ3AttributeSet>(arg(c, 3)), v.type, v.ptr());
        if(c.r3 == (uint32_t)kQ3Success)
            v.writeBack();
    });
    entry("Q3Attribute_Submit", [](Call &c) {
        AttrValue v((TQ3AttributeType)arg(c, 3), arg(c, 4), true);
        c.r3 = (uint32_t)Q3Attribute_Submit(v.type, v.ptr(), obj<TQ3ViewObject>(arg(c, 5)));
    });

    /* point arrays with strides (the generator copies one struct only) */
    auto transformArray = [](Call &c, bool rational) {
        uint32_t in = arg(c, 3), out = arg(c, 5), n = arg(c, 6), inSize = arg(c, 7), outSize = arg(c, 8);
        uint8_t *mp = host(arg(c, 4));
        if(!in || !out || !mp)
        {
            c.r3 = (uint32_t)kQ3Failure;
            return;
        }
        auto f = [](const uint8_t *p) { uint32_t u = load32(p); float v; std::memcpy(&v, &u, 4); return v; };
        auto put = [](uint8_t *p, float v) { uint32_t u; std::memcpy(&u, &v, 4); store32(p, u); };
        float m[4][4];
        for(int r = 0; r < 4; r++)
            for(int k = 0; k < 4; k++)
                m[r][k] = f(mp + 16 * r + 4 * k);
        for(uint32_t i = 0; i < n; i++)
        {
            const uint8_t *p = host(in + i * inSize);
            float x = f(p), y = f(p + 4), z = f(p + 8);
            float o[4];
            for(int k = 0; k < 4; k++)
                o[k] = x * m[0][k] + y * m[1][k] + z * m[2][k] + m[3][k];
            uint8_t *q = host(out + i * outSize);
            if(rational)
                for(int k = 0; k < 4; k++)
                    put(q + 4 * k, o[k]);
            else
            {
                float w = o[3] != 0 ? 1.0f / o[3] : 1.0f;
                for(int k = 0; k < 3; k++)
                    put(q + 4 * k, o[k] * w);
            }
        }
        c.r3 = (uint32_t)kQ3Success;
    };
    entry("Q3Point3D_To3DTransformArray", [transformArray](Call &c) { transformArray(c, false); });
    entry("Q3Point3D_To4DTransformArray", [transformArray](Call &c) { transformArray(c, true); });

    /* the API is QuickDraw 3D 1.6's, not Quesa's version (2.x): programs test "minor >= 5" alone */
    entry("Q3GetVersion", [](Call &c) {
        if(uint8_t *p = host(arg(c, 3))) store32(p, 1);
        if(uint8_t *p = host(arg(c, 4))) store32(p, 6);
        c.r3 = (uint32_t)kQ3Success;
    });

    entry("qrx.TriMeshDataSize", [](Call &c) {
        TQ3TriMeshData d{};
        c.r3 = 0;
        if(Q3TriMesh_GetData(obj<TQ3GeometryObject>(arg(c, 3)), &d) == kQ3Success)
        {
            c.r3 = (uint32_t)triMeshBytes(d);
            Q3TriMesh_EmptyData(&d);
        }
    });
    entry("qrx.TriMeshDataInto", [](Call &c) {
        TQ3TriMeshData d{};
        uint32_t out = arg(c, 4), blockGuest = arg(c, 5), size = arg(c, 6);
        c.r3 = (uint32_t)kQ3Failure;
        if(!out || Q3TriMesh_GetData(obj<TQ3GeometryObject>(arg(c, 3)), &d) != kQ3Success)
            return;
        if(triMeshBytes(d) > size || (triMeshBytes(d) && !blockGuest))
        {
            Q3TriMesh_EmptyData(&d);
            return;
        }
        uint8_t *block = host(blockGuest), *o = host(out);
        uint32_t at = 0;
        store32(o + 0, handle(d.triMeshAttributeSet));
        store32(o + 4, d.numTriangles);
        store32(o + 8, putWords(block, blockGuest, at, d.triangles, 3 * (size_t)d.numTriangles));
        store32(o + 12, d.numTriangleAttributeTypes);
        store32(o + 16, putAttrs(block, blockGuest, at, d.triangleAttributeTypes, d.numTriangleAttributeTypes, d.numTriangles));
        store32(o + 20, d.numEdges);
        store32(o + 24, putWords(block, blockGuest, at, d.edges, 4 * (size_t)d.numEdges));
        store32(o + 28, d.numEdgeAttributeTypes);
        store32(o + 32, putAttrs(block, blockGuest, at, d.edgeAttributeTypes, d.numEdgeAttributeTypes, d.numEdges));
        store32(o + 36, d.numPoints);
        store32(o + 40, putWords(block, blockGuest, at, d.points, 3 * (size_t)d.numPoints));
        store32(o + 44, d.numVertexAttributeTypes);
        store32(o + 48, putAttrs(block, blockGuest, at, d.vertexAttributeTypes, d.numVertexAttributeTypes, d.numPoints));
        const uint32_t *bb = (const uint32_t *)&d.bBox;
        for(int i = 0; i < 7; i++)
            store32(o + 52 + 4 * i, bb[i]);
        /* the guest keeps the reference GetData took on the attribute set (its texture shader): the
           game may dispose the mesh and go on submitting the data; Q3TriMesh_EmptyData drops it */
        d.triMeshAttributeSet = nullptr;
        Q3TriMesh_EmptyData(&d);
        c.r3 = (uint32_t)kQ3Success;
    });

    /* Memory storages as QuickDraw 3D had them: one made with Q3MemoryStorage_NewBuffer uses the
       program's buffer, and SetBuffer gives it another; one made with Q3MemoryStorage_New owns its buffer,
       and SetBuffer copies the data in.  (Quesa's SetBuffer always switches to the program's buffer:
       Nanosaur builds every terrain texture in one scratch buffer and SetBuffers it into each texture's
       storage, so with Quesa's rule all of them would show the scratch buffer.)  A property marks the
       storages that use a program's buffer. */
    entry("Q3MemoryStorage_NewBuffer", [](Call &c) {
        TQ3StorageObject s = ::Q3MemoryStorage_NewBuffer((unsigned char *)host(arg(c, 3)), arg(c, 4), arg(c, 5));
        if(s)
        {
            TQ3Uns32 one = 1;
            Q3Object_SetProperty(s, kClientBufferProperty, sizeof one, &one);
        }
        c.r3 = handle(s);
    });
    entry("Q3MemoryStorage_SetBuffer", [](Call &c) {
        TQ3StorageObject s = obj<TQ3StorageObject>(arg(c, 3));
        unsigned char *buf = (unsigned char *)host(arg(c, 4));
        TQ3Uns32 valid = arg(c, 5), size = arg(c, 6);
        TQ3Uns32 one = 0, got = 0;
        bool client = Q3Object_GetProperty(s, kClientBufferProperty, sizeof one, &got, &one) == kQ3Success && one;
        c.r3 = (uint32_t)(buf == nullptr || client ? ::Q3MemoryStorage_SetBuffer(s, buf, valid, size)
                                                     : ::Q3MemoryStorage_Set(s, buf, valid));
    });
    entry("qrx.MemoryStorageSize", [](Call &c) {
        TQ3Uns8 *buf = nullptr;
        TQ3Uns32 valid = 0, size = 0;
        c.r3 = Q3MemoryStorage_GetBuffer(obj<TQ3StorageObject>(arg(c, 3)), &buf, &valid, &size) == kQ3Success
            ? valid : 0;
    });
    entry("qrx.MemoryStorageInto", [](Call &c) {
        TQ3Uns8 *buf = nullptr;
        TQ3Uns32 valid = 0, size = 0;
        uint32_t dst = arg(c, 4), n = arg(c, 5);
        c.r3 = (uint32_t)kQ3Failure;
        if(Q3MemoryStorage_GetBuffer(obj<TQ3StorageObject>(arg(c, 3)), &buf, &valid, &size) == kQ3Success
           && dst && buf)
        {
            std::memcpy(host(dst), buf, std::min(n, valid));
            c.r3 = (uint32_t)kQ3Success;
        }
    });

    /* RAVE (QuickDraw 3D's accelerator layer): the Mac side gives the program a TQADrawContext whose
       functions come here.  A context keeps the state tags the program sets; those Quesa's renderer
       understands are passed on (texture filter).  Quesa draws with OpenGL, not through RAVE, so the
       context's own drawing functions only count what programs would draw through it.
         qrx.RaveNew(renderer)                 -> r3 context id
         qrx.RaveSetInt(id, tag, value)        qrx.RaveGetInt(id, tag) -> r3
         qrx.RaveSetFloat(id, tag; f1)         qrx.RaveGetFloat(id, tag) -> f1
         qrx.RaveDispose(id) */
    entry("qrx.RaveNew", [](Call &c) {
        static uint32_t next = 1;
        uint32_t id = next++;
        raves()[id].renderer = obj<TQ3RendererObject>(arg(c, 3));
        c.r3 = id;
    });
    entry("qrx.RaveDispose", [](Call &c) { raves().erase(arg(c, 3)); });
    entry("qrx.RaveSetInt", [](Call &c) {
        auto it = raves().find(arg(c, 3));
        if(it == raves().end())
            return;
        uint32_t tag = arg(c, 4), v = arg(c, 5);
        it->second.ints[tag] = v;
        if(tag == kRaveTagTextureFilter && it->second.renderer)
            Q3InteractiveRenderer_SetRAVETextureFilter(it->second.renderer, (TQ3TextureFilter)v);
    });
    entry("qrx.RaveGetInt", [](Call &c) {
        auto it = raves().find(arg(c, 3));
        c.r3 = 0;
        if(it != raves().end())
        {
            auto v = it->second.ints.find(arg(c, 4));
            if(v != it->second.ints.end())
                c.r3 = v->second;
        }
    });
    entry("qrx.RaveSetFloat", [](Call &c) {
        auto it = raves().find(arg(c, 3));
        if(it != raves().end())
            it->second.floats[arg(c, 4)] = (float)c.f[1];
    });
    entry("qrx.RaveGetFloat", [](Call &c) {
        auto it = raves().find(arg(c, 3));
        c.f1 = 0;
        if(it != raves().end())
        {
            auto v = it->second.floats.find(arg(c, 4));
            if(v != it->second.floats.end())
                c.f1 = v->second;
        }
    });
}

void init()
{
    static std::once_flag once;
    std::call_once(once, [] {
        registerGenerated();
        registerQuesa();
    });
}
}
