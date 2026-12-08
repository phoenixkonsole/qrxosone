/* QuickDraw 3D for classic Mac programs under Executor 2000, on Quesa: the runtime of the PowerPC
 * bridge (gen_bridge.py writes the entries, qrx_qd3d_manual.cpp the special ones).
 *
 * The Mac side sees QuickDraw 3D as the shared library "QuickDraw(tm) 3D" (and its older name
 * "QD3DLib"): every function is a PowerPC entry that takes its arguments from r3.. / f1.. and the
 * parameter area (Mac OS Runtime Architectures).  What differs between the guest and Quesa:
 *   - objects (TQ3Object and its kinds, TQ3AttributeSet, TQ3GroupPosition) are Quesa pointers on the
 *     host (64 bits); the guest gets 32-bit handles out of a table (handle(), obj<T>());
 *   - structs in guest memory are big-endian with 32-bit pointers.  Structs of 32-bit floats and
 *     integers only (Words<T>) are used in place on a big-endian host (QRX OS One 64), and copied with
 *     a byte swap per word on a little-endian one (the Linux test build); structs with pointers or
 *     objects (Deep<T>, qrx_qd3d_manual.cpp) are rebuilt as host structs. */
#pragma once

#include <base/common.h>
#include <base/builtinlibs.h>
#include <PowerCore.h>
#include <Quesa.h>
#include <QuesaCamera.h>
#include <QuesaDrawContext.h>
#include <QuesaErrors.h>
#include <QuesaExtension.h>
#include <QuesaGeometry.h>
#include <QuesaGroup.h>
#include <QuesaIO.h>
#include <QuesaLight.h>
#include <QuesaMath.h>
#include <QuesaMemory.h>
#include <QuesaPick.h>
#include <QuesaRenderer.h>
#include <QuesaSet.h>
#include <QuesaShader.h>
#include <QuesaStorage.h>
#include <QuesaString.h>
#include <QuesaStyle.h>
#include <QuesaTransform.h>
#include <QuesaView.h>

#include <cstdint>
#include <cstring>
#include <functional>
#include <unordered_map>
#include <vector>

namespace qrx_qd3d
{
namespace rt
{
inline uint8_t *host(uint32_t guest)
{
    return guest ? (uint8_t *)SYN68K_TO_US(guest) : nullptr;
}
inline uint32_t guest(const void *p)
{
    return p ? US_TO_SYN68K(p) : 0;
}
inline uint32_t swap32(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0xFF00) | ((v & 0xFF00) << 8) | (v << 24);
}
inline uint32_t load32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
inline void store32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}
constexpr bool hostIsBig()
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return true;
#else
    return false;
#endif
}

/* argument number n (3 = r3 ...): r3-r10, then the caller's parameter area at r1+24+4*(n-3) */
inline uint32_t arg(PowerCore &cpu, int n)
{
    if(n <= 10)
        return cpu.r[n];
    return load32(host(cpu.r[1] + 24 + 4 * (n - 3)));
}
inline uint32_t ret(PowerCore &cpu, uint32_t v)
{
    cpu.r[3] = v;
    return cpu.lr;
}

/* ---- object handles */
uint32_t handle(void *quesaObject);              /* 0 for nullptr; the same object keeps its handle */
void *object(uint32_t handle);
void forget(uint32_t handle);                   /* after Q3Object_Dispose dropped the last reference */
template<typename T> T obj(uint32_t h) { return (T)object(h); }

/* an object out-parameter: Quesa writes a pointer, the guest gets its handle */
template<typename T> struct ObjOut
{
    uint32_t g;
    T value = nullptr;
    explicit ObjOut(uint32_t guestAddr) : g(guestAddr)
    {
        if(uint8_t *p = host(g))
            value = (T)object(load32(p));       /* in/out use (Q3Group_GetNextPosition) */
    }
    T *ptr() { return g ? &value : nullptr; }
    ~ObjOut()
    {
        if(uint8_t *p = host(g))
            store32(p, handle((void *)value));
    }
};

/* a struct of 32-bit words in guest memory */
template<typename T> struct Words
{
    static_assert(sizeof(T) % 4 == 0, "word struct");
    uint32_t g;
    bool writeBack;
    T copy;
    explicit Words(uint32_t guestAddr, bool out) : g(guestAddr), writeBack(out)
    {
        if(!hostIsBig() && g)
        {
            const uint8_t *p = host(g);
            uint32_t *w = (uint32_t *)&copy;
            for(size_t i = 0; i < sizeof(T) / 4; i++)
                w[i] = load32(p + 4 * i);
        }
    }
    T *ptr()
    {
        if(!g)
            return nullptr;
        return hostIsBig() ? (T *)host(g) : &copy;
    }
    uint32_t guest() const { return g; }
    ~Words()
    {
        if(!hostIsBig() && g && writeBack)
        {
            uint8_t *p = host(g);
            const uint32_t *w = (const uint32_t *)&copy;
            for(size_t i = 0; i < sizeof(T) / 4; i++)
                store32(p + 4 * i, w[i]);
        }
    }
};

/* structs with pointers or objects: a specialisation per type in qrx_qd3d_manual.cpp */
template<typename T> struct Deep;

/* register a PowerPC entry under every library name programs use for QuickDraw 3D */
void entry(const char *name, std::function<uint32_t(PowerCore &)> f);
}

void registerGenerated();       /* qrx_qd3d_generated.cpp */
void registerManual();          /* qrx_qd3d_manual.cpp */
}

#include "qrx_qd3d_deep.h"
