/* qd_classic.c - QRXDarwin: the classic Toolbox calls that Carbon CFM programs still make.
 *
 * Thread Manager (on the cooperative threads of qd_main.c), Time Manager (tasks fire from the event
 * pump and the time slices, like interrupts), Display Manager (a mode list for SDL window sizes),
 * QuickDraw regions/points/pen, dialogs from DLOG/DITL resources (answered like nib dialogs),
 * menus and window-management calls as far as a full-screen game needs them, CFM library lookup
 * (GetSharedLibrary/FindSymbol give transition vectors to our functions), Apple Events (none
 * arrive), text encodings, SANE decimal conversion, dates and the remaining small utilities.
 */
#define _GNU_SOURCE
#include "qd.h"
#include "../qrxlocale/qrx_syslocale.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))
#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
enum { noErr = 0, paramErr = -50, memFullErr = -108, resNotFound = -192, procNotFound = -600,
       errAEDescNotFound = -1701, cfragNoSymbolErr = -2805, threadNotFoundErr = -618 };

static void ret0(qd_t *q) { RET(0); }
static void ret1(qd_t *q) { RET(1); }
static void noop(qd_t *q) { (void)q; }
static void upp(qd_t *q) { RET(A(0)); }            /* UPPs are the routine (a transition vector for CFM) */
#define MAC_EPOCH 2082844800u

/* ======== Thread Manager ======== */
enum { kReadyThreadState = 0, kStoppedThreadState = 1, kRunningThreadState = 2, kNewSuspend = 1 };
/* NewThread(style, entry, param, stackSize, options, void **result, ThreadID *made) */
static void f_NewThread(qd_t *q)
{
    uint32_t id = qd_thread_create(q, A(1), A(2));
    if (!id) { RET(memFullErr); return; }
    qd_thread_set_coop(id);
    if (A(4) & kNewSuspend) qd_thread_set_stopped(q, id, 1);
    if (A(6)) qd_w32(q, A(6), id);
    RET(noErr);
}
static void f_GetCurrentThread(qd_t *q) { if (A(0)) qd_w32(q, A(0), qd_thread_self(q)); RET(noErr); }
static void f_YieldToThread(qd_t *q) { qd_yield(q, 0); RET(noErr); }
static void f_DisposeThread(qd_t *q) { qd_thread_kill(q, A(0)); RET(noErr); }
/* SetThreadState(thread, newState, suggestedThread) */
static void f_SetThreadState(qd_t *q)
{
    uint32_t id = A(0) ? A(0) : qd_thread_self(q);
    if (qd_thread_is_stopped(id) < 0) { RET(threadNotFoundErr); return; }
    RET(noErr);
    qd_thread_set_stopped(q, id, A(1) == kStoppedThreadState);
    RET(noErr);
}
static void f_GetThreadCurrentTaskRef(qd_t *q) { if (A(0)) qd_w32(q, A(0), 1); RET(noErr); }
/* GetThreadStateGivenTaskRef(taskRef, thread, ThreadState *) */
static void f_GetThreadStateGivenTaskRef(qd_t *q)
{
    int s = qd_thread_is_stopped(A(1));
    if (s < 0) { RET(threadNotFoundErr); return; }
    if (A(2)) qd_w16(q, A(2), s ? kStoppedThreadState : A(1) == qd_thread_self(q) ? kRunningThreadState : kReadyThreadState);
    RET(noErr);
}
/* SetThreadSwitcher(thread, switcher, param, inOrOut): called with (ThreadID, param) as the thread
 * is switched in (true) or out */
static void f_SetThreadSwitcher(qd_t *q)
{
    uint32_t id = A(0) ? A(0) : qd_thread_self(q);
    if (qd_thread_is_stopped(id) < 0) { RET(threadNotFoundErr); return; }
    qd_thread_set_switcher(id, A(1), A(2), (A(3) & 0xFF) != 0);
    RET(noErr);
}
static void f_SetThreadReadyGivenTaskRef(qd_t *q) { qd_thread_set_stopped(q, A(1), 0); RET(noErr); }

/* ======== Time Manager: TMTask {qLink, qType (16), tmAddr @6, tmCount @10, tmWakeUp @14, tmReserved @18} ======== */
#define MAX_TM 64
static struct { uint32_t task; double due; int active; } tms[MAX_TM];
static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
static int tm_slot(uint32_t task, int make)
{
    for (int i = 0; i < MAX_TM; i++) if (tms[i].task == task) return i;
    if (!make) return -1;
    for (int i = 0; i < MAX_TM; i++) if (!tms[i].task) { tms[i].task = task; tms[i].active = 0; return i; }
    return -1;
}
static void f_InsTime(qd_t *q) { tm_slot(A(0), 1); RET(noErr); }
static void f_RmvTime(qd_t *q)
{
    int i = tm_slot(A(0), 0);
    if (i >= 0) tms[i].task = 0;
    RET(noErr);
}
/* PrimeTime(task, count): count > 0 milliseconds, < 0 negated microseconds */
static void f_PrimeTime(qd_t *q)
{
    int i = tm_slot(A(0), 1);
    if (i < 0) { RET(paramErr); return; }
    int32_t c = (int32_t)A(1);
    tms[i].due = now_s() + (c >= 0 ? c / 1e3 : -c / 1e6);
    tms[i].active = 1;
    RET(noErr);
}
void qd_classic_pump(qd_t *q)
{
    static int busy;
    if (busy) return;
    busy = 1;
    double t = 0;
    for (int i = 0; i < MAX_TM; i++) {
        if (!tms[i].task || !tms[i].active) continue;
        if (!t) t = now_s();
        if (tms[i].due > t) continue;
        tms[i].active = 0;
        uint32_t task = tms[i].task, fn = qd_r32(q, task + 6);
        if (fn) {
            uint32_t a[1] = { task };
            qd_call(q, fn, 1, a);
        }
    }
    busy = 0;
}

