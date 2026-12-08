/* QuickDraw 3D door, host side: board service 20 (qrx_qd3d_door.h) runs the bridge (Quesa, offscreen
 * OpenGL into the guest's pixmaps) for Executor's Mac programs in the guest.
 *
 * Quesa's GL contexts are current on one thread only and must not disturb the GL door's contexts on the
 * CPU threads, so a worker thread of its own runs every call (as qrx_gl3.c does); the calling core waits.
 * Guest memory: the guest's Mac addresses are translated with Executor's own region table, which the
 * guest sends with each call (ROMlib_offsets/ROMlib_sizes live in guest RAM); an address outside it,
 * or outside the board's RAM, reads and writes a scratch page and fails the call. */
#include "qrx_qd3d_rt.h"
#include "qrx_qd3d_door.h"

#include <condition_variable>
#include <mutex>
#include <thread>

extern "C" {
int qrx_qd3d_available(void);
void qrx_qd3d_service(uint8_t *ram, uint64_t ram_size, uint8_t *q);
}

namespace
{
using namespace qrx_qd3d;

uint32_t be32(const uint8_t *p) { return rt::load32(p); }
uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
void put_be32(uint8_t *p, uint32_t v) { rt::store32(p, v); }
double get_double(const uint8_t *p)
{
    uint64_t b = be64(p);
    double d;
    std::memcpy(&d, &b, 8);
    return d;
}
void put_double(uint8_t *p, double d)
{
    uint64_t b;
    std::memcpy(&b, &d, 8);
    put_be32(p, (uint32_t)(b >> 32));
    put_be32(p + 4, (uint32_t)b);
}

/* the current call's view of guest memory (only the worker thread uses it) */
struct Map
{
    uint8_t *ram = nullptr;
    uint64_t ramSize = 0;
    uint64_t offsets[4] = {0}, sizes[4] = {0};
    bool bad = false;
};
Map cur;
alignas(16) uint8_t scratch[1 << 16];

uint8_t *macToHost(uint32_t m)
{
    unsigned i = m >> 30;
    uint64_t start = cur.offsets[i] + ((uint64_t)i << 30);
    uint64_t g = (uint64_t)m + cur.offsets[i];
    if(g - start < cur.sizes[i] && g < cur.ramSize)
        return cur.ram + g;
    cur.bad = true;
    std::memset(scratch, 0, 256);
    return scratch;
}

struct Worker
{
    std::mutex callers, m;
    std::condition_variable wake, done;
    uint8_t *req = nullptr;
    bool busy = false, ready = false, ok = false;
    std::vector<std::pair<std::string, rt::Fn>> table;   /* id - 1 -> function */
    std::thread thread;

    Worker() : thread([this] { run(); })
    {
        std::unique_lock lk(m);
        done.wait(lk, [this] { return ready; });
    }
    void run()
    {
        rt::mem.host = macToHost;
        ok = Q3Initialize() == kQ3Success;
        if(ok)
        {
            init();
            for(auto &f : rt::functions())
                table.emplace_back(f.first, f.second);
        }
        std::unique_lock lk(m);
        ready = true;
        done.notify_all();
        for(;;)
        {
            wake.wait(lk, [this] { return busy; });
            serve(req);
            busy = false;
            done.notify_all();
        }
    }
    void serve(uint8_t *q)
    {
        uint32_t op = be32(q + 4 * QRX_QD3D_W_OP);
        put_be32(q + 4 * QRX_QD3D_W_STATUS, QRX_QD3D_ST_DONE);
        if(!ok)
        {
            put_be32(q + 4 * QRX_QD3D_W_STATUS, QRX_QD3D_ST_NOGL);
            return;
        }
        if(op == QRX_QD3D_LOOKUP)
        {
            uint64_t a = be64(q + 4 * QRX_QD3D_W_NAME);
            std::string name;
            for(; a < cur.ramSize && cur.ram[a] && name.size() < 128; a++)
                name += (char)cur.ram[a];
            uint32_t id = 0;
            for(size_t i = 0; i < table.size(); i++)
                if(table[i].first == name)
                    id = (uint32_t)i + 1;
            put_be32(q + 4 * QRX_QD3D_W_ID_OUT, id);
            return;
        }
        if(op != QRX_QD3D_CALL)
            return;
        uint32_t id = be32(q + 4 * QRX_QD3D_W_ID);
        if(!id || id > table.size())
        {
            put_be32(q + 4 * QRX_QD3D_W_STATUS, QRX_QD3D_ST_BADID);
            return;
        }
        uint64_t off = be64(q + 4 * QRX_QD3D_W_OFFSETS), siz = be64(q + 4 * QRX_QD3D_W_SIZES);
        if(off >= cur.ramSize || cur.ramSize - off < 32 || siz >= cur.ramSize || cur.ramSize - siz < 32)
        {
            put_be32(q + 4 * QRX_QD3D_W_STATUS, QRX_QD3D_ST_BADMEM);
            return;
        }
        for(int i = 0; i < 4; i++)
        {
            cur.offsets[i] = be64(cur.ram + off + 8 * i);
            cur.sizes[i] = be64(cur.ram + siz + 8 * i);
        }
        cur.bad = false;
        rt::Call c;
        c.sp = be32(q + 4 * QRX_QD3D_W_SP);
        for(int r = 3; r <= 10; r++)
            c.r[r] = be32(q + 4 * (QRX_QD3D_W_R3 + r - 3));
        for(int f = 1; f <= 13; f++)
            c.f[f] = get_double(q + 4 * QRX_QD3D_W_F1 + 8 * (f - 1));
        table[id - 1].second(c);
        put_be32(q + 4 * QRX_QD3D_W_R3_OUT, c.r3);
        put_double(q + 4 * QRX_QD3D_W_F1_OUT, c.f1);
        if(cur.bad)
            put_be32(q + 4 * QRX_QD3D_W_STATUS, QRX_QD3D_ST_BADMEM);
    }
    void call(uint8_t *ram, uint64_t ramSize, uint8_t *q)
    {
        std::lock_guard serial(callers);         /* one request at a time */
        std::unique_lock lk(m);
        cur.ram = ram;
        cur.ramSize = ramSize;
        req = q;
        busy = true;
        wake.notify_one();
        done.wait(lk, [this] { return !busy; });
    }
};

Worker &worker()
{
    static Worker *w = new Worker();             /* lives as long as the engine: Quesa keeps its contexts */
    return *w;
}
}

int qrx_qd3d_available(void)
{
    if(std::getenv("QRX_NO_QD3D"))
        return 0;
    return worker().ok;
}

void qrx_qd3d_service(uint8_t *ram, uint64_t ram_size, uint8_t *q)
{
    if(!qrx_qd3d_available())
    {
        put_be32(q + 4 * QRX_QD3D_W_STATUS, QRX_QD3D_ST_NOGL);
        return;
    }
    worker().call(ram, ram_size, q);
}
