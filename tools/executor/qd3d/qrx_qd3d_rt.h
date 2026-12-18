/* QuickDraw 3D for classic Mac programs under Executor 2000, on Quesa: the runtime of the bridge.
 *
 * The bridge (gen_bridge.py writes the functions, qrx_qd3d_quesa.cpp the special ones) is plain C++
 * on Quesa with no Executor in it, so the same code runs
 *   - inside Executor (the Linux reference build): qrx_qd3d_executor.cpp hands it the PowerPC registers;
 *   - on the host behind board service 20 (QRX OS One 64): the engine hands it the registers the guest
 *     sent and the guest's memory (tools/executor/qd3d/README.md).
 * A call (rt::Call) carries the arguments as the PowerPC calling conventions place them (r3-r10,
 * f1-f13, the caller's parameter area at sp+24) and gets the results (r3, f1).  Guest memory is
 * reached through rt::mem: the Mac address -> host pointer of whoever runs the bridge.
 *   - QD3D objects (TQ3Object and its kinds, TQ3AttributeSet, TQ3GroupPosition) are Quesa pointers
 *     here; the guest gets 32-bit handles out of a table (handle(), obj<T>());
 *   - structs in guest memory are big-endian with 32-bit pointers.  Structs of 32-bit floats and
 *     integers only (Words<T>) are used in place on a big-endian host and copied with a byte swap per
 *     word on a little-endian one; structs with pointers or objects (Deep<T>, qrx_qd3d_deep.h) are
 *     rebuilt as host structs. */
#pragma once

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
#include <string>
#include <unordered_map>
#include <vector>

namespace qrx_qd3d
{
namespace rt
{
/* one call: arguments in, results out */
struct Call
{
    uint32_t r[11] = {0};       /* r3..r10 at their own numbers */
    double f[14] = {0};         /* f1..f13 */
    uint32_t sp = 0;            /* r1: the parameter area is at sp + 24 */
    uint32_t r3 = 0;            /* results */
    double f1 = 0;
};

/* guest memory as whoever runs the bridge reaches it */
struct Memory
{
    uint8_t *(*host)(uint32_t macAddress) = nullptr;
    uint32_t (*guest)(const void *hostPointer) = nullptr;   /* 0 when it is not guest memory */
};
extern Memory mem;

inline uint8_t *host(uint32_t g) { return g ? mem.host(g) : nullptr; }
inline uint32_t guest(const void *p) { return p && mem.guest ? mem.guest(p) : 0; }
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

/* argument number n (3 = r3 ...): r3-r10, then the parameter area at sp + 24 + 4 * (n - 3) */
inline uint32_t arg(const Call &c, int n)
{
    if(n <= 10)
        return c.r[n];
    return load32(host(c.sp + 24 + 4 * (n - 3)));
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

/* structs with pointers or objects: a specialisation per type in qrx_qd3d_deep.h */
template<typename T> struct Deep;

/* the functions of the bridge, by name (the order of needed-functions.txt numbers them for the door) */
using Fn = std::function<void(Call &)>;
void entry(const char *name, Fn f);
const std::unordered_map<std::string, Fn> &functions();
/* run one function: false when the bridge does not have it */
bool call(const std::string &name, Call &c);
}

void registerGenerated();       /* qrx_qd3d_generated.cpp */
void registerQuesa();           /* qrx_qd3d_quesa.cpp */
void init();                    /* both, once */
}

#include "qrx_qd3d_deep.h"