/* ======== Display Manager: modes of the SDL screen ======== */
static const struct { int w, h; } modes[] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 1024 } };
#define NMODES (int)(sizeof modes / sizeof modes[0])
#define MODE_ID(i) (0x1000 + (i))
static void f_DMGetFirstScreenDevice(qd_t *q) { RET(qd_main_gdevice(q)); }
static void f_DMGetNextScreenDevice(qd_t *q) { RET(0); }
static void f_DMGetDisplayIDByGDevice(qd_t *q) { if (A(1)) qd_w32(q, A(1), 1); RET(noErr); }
/* DMNewDisplayModeList(displayID, options, optionsPtr, DMListIndexType *count, DMListType *list) */
static void f_DMNewDisplayModeList(qd_t *q)
{
    if (A(3)) qd_w32(q, A(3), NMODES);
    if (A(4)) qd_w32(q, A(4), 0x514D4C53u);
    RET(noErr);
}
/* DMGetIndexedDisplayModeFromList(list, index, options, iterator(userData, index, DMDisplayModeListEntryPtr), userData) */
static void f_DMGetIndexedDisplayModeFromList(qd_t *q)
{
    uint32_t idx = A(1);
    if (idx >= (uint32_t)NMODES) { RET(paramErr); return; }
    int w = modes[idx].w, h = modes[idx].h;
    uint32_t e = qd_malloc(q, 32), sw = qd_malloc(q, 16), ri = qd_malloc(q, 32), db = qd_malloc(q, 8),
             dinfo = qd_malloc(q, 2 * 20), vp = qd_malloc(q, 2 * 48), sw2 = qd_malloc(q, 2 * 16);
    memset(qd_ptr(q, e), 0, 32); memset(qd_ptr(q, sw), 0, 16); memset(qd_ptr(q, ri), 0, 32);
    memset(qd_ptr(q, dinfo), 0, 40); memset(qd_ptr(q, vp), 0, 96); memset(qd_ptr(q, sw2), 0, 32);
    /* VDSwitchInfoRec: csMode (depth mode) @0, csData (display mode id) @2 */
    qd_w16(q, sw, 0x82);
    qd_w32(q, sw + 2, MODE_ID(idx));
    /* VDResolutionInfoRec: mode id @4, pixels @8, lines @12, refresh (Fixed) @16, max depth mode @20 */
    qd_w32(q, ri + 4, MODE_ID(idx));
    qd_w32(q, ri + 8, (uint32_t)w);
    qd_w32(q, ri + 12, (uint32_t)h);
    qd_w32(q, ri + 16, 60u << 16);
    qd_w16(q, ri + 20, 0x82);
    /* depths: 16 and 32 bits (DMDepthInfoRec {switchInfo, VPBlock, flags, 2 reserved}) */
    for (int d = 0; d < 2; d++) {
        uint32_t s = sw2 + 16 * d, v = vp + 48 * d, di = dinfo + 20 * d;
        int bits = d ? 32 : 16;
        qd_w16(q, s, (uint16_t)(0x81 + d));
        qd_w32(q, s + 2, MODE_ID(idx));
        qd_w16(q, v + 4, (uint16_t)(w * bits / 8));          /* vpRowBytes */
        qd_w16(q, v + 10, (uint16_t)h);                       /* vpBounds bottom */
        qd_w16(q, v + 12, (uint16_t)w);                       /* vpBounds right */
        qd_w32(q, v + 22, 72u << 16);
        qd_w32(q, v + 26, 72u << 16);
        qd_w16(q, v + 30, 16);                                /* vpPixelType: RGBDirect */
        qd_w16(q, v + 32, (uint16_t)bits);                    /* vpPixelSize */
        qd_w16(q, v + 34, 3);                                 /* vpCmpCount */
        qd_w16(q, v + 36, (uint16_t)(d ? 8 : 5));             /* vpCmpSize */
        qd_w32(q, di, s);
        qd_w32(q, di + 4, v);
    }
    qd_w32(q, db, 2);
    qd_w32(q, db + 4, dinfo);
    /* DMDisplayModeListEntryRec: flags @0, switchInfo @2, resolutionInfo @6, timingInfo @10, depthBlock @14 */
    qd_w32(q, e + 2, sw);
    qd_w32(q, e + 6, ri);
    qd_w32(q, e + 14, db);
    if (A(3)) {
        uint32_t a[3] = { A(4), idx, e };
        qd_call(q, A(3), 3, a);
    }
    RET(noErr);
}
static int cur_mode = 1;
/* DMGetDisplayMode(gdevice, VDSwitchInfoPtr) */
static void f_DMGetDisplayMode(qd_t *q)
{
    if (A(1)) {
        int w, h;
        qd_host_screen(&w, &h);
        for (int i = 0; i < NMODES; i++) if (modes[i].w == w && modes[i].h == h) cur_mode = i;
        memset(qd_ptr(q, A(1)), 0, 16);
        qd_w16(q, A(1), 0x82);
        qd_w32(q, A(1) + 2, MODE_ID(cur_mode));
    }
    RET(noErr);
}
/* DMSetDisplayMode(gdevice, mode, unsigned long *depthMode, reserved, displayState) */
static void f_DMSetDisplayMode(qd_t *q)
{
    uint32_t m = A(1);
    if (m >= MODE_ID(0) && m < MODE_ID(NMODES)) {
        cur_mode = (int)(m - MODE_ID(0));
        qd_host_set_screen(modes[cur_mode].w, modes[cur_mode].h);
    }
    RET(noErr);
}
static void f_DMBeginConfigureDisplays(qd_t *q) { if (A(0)) qd_w32(q, A(0), 0x514D4344u); RET(noErr); }
static void f_DMGetNameByAVID(qd_t *q)
{
    if (A(2)) { const char *n = "QRX Display"; *qd_ptr(q, A(2)) = (uint8_t)strlen(n); memcpy(qd_ptr(q, A(2) + 1), n, strlen(n)); }
    RET(noErr);
}

