/* QuickDraw 3D bridge: structs with pointers or objects, guest (32-bit pointers, big-endian) -> host.
 * Included by qrx_qd3d_rt.h.  Arrays of 32-bit words (points, indices, normals, UVs, colours) are
 * used in place on a big-endian host and copied with a byte swap on a little-endian one; the
 * attributeUseArray bytes are used in place everywhere.  Out-parameters of these types
 * (Q3TriMesh_GetData, Q3MipmapTexture_GetMipmap) are served by hand in qrx_qd3d_manual.cpp. */
#pragma once

namespace qrx_qd3d
{
namespace rt
{
/* words of an array in guest memory, as the host reads them */
struct WordArray
{
    std::vector<uint32_t> copy;
    void *p = nullptr;
    WordArray() = default;
    WordArray(uint32_t g, size_t words)
    {
        if(!g || !words)
            return;
        if(hostIsBig())
            p = host(g);
        else
        {
            const uint8_t *s = host(g);
            copy.resize(words);
            for(size_t i = 0; i < words; i++)
                copy[i] = load32(s + 4 * i);
            p = copy.data();
        }
    }
};

inline uint32_t field(uint32_t g, unsigned off) { return load32(host(g + off)); }

/* bytes of one value of a QD3D attribute type (the standard ones; custom attributes: 4) */
inline size_t attributeWords(TQ3AttributeType t)
{
    switch(t)
    {
        case kQ3AttributeTypeSurfaceUV: case kQ3AttributeTypeShadingUV: return 2;
        case kQ3AttributeTypeNormal: case kQ3AttributeTypeDiffuseColor:
        case kQ3AttributeTypeSpecularColor: case kQ3AttributeTypeTransparencyColor: return 3;
        case kQ3AttributeTypeSurfaceTangent: return 6;      /* two vectors */
        default: return 1;
    }
}

struct AttrArray
{
    std::vector<TQ3TriMeshAttributeData> data;
    std::vector<WordArray> values;
    AttrArray() = default;
    AttrArray(uint32_t g, uint32_t n, uint32_t count)
    {
        data.resize(n);
        values.resize(n);
        for(uint32_t i = 0; i < n; i++)
        {
            uint32_t e = g + 12 * i;
            TQ3AttributeType t = (TQ3AttributeType)field(e, 0);
            values[i] = WordArray(field(e, 4), attributeWords(t) * count);
            data[i].attributeType = t;
            data[i].data = values[i].p;
            data[i].attributeUseArray = (char *)host(field(e, 8));
        }
    }
    TQ3TriMeshAttributeData *ptr() { return data.empty() ? nullptr : data.data(); }
};

template<> struct Deep<TQ3TriMeshData>
{
    TQ3TriMeshData d{};
    WordArray tri, edges, points;
    AttrArray triAttr, edgeAttr, vtxAttr;
    Words<TQ3BoundingBox> box;
    Deep(uint32_t g, bool) : box(g ? g + 52 : 0, false)
    {
        if(!g)
            return;
        d.triMeshAttributeSet = obj<TQ3AttributeSet>(field(g, 0));
        d.numTriangles = field(g, 4);
        tri = WordArray(field(g, 8), 3 * (size_t)d.numTriangles);
        d.triangles = (TQ3TriMeshTriangleData *)tri.p;
        d.numTriangleAttributeTypes = field(g, 12);
        triAttr = AttrArray(field(g, 16), d.numTriangleAttributeTypes, d.numTriangles);
        d.triangleAttributeTypes = triAttr.ptr();
        d.numEdges = field(g, 20);
        edges = WordArray(field(g, 24), 4 * (size_t)d.numEdges);
        d.edges = (TQ3TriMeshEdgeData *)edges.p;
        d.numEdgeAttributeTypes = field(g, 28);
        edgeAttr = AttrArray(field(g, 32), d.numEdgeAttributeTypes, d.numEdges);
        d.edgeAttributeTypes = edgeAttr.ptr();
        d.numPoints = field(g, 36);
        points = WordArray(field(g, 40), 3 * (size_t)d.numPoints);
        d.points = (TQ3Point3D *)points.p;
        d.numVertexAttributeTypes = field(g, 44);
        vtxAttr = AttrArray(field(g, 48), d.numVertexAttributeTypes, d.numPoints);
        d.vertexAttributeTypes = vtxAttr.ptr();
        d.bBox = *box.ptr();
        orientByNormals();
    }
    /* QuickDraw 3D decided which side of a TriMesh triangle faces the camera by the vertex normals the
       program gives, Quesa (OpenGL) by the winding.  Nanosaur's flat terrain supertiles have one triangle
       wound each way, so with backfacing "remove" half of each vanished.  Triangles whose winding
       disagrees with their vertex normals are turned around (on a copy of the triangle list). */
    std::vector<TQ3TriMeshTriangleData> ownTri;
    void orientByNormals()
    {
        const TQ3Vector3D *n = nullptr;
        for(uint32_t i = 0; i < d.numVertexAttributeTypes; i++)
            if(d.vertexAttributeTypes[i].attributeType == kQ3AttributeTypeNormal && !d.vertexAttributeTypes[i].attributeUseArray)
                n = (const TQ3Vector3D *)d.vertexAttributeTypes[i].data;
        if(!n || !d.triangles || !d.points)
            return;
        for(uint32_t t = 0; t < d.numTriangles; t++)
        {
            const TQ3Uns32 *k = d.triangles[t].pointIndices;
            if(k[0] >= d.numPoints || k[1] >= d.numPoints || k[2] >= d.numPoints)
                return;
            const TQ3Point3D &a = d.points[k[0]], &b = d.points[k[1]], &c = d.points[k[2]];
            float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z, vx = c.x - a.x, vy = c.y - a.y, vz = c.z - a.z;
            float gx = uy * vz - uz * vy, gy = uz * vx - ux * vz, gz = ux * vy - uy * vx;
            float nx = n[k[0]].x + n[k[1]].x + n[k[2]].x, ny = n[k[0]].y + n[k[1]].y + n[k[2]].y,
                  nz = n[k[0]].z + n[k[1]].z + n[k[2]].z;
            if(gx * nx + gy * ny + gz * nz < 0)
            {
                if(ownTri.empty())
                {
                    ownTri.assign(d.triangles, d.triangles + d.numTriangles);
                    d.triangles = ownTri.data();
                    k = d.triangles[t].pointIndices;
                }
                std::swap(ownTri[t].pointIndices[1], ownTri[t].pointIndices[2]);
            }
        }
    }
    TQ3TriMeshData *ptr() { return &d; }
};

/* TQ3Vertex3D on the guest: point (12 bytes) + attribute set (4) */
inline void vertices(uint32_t g, uint32_t n, std::vector<TQ3Vertex3D> &out)
{
    out.resize(n);
    for(uint32_t i = 0; i < n; i++)
    {
        Words<TQ3Point3D> pt(g + 16 * i, false);
        out[i].point = *pt.ptr();
        out[i].attributeSet = obj<TQ3AttributeSet>(field(g + 16 * i, 12));
    }
}

template<> struct Deep<TQ3PolygonData>
{
    TQ3PolygonData d{};
    std::vector<TQ3Vertex3D> v;
    Deep(uint32_t g, bool)
    {
        if(!g)
            return;
        d.numVertices = field(g, 0);
        vertices(field(g, 4), d.numVertices, v);
        d.vertices = v.data();
        d.polygonAttributeSet = obj<TQ3AttributeSet>(field(g, 8));
    }
    TQ3PolygonData *ptr() { return &d; }
};

template<> struct Deep<TQ3PolyLineData>
{
    TQ3PolyLineData d{};
    std::vector<TQ3Vertex3D> v;
    std::vector<TQ3AttributeSet> seg;
    Deep(uint32_t g, bool)
    {
        if(!g)
            return;
        d.numVertices = field(g, 0);
        vertices(field(g, 4), d.numVertices, v);
        d.vertices = v.data();
        if(uint32_t s = field(g, 8))
        {
            seg.resize(d.numVertices ? d.numVertices - 1 : 0);
            for(size_t i = 0; i < seg.size(); i++)
                seg[i] = obj<TQ3AttributeSet>(field(s, 4 * i));
            d.segmentAttributeSet = seg.empty() ? nullptr : seg.data();
        }
        d.polyLineAttributeSet = obj<TQ3AttributeSet>(field(g, 12));
    }
    TQ3PolyLineData *ptr() { return &d; }
};

template<> struct Deep<TQ3LineData>
{
    TQ3LineData d{};
    std::vector<TQ3Vertex3D> v;
    Deep(uint32_t g, bool)
    {
        if(!g)
            return;
        vertices(g, 2, v);
        d.vertices[0] = v[0];
        d.vertices[1] = v[1];
        d.lineAttributeSet = obj<TQ3AttributeSet>(field(g, 32));
    }
    TQ3LineData *ptr() { return &d; }
};

/* the draw context header: 4 + 16 + 16 + 4 + mask (bitmap: 4 pointer + 16) + 4 + 4 = 68 bytes */
inline void drawContextData(uint32_t g, TQ3DrawContextData &d)
{
    d.clearImageMethod = (TQ3DrawContextClearImageMethod)field(g, 0);
    Words<TQ3ColorARGB> c(g + 4, false);
    d.clearImageColor = *c.ptr();
    Words<TQ3Area> a(g + 20, false);
    d.pane = *a.ptr();
    d.paneState = (TQ3Boolean)field(g, 36);
    d.mask.image = host(field(g, 40));
    d.mask.width = field(g, 44);
    d.mask.height = field(g, 48);
    d.mask.rowBytes = field(g, 52);
    d.mask.bitOrder = (TQ3Endian)field(g, 56);
    d.maskState = (TQ3Boolean)field(g, 60);
    d.doubleBufferState = (TQ3Boolean)field(g, 64);
}

template<> struct Deep<TQ3PixmapDrawContextData>
{
    TQ3PixmapDrawContextData d{};
    Deep(uint32_t g, bool)
    {
        if(!g)
            return;
        drawContextData(g, d.drawContextData);
        uint32_t p = g + 68;
        d.pixmap.image = host(field(p, 0));
        d.pixmap.width = field(p, 4);
        d.pixmap.height = field(p, 8);
        d.pixmap.rowBytes = field(p, 12);
        d.pixmap.pixelSize = field(p, 16);
        d.pixmap.pixelType = (TQ3PixelType)field(p, 20);
        d.pixmap.bitOrder = (TQ3Endian)field(p, 24);
        d.pixmap.byteOrder = (TQ3Endian)field(p, 28);
    }
    TQ3PixmapDrawContextData *ptr() { return &d; }
};

/* TQ3Mipmap on the guest: image (storage object handle), 4 words, 32 x TQ3MipmapImage (16 bytes) */
template<> struct Deep<TQ3Mipmap>
{
    TQ3Mipmap d{};
    uint32_t g;
    bool out;
    Deep(uint32_t guestAddr, bool isOut) : g(guestAddr), out(isOut)
    {
        if(!g || out)
            return;
        d.image = obj<TQ3StorageObject>(field(g, 0));
        d.useMipmapping = (TQ3Boolean)field(g, 4);
        d.pixelType = (TQ3PixelType)field(g, 8);
        d.bitOrder = (TQ3Endian)field(g, 12);
        d.byteOrder = (TQ3Endian)field(g, 16);
        d.reserved = field(g, 20);
        for(int i = 0; i < 32; i++)
        {
            uint32_t m = g + 24 + 16 * i;
            d.mipmaps[i] = { field(m, 0), field(m, 4), field(m, 8), field(m, 12) };
        }
    }
    TQ3Mipmap *ptr() { return g ? &d : nullptr; }
    ~Deep()
    {
        if(!g || !out)
            return;
        uint8_t *p = host(g);
        store32(p, handle(d.image));
        store32(p + 4, d.useMipmapping);
        store32(p + 8, d.pixelType);
        store32(p + 12, d.bitOrder);
        store32(p + 16, d.byteOrder);
        store32(p + 20, d.reserved);
        for(int i = 0; i < 32; i++)
        {
            uint8_t *m = p + 24 + 16 * i;
            store32(m, d.mipmaps[i].width);
            store32(m + 4, d.mipmaps[i].height);
            store32(m + 8, d.mipmaps[i].rowBytes);
            store32(m + 12, d.mipmaps[i].offset);
        }
    }
};
}
}