/* ======== QuickDraw: regions (handles to {size, bbox}), points, pens, colours ======== */
static uint32_t new_handle(qd_t *q, uint32_t size) { return qd_new_handle(q, size); }
static uint32_t deref(qd_t *q, uint32_t h) { return h ? qd_r32(q, h) : 0; }
static void put_rect(qd_t *q, uint32_t a, int t, int l, int b, int r)
{
    qd_w16(q, a, (uint16_t)t); qd_w16(q, a + 2, (uint16_t)l); qd_w16(q, a + 4, (uint16_t)b); qd_w16(q, a + 6, (uint16_t)r);
}
static void f_NewRgn(qd_t *q)
{
    uint32_t h = new_handle(q, 10), p = deref(q, h);
    memset(qd_ptr(q, p), 0, 10);
    qd_w16(q, p, 10);
    RET(h);
}
static void set_rgn(qd_t *q, uint32_t rgn, int t, int l, int b, int r) { if (deref(q, rgn)) put_rect(q, deref(q, rgn) + 2, t, l, b, r); }
static void f_GetRegionBounds(qd_t *q)
{
    uint32_t p = deref(q, A(0));
    if (A(1)) { if (p) memcpy(qd_ptr(q, A(1)), qd_ptr(q, p + 2), 8); else memset(qd_ptr(q, A(1)), 0, 8); }
    RET(A(1));
}
/* the rest of the region calls, on bounding boxes (regions here are rectangles) */
typedef struct { int t, l, b, r; } box_t;
static box_t rgn_box(qd_t *q, uint32_t rgn)
{
    box_t x = { 0, 0, 0, 0 };
    uint32_t p = deref(q, rgn);
    if (p) { x.t = (int16_t)qd_r16(q, p + 2); x.l = (int16_t)qd_r16(q, p + 4); x.b = (int16_t)qd_r16(q, p + 6); x.r = (int16_t)qd_r16(q, p + 8); }
    return x;
}
static int box_empty(box_t x) { return x.b <= x.t || x.r <= x.l; }
static void put_box(qd_t *q, uint32_t rgn, box_t x) { if (box_empty(x)) x.t = x.l = x.b = x.r = 0; set_rgn(q, rgn, x.t, x.l, x.b, x.r); }
static void f_SetEmptyRgn(qd_t *q) { set_rgn(q, A(0), 0, 0, 0, 0); }
static void f_SetRectRgn(qd_t *q) { box_t x = { (int16_t)A(2), (int16_t)A(1), (int16_t)A(4), (int16_t)A(3) }; put_box(q, A(0), x); }
static void f_RectRgn(qd_t *q)
{
    box_t x = { 0, 0, 0, 0 };
    if (A(1)) { x.t = (int16_t)qd_r16(q, A(1)); x.l = (int16_t)qd_r16(q, A(1) + 2); x.b = (int16_t)qd_r16(q, A(1) + 4); x.r = (int16_t)qd_r16(q, A(1) + 6); }
    put_box(q, A(0), x);
}
static void f_CopyRgn(qd_t *q) { put_box(q, A(1), rgn_box(q, A(0))); }
static void f_OffsetRgn(qd_t *q)
{
    box_t x = rgn_box(q, A(0));
    int dh = (int16_t)A(1), dv = (int16_t)A(2);
    if (!box_empty(x)) { x.l += dh; x.r += dh; x.t += dv; x.b += dv; put_box(q, A(0), x); }
}
static void f_InsetRgn(qd_t *q)
{
    box_t x = rgn_box(q, A(0));
    int dh = (int16_t)A(1), dv = (int16_t)A(2);
    x.l += dh; x.r -= dh; x.t += dv; x.b -= dv;
    put_box(q, A(0), x);
}
static void f_SectRgn(qd_t *q)
{
    box_t a = rgn_box(q, A(0)), b = rgn_box(q, A(1)), x;
    x.t = a.t > b.t ? a.t : b.t; x.l = a.l > b.l ? a.l : b.l; x.b = a.b < b.b ? a.b : b.b; x.r = a.r < b.r ? a.r : b.r;
    put_box(q, A(2), x);
}
static void f_UnionRgn(qd_t *q)
{
    box_t a = rgn_box(q, A(0)), b = rgn_box(q, A(1)), x;
    if (box_empty(a)) x = b;
    else if (box_empty(b)) x = a;
    else { x.t = a.t < b.t ? a.t : b.t; x.l = a.l < b.l ? a.l : b.l; x.b = a.b > b.b ? a.b : b.b; x.r = a.r > b.r ? a.r : b.r; }
    put_box(q, A(2), x);
}
static void f_DiffRgn(qd_t *q)
{
    /* a minus b: empty when b covers a, else a (the box cannot hold the notch) */
    box_t a = rgn_box(q, A(0)), b = rgn_box(q, A(1));
    if (!box_empty(b) && b.t <= a.t && b.l <= a.l && b.b >= a.b && b.r >= a.r) a.t = a.l = a.b = a.r = 0;
    put_box(q, A(2), a);
}
static void f_EmptyRgn(qd_t *q) { RET(box_empty(rgn_box(q, A(0)))); }
static void f_PtInRgn(qd_t *q)
{
    /* Point by value: v in the high half, h in the low half */
    int v = (int16_t)(A(0) >> 16), h = (int16_t)A(0);
    box_t x = rgn_box(q, A(1));
    if (getenv("QRX_DARWIN_TRACE_RGN")) fprintf(stderr, "qrx-darwin: PtInRgn %d,%d in %d,%d-%d,%d\n", h, v, x.l, x.t, x.r, x.b);
    RET(v >= x.t && v < x.b && h >= x.l && h < x.r);
}
static void f_CloseRgn(qd_t *q) { set_rgn(q, A(0), 0, 0, 0, 0); }
static void f_BitMapToRegion(qd_t *q)
{
    /* the bitmap's bounds (at 6 in a BitMap) */
    uint32_t bm = A(1);
    box_t x = { 0, 0, 0, 0 };
    if (bm) { x.t = (int16_t)qd_r16(q, bm + 6); x.l = (int16_t)qd_r16(q, bm + 8); x.b = (int16_t)qd_r16(q, bm + 10); x.r = (int16_t)qd_r16(q, bm + 12); }
    put_box(q, A(0), x);
    RET(0);
}
/* QDRegionToRects(rgn, dir, proc, userData): one rectangle, between the init and terminate messages */
static void f_NewRegionToRectsUPP(qd_t *q) { RET(A(0)); }
static void f_QDRegionToRects(qd_t *q)
{
    box_t x = rgn_box(q, A(0));
    uint32_t proc = A(2), ud = A(3);
    if (proc && !box_empty(x)) {
        uint32_t r = qd_malloc(q, 8);
        put_rect(q, r, x.t, x.l, x.b, x.r);
        /* kQDRegionToRectsMsgInit 1, Parse 2, Terminate 3 */
        for (uint32_t m = 1; m <= 3; m++) {
            uint32_t a1[4] = { m, A(0), r, ud };
            qd_call(q, proc, 4, a1);
        }
        qd_free(q, r);
    }
    RET(0);
}
static void screen_rgn(qd_t *q, uint32_t rgn)
{
    int w, h;
    qd_host_screen(&w, &h);
    set_rgn(q, rgn, 0, 0, h, w);
}
/* GetPortVisibleRegion(port, rgn): the port's rectangle (at 8 in our ports) */
static void f_GetPortVisibleRegion(qd_t *q)
{
    uint32_t p = deref(q, A(1));
    if (p && A(0)) memcpy(qd_ptr(q, p + 2), qd_ptr(q, A(0) + 8), 8);
    else screen_rgn(q, A(1));
    RET(A(1));
}
static uint32_t gray;
static void f_GetGrayRgn(qd_t *q)
{
    if (!gray) {
        gray = new_handle(q, 10);
        qd_w16(q, deref(q, gray), 10);
    }
    screen_rgn(q, gray);
    RET(gray);
}
static uint8_t clip[8];
static void f_GetClip(qd_t *q) { uint32_t p = deref(q, A(0)); if (p) memcpy(qd_ptr(q, p + 2), clip, 8); }
static void f_SetClip(qd_t *q) { uint32_t p = deref(q, A(0)); if (p) memcpy(clip, qd_ptr(q, p + 2), 8); }
static void f_ClipRect(qd_t *q) { if (A(0)) memcpy(clip, qd_ptr(q, A(0)), 8); }
/* Points by value: v in the high half, h in the low half */
static int16_t pv(uint32_t p) { return (int16_t)(p >> 16); }
static int16_t ph(uint32_t p) { return (int16_t)p; }
static void f_AddPt(qd_t *q)
{
    uint32_t d = A(1);
    qd_w16(q, d, (uint16_t)((int16_t)qd_r16(q, d) + pv(A(0))));
    qd_w16(q, d + 2, (uint16_t)((int16_t)qd_r16(q, d + 2) + ph(A(0))));
}
static void f_SubPt(qd_t *q)
{
    uint32_t d = A(1);
    qd_w16(q, d, (uint16_t)((int16_t)qd_r16(q, d) - pv(A(0))));
    qd_w16(q, d + 2, (uint16_t)((int16_t)qd_r16(q, d + 2) - ph(A(0))));
}
static void f_EqualPt(qd_t *q) { RET(A(0) == A(1)); }
static void f_EqualRect(qd_t *q) { RET(!memcmp(qd_ptr(q, A(0)), qd_ptr(q, A(1)), 8)); }
static void f_EmptyRect(qd_t *q)
{
    int16_t t = (int16_t)qd_r16(q, A(0)), l = (int16_t)qd_r16(q, A(0) + 2), b = (int16_t)qd_r16(q, A(0) + 4), r = (int16_t)qd_r16(q, A(0) + 6);
    RET(b <= t || r <= l);
}
static void f_PtInRect(qd_t *q)
{
    int16_t v = pv(A(0)), h = ph(A(0));
    uint32_t r = A(1);
    RET(v >= (int16_t)qd_r16(q, r) && h >= (int16_t)qd_r16(q, r + 2) && v < (int16_t)qd_r16(q, r + 4) && h < (int16_t)qd_r16(q, r + 6));
}
/* PinRect(const Rect *, Point) -> Point */
static void f_PinRect(qd_t *q)
{
    uint32_t r = A(0);
    int v = pv(A(1)), h = ph(A(1));
    int t = (int16_t)qd_r16(q, r), l = (int16_t)qd_r16(q, r + 2), b = (int16_t)qd_r16(q, r + 4) - 1, rr = (int16_t)qd_r16(q, r + 6) - 1;
    if (v < t) v = t;
    if (v > b) v = b;
    if (h < l) h = l;
    if (h > rr) h = rr;
    RET((uint32_t)(uint16_t)v << 16 | (uint16_t)h);
}
static void f_GetForeColor(qd_t *q) { if (A(0)) memset(qd_ptr(q, A(0)), 0, 6); }
static void f_GetBackColor(qd_t *q) { if (A(0)) memset(qd_ptr(q, A(0)), 0xFF, 6); }
static uint8_t pen[18] = { 0, 0, 0, 1, 0, 1, 0, 8, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
static void f_GetPenState(qd_t *q) { if (A(0)) memcpy(qd_ptr(q, A(0)), pen, 18); }
static void f_SetPenState(qd_t *q) { if (A(0)) memcpy(pen, qd_ptr(q, A(0)), 18); }
static void f_GetQDGlobalsArrow(qd_t *q) { if (A(0)) memset(qd_ptr(q, A(0)), 0, 68); RET(A(0)); }
static void f_GetQDGlobalsBlack(qd_t *q) { if (A(0)) memset(qd_ptr(q, A(0)), 0xFF, 8); RET(A(0)); }
static void f_SetPortBounds(qd_t *q) { if (A(0) && A(1)) memcpy(qd_ptr(q, A(0) + 8), qd_ptr(q, A(1)), 8); }
static void f_GetGlobalMouse(qd_t *q)
{
    int x, y, d;
    qd_host_mouse(&x, &y, &d);
    if (A(0)) { qd_w16(q, A(0), (uint16_t)y); qd_w16(q, A(0) + 2, (uint16_t)x); }
}
static void f_OpenCPicture(qd_t *q) { RET(new_handle(q, 16)); }
static void f_GetPicture(qd_t *q) { RET(qd_get_resource(q, FOURCC('P', 'I', 'C', 'T'), (int16_t)A(0))); }

/* SetPortWindowPort/SetPortDialogPort: through the toolbox's SetPort */
static void call_export(qd_t *q, const char *name, uint32_t a0)
{
    const qd_export_t *e = qd_lookup(name);
    if (!e || !e->fn) return;
    uint32_t saved = q->p.cpu.gpr[3];
    q->p.cpu.gpr[3] = a0;
    e->fn(q);
    (void)saved;
}
static void f_SetPortWindowPort(qd_t *q) { call_export(q, "_SetPort", qd_window_port(q, A(0))); }

/* ======== dialogs: DLOG (bounds @0, items 'DITL' id @18) and DITL resources ======== */
#define MAX_DLG 32
static struct { uint32_t win, ditl; int default_item, cancel_item; } dlgs[MAX_DLG];
static int dlg_index(uint32_t d) { for (int i = 0; i < MAX_DLG; i++) if (dlgs[i].win && dlgs[i].win == d) return i; return -1; }
/* GetNewDialog(id, storage, behind) */
static void f_GetNewDialog(qd_t *q)
{
    uint32_t h = qd_get_resource(q, FOURCC('D', 'L', 'O', 'G'), (int16_t)A(0));
    if (!h) { RET(0); return; }
    uint32_t p = deref(q, h);
    int t = (int16_t)qd_r16(q, p), l = (int16_t)qd_r16(q, p + 2), b = (int16_t)qd_r16(q, p + 4), r = (int16_t)qd_r16(q, p + 6);
    uint32_t w = qd_new_window(q, t, l, b, r);
    for (int i = 0; i < MAX_DLG; i++)
        if (!dlgs[i].win) {
            dlgs[i].win = w;
            dlgs[i].ditl = qd_get_resource(q, FOURCC('D', 'I', 'T', 'L'), (int16_t)qd_r16(q, p + 18));
            dlgs[i].default_item = 1;
            dlgs[i].cancel_item = 2;
            break;
        }
    if (getenv("QRX_DARWIN_TRACE_UI")) fprintf(stderr, "qrx-darwin: dialog %d\n", (int16_t)A(0));
    RET(w);
}
static void f_DisposeDialog(qd_t *q) { int i = dlg_index(A(0)); if (i >= 0) dlgs[i].win = 0; }
static void f_GetDialogWindow(qd_t *q) { RET(A(0)); }
static void f_SetDialogDefaultItem(qd_t *q) { int i = dlg_index(A(0)); if (i >= 0) dlgs[i].default_item = (int16_t)A(1); RET(noErr); }
static void f_SetDialogCancelItem(qd_t *q) { int i = dlg_index(A(0)); if (i >= 0) dlgs[i].cancel_item = (int16_t)A(1); RET(noErr); }
/* the DITL entry of an item: {placeholder 4, rect 8, type 1, length 1, data (even)} */
static uint32_t ditl_item(qd_t *q, uint32_t ditl, int item)
{
    uint32_t p = deref(q, ditl);
    if (!p || item < 1 || item > (int16_t)qd_r16(q, p) + 1) return 0;
    uint32_t e = p + 2;
    for (int i = 1; i < item; i++) {
        uint32_t len = *qd_ptr(q, e + 13);
        e += 14 + ((len + 1) & ~1u);
    }
    return e;
}
/* GetDialogItem(dialog, item, short *type, Handle *item, Rect *box) */
static void f_GetDialogItem(qd_t *q)
{
    int i = dlg_index(A(0));
    uint32_t e = i >= 0 ? ditl_item(q, dlgs[i].ditl, (int16_t)A(1)) : 0;
    if (A(2)) qd_w16(q, A(2), e ? *qd_ptr(q, e + 12) : 0);
    if (A(3)) qd_w32(q, A(3), e ? new_handle(q, 64) : 0);
    if (A(4)) { if (e) memcpy(qd_ptr(q, A(4)), qd_ptr(q, e + 4), 8); else memset(qd_ptr(q, A(4)), 0, 8); }
}
/* GetDialogItemAsControl(dialog, item, ControlRef *): a control the toolbox's control calls know */
static void f_GetDialogItemAsControl(qd_t *q)
{
    const qd_export_t *e = qd_lookup("_GetControlByID");
    uint32_t id = qd_malloc(q, 8);
    qd_w32(q, id, FOURCC('D', 'I', 'T', 'L'));
    qd_w32(q, id + 4, (uint32_t)(int16_t)A(1));
    uint32_t out = A(2);
    q->p.cpu.gpr[4] = id;
    q->p.cpu.gpr[5] = out;
    if (e && e->fn) e->fn(q);
    RET(noErr);
}
/* ModalDialog(filter, short *itemHit): answered like the nib dialogs (QRX_DARWIN_DIALOG=cancel) */
static void f_ModalDialog(qd_t *q)
{
    const char *d = getenv("QRX_DARWIN_DIALOG");
    int item = 1;
    for (int i = 0; i < MAX_DLG; i++)
        if (dlgs[i].win) item = d && !strcmp(d, "cancel") ? dlgs[i].cancel_item : dlgs[i].default_item;
    fprintf(stderr, "qrx-darwin: dialog answered with item %d\n", item);
    if (A(1)) qd_w16(q, A(1), (uint16_t)item);
}

/* ======== menus and windows: a full-screen game shows none ======== */
static void f_GetNewMBar(qd_t *q) { RET(new_handle(q, 16)); }
static void f_GetMenuItemCommandID(qd_t *q) { if (A(2)) qd_w32(q, A(2), 0); RET(noErr); }
static void f_GetControlPopupMenuHandle(qd_t *q) { RET(0x514D4E55u); }
/* FindWindow(Point, WindowRef *): inContent of the front window */
static void f_FindWindow(qd_t *q)
{
    const qd_export_t *e = qd_lookup("_FrontWindow");
    uint32_t out = A(1);
    if (e && e->fn) e->fn(q);
    uint32_t w = q->p.cpu.gpr[3];
    if (out) qd_w32(q, out, w);
    RET(w ? 3 : 0);
}
static void f_GetWindowKind(qd_t *q) { RET(8); }
static void f_GetWTitle(qd_t *q) { if (A(1)) *qd_ptr(q, A(1)) = 0; }
static void f_GetDblTime(qd_t *q) { RET(30); }

/* ======== CFM library lookup ======== */
/* GetSharedLibrary(libName, arch, options, CFragConnectionID *, Ptr *mainAddr, Str255 errMessage) */
static void f_GetSharedLibrary(qd_t *q)
{
    if (A(3)) qd_w32(q, A(3), 0x51434F4Eu);
    if (A(4)) qd_w32(q, A(4), 0);
    if (A(5)) *qd_ptr(q, A(5)) = 0;
    RET(noErr);
}
/* FindSymbol(connID, Str255 name, Ptr *symAddr, CFragSymbolClass *) */
static void f_FindSymbol(qd_t *q)
{
    const uint8_t *n = qd_ptr(q, A(1));
    char name[300];
    snprintf(name, sizeof name, "_%.*s", n[0], (const char *)n + 1);
    uint32_t tv = qd_pef_symbol(q, name);
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: FindSymbol %s -> %08x\n", name + 1, tv);
    if (!tv) { RET(cfragNoSymbolErr); return; }
    if (A(2)) qd_w32(q, A(2), tv);
    if (A(3)) *qd_ptr(q, A(3)) = 2;           /* kTVectorCFragSymbol */
    RET(noErr);
}

/* ======== queues: QHdr {qFlags 16, qHead @2, qTail @6}, elements linked at 0 ======== */
static void f_Enqueue(qd_t *q)
{
    uint32_t e = A(0), h = A(1);
    qd_w32(q, e, 0);
    uint32_t tail = qd_r32(q, h + 6);
    if (tail) qd_w32(q, tail, e); else qd_w32(q, h + 2, e);
    qd_w32(q, h + 6, e);
}
static void f_Dequeue(qd_t *q)
{
    uint32_t e = A(0), h = A(1), prev = 0, cur = qd_r32(q, h + 2);
    while (cur && cur != e) { prev = cur; cur = qd_r32(q, cur); }
    if (!cur) { RET(-1); return; }                   /* qErr */
    uint32_t next = qd_r32(q, cur);
    if (prev) qd_w32(q, prev, next); else qd_w32(q, h + 2, next);
    if (qd_r32(q, h + 6) == cur) qd_w32(q, h + 6, prev);
    RET(noErr);
}

/* ======== strings, text, dates, numbers ======== */
static void f_DebugStr(qd_t *q) { const uint8_t *p = qd_ptr(q, A(0)); fprintf(stderr, "qrx-darwin: DebugStr: %.*s\n", p[0], (const char *)p + 1); }
/* GetIndString(Str255, strListID, index): the index-th string of 'STR#' */
static void f_GetIndString(qd_t *q)
{
    uint32_t out = A(0), h = qd_get_resource(q, FOURCC('S', 'T', 'R', '#'), (int16_t)A(1));
    int index = (int16_t)A(2);
    *qd_ptr(q, out) = 0;
    uint32_t p = deref(q, h);
    if (!p || index < 1 || index > (int16_t)qd_r16(q, p)) return;
    uint32_t s = p + 2;
    for (int i = 1; i < index; i++) s += 1 + *qd_ptr(q, s);
    memcpy(qd_ptr(q, out), qd_ptr(q, s), 1 + *qd_ptr(q, s));
}
/* GetIntlResource(id): 'itl0' (numbers, time) and 'itl1' (day and month names) from the global locale
 * of QRX OS One; other ids are zero-filled. One handle per id, like the System file's resources. */
const qrx_syslocale_t *qd_sys_locale(void);
static char intl_char(const char *s, char dflt) { return s[0] && !(s[0] & 0x80) && !s[1] ? s[0] : dflt; }
static void f_GetIntlResource(qd_t *q)
{
    static uint32_t cache[8];
    int id = (int16_t)A(0);
    if (id >= 0 && id < 8 && cache[id]) { RET(cache[id]); return; }
    uint32_t h = new_handle(q, 512), p = deref(q, h);
    uint8_t *r = qd_ptr(q, p);
    memset(r, 0, 512);
    const qrx_syslocale_t *l = qd_sys_locale();
    if (id == 0) {                      /* Intl0Rec */
        int h24 = strstr(l->time_fmt, "%H") != NULL;
        r[0] = (uint8_t)intl_char(l->decimal, '.');
        r[1] = (uint8_t)intl_char(l->group, ',');
        r[2] = r[0] == ',' ? ';' : ',';                     /* list separator */
        r[3] = !strcmp(l->currency, "EUR") ? 0xDB : (uint8_t)intl_char(l->currency_sign, '$');   /* euro in MacRoman */
        r[6] = 0xA0;                                        /* currSymLead | currNegSym */
        const char *d = l->date_short;                      /* dateOrder: 0 mdy, 1 dmy, 2 ymd */
        const char *pd = strstr(d, "%d"), *pm = strstr(d, "%m"), *py = strstr(d, "%Y");
        if (!py) py = strstr(d, "%y");
        r[7] = py && pm && py < pm ? 2 : pd && pm && pd < pm ? 1 : 0;
        r[8] = 0x60;                                        /* century | monthLeadingZero... */
        r[9] = pd && pd[2] && pd[2] != '%' ? (uint8_t)pd[2] : '/';
        r[10] = h24 ? 0 : 255;                              /* timeCycle: 0 = 24 hours, 255 = 12 hours */
        r[11] = 0xE0;                                       /* leading zeros */
        memcpy(r + 12, "AM\0\0", 4);
        memcpy(r + 16, "PM\0\0", 4);
        r[20] = ':';
        r[29] = l->metric ? 255 : 0;
        r[30] = 0; r[31] = 0;
    } else if (id == 1) {               /* Intl1Rec: days[7] and months[12] as Str15 */
        static const char *days[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
        static const char *mons[12] = { "January", "February", "March", "April", "May", "June", "July", "August",
                                        "September", "October", "November", "December" };
        for (int i = 0; i < 7; i++) { r[i * 16] = (uint8_t)strlen(days[i]); memcpy(r + i * 16 + 1, days[i], strlen(days[i])); }
        for (int i = 0; i < 12; i++) { r[112 + i * 16] = (uint8_t)strlen(mons[i]); memcpy(r + 112 + i * 16 + 1, mons[i], strlen(mons[i])); }
        r[307] = 3;                                         /* abbrLen */
        memcpy(r + 312, ", ", 2);                           /* st1..st3: separators of the long date (4-byte fields) */
        memcpy(r + 316, " ", 1);
        memcpy(r + 320, ", ", 2);
    }
    if (id >= 0 && id < 8) cache[id] = h;
    RET(h);
}
static void f_CopyPascalStringToC(qd_t *q)
{
    uint8_t n = *qd_ptr(q, A(0));
    memmove(qd_ptr(q, A(1)), qd_ptr(q, A(0) + 1), n);
    *qd_ptr(q, A(1) + n) = 0;
}
/* c2pstrcpy(Str255 dst, const char *src), p2cstrcpy(char *dst, ConstStr255Param src) */
static void f_c2pstrcpy(qd_t *q)
{
    size_t n = strlen((const char *)qd_ptr(q, A(1)));
    if (n > 255) n = 255;
    memmove(qd_ptr(q, A(0) + 1), qd_ptr(q, A(1)), n);
    *qd_ptr(q, A(0)) = (uint8_t)n;
}
static void f_p2cstrcpy(qd_t *q)
{
    uint8_t n = *qd_ptr(q, A(1));
    memmove(qd_ptr(q, A(0)), qd_ptr(q, A(1) + 1), n);
    *qd_ptr(q, A(0) + n) = 0;
}
static void f_IdenticalString(qd_t *q)
{
    const uint8_t *a = qd_ptr(q, A(0)), *b = qd_ptr(q, A(1));
    RET(a[0] != b[0] || memcmp(a + 1, b + 1, a[0]) ? 1 : 0);
}
/* KeyTranslate(transData, keycode, UInt32 *state): the character of a US keyboard */
static void f_KeyTranslate(qd_t *q)
{
    static const char plain[128] = "asdfhgzxcv\0bqweryt123465=97-80]ou[ip\rlj'k;\\,/nm.\t `\b\0\033";
    static const char shift[128] = "ASDFHGZXCV\0BQWERYT!@#$^%+(&_*)}OU{IP\rLJ\"K:|<?NM>\t ~\b\0\033";
    uint16_t k = (uint16_t)A(1);
    int up = k & 0x80, sh = k & 0x200;
    k &= 0x7F;
    char c = k < 0x36 ? (sh ? shift[k] : plain[k]) : 0;
    RET(up ? 0 : (uint8_t)c);
}
static void put_date(qd_t *q, uint32_t d, time_t t, int long_rec)
{
    struct tm tm;
    localtime_r(&t, &tm);
    int16_t v[7] = { (int16_t)(tm.tm_year + 1900), (int16_t)(tm.tm_mon + 1), (int16_t)tm.tm_mday, (int16_t)tm.tm_hour,
                     (int16_t)tm.tm_min, (int16_t)tm.tm_sec, (int16_t)(tm.tm_wday + 1) };
    if (long_rec) {                                   /* LongDateRec: era, then the same, dayOfYear, weekOfYear */
        memset(qd_ptr(q, d), 0, 28);
        for (int i = 0; i < 7; i++) qd_w16(q, d + 2 + 2 * i, (uint16_t)v[i]);
        qd_w16(q, d + 16, (uint16_t)(tm.tm_yday + 1));
        qd_w16(q, d + 18, (uint16_t)(tm.tm_yday / 7 + 1));
    } else
        for (int i = 0; i < 7; i++) qd_w16(q, d + 2 * i, (uint16_t)v[i]);
}
static void f_SecondsToDate(qd_t *q) { put_date(q, A(1), (time_t)(A(0) - MAC_EPOCH), 0); }
static void f_GetTime(qd_t *q) { put_date(q, A(0), time(NULL), 0); }
/* LongSecondsToDate(const LongDateTime *, LongDateRec *) */
static void f_LongSecondsToDate(qd_t *q)
{
    int64_t s = (int64_t)((uint64_t)qd_r32(q, A(0)) << 32 | qd_r32(q, A(0) + 4));
    put_date(q, A(1), (time_t)(s - MAC_EPOCH), 1);
}
static void f_LongDateToSeconds(qd_t *q)
{
    uint32_t d = A(0);
    struct tm tm = { 0 };
    tm.tm_year = (int16_t)qd_r16(q, d + 2) - 1900;
    tm.tm_mon = (int16_t)qd_r16(q, d + 4) - 1;
    tm.tm_mday = (int16_t)qd_r16(q, d + 6);
    tm.tm_hour = (int16_t)qd_r16(q, d + 8);
    tm.tm_min = (int16_t)qd_r16(q, d + 10);
    tm.tm_sec = (int16_t)qd_r16(q, d + 12);
    tm.tm_isdst = -1;
    int64_t s = (int64_t)mktime(&tm) + MAC_EPOCH;
    qd_w32(q, A(1), (uint32_t)((uint64_t)s >> 32));
    qd_w32(q, A(1) + 4, (uint32_t)s);
}
static void f_ReadLocation(qd_t *q) { if (A(0)) memset(qd_ptr(q, A(0)), 0, 12); }
static void f_UpgradeScriptInfoToTextEncoding(qd_t *q) { if (A(4)) qd_w32(q, A(4), 0); RET(noErr); }
static void f_CreateTextToUnicodeInfoByEncoding(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0x51545531u); RET(noErr); }
/* ConvertFromTextToUnicode(info, srcLen, src, flags, offCount, offArray, offCountOut*, offArrayOut,
 *                          outLen (bytes), ByteCount *srcRead, ByteCount *uniLen, UniChar *out) */
static void f_ConvertFromTextToUnicode(qd_t *q)
{
    uint32_t len = A(1), src = A(2), cap = A(8) / 2, out = A(11);
    uint32_t n = len < cap ? len : cap;
    for (uint32_t i = 0; i < n; i++) qd_w16(q, out + 2 * i, *qd_ptr(q, src + i));   /* MacRoman: ASCII part */
    if (A(6)) qd_w32(q, A(6), 0);
    if (A(9)) qd_w32(q, A(9), n);
    if (A(10)) qd_w32(q, A(10), 2 * n);
    RET(noErr);
}
/* Unicode -> text: the info handle records whether the target is UTF-8 (0x55544638) or a Mac script
 * encoding (0x55545431, ASCII kept, the rest MacRoman where Latin-1 maps, else '?') */
static uint32_t u2t_info(uint32_t enc) { return (enc & 0xFFFF) == 0x0100 || (enc & 0xFFFF) == 0x0103 ? 0x55544638u : 0x55545431u; }
static void f_CreateUnicodeToTextInfoByEncoding(qd_t *q) { if (A(1)) qd_w32(q, A(1), u2t_info(A(0))); RET(noErr); }
static void f_CreateUnicodeToTextInfo(qd_t *q)   /* (ConstUnicodeMappingPtr {unicodeEncoding, otherEncoding, version}, info*) */
{
    if (A(1)) qd_w32(q, A(1), u2t_info(A(0) ? qd_r32(q, A(0) + 4) : 0));
    RET(noErr);
}
static int mac_roman_of(uint32_t c)
{
    static const uint16_t hi[128] = {   /* MacRoman 0x80..0xFF as Unicode */
        0xC4,0xC5,0xC7,0xC9,0xD1,0xD6,0xDC,0xE1,0xE0,0xE2,0xE4,0xE3,0xE5,0xE7,0xE9,0xE8,0xEA,0xEB,0xED,0xEC,0xEE,0xEF,0xF1,0xF3,0xF2,0xF4,0xF6,0xF5,0xFA,0xF9,0xFB,0xFC,
        0x2020,0xB0,0xA2,0xA3,0xA7,0x2022,0xB6,0xDF,0xAE,0xA9,0x2122,0xB4,0xA8,0x2260,0xC6,0xD8,0x221E,0xB1,0x2264,0x2265,0xA5,0xB5,0x2202,0x2211,0x220F,0x3C0,0x222B,0xAA,0xBA,0x3A9,0xE6,0xF8,
        0xBF,0xA1,0xAC,0x221A,0x192,0x2248,0x2206,0xAB,0xBB,0x2026,0xA0,0xC0,0xC3,0xD5,0x152,0x153,0x2013,0x2014,0x201C,0x201D,0x2018,0x2019,0xF7,0x25CA,0xFF,0x178,0x2044,0x20AC,0x2039,0x203A,0xFB01,0xFB02,
        0x2021,0xB7,0x201A,0x201E,0x2030,0xC2,0xCA,0xC1,0xCB,0xC8,0xCD,0xCE,0xCF,0xCC,0xD3,0xD4,0xF8FF,0xD2,0xDA,0xDB,0xD9,0x131,0x2C6,0x2DC,0xAF,0x2D8,0x2D9,0x2DA,0xB8,0x2DD,0x2DB,0x2C7 };
    if (c < 0x80) return (int)c;
    for (int i = 0; i < 128; i++) if (hi[i] == c) return 0x80 + i;
    return '?';
}
/* ConvertFromUnicodeToText(info, uniLen (bytes), uni, flags, offCount, offArray, offCountOut*, offArrayOut,
 *                          outLen, ByteCount *uniRead, ByteCount *outLenOut, out) */
static void f_ConvertFromUnicodeToText(qd_t *q)
{
    uint32_t info = A(0), n = A(1) / 2, src = A(2), cap = A(8), out = A(11), k = 0, i;
    int utf8 = info == 0x55544638u;
    for (i = 0; i < n; i++) {
        uint32_t c = qd_r16(q, src + 2 * i);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) {
            uint32_t d = qd_r16(q, src + 2 * i + 2);
            if (d >= 0xDC00 && d < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00); i++; }
        }
        uint8_t b[4];
        int m;
        if (!utf8) { b[0] = (uint8_t)mac_roman_of(c); m = 1; }
        else if (c < 0x80) { b[0] = (uint8_t)c; m = 1; }
        else if (c < 0x800) { b[0] = (uint8_t)(0xC0 | c >> 6); b[1] = (uint8_t)(0x80 | (c & 63)); m = 2; }
        else if (c < 0x10000) { b[0] = (uint8_t)(0xE0 | c >> 12); b[1] = (uint8_t)(0x80 | (c >> 6 & 63)); b[2] = (uint8_t)(0x80 | (c & 63)); m = 3; }
        else { b[0] = (uint8_t)(0xF0 | c >> 18); b[1] = (uint8_t)(0x80 | (c >> 12 & 63)); b[2] = (uint8_t)(0x80 | (c >> 6 & 63)); b[3] = (uint8_t)(0x80 | (c & 63)); m = 4; }
        if (k + (uint32_t)m > cap) break;
        for (int j = 0; j < m; j++) *qd_ptr(q, out + k + (uint32_t)j) = b[j];
        k += (uint32_t)m;
    }
    if (A(6)) qd_w32(q, A(6), 0);
    if (A(9)) qd_w32(q, A(9), 2 * i);
    if (A(10)) qd_w32(q, A(10), k);
    RET(i < n ? (uint32_t)-8762 : noErr);   /* kTECOutputBufferFullStatus */
}

/* SANE: decimal {sgn 8, unused 8, exp 16, sig {length 8, text[36]}} */
static void f_dec2num(qd_t *q)
{
    uint32_t d = A(0);
    char buf[64];
    int n = *qd_ptr(q, d + 4);
    if (n > 36) n = 36;
    memcpy(buf, qd_ptr(q, d + 5), n);
    buf[n] = 0;
    double v;
    if (buf[0] == 'N') v = NAN;
    else if (buf[0] == 'I') v = INFINITY;
    else v = strtod(buf, NULL) * pow(10, (int16_t)qd_r16(q, d + 2));
    if (*qd_ptr(q, d)) v = -v;
    qd_fret(q, v);
}
/* num2dec(const decform *, double x (f1, words 2-3), decimal *d (r6)) */
static void f_num2dec(qd_t *q)
{
    uint32_t f = A(0), d = A(3);
    double x = qd_farg(q, 0);
    int style = (int16_t)qd_r16(q, f), digits = (int16_t)qd_r16(q, f + 2);
    memset(qd_ptr(q, d), 0, 42);
    *qd_ptr(q, d) = signbit(x) ? 1 : 0;
    x = fabs(x);
    char buf[80];
    if (isnan(x)) { strcpy(buf, "N"); qd_w16(q, d + 2, 0); }
    else if (isinf(x)) { strcpy(buf, "I"); qd_w16(q, d + 2, 0); }
    else if (style == 1) {                            /* FIXEDDECIMAL: digits after the point */
        if (digits < 0) digits = 0;
        if (digits > 30) digits = 30;
        double s = round(x * pow(10, digits));
        snprintf(buf, sizeof buf, "%.0f", s);
        qd_w16(q, d + 2, (uint16_t)(-digits));
    } else {                                          /* FLOATDECIMAL: significant digits */
        if (digits < 1) digits = 1;
        if (digits > 19) digits = 19;
        if (x == 0) { strcpy(buf, "0"); qd_w16(q, d + 2, 0); }
        else {
            int e = (int)floor(log10(x)) - digits + 1;
            double s = round(x / pow(10, e));
            snprintf(buf, sizeof buf, "%.0f", s);
            qd_w16(q, d + 2, (uint16_t)e);
        }
    }
    size_t n = strlen(buf);
    if (n > 36) n = 36;
    *qd_ptr(q, d + 4) = (uint8_t)n;
    memcpy(qd_ptr(q, d + 5), buf, n);
}
static void f_nan(qd_t *q) { qd_fret(q, NAN); }
/* __fpclassifyf(float): FP_NAN 1, FP_INFINITE 2, FP_ZERO 3, FP_NORMAL 4, FP_SUBNORMAL 5 */
static void f___fpclassifyf(qd_t *q)
{
    float x = (float)qd_farg(q, 0);
    int c = fpclassify(x);
    RET(c == FP_NAN ? 1 : c == FP_INFINITE ? 2 : c == FP_ZERO ? 3 : c == FP_SUBNORMAL ? 5 : 4);
}

/* ======== memory, processes, resources, misc ======== */
/* MPAllocateAligned(size, alignment (log2), options) */
static void f_MPAllocateAligned(qd_t *q)
{
    uint32_t al = 1u << (A(1) > 12 ? 12 : A(1));
    uint32_t raw = qd_malloc(q, A(0) + al + 4);
    if (!raw) { RET(0); return; }
    uint32_t p = (raw + 4 + al - 1) & ~(al - 1);
    if (A(2) & 1) memset(qd_ptr(q, p), 0, A(0));      /* kMPAllocateClearMask */
    RET(p);
}
static void f_SetPtrSize(qd_t *q) { (void)q; }
static int16_t unique_id = 1000;
static void f_Unique1ID(qd_t *q) { RET((uint16_t)unique_id++); }
/* GetNextProcess(ProcessSerialNumber *): only this one */
static void f_GetNextProcess(qd_t *q)
{
    uint32_t p = A(0);
    if (!qd_r32(q, p) && !qd_r32(q, p + 4)) { qd_w32(q, p + 4, 2); RET(noErr); return; }
    qd_w32(q, p, 0); qd_w32(q, p + 4, 0);
    RET(procNotFound);
}
/* NumVersion is an aggregate: the PowerPC ABI returns it through a hidden pointer in r3 */
static void f_SndSoundManagerVersion(qd_t *q) { if (A(0)) qd_w32(q, A(0), 0x03600000u); RET(A(0)); }
/* TestDeviceAttribute(gd, attribute): main screen, screen device, active */
static void f_TestDeviceAttribute(qd_t *q) { int a = (int16_t)A(1); RET(a == 0 || a == 11 || a == 13 || a == 15); }
static void f_ConvertEventRefToEventRecord(qd_t *q) { if (A(1)) memset(qd_ptr(q, A(1)), 0, 16); RET(0); }
static void f_GetMovieBox(qd_t *q) { if (A(1)) put_rect(q, A(1), 0, 0, 480, 640); }
static void f_AEGetParamDesc(qd_t *q) { RET(errAEDescNotFound); }
static void f_CreateCGContextForPort(qd_t *q) { RET(paramErr); }
/* renderers: one accelerated renderer (a Radeon 9700 class card with 128 MB) on every screen */
static void f_aglQueryRendererInfo(qd_t *q) { RET(0x52454E44u); }
/* aglDescribeRenderer(rend, prop, GLint *value) */
static void f_aglDescribeRenderer(qd_t *q)
{
    int32_t v = 0;
    if (A(0) != 0x52454E44u) { RET(0); return; }
    switch (A(1)) {
    case 70: v = 0x00021C00; break;            /* AGL_RENDERER_ID: ATI Radeon 9700 */
    case 72: case 73: case 76: case 78: case 80: case 83: v = 1; break;
        /* NO_RECOVERY, ACCELERATED, BACKING_STORE, MP_SAFE, WINDOW, COMPLIANT */
    case 81: v = 1; break;                     /* AGL_MULTISCREEN */
    case 100: v = 0x3; break;                  /* AGL_BUFFER_MODES: single, double */
    case 101: case 102: v = 0; break;          /* AGL_MIN_LEVEL, AGL_MAX_LEVEL */
    case 103: v = 0x00FFFFFF; break;           /* AGL_COLOR_MODES: all packed formats */
    case 104: v = 0x00FFFFFF; break;           /* AGL_ACCUM_MODES */
    case 105: v = 0x1C01; break;               /* AGL_DEPTH_MODES: 0, 16, 24, 32 bits */
    case 106: v = 0x81; break;                 /* AGL_STENCIL_MODES: 0, 8 bits */
    case 107: v = 2; break;                    /* AGL_MAX_AUX_BUFFERS */
    case 120: case 121: v = 128 << 20; break;  /* AGL_VIDEO_MEMORY, AGL_TEXTURE_MEMORY */
    case 128: v = 1; break;                    /* AGL_RENDERER_COUNT */
    default: v = 0; break;
    }
    if (A(2)) qd_w32(q, A(2), (uint32_t)v);
    RET(1);
}

#define X(n) { "_" #n, f_##n }
#define U(n) { "_" #n, upp }
#define D(n) { "_" #n, noop }
#define Z(n) { "_" #n, ret0 }
const qd_export_t qd_classic[] = {
    /* Thread Manager */
    X(NewThread), X(GetCurrentThread), X(YieldToThread), X(DisposeThread), X(SetThreadState),
    { "_SetThreadStateEndCritical", f_SetThreadState }, Z(ThreadBeginCritical), Z(ThreadEndCritical),
    X(SetThreadSwitcher), Z(SetThreadTerminator), X(GetThreadCurrentTaskRef), X(GetThreadStateGivenTaskRef),
    X(SetThreadReadyGivenTaskRef), U(NewThreadEntryUPP), U(NewThreadSwitchUPP), D(DisposeThreadEntryUPP),
    /* Time Manager */
    X(InsTime), X(RmvTime), X(PrimeTime), U(NewTimerUPP), D(DisposeTimerUPP),
    /* Display Manager */
    X(DMGetFirstScreenDevice), X(DMGetNextScreenDevice), X(DMGetDisplayIDByGDevice), X(DMNewDisplayModeList),
    X(DMGetIndexedDisplayModeFromList), X(DMGetDisplayMode), X(DMSetDisplayMode), X(DMBeginConfigureDisplays),
    Z(DMEndConfigureDisplays), Z(DMDisposeList), X(DMGetNameByAVID), { "_DMGetDeskRegion", f_GetGrayRgn },
    U(NewDMDisplayModeListIteratorUPP), D(DisposeDMDisplayModeListIteratorUPP),
    /* QuickDraw */
    X(SetEmptyRgn), X(SetRectRgn), X(RectRgn), X(CopyRgn), X(OffsetRgn), X(InsetRgn), X(SectRgn), X(UnionRgn), X(DiffRgn),
    X(EmptyRgn), X(PtInRgn), D(OpenRgn), X(CloseRgn), X(BitMapToRegion), X(QDRegionToRects), D(PaintRgn),
    { "_NewRegionToRectsUPP", f_NewRegionToRectsUPP }, D(DisposeRegionToRectsUPP),
    X(NewRgn), D(DisposeRgn), X(GetRegionBounds), X(GetPortVisibleRegion), X(GetGrayRgn), X(GetClip), X(SetClip),
    X(ClipRect), X(AddPt), X(SubPt), X(EqualPt), X(EqualRect), X(EmptyRect), X(PtInRect), X(PinRect), D(LocalToGlobal),
    D(GlobalToLocal), X(GetForeColor), X(GetBackColor), X(GetPenState), X(SetPenState), D(FillRect),
    X(GetQDGlobalsArrow), X(GetQDGlobalsBlack), D(SetQDGlobalsRandomSeed), X(SetPortBounds), X(GetGlobalMouse),
    X(OpenCPicture), D(ClosePicture), D(KillPicture), D(DrawPicture), X(GetPicture),
    X(SetPortWindowPort), { "_SetPortDialogPort", f_SetPortWindowPort },
    /* dialogs */
    X(GetNewDialog), X(DisposeDialog), X(GetDialogWindow), X(SetDialogDefaultItem), X(SetDialogCancelItem),
    X(GetDialogItem), X(GetDialogItemAsControl), X(ModalDialog), Z(IsDialogEvent), Z(DialogSelect),
    /* menus, windows, controls */
    X(GetNewMBar), D(SetMenuBar), Z(MenuSelect), Z(MenuKey), D(InsertMenuItem), Z(HiliteMenu), { "_IsMenuItemEnabled", ret1 },
    X(GetMenuItemCommandID), Z(SetMenuItemData), Z(CopyMenuItemData), X(GetControlPopupMenuHandle),
    D(HiliteControl), { "_IsControlActive", ret1 }, Z(GetControlOwner), Z(GetControlCommandID), D(SetControlAction),
    Z(AutoEmbedControl), U(NewControlActionUPP), D(DisposeControlActionUPP),
    U(NewControlUserPaneActivateUPP), U(NewControlUserPaneBackgroundUPP), U(NewControlUserPaneFocusUPP),
    U(NewControlUserPaneHitTestUPP), U(NewControlUserPaneIdleUPP), U(NewControlUserPaneKeyDownUPP),
    U(NewControlUserPaneTrackingUPP), U(NewControlUserPaneDrawUPP), D(DisposeControlUserPaneActivateUPP),
    D(DisposeControlUserPaneBackgroundUPP), D(DisposeControlUserPaneFocusUPP), D(DisposeControlUserPaneIdleUPP),
    D(DisposeControlUserPaneKeyDownUPP), D(DisposeControlUserPaneTrackingUPP), D(DisposeControlUserPaneDrawUPP),
    X(FindWindow), D(DragWindow), Z(TrackBox), Z(TrackGoAway), D(ZoomWindow), D(SendBehind), Z(GetNextWindow),
    X(GetWindowKind), D(SetWindowKind), X(GetWTitle), Z(SetWindowContentColor), Z(SetWindowProxyCreatorAndType),
    Z(CheckUpdate), X(GetDblTime), U(NewIOCompletionUPP), D(DisposeIOCompletionUPP),
    /* CFM */
    X(GetSharedLibrary), X(FindSymbol), Z(CloseConnection),
    /* utilities */
    X(Enqueue), X(Dequeue), X(DebugStr), X(GetIndString), X(GetIntlResource), Z(IntlScript), X(KeyTranslate),
    X(CopyPascalStringToC), X(c2pstrcpy), X(p2cstrcpy), X(IdenticalString), X(SecondsToDate), X(GetTime),
    X(LongSecondsToDate), X(LongDateToSeconds), X(ReadLocation), X(UpgradeScriptInfoToTextEncoding),
    X(CreateTextToUnicodeInfoByEncoding), X(ConvertFromTextToUnicode), Z(DisposeTextToUnicodeInfo),
    X(CreateUnicodeToTextInfoByEncoding), X(CreateUnicodeToTextInfo), X(ConvertFromUnicodeToText), Z(DisposeUnicodeToTextInfo),
    X(dec2num), X(num2dec), X(nan), X(__fpclassifyf), X(MPAllocateAligned), D(MPFree), D(MoreMasterPointers),
    X(SetPtrSize), X(Unique1ID), D(AddResource), D(RemoveResource), D(WriteResource), X(GetNextProcess),
    Z(WakeUpProcess), { "_LaunchApplication", f_AEGetParamDesc }, Z(LSOpenFSRef), X(SndSoundManagerVersion),
    X(TestDeviceAttribute), X(ConvertEventRefToEventRecord), Z(RemoveEventTypesFromHandler),
    X(GetMovieBox), D(SetMovieBox), D(GoToEndOfMovie), D(SetMovieActiveSegment), X(CreateCGContextForPort),
    /* Apple Events: none arrive, none go out */
    { "_AECreateAppleEvent", f_AEGetParamDesc }, Z(AEPutParamPtr), Z(AESend), X(AEGetParamDesc),
    { "_AEGetAttributePtr", f_AEGetParamDesc }, Z(AEProcessAppleEvent),
    /* AGL renderer info */
    X(aglDescribeRenderer), Z(aglNextRendererInfo), X(aglQueryRendererInfo),
    { NULL, NULL },
};
