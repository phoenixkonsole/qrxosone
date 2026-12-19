/* QRXDarwin: the rest of the Carbon toolbox natively on the host - Carbon Event Manager (events
 * from the SDL window, handlers, timers, modal loops), windows/controls/nibs as far as games need
 * them, QuickDraw offscreen worlds and CopyBits, QuickTime graphics importers (JPEG/PNG/GIF/BMP via
 * stb_image, TIFF natively) and movies (timed, sound through qd_sound.c), CoreGraphics display modes,
 * time, Gestalt and the Process Manager. */
#define _GNU_SOURCE
#include "qd.h"

#include <errno.h>
#include <iconv.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO_DEPRECATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#include "third_party/stb_image.h"

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

enum { noErr = 0, paramErr = -50, memFullErr = -108, fnfErr = -43, userCanceledErr = -128,
       eventLoopTimedOutErr = -9875, eventNotHandledErr = -9874, eventParameterNotFoundErr = -9870,
       errUnknownControl = -30584, gestaltUndefSelectorErr = -5551, couldNotResolveDataRef = -2000 };

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static double boot_s;
static void noop(qd_t *q) { (void)q; }
static void ret0(qd_t *q) { RET(0); }
static void f_ret_arg0(qd_t *q) { RET(A(0)); }
static void ret1(qd_t *q) { RET(1); }

/* ======== time ======== */
static void f_TickCount(qd_t *q) { RET((uint32_t)((now_s() - boot_s) * 60.0)); }
static void f_GetDateTime(qd_t *q) { if (A(0)) qd_w32(q, A(0), (uint32_t)(time(NULL) + 2082844800u)); }
static void put64(qd_t *q, uint32_t a, uint64_t v) { qd_w32(q, a, (uint32_t)(v >> 32)); qd_w32(q, a + 4, (uint32_t)v); }
/* AbsoluteTime is nanoseconds here; struct results come back through r3 */
static void f_UpTime(qd_t *q)
{
    uint64_t t = now_ns();
    if (getenv("QRX_DARWIN_DEBUG_TIME")) fprintf(stderr, "[up %llu lr %08x]\n", (unsigned long long)t, q->p.cpu.lr);
    put64(q, A(0), t);
}
static void f_Microseconds(qd_t *q) { put64(q, A(0), now_ns() / 1000); }
static void f_AbsoluteToNanoseconds(qd_t *q)
{
    if (getenv("QRX_DARWIN_DEBUG_TIME")) fprintf(stderr, "[ns %u]\n", A(2));
    put64(q, A(0), (uint64_t)A(1) << 32 | A(2));
}
static void f_NanosecondsToAbsolute(qd_t *q) { put64(q, A(0), (uint64_t)A(1) << 32 | A(2)); }
static void f_AbsoluteToDuration(qd_t *q)
{
    uint64_t ns = (uint64_t)A(0) << 32 | A(1);
    RET(ns / 1000000);   /* milliseconds (positive Duration) */
}
static int64_t duration_ns(int32_t d) { return d >= 0 ? (int64_t)d * 1000000 : (int64_t)-d * 1000; }
static void f_AddDurationToAbsolute(qd_t *q)
{
    uint64_t t = (uint64_t)A(2) << 32 | A(3);
    put64(q, A(0), t + duration_ns((int32_t)A(1)));
}
static void f_SubAbsoluteFromAbsolute(qd_t *q)
{
    uint64_t a = (uint64_t)A(1) << 32 | A(2), b = (uint64_t)A(3) << 32 | A(4);
    put64(q, A(0), a - b);
}
static void f_MPDelayUntil(qd_t *q)
{
    uint64_t t = (uint64_t)qd_r32(q, A(0)) << 32 | qd_r32(q, A(0) + 4), n = now_ns();
    qd_yield(q, t > n && t - n < 5000000000ull ? (t - n) / 1e9 : 0);
    RET(0);
}
static void f_Delay(qd_t *q)
{
    qd_yield(q, A(0) / 60.0);
    if (A(1)) qd_w32(q, A(1), (uint32_t)((now_s() - boot_s) * 60.0));
}

/* ======== Gestalt, processes ======== */
static void f_Gestalt(qd_t *q)
{
    uint32_t sel = A(0), v;
    if (getenv("QRX_DARWIN_TRACE_UI"))
        fprintf(stderr, "qrx-darwin: Gestalt('%c%c%c%c')\n", sel >> 24, sel >> 16 & 255, sel >> 8 & 255, sel & 255);
    switch (sel) {
    case FOURCC('s', 'y', 's', 'v'): v = 0x1058; break;          /* the last PowerPC Mac OS X */
    case FOURCC('s', 'y', 's', '1'): v = 10; break;
    case FOURCC('s', 'y', 's', '2'): v = 5; break;
    case FOURCC('s', 'y', 's', '3'): v = 8; break;
    case FOURCC('s', 'y', 's', 'a'): v = 2; break;               /* gestaltPowerPC */
    case FOURCC('c', 'p', 'u', 't'): v = 0x0110; break;          /* gestaltCPUG47450 */
    case FOURCC('p', 'p', 'c', 'f'): v = 0; break;               /* no AltiVec claimed */
    case FOURCC('r', 'a', 'm', ' '): case FOURCC('p', 'r', 'a', 'm'): case FOURCC('l', 'r', 'a', 'm'): v = 512u << 20; break;
    case FOURCC('q', 't', 'i', 'm'): v = 0x07600000; break;
    case FOURCC('m', 'a', 'c', 'h'): v = 406; break;
    case FOURCC('p', 'c', 'l', 'k'): case FOURCC('c', 'l', 'k', 'p'): v = 1000; break;
    case FOURCC('s', 'n', 'd', ' '): v = 0x3F00; break;
    case FOURCC('o', 'g', 'l', ' '): v = 1; break;
    case FOURCC('a', 'p', 'p', 'r'): v = 0x7F; break;
    case FOURCC('m', 'e', 'n', 'u'): v = 1; break;
    case FOURCC('c', 'b', 'o', 'n'): v = 0x0170; break;         /* gestaltCarbonVersion */
    default:
        RET(gestaltUndefSelectorErr);
        return;
    }
    if (A(1)) qd_w32(q, A(1), v);
    RET(noErr);
}
static void f_GetCurrentProcess(qd_t *q) { if (A(0)) { qd_w32(q, A(0), 0); qd_w32(q, A(0) + 4, 2); } RET(0); }
static void f_SameProcess(qd_t *q)
{
    int same = qd_r32(q, A(0)) == qd_r32(q, A(1)) && qd_r32(q, A(0) + 4) == qd_r32(q, A(1) + 4);
    if (A(2)) *qd_ptr(q, A(2)) = (uint8_t)same;
    RET(0);
}
static void f_GetProcessInformation(qd_t *q)
{
    uint32_t info = A(1);
    if (info) {
        uint32_t len = qd_r32(q, info);
        uint32_t name = qd_r32(q, info + 4), spec = len >= 60 ? qd_r32(q, info + 56) : 0;
        memset(qd_ptr(q, info + 4 + 4), 0, len > 8 ? len - 8 : 0);
        if (spec) qd_w32(q, info + 56, spec);
        if (name) { *qd_ptr(q, name) = 4; memcpy(qd_ptr(q, name + 1), "Game", 4); }
        qd_w32(q, info + 8 + 8, FOURCC('A', 'P', 'P', 'L'));    /* processType */
        if (len >= 60 && qd_r32(q, info + 56) && q->exe_path)      /* processAppSpec: the executable */
            qd_make_fsspec(q, qd_r32(q, info + 56), q->exe_path);
    }
    RET(0);
}
/* the program's name: its executable's file name */
static const char *proc_name(qd_t *q)
{
    const char *p = q->exe_path ? strrchr(q->exe_path, '/') : NULL;
    return p ? p + 1 : q->exe_path ? q->exe_path : "Application";
}
/* CopyProcessName(const ProcessSerialNumber *, CFStringRef *) */
static void f_CopyProcessName(qd_t *q) { if (A(1)) qd_w32(q, A(1), qd_cf_string(q, proc_name(q))); RET(0); }
/* ProcessInformationCopyDictionary(psn, infoToReturn): name, executable, PSN parts */
static void f_ProcessInformationCopyDictionary(qd_t *q)
{
    uint32_t d = qd_cf_dict(q);
    qd_cf_dict_set(q, d, qd_cf_string(q, "CFBundleName"), qd_cf_string(q, proc_name(q)));
    if (q->exe_path) qd_cf_dict_set(q, d, qd_cf_string(q, "CFBundleExecutable"), qd_cf_string(q, q->exe_path));
    qd_cf_dict_set(q, d, qd_cf_string(q, "PSN"), qd_cf_number(q, 2));
    qd_cf_dict_set(q, d, qd_cf_string(q, "pid"), qd_cf_number(q, (double)getpid()));
    RET(d);
}
static void f_ExitToShell(qd_t *q)
{
    /* QRX_DARWIN_EXIT_STACK: list saved return addresses in the stale stack below r1
       (frames of calls that already returned) to see which path ended the program */
    if (getenv("QRX_DARWIN_EXIT_STACK")) {
        uint32_t sp = q->p.cpu.gpr[1];
        for (uint32_t a = sp - 0x8000; a < sp + 0x400; a += 4) {
            uint32_t v = qd_r32(q, a);
            if (v < 0x1000 || v >= 0x10000000 || (v & 3)) continue;
            uint32_t ins = qd_r32(q, v - 4);
            if ((ins & 0xFC000003u) == 0x48000001u || ins == 0x4E800421u || ins == 0x4E800021u)
                fprintf(stderr, "qrx-darwin: exit stack %08x (sp%+d): ret %08x\n", a, (int)(a - sp), v);
        }
    }
    qd_exit(q, 0);
}

/* ======== Carbon events ======== */
#define EV_MAGIC FOURCC('Q', 'D', 'E', 'V')
enum { EV_CLASS = 4, EV_KIND = 8, EV_KCOD = 12, EV_KCHR = 16, EV_KMOD = 20, EV_MX = 24, EV_MY = 28, EV_CMD = 32,
       EV_WIN = 36, EV_TIME = 40, EV_TARGET = 48, EV_SIZE = 64 };
#define APP_TARGET 0x51544150u
#define DISPATCHER_TARGET 0x51544453u
#define MAIN_QUEUE 0x5154514Du
#define MAIN_LOOP 0x51544C50u

static uint32_t new_event(qd_t *q, uint32_t cls, uint32_t kind)
{
    uint32_t e = qd_malloc(q, EV_SIZE);
    memset(qd_ptr(q, e), 0, EV_SIZE);
    qd_w32(q, e, EV_MAGIC);
    qd_w32(q, e + EV_CLASS, cls);
    qd_w32(q, e + EV_KIND, kind);
    double t = now_s() - boot_s;
    uint64_t b;
    memcpy(&b, &t, 8);
    put64(q, e + EV_TIME, b);
    return e;
}
static int is_event(qd_t *q, uint32_t e) { return e && qd_r32(q, e) == EV_MAGIC; }

/* posted events (commands, quit) */
#define PQ 64
static uint32_t posted[PQ];
static int posted_n;
static void post_event(uint32_t e) { if (posted_n < PQ) posted[posted_n++] = e; }
/* Apple events (see below) */
#define MAX_AE 8
static struct { uint32_t cls, id, upp, refcon; } ae_handlers[64];
static int n_ae_handlers;
static struct { uint32_t cls, id; int posted, done; double resend_at; char text[1024]; } ae_queue[MAX_AE];
static int n_ae_queue;
static uint32_t ae_run(qd_t *q, int k);
static void ae_post_ready(qd_t *q);

typedef struct { uint32_t target, upp, userdata, ref; int n; uint32_t types[32][2]; } handler_t;
#define MAX_HANDLERS 256
static handler_t handlers[MAX_HANDLERS];
static int nhandlers;

typedef struct { int used; uint32_t upp, userdata, ref; double next, interval; } timer_t_;
#define MAX_TIMERS 64
static timer_t_ timers[MAX_TIMERS];

static void fire_timers(qd_t *q)
{
    qd_net_pump(q);                    /* CFSocket and run loop source callbacks, as from the main run loop */
    double t = now_s();
    for (int i = 0; i < MAX_TIMERS; i++) {
        timer_t_ *tm = &timers[i];
        if (!tm->used || tm->next > t)
            continue;
        if (tm->interval > 0) {
            tm->next += tm->interval;
            if (tm->next < t) tm->next = t + tm->interval;
        } else {
            tm->next = 1e300;
        }
        uint32_t args[2] = { tm->ref, tm->userdata };
        qd_call(q, tm->upp, 2, args);
    }
}

/* mouse events, for programs that handle them (Carbon 'mous' handlers): down 1, up 2, moved 5, dragged 6,
 * sent to the window under the mouse (or the one the button went down in) */
static uint32_t window_at(qd_t *q, int x, int y, int *part);
static uint32_t key_focus_window(qd_t *q);
static uint32_t ev_mods(void);
static int appkit_mouse;
extern void (*qd_appkit_menu_hook)(qd_t *q, uint32_t cmd, uint32_t menu, int index);
int qd_objc_is_object(qd_t *q, uint32_t o);
extern void (*qd_appkit_menu_open_hook)(qd_t *q, uint32_t menu);
static void get_rect(qd_t *q, uint32_t a, int *t, int *l, int *b, int *r);
static int title_height(qd_t *q, uint32_t w);
static void select_window(qd_t *q, uint32_t w);
static int wants_mouse(void)
{
    static int n = -1, seen;
    if (n == nhandlers) return seen;
    n = nhandlers; seen = 0;
    for (int i = 0; i < nhandlers && !seen; i++)
        for (int k = 0; k < handlers[i].n; k++)
            if (handlers[i].upp && handlers[i].types[k][0] == FOURCC('m', 'o', 'u', 's')) { seen = 1; break; }
    return seen;
}
static uint32_t mouse_event(qd_t *q)
{
    static int px = -1, py = -1, pdown;
    static uint32_t grab;
    static double last_click;
    static int clicks;
    int x, y, d;
    qd_host_mouse(&x, &y, &d);
    if (x != px || y != py || d != pdown) {             /* the menu bar and open menus come first */
        uint32_t mc, mm;
        int mi, r = qd_host_menu_mouse(q, x, y, d, d != pdown, &mc, &mm, &mi);
        if (r) {
            px = x; py = y; pdown = d;
            if (r == 2) qd_send_menu_command(q, mc, mm, mi, 0);
            return 0;
        }
    }
    if ((!wants_mouse() && !appkit_mouse) || (x == px && y == py && d == pdown)) return 0;
    uint32_t kind = d != pdown ? (d ? 1 : 2) : (d ? 6 : 5);
    int part = 0;
    uint32_t w = window_at(q, x, y, &part);
    if (kind == 1) {
        grab = w;
        double t = now_s();
        clicks = t - last_click < 0.4 && abs(x - px) < 4 && abs(y - py) < 4 ? clicks + 1 : 1;
        last_click = t;
        if (w) select_window(q, w);
    }
    if ((kind == 2 || kind == 6) && grab) w = grab;
    if (kind == 2) grab = 0;
    px = x; py = y; pdown = d;
    uint32_t e = new_event(q, FOURCC('m', 'o', 'u', 's'), kind);
    qd_w32(q, e + EV_MX, (uint32_t)x);
    qd_w32(q, e + EV_MY, (uint32_t)y);
    qd_w32(q, e + EV_KMOD, ev_mods() & ~0x80u);
    qd_w32(q, e + EV_KCOD, (uint32_t)(kind == 1 || kind == 2 ? clicks : 0));
    qd_w32(q, e + EV_KCHR, (uint32_t)part);
    qd_w32(q, e + EV_WIN, w);
    if (w) qd_w32(q, e + EV_TARGET, w ^ 0x80000000u);
    return e;
}

/* the next event from the window or the posted queue, or 0 */
static uint32_t next_event(qd_t *q)
{
    qd_host_pump(q);
    if (n_ae_queue) ae_post_ready(q);
    if (posted_n) {
        uint32_t e = posted[0];
        memmove(posted, posted + 1, --posted_n * sizeof *posted);
        return e;
    }
    if (qd_host_quit_requested()) {
        static int sent;
        if (!sent++) {
            uint32_t e = new_event(q, FOURCC('a', 'p', 'p', 'l'), 3);   /* kEventAppQuit */
            return e;
        }
    }
    int down, code, ch;
    if (qd_host_next_key(&down, &code, &ch)) {
        uint32_t e = new_event(q, FOURCC('k', 'e', 'y', 'b'), down ? 1 : 3);   /* raw key down / up */
        qd_w32(q, e + EV_KCOD, (uint32_t)code);
        qd_w32(q, e + EV_KCHR, (uint32_t)ch);
        qd_w32(q, e + EV_KMOD, (ev_mods() & ~0x1B80u) | qd_host_key_mods());
        uint32_t fw = key_focus_window(q);
        if (fw) qd_w32(q, e + EV_TARGET, fw ^ 0x80000000u);
        return e;
    }
    return mouse_event(q);
}

/* ReceiveNextEvent(numTypes, list, EventTimeout (double), pullEvent, EventRef *out) */
static void f_ReceiveNextEvent(qd_t *q)
{
    double timeout = qd_farg(q, 0);
    uint32_t out = A(5);
    double end = now_s() + (timeout > 0 ? (timeout > 0.05 ? 0.05 : timeout) : 0);
    for (;;) {
        fire_timers(q);
        uint32_t e = next_event(q);
        if (e) {
            if (out) qd_w32(q, out, e);
            RET(noErr);
            return;
        }
        if (q->exited || now_s() >= end)
            break;
        qd_yield(q, 0.002);
    }
    RET(eventLoopTimedOutErr);
}
static void f_GetEventDispatcherTarget(qd_t *q) { RET(DISPATCHER_TARGET); }
static void f_GetApplicationEventTarget(qd_t *q) { RET(APP_TARGET); }
static void f_GetWindowEventTarget(qd_t *q) { RET(A(0) ^ 0x80000000u); }
static void f_GetControlEventTarget(qd_t *q) { RET(A(0) ^ 0x40000000u); }
static void f_GetMenuEventTarget(qd_t *q) { RET(A(0) ^ 0x20000000u); }
static void f_GetCurrentEventLoop(qd_t *q) { RET(MAIN_LOOP); }
static void f_GetMainEventLoop(qd_t *q) { RET(MAIN_LOOP); }
static void f_GetMainEventQueue(qd_t *q) { RET(MAIN_QUEUE); }
static void f_GetEventClass(qd_t *q) { RET(is_event(q, A(0)) ? qd_r32(q, A(0) + EV_CLASS) : 0); }
static void f_GetEventKind(qd_t *q) { RET(is_event(q, A(0)) ? qd_r32(q, A(0) + EV_KIND) : 0); }
static void f_GetEventTime(qd_t *q)
{
    uint64_t b = is_event(q, A(0)) ? (uint64_t)qd_r32(q, A(0) + EV_TIME) << 32 | qd_r32(q, A(0) + EV_TIME + 4) : 0;
    double d;
    memcpy(&d, &b, 8);
    qd_fret(q, d);
}
static void f_GetCurrentEventTime(qd_t *q) { qd_fret(q, now_s() - boot_s); }
static void f_GetLastUserEventTime(qd_t *q) { qd_fret(q, now_s() - boot_s); }

/* CreateEvent(alloc, class, kind, EventTime when (double), attributes, EventRef *out) */
static void f_CreateEvent(qd_t *q)
{
    uint32_t e = new_event(q, A(1), A(2));
    if (A(6)) qd_w32(q, A(6), e);
    RET(noErr);
}
static void f_PostEventToQueue(qd_t *q) { post_event(A(1)); RET(noErr); }

/* GetEventParameter(event, name, desiredType, actualType*, bufferSize, actualSize*, outData) */
static void f_GetEventParameter(qd_t *q)
{
    uint32_t e = A(0), name = A(1), type = A(2), at = A(3), size = A(4), as = A(5), data = A(6);
    if (!is_event(q, e)) { RET(paramErr); return; }
    uint32_t cls = qd_r32(q, e + EV_CLASS);
    uint8_t buf[16];
    uint32_t n = 0, t = type;
    memset(buf, 0, sizeof buf);
    #define PUT32(v) do { uint32_t _v = (v); buf[0] = (uint8_t)(_v >> 24); buf[1] = (uint8_t)(_v >> 16); \
                          buf[2] = (uint8_t)(_v >> 8); buf[3] = (uint8_t)_v; n = 4; } while (0)
    switch (name) {
    case FOURCC('k', 'c', 'o', 'd'): PUT32(qd_r32(q, e + EV_KCOD)); t = FOURCC('m', 'a', 'g', 'n'); break;
    case FOURCC('k', 'c', 'h', 'r'): buf[0] = (uint8_t)qd_r32(q, e + EV_KCHR); n = 1; t = FOURCC('T', 'E', 'X', 'T'); break;
    case FOURCC('k', 'm', 'o', 'd'): PUT32(qd_r32(q, e + EV_KMOD)); t = FOURCC('m', 'a', 'g', 'n'); break;
    case FOURCC('k', 'u', 'n', 'i'): buf[0] = 0; buf[1] = (uint8_t)qd_r32(q, e + EV_KCHR); n = 2; t = FOURCC('u', 't', 'x', 't'); break;
    case FOURCC('t', 's', 't', 'x'):              /* kEventParamTextInputSendText: the typed character */
        if (cls != FOURCC('t', 'e', 'x', 't')) { RET(eventParameterNotFoundErr); return; }
        buf[0] = 0; buf[1] = (uint8_t)qd_r32(q, e + EV_KCHR); n = 2; t = FOURCC('u', 't', 'x', 't');
        break;
    case FOURCC('e', 'v', 'c', 'l'):              /* kEventParamAEEventClass / ID of a kEventAppleEvent */
    case FOURCC('e', 'v', 'i', 'd'): {
        int k = (int)qd_r32(q, e + EV_CMD) - 1;
        if (cls != FOURCC('e', 'p', 'p', 'c') || k < 0 || k >= n_ae_queue) { RET(eventParameterNotFoundErr); return; }
        PUT32(name == FOURCC('e', 'v', 'c', 'l') ? ae_queue[k].cls : ae_queue[k].id); t = FOURCC('t', 'y', 'p', 'e');
        break;
    }
    case FOURCC('t', 's', 's', 'l'):              /* kEventParamTextInputSendSLRec: Roman, English */
        if (cls != FOURCC('t', 'e', 'x', 't')) { RET(eventParameterNotFoundErr); return; }
        n = 4; t = FOURCC('i', 'n', 't', 'l');
        break;
    case FOURCC('t', 's', 'k', 'e'):              /* kEventParamTextInputSendKeyboardEvent: the raw key event */
        if (cls != FOURCC('t', 'e', 'x', 't') || !qd_r32(q, e + EV_CMD)) { RET(eventParameterNotFoundErr); return; }
        PUT32(qd_r32(q, e + EV_CMD)); t = FOURCC('e', 'v', 'r', 'f');
        break;
    case FOURCC('m', 'l', 'o', 'c'):              /* kEventParamMouseLocation (global) */
    case FOURCC('m', 'o', 'u', 's'): {
        int x = (int)qd_r32(q, e + EV_MX), y = (int)qd_r32(q, e + EV_MY);
        if (type == FOURCC('h', 'i', 'p', 't')) {
            float fx = (float)x, fy = (float)y;
            uint32_t bx, by;
            memcpy(&bx, &fx, 4); memcpy(&by, &fy, 4);
            PUT32(bx);
            buf[4] = (uint8_t)(by >> 24); buf[5] = (uint8_t)(by >> 16); buf[6] = (uint8_t)(by >> 8); buf[7] = (uint8_t)by;
            n = 8;
        } else {
            buf[0] = (uint8_t)(y >> 8); buf[1] = (uint8_t)y; buf[2] = (uint8_t)(x >> 8); buf[3] = (uint8_t)x;
            n = 4;
            t = FOURCC('Q', 'D', 'p', 't');
        }
        break;
    }
    case FOURCC('m', 'c', 't', 'x'):              /* kEventParamMenuContext */
        if (cls != FOURCC('m', 'e', 'n', 'u')) { RET(eventParameterNotFoundErr); return; }
        PUT32(qd_r32(q, e + EV_KMOD)); t = FOURCC('m', 'a', 'g', 'n');
        break;
    case FOURCC('f', 'r', 's', 't'):              /* kEventParamMenuFirstOpen */
        if (cls != FOURCC('m', 'e', 'n', 'u')) { RET(eventParameterNotFoundErr); return; }
        buf[0] = (uint8_t)qd_r32(q, e + EV_KCHR); n = 1; t = FOURCC('b', 'o', 'o', 'l');
        break;
    case FOURCC('m', 'b', 't', 'n'): buf[0] = 0; buf[1] = 1; n = 2; break;
    case FOURCC('a', 't', 't', 'r'):              /* kEventParamAttributes of a bounds change */
        if (cls != FOURCC('w', 'i', 'n', 'd')) { RET(eventParameterNotFoundErr); return; }
        PUT32(qd_r32(q, e + EV_KMOD));
        t = FOURCC('m', 'a', 'g', 'n');
        break;
    case FOURCC('c', 'r', 'c', 't'):              /* current, previous and original bounds */
    case FOURCC('p', 'r', 'c', 't'):
    case FOURCC('o', 'r', 'c', 't'): {
        uint32_t w = qd_r32(q, e + EV_WIN);
        if (cls != FOURCC('w', 'i', 'n', 'd') || !w) { RET(eventParameterNotFoundErr); return; }
        const uint8_t *src = name == FOURCC('c', 'r', 'c', 't') ? qd_ptr(q, w + 8) : qd_ptr(q, e + EV_KCOD);   /* WN_BOUNDS */
        if (type == FOURCC('h', 'i', 'r', 'c')) {     /* as an HIRect of floats */
            int16_t r[4];
            for (int k = 0; k < 4; k++) r[k] = (int16_t)(src[2 * k] << 8 | src[2 * k + 1]);
            float f[4] = { r[1], r[0], (float)(r[3] - r[1]), (float)(r[2] - r[0]) };
            for (int k = 0; k < 4; k++) { uint32_t u; memcpy(&u, &f[k], 4); buf[4 * k] = (uint8_t)(u >> 24); buf[4 * k + 1] = (uint8_t)(u >> 16); buf[4 * k + 2] = (uint8_t)(u >> 8); buf[4 * k + 3] = (uint8_t)u; }
            n = 16;
        } else {
            memcpy(buf, src, 8);
            n = 8;
            t = FOURCC('q', 'd', 'r', 't');
        }
        break;
    }
    case FOURCC('w', 'i', 'n', 'd'):              /* kEventParamWindowRef of a mouse event */
        if (!qd_r32(q, e + EV_WIN)) { RET(eventParameterNotFoundErr); return; }
        PUT32(qd_r32(q, e + EV_WIN)); t = FOURCC('w', 'i', 'n', 'd');
        break;
    case FOURCC('w', 'm', 'o', 'u'): {            /* kEventParamWindowMouseLocation: relative to the window's structure */
        uint32_t w = qd_r32(q, e + EV_WIN);
        if (!w) { RET(eventParameterNotFoundErr); return; }
        int wt, wl, wb, wr;
        get_rect(q, w + 8 /* WN_BOUNDS */, &wt, &wl, &wb, &wr);
        float f[2] = { (float)((int)qd_r32(q, e + EV_MX) - wl), (float)((int)qd_r32(q, e + EV_MY) - (wt - title_height(q, w))) };
        for (int k = 0; k < 2; k++) { uint32_t u; memcpy(&u, &f[k], 4); buf[4 * k] = (uint8_t)(u >> 24); buf[4 * k + 1] = (uint8_t)(u >> 16); buf[4 * k + 2] = (uint8_t)(u >> 8); buf[4 * k + 3] = (uint8_t)u; }
        n = 8; t = FOURCC('h', 'i', 'p', 't');
        break;
    }
    case FOURCC('c', 'c', 'n', 't'):              /* kEventParamClickCount */
        if (cls != FOURCC('m', 'o', 'u', 's')) { RET(eventParameterNotFoundErr); return; }
        PUT32(qd_r32(q, e + EV_KCOD)); t = FOURCC('m', 'a', 'g', 'n');
        break;
    case FOURCC('m', 'c', 'h', 'd'):              /* kEventParamMouseChord: the buttons held */
        PUT32(qd_r32(q, e + EV_KIND) == 1 || qd_r32(q, e + EV_KIND) == 6 ? 1 : 0); t = FOURCC('m', 'a', 'g', 'n');
        break;
    case FOURCC('w', 'p', 'a', 'r'):              /* kEventParamWindowPartCode */
        if (cls != FOURCC('m', 'o', 'u', 's')) { RET(eventParameterNotFoundErr); return; }
        buf[0] = 0; buf[1] = (uint8_t)qd_r32(q, e + EV_KCHR); n = 2;
        break;
    case FOURCC('-', '-', '-', '-'):
        if (cls == FOURCC('w', 'i', 'n', 'd') && qd_r32(q, e + EV_WIN)) {
            PUT32(qd_r32(q, e + EV_WIN));
            t = FOURCC('w', 'i', 'n', 'd');
            break;
        }
        if (cls == FOURCC('m', 'e', 'n', 'u')) {     /* the MenuRef of a menu event */
            PUT32(qd_r32(q, e + EV_KCOD)); t = FOURCC('m', 'e', 'n', 'u');
            break;
        }
        if (cls == FOURCC('c', 'm', 'd', 's')) {     /* HICommand: attributes, commandID, menu ref, index */
            uint32_t c = qd_r32(q, e + EV_CMD), at = qd_r32(q, e + EV_KMOD), mr = qd_r32(q, e + EV_KCOD), ix = qd_r32(q, e + EV_KCHR);
            buf[0] = (uint8_t)(at >> 24); buf[1] = (uint8_t)(at >> 16); buf[2] = (uint8_t)(at >> 8); buf[3] = (uint8_t)at;
            buf[4] = (uint8_t)(c >> 24); buf[5] = (uint8_t)(c >> 16); buf[6] = (uint8_t)(c >> 8); buf[7] = (uint8_t)c;
            buf[8] = (uint8_t)(mr >> 24); buf[9] = (uint8_t)(mr >> 16); buf[10] = (uint8_t)(mr >> 8); buf[11] = (uint8_t)mr;
            buf[12] = (uint8_t)(ix >> 8); buf[13] = (uint8_t)ix;
            n = 14;
            t = FOURCC('h', 'c', 'm', 'd');
            break;
        }
        RET(eventParameterNotFoundErr);
        return;
    default:
        RET(eventParameterNotFoundErr);
        return;
    }
    #undef PUT32
    if (at) qd_w32(q, at, t);
    if (as) qd_w32(q, as, n);
    if (data) memcpy(qd_ptr(q, data), buf, n < size ? n : size);
    RET(noErr);
}
static void f_SetEventParameter(qd_t *q)
{
    uint32_t e = A(0), name = A(1), data = A(4);
    if (!is_event(q, e)) { RET(paramErr); return; }
    if (name == FOURCC('-', '-', '-', '-') && data && A(3) >= 8) qd_w32(q, e + EV_CMD, qd_r32(q, data + 4));
    else if (name == FOURCC('k', 'c', 'o', 'd') && data) qd_w32(q, e + EV_KCOD, qd_r32(q, data));
    RET(noErr);
}

/* InstallEventHandler(target, upp, numTypes, list, userData, EventHandlerRef *out) */
static void f_InstallEventHandler(qd_t *q)
{
    if (nhandlers >= MAX_HANDLERS) { RET(memFullErr); return; }
    handler_t *h = &handlers[nhandlers++];
    h->target = A(0);
    h->upp = A(1);
    h->n = (int)A(2) > 32 ? 32 : (int)A(2);
    for (int i = 0; i < h->n; i++) {
        h->types[i][0] = qd_r32(q, A(3) + 8 * i);
        h->types[i][1] = qd_r32(q, A(3) + 8 * i + 4);
    }
    h->userdata = A(4);
    h->ref = 0x51480000u + (uint32_t)nhandlers;
    if (getenv("QRX_DARWIN_TRACE_EVENTS"))
        for (int i = 0; i < h->n; i++)
            fprintf(stderr, "qrx-darwin: handler %08x on %08x: '%.4s' %u\n", h->ref, h->target,
                    (char *)&(uint32_t){ __builtin_bswap32(h->types[i][0]) }, h->types[i][1]);
    if (A(5)) qd_w32(q, A(5), h->ref);
    RET(noErr);
}
static void f_RemoveEventHandler(qd_t *q)
{
    for (int i = 0; i < nhandlers; i++)
        if (handlers[i].ref == A(0)) handlers[i].upp = 0;
    RET(noErr);
}
static void f_AddEventTypesToHandler(qd_t *q)
{
    for (int i = 0; i < nhandlers; i++)
        if (handlers[i].ref == A(0))
            for (int k = 0; k < (int)A(1) && handlers[i].n < 32; k++) {
                handlers[i].types[handlers[i].n][0] = qd_r32(q, A(2) + 8 * k);
                handlers[i].types[handlers[i].n++][1] = qd_r32(q, A(2) + 8 * k + 4);
                if (getenv("QRX_DARWIN_TRACE_EVENTS"))
                    fprintf(stderr, "qrx-darwin: handler %08x on %08x: '%.4s' %u\n", handlers[i].ref, handlers[i].target,
                            (char *)&(uint32_t){ __builtin_bswap32(qd_r32(q, A(2) + 8 * k)) }, qd_r32(q, A(2) + 8 * k + 4));
            }
    RET(noErr);
}
static void f_NewUPP(qd_t *q) { RET(A(0)); }       /* UPPs are plain function pointers on Mac OS X */

static int app_loop_quit, modal_quit;
static uint32_t dispatch_event(qd_t *q, uint32_t e, uint32_t target);
static void upd_clear(qd_t *q, uint32_t w);

/* the handlers of one target, newest first */
static uint32_t call_handlers(qd_t *q, uint32_t e, uint32_t target)
{
    uint32_t cls = qd_r32(q, e + EV_CLASS), kind = qd_r32(q, e + EV_KIND);
    for (int i = nhandlers - 1; i >= 0; i--) {
        handler_t *h = &handlers[i];
        if (!h->upp || h->target != target) continue;
        for (int k = 0; k < h->n; k++)
            if (h->types[k][0] == cls && h->types[k][1] == kind) {
                uint32_t args[3] = { 0x51434E48u /* next handler */, e, h->userdata };
                uint32_t r = qd_call(q, h->upp, 3, args);
                if ((int32_t)r != eventNotHandledErr)
                    return r;
                break;
            }
    }
    return (uint32_t)eventNotHandledErr;
}
static uint32_t dispatch_event(qd_t *q, uint32_t e, uint32_t target)
{
    uint32_t r = (uint32_t)eventNotHandledErr;
    if (getenv("QRX_DARWIN_TRACE_EVENTS"))
        fprintf(stderr, "qrx-darwin: event '%.4s' %u to %08x\n", (char *)&(uint32_t){ __builtin_bswap32(qd_r32(q, e + EV_CLASS)) },
                qd_r32(q, e + EV_KIND), target);
    /* text input (TSM): a key that types a character first goes out as kEventTextInputUnicodeForKeyEvent with the
     * raw event inside; only when nobody takes that does the raw key event go to the handlers */
    /* menu key equivalents come first (the menu bar matches Cmd keys before the focus sees them):
     * the item's command goes out as kEventCommandProcess, from the menu */
    if (qd_r32(q, e + EV_CLASS) == FOURCC('k', 'e', 'y', 'b') && (qd_r32(q, e + EV_KIND) == 1 || qd_r32(q, e + EV_KIND) == 2)
        && (qd_r32(q, e + EV_KMOD) & 0x100)) {
        uint32_t mref, cmd;
        int idx;
        int ch = (int)(uint8_t)qd_r32(q, e + EV_KCHR);
        if (qd_menu_match_key(q, ch, qd_r32(q, e + EV_KMOD), &mref, &idx, &cmd)) {
            qd_menu_update_status(q, cmd, mref, idx);
            if (!qd_menu_item_enabled(q, mref, idx)) return noErr;
            qd_send_menu_command(q, cmd, mref, idx, qd_r32(q, e + EV_TARGET) ? qd_r32(q, e + EV_TARGET) : target);
            return noErr;
        }
    }
    static int in_text;
    if (!in_text && qd_r32(q, e + EV_CLASS) == FOURCC('k', 'e', 'y', 'b') && (qd_r32(q, e + EV_KIND) == 1 || qd_r32(q, e + EV_KIND) == 2)
        && qd_r32(q, e + EV_KCHR)) {
        uint32_t t = new_event(q, FOURCC('t', 'e', 'x', 't'), 2);
        qd_w32(q, t + EV_CMD, e);
        qd_w32(q, t + EV_KCHR, qd_r32(q, e + EV_KCHR));
        qd_w32(q, t + EV_KCOD, qd_r32(q, e + EV_KCOD));
        qd_w32(q, t + EV_KMOD, qd_r32(q, e + EV_KMOD));
        uint32_t tt = qd_r32(q, e + EV_TARGET) ? qd_r32(q, e + EV_TARGET) : target;
        in_text = 1;
        uint32_t tr = dispatch_event(q, t, tt);
        in_text = 0;
        if ((int32_t)tr != eventNotHandledErr) return tr;
    }
    if (target != DISPATCHER_TARGET && target != APP_TARGET)
        r = call_handlers(q, e, target);
    if ((int32_t)r == eventNotHandledErr)
        r = call_handlers(q, e, APP_TARGET);
    if ((int32_t)r == eventNotHandledErr) {
        uint32_t cls = qd_r32(q, e + EV_CLASS), kind = qd_r32(q, e + EV_KIND);
        if (cls == FOURCC('w', 'i', 'n', 'd') && kind == 1 && target != DISPATCHER_TARGET && target != APP_TARGET) {
            qd_w32(q, e + EV_KIND, 2);          /* the standard handler: an unhandled update becomes DrawContent */
            r = call_handlers(q, e, target);
            qd_host_mark_2d();
        } else if (cls == FOURCC('e', 'p', 'p', 'c') && kind == 1) {   /* standard handler: AEProcessAppleEvent */
            ae_run(q, (int)qd_r32(q, e + EV_CMD) - 1);
            r = noErr;
        } else if (cls == FOURCC('a', 'p', 'p', 'l') && kind == 3) {   /* default quit: leave the loop */
            app_loop_quit = 1;
            r = noErr;
        } else if (cls == FOURCC('c', 'm', 'd', 's') && qd_r32(q, e + EV_CMD) == FOURCC('q', 'u', 'i', 't')) {
            app_loop_quit = 1;
            r = noErr;
        }
    }
    if (qd_r32(q, e + EV_CLASS) == FOURCC('w', 'i', 'n', 'd') && (qd_r32(q, e + EV_KIND) == 1 || qd_r32(q, e + EV_KIND) == 2)) {
        upd_clear(q, qd_r32(q, e + EV_WIN));              /* the update has been drawn (EndUpdate) */
    }
    if (getenv("QRX_DARWIN_TRACE_EVENTS") && qd_r32(q, e + EV_CLASS) != FOURCC('w', 'i', 'n', 'd'))
        fprintf(stderr, "qrx-darwin: event '%.4s' %u -> %d\n", (char *)&(uint32_t){ __builtin_bswap32(qd_r32(q, e + EV_CLASS)) },
                qd_r32(q, e + EV_KIND), (int32_t)r);
    return r;
}
/* a menu command (key equivalent or menu bar choice): kEventCommandProcess with an HICommand from the menu */
void qd_send_menu_command(qd_t *q, uint32_t cmd, uint32_t menu, int index, uint32_t target)
{
    /* items of the Cocoa main menu carry their NSMenuItem; toolbox menus of a Cocoa program take the Carbon path */
    if (qd_appkit_menu_hook && cmd && qd_objc_is_object(q, cmd)) { qd_appkit_menu_hook(q, cmd, menu, index); return; }
    uint32_t c = new_event(q, FOURCC('c', 'm', 'd', 's'), 1);
    qd_w32(q, c + EV_CMD, cmd);
    qd_w32(q, c + EV_KCOD, menu);
    qd_w32(q, c + EV_KCHR, (uint32_t)index);
    qd_w32(q, c + EV_KMOD, 1);                             /* kHICommandFromMenu */
    if (!target) target = key_focus_window(q) ? key_focus_window(q) ^ 0x80000000u : APP_TARGET;
    uint32_t r = dispatch_event(q, c, target);
    if (getenv("QRX_DARWIN_TRACE_MENU"))
        fprintf(stderr, "qrx-darwin: menu command '%.4s' -> %d\n", (char *)&(uint32_t){ __builtin_bswap32(cmd) }, (int32_t)r);
}
/* menu tracking events: kind 1 begin tracking, 2 end tracking, 4 opening, 5 closed, 9 populate ('menu' class,
 * the MenuRef as the direct object), to the user focus and on to the application */
void qd_menu_event(qd_t *q, uint32_t kind, uint32_t menu, uint32_t context)
{
    if (qd_appkit_menu_open_hook) { if (kind == 4 || kind == 9) qd_appkit_menu_open_hook(q, menu); return; }
    uint32_t e = new_event(q, FOURCC('m', 'e', 'n', 'u'), kind);
    qd_w32(q, e + EV_KCOD, menu);
    qd_w32(q, e + EV_KMOD, context);
    qd_w32(q, e + EV_KCHR, 1);                             /* kEventParamMenuFirstOpen */
    uint32_t fw = key_focus_window(q);
    dispatch_event(q, e, fw ? fw ^ 0x80000000u : APP_TARGET);
}
/* kEventCommandUpdateStatus for one menu item: the program enables or disables it */
void qd_menu_update_status(qd_t *q, uint32_t cmd, uint32_t menu, int index)
{
    uint32_t c = new_event(q, FOURCC('c', 'm', 'd', 's'), 2);
    qd_w32(q, c + EV_CMD, cmd);
    qd_w32(q, c + EV_KCOD, menu);
    qd_w32(q, c + EV_KCHR, (uint32_t)index);
    qd_w32(q, c + EV_KMOD, 1);
    uint32_t fw = key_focus_window(q);
    dispatch_event(q, c, fw ? fw ^ 0x80000000u : APP_TARGET);
}
static void f_SendEventToEventTarget(qd_t *q) { RET(is_event(q, A(0)) ? dispatch_event(q, A(0), A(1)) : (uint32_t)paramErr); }
static void f_CallNextEventHandler(qd_t *q) { RET((uint32_t)eventNotHandledErr); }
static void f_ReleaseEvent(qd_t *q) { (void)q; }
static void f_RetainEvent(qd_t *q) { RET(A(0)); }
static void f_FlushEventQueue(qd_t *q) { int d, c, ch; posted_n = 0; while (qd_host_next_key(&d, &c, &ch)) {} RET(0); }
static void f_FlushEventsMatchingListFromQueue(qd_t *q) { f_FlushEventQueue(q); }

/* InstallEventLoopTimer(loop, fireDelay (double), interval (double), upp, userData, EventLoopTimerRef *out) */
static void f_InstallEventLoopTimer(qd_t *q)
{
    for (int i = 0; i < MAX_TIMERS; i++)
        if (!timers[i].used) {
            timer_t_ *t = &timers[i];
            t->used = 1;
            t->next = now_s() + qd_farg(q, 0);
            t->interval = qd_farg(q, 1);
            t->upp = A(5);
            t->userdata = A(6);
            t->ref = 0x51540000u + (uint32_t)i;
            if (A(7)) qd_w32(q, A(7), t->ref);
            RET(noErr);
            return;
        }
    RET(memFullErr);
}
static timer_t_ *find_timer(uint32_t ref)
{
    for (int i = 0; i < MAX_TIMERS; i++)
        if (timers[i].used && timers[i].ref == ref) return &timers[i];
    return NULL;
}
static void f_RemoveEventLoopTimer(qd_t *q) { timer_t_ *t = find_timer(A(0)); if (t) t->used = 0; RET(noErr); }
static void f_SetEventLoopTimerNextFireTime(qd_t *q)
{
    timer_t_ *t = find_timer(A(0));
    if (t) t->next = now_s() + qd_farg(q, 0);
    RET(noErr);
}

static void run_loop(qd_t *q, int *quit)
{
    while (!*quit && !q->exited) {
        fire_timers(q);
        uint32_t e = next_event(q);
        if (e) dispatch_event(q, e, qd_r32(q, e + EV_TARGET) ? qd_r32(q, e + EV_TARGET) : DISPATCHER_TARGET);
        else qd_yield(q, 0.001);       /* idle: the other threads run */
    }
}
/* windows: magic, port, bounds, visible, refcon */
enum { WN_MAGIC = 0, WN_PORT = 4, WN_BOUNDS = 8, WN_VISIBLE = 16, WN_REFCON = 20, WN_CLASS = 24, WN_ATTR = 28,
       WN_GROUP = 32, WN_ACTIVE = 36, WN_ROOT = 40, WN_UPD = 44 /* update rect, global */, WN_SIZE = 64 };
static uint32_t nib_dialog;          /* the last window made from a nib */
#define MAX_WINS 256
static uint32_t wins[MAX_WINS];      /* bottom to top */
static int nwins;
static int is_window(qd_t *q, uint32_t w);
/* the application event loop; a settings window from a nib that is showing when it starts (a game's
 * launcher) is answered like a modal dialog: OK, or Cancel with QRX_DARWIN_DIALOG=cancel, or left
 * alone with QRX_DARWIN_DIALOG=none */
static void f_RunApplicationEventLoop(qd_t *q)
{
    app_loop_quit = 0;
    const char *ans = getenv("QRX_DARWIN_DIALOG");
    uint32_t w = nib_dialog;
    if (w && is_window(q, w) && qd_r32(q, w + WN_VISIBLE) && !(ans && !strcmp(ans, "none"))) {
        nib_dialog = 0;
        double end = now_s() + 0.2;
        while (!app_loop_quit && !q->exited && now_s() < end) {    /* let the program finish setting it up */
            fire_timers(q);
            uint32_t ev = next_event(q);
            if (ev) dispatch_event(q, ev, DISPATCHER_TARGET);
            else qd_yield(q, 0.001);       /* idle: the other threads run */
        }
        uint32_t cmd = ans && !strcmp(ans, "cancel") ? FOURCC('n', 'o', 't', '!') : FOURCC('o', 'k', ' ', ' ');
        uint32_t e = new_event(q, FOURCC('c', 'm', 'd', 's'), 1);     /* kEventCommandProcess */
        qd_w32(q, e + EV_CMD, cmd);
        fprintf(stderr, "qrx-darwin: settings window answered with '%.4s'\n", (char *)&(uint32_t){ __builtin_bswap32(cmd) });
        dispatch_event(q, e, w ^ 0x80000000u);
    }
    run_loop(q, &app_loop_quit);
}
static void f_QuitApplicationEventLoop(qd_t *q) { (void)q; app_loop_quit = 1; }

/* a modal dialog from a nib: nobody can click it, so it is accepted at once (OK) after the program
 * had a chance to set it up; QRX_DARWIN_DIALOG=cancel answers Cancel instead */
static void f_RunAppModalLoopForWindow(qd_t *q)
{
    uint32_t w = A(0);
    modal_quit = 0;
    const char *ans = getenv("QRX_DARWIN_DIALOG");
    uint32_t cmd = ans && !strcmp(ans, "cancel") ? FOURCC('n', 'o', 't', '!') : FOURCC('o', 'k', ' ', ' ');
    uint32_t e = new_event(q, FOURCC('c', 'm', 'd', 's'), 1);     /* kEventCommandProcess */
    qd_w32(q, e + EV_CMD, cmd);
    fprintf(stderr, "qrx-darwin: modal dialog answered with '%.4s'\n", (char *)&(uint32_t){ __builtin_bswap32(cmd) });
    dispatch_event(q, e, w ^ 0x80000000u);
    double end = now_s() + 2;
    while (!modal_quit && !q->exited && now_s() < end) {
        fire_timers(q);
        uint32_t ev = next_event(q);
        if (ev) dispatch_event(q, ev, w ^ 0x80000000u);
        else qd_yield(q, 0.001);       /* idle: the other threads run */
    }
    RET(noErr);
}
static void f_QuitAppModalLoopForWindow(qd_t *q) { (void)q; modal_quit = 1; RET(noErr); }

/* ---- classic Event Manager ---- */
static uint32_t ev_mods(void)
{
    uint8_t km[16];
    qd_host_keymap(km);
    uint32_t m = 0;
    if (km[0x38 >> 3] & (1 << (0x38 & 7))) m |= 0x200;   /* shift */
    if (km[0x37 >> 3] & (1 << (0x37 & 7))) m |= 0x100;   /* cmd */
    if (km[0x3A >> 3] & (1 << (0x3A & 7))) m |= 0x800;   /* option */
    if (km[0x3B >> 3] & (1 << (0x3B & 7))) m |= 0x1000;  /* control */
    int x, y, d;
    qd_host_mouse(&x, &y, &d);
    if (!d) m |= 0x80;                                     /* btnState: up */
    return m;
}
static int classic_event(qd_t *q, uint32_t rec)
{
    qd_host_pump(q);
    fire_timers(q);
    int down, code, ch, x, y, b;
    qd_host_mouse(&x, &y, &b);
    memset(qd_ptr(q, rec), 0, 16);
    qd_w32(q, rec + 6, (uint32_t)((now_s() - boot_s) * 60));
    qd_w16(q, rec + 10, (uint16_t)y);
    qd_w16(q, rec + 12, (uint16_t)x);
    qd_w16(q, rec + 14, (uint16_t)ev_mods());
    if (qd_host_next_key(&down, &code, &ch)) {
        qd_w16(q, rec + 14, (uint16_t)((ev_mods() & ~0x1B00u) | qd_host_key_mods()));
        qd_w16(q, rec, down ? 3 : 4);
        qd_w32(q, rec + 2, (uint32_t)code << 8 | (uint32_t)ch);
        return 1;
    }
    return 0;
}
static void f_GetNextEvent(qd_t *q) { RET(classic_event(q, A(1))); }
static void f_WaitNextEvent(qd_t *q)
{
    int r = classic_event(q, A(1));
    if (!r && A(2)) usleep(A(2) > 6 ? 100000 : A(2) * 16667);
    RET(r);
}
static void f_EventAvail(qd_t *q) { memset(qd_ptr(q, A(1)), 0, 16); RET(0); }
static void f_FlushEvents(qd_t *q) { int d, c, ch; (void)q; while (qd_host_next_key(&d, &c, &ch)) {} }
static void f_GetKeys(qd_t *q)
{
    uint8_t km[16];
    qd_host_pump(q);
    qd_host_keymap(km);
    memcpy(qd_ptr(q, A(0)), km, 16);
}
static void f_Button(qd_t *q) { int x, y, d; qd_host_pump(q); qd_host_mouse(&x, &y, &d); RET(d); }
static void f_GetMouse(qd_t *q)
{
    int x, y, d;
    qd_host_pump(q);
    qd_host_mouse(&x, &y, &d);
    qd_w16(q, A(0), (uint16_t)y);
    qd_w16(q, A(0) + 2, (uint16_t)x);
}
/* keyboard layouts: one U.S. layout; its 'uchr' data is a dummy block, UCKeyTranslate knows the table itself */
static uint16_t us_char(int k, int shift)
{
    static const char plain[] = "asdfhgzxcv\0bqweryt123465=97-80]ou[ip\rlj'k;\\,/nm.\t `";
    static const char shifted[] = "ASDFHGZXCV\0BQWERYT!@#$^%+(&_*)}OU{IP\rLJ\"K:|<?NM>\t ~";
    if (k >= 0 && k <= 0x32) return (uint8_t)(shift ? shifted[k] : plain[k]);
    switch (k) {
    case 0x33: return 8; case 0x35: return 27; case 0x4C: return 3; case 0x75: return 127;
    case 0x7B: return 28; case 0x7C: return 29; case 0x7E: return 30; case 0x7D: return 31;
    case 0x73: return 1; case 0x77: return 4; case 0x74: return 11; case 0x79: return 12;
    }
    return 0;
}
static void f_KLGetCurrentKeyboardLayout(qd_t *q) { if (A(0)) qd_w32(q, A(0), 0x4B4C5553u); RET(noErr); }
static void f_KLGetKeyboardLayoutProperty(qd_t *q)
{
    static uint32_t data, name;
    if (!data) { data = qd_data_alloc(q, 64, 4); memset(qd_ptr(q, data), 0, 64); }
    uint32_t v = 0;
    switch (A(1)) {
    case 0: case 1: v = data; break;                   /* kKLKCHRData, kKLuchrData */
    case 2: v = 0; break;                              /* kKLIdentifier: U.S. */
    case 4: case 5:                                    /* kKLLocalizedName, kKLName */
        if (!name) name = qd_cf_string(q, "U.S.");
        v = name; break;
    case 7: v = 2; break;                              /* kKLKind: kKLuchrKind... both */
    default: RET(-50); return;
    }
    if (A(2)) qd_w32(q, A(2), v);
    RET(noErr);
}
/* UCKeyTranslate(layout, keycode, action, modifierKeyState, kbdType, options, *deadKeyState, maxLen, *len, chars) */
/* UCCompareTextDefault(options, const UniChar *t1, len1, const UniChar *t2, len2, Boolean *equivalent, SInt32 *order):
 * code-point order; kUCCollateCaseInsensitiveMask (1 << 3) folds case, kUCCollateDigitsAsNumberMask (1 << 9) compares
 * runs of digits by value; other options are not looked at */
static uint32_t uc_fold(uint32_t c)
{
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F)) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    if (c >= 0x100 && c <= 0x17F && !(c & 1)) return c + 1;
    return c;
}
static void f_UCCompareTextDefault(qd_t *q)
{
    uint32_t opt = A(0), p1 = A(1), n1 = A(2), p2 = A(3), n2 = A(4);
    int ci = (opt >> 3) & 1, num = (opt >> 9) & 1, ord = 0;
    uint32_t i = 0, j = 0;
    while (i < n1 && j < n2 && !ord) {
        uint32_t a = qd_r16(q, p1 + 2 * i), b = qd_r16(q, p2 + 2 * j);
        if (num && a >= '0' && a <= '9' && b >= '0' && b <= '9') {
            uint64_t va = 0, vb = 0;
            while (i < n1 && (a = qd_r16(q, p1 + 2 * i)) >= '0' && a <= '9') { va = va * 10 + (a - '0'); i++; }
            while (j < n2 && (b = qd_r16(q, p2 + 2 * j)) >= '0' && b <= '9') { vb = vb * 10 + (b - '0'); j++; }
            ord = va < vb ? -1 : va > vb;
            continue;
        }
        if (ci) { a = uc_fold(a); b = uc_fold(b); }
        ord = a < b ? -1 : a > b;
        i++; j++;
    }
    if (!ord) ord = (i < n1) - (j < n2);
    if (A(5)) *qd_ptr(q, A(5)) = ord == 0;
    if (A(6)) qd_w32(q, A(6), (uint32_t)ord);
    RET(0);
}
static void f_UCKeyTranslate(qd_t *q)
{
    uint32_t code = A(1) & 0x7F, action = A(2), mods = A(3), lenp = qd_arg(q, 8), out = qd_arg(q, 9);
    if (A(6)) qd_w32(q, A(6), 0);
    uint16_t c = action == 1 ? 0 : us_char((int)code, (mods & 0x06) != 0);   /* kUCKeyActionUp gives nothing */
    if ((mods & 0x04) && !(mods & 0x02) && c >= 'a' && c <= 'z') c -= 32;     /* caps lock */
    int n = c && A(7) ? 1 : 0;
    if (n) qd_w16(q, out, c);
    if (lenp) qd_w32(q, lenp, (uint32_t)n);
    RET(noErr);
}
static void f_LMGetKbdType(qd_t *q) { RET(40); }        /* an ANSI keyboard */
static void f_GetCurrentKeyModifiers(qd_t *q) { RET(ev_mods() & ~0x80u); }

/* ======== QuickDraw: ports, offscreen worlds, pixel maps ======== */
/* our port (also the GWorld and the window's port): */
enum { PT_MAGIC = 0, PT_PIXMAP = 4, PT_RECT = 8, PT_WINDOW = 16, PT_SIZE = 64 };
#define PORT_MAGIC FOURCC('Q', 'D', 'P', 'T')
/* PixMap: baseAddr 0, rowBytes 4, bounds 6, pmVersion 14, packType 16, packSize 18, hRes 22, vRes 26,
 * pixelType 30, pixelSize 32, cmpCount 34, cmpSize 36, pixelFormat 38, pmTable 42, pmExt 46 */
static uint32_t cur_port, cur_gdev, main_gdev;

static void put_rect(qd_t *q, uint32_t a, int t, int l, int b, int r)
{
    qd_w16(q, a, (uint16_t)t); qd_w16(q, a + 2, (uint16_t)l); qd_w16(q, a + 4, (uint16_t)b); qd_w16(q, a + 6, (uint16_t)r);
}
static void get_rect(qd_t *q, uint32_t a, int *t, int *l, int *b, int *r)
{
    *t = (int16_t)qd_r16(q, a); *l = (int16_t)qd_r16(q, a + 2); *b = (int16_t)qd_r16(q, a + 4); *r = (int16_t)qd_r16(q, a + 6);
}

/* QuickDraw rectangles: top, left, bottom, right (16 bits each) */
static void f_SetRect(qd_t *q) { if (A(0)) put_rect(q, A(0), (int16_t)A(2), (int16_t)A(1), (int16_t)A(4), (int16_t)A(3)); }
static void f_OffsetRect(qd_t *q)
{
    int t, l, b, r, dh = (int16_t)A(1), dv = (int16_t)A(2);
    get_rect(q, A(0), &t, &l, &b, &r);
    put_rect(q, A(0), t + dv, l + dh, b + dv, r + dh);
}
static void f_InsetRect(qd_t *q)
{
    int t, l, b, r, dh = (int16_t)A(1), dv = (int16_t)A(2);
    get_rect(q, A(0), &t, &l, &b, &r);
    t += dv; b -= dv; l += dh; r -= dh;
    if (b <= t || r <= l) t = l = b = r = 0;
    put_rect(q, A(0), t, l, b, r);
}
/* SectRect(a, b, dst) -> Boolean: the intersection, empty (all 0) if none */
static void f_SectRect(qd_t *q)
{
    int t1, l1, b1, r1, t2, l2, b2, r2;
    get_rect(q, A(0), &t1, &l1, &b1, &r1);
    get_rect(q, A(1), &t2, &l2, &b2, &r2);
    int t = t1 > t2 ? t1 : t2, l = l1 > l2 ? l1 : l2, b = b1 < b2 ? b1 : b2, r = r1 < r2 ? r1 : r2;
    int ok = b > t && r > l;
    put_rect(q, A(2), ok ? t : 0, ok ? l : 0, ok ? b : 0, ok ? r : 0);
    RET(ok);
}
static void f_UnionRect(qd_t *q)
{
    int t1, l1, b1, r1, t2, l2, b2, r2;
    get_rect(q, A(0), &t1, &l1, &b1, &r1);
    get_rect(q, A(1), &t2, &l2, &b2, &r2);
    put_rect(q, A(2), t1 < t2 ? t1 : t2, l1 < l2 ? l1 : l2, b1 > b2 ? b1 : b2, r1 > r2 ? r1 : r2);
}
static uint32_t new_pixmap(qd_t *q, int w, int h, int depth, uint32_t format, uint32_t base, uint32_t rowbytes)
{
    uint32_t pm = qd_malloc(q, 64);
    memset(qd_ptr(q, pm), 0, 64);
    if (!rowbytes) rowbytes = ((uint32_t)(w * depth / 8) + 15) & ~15u;
    if (!base && w > 0 && h > 0) {
        base = qd_malloc(q, rowbytes * h);
        memset(qd_ptr(q, base), 0, rowbytes * h);
    }
    qd_w32(q, pm, base);
    qd_w16(q, pm + 4, (uint16_t)(0x8000 | rowbytes));
    put_rect(q, pm + 6, 0, 0, h, w);
    qd_w32(q, pm + 22, 72 << 16);
    qd_w32(q, pm + 26, 72 << 16);
    qd_w16(q, pm + 30, depth > 8 ? 16 : 0);                  /* RGBDirect */
    qd_w16(q, pm + 32, (uint16_t)depth);
    qd_w16(q, pm + 34, depth > 8 ? 3 : 1);
    qd_w16(q, pm + 36, depth == 32 ? 8 : depth == 16 ? 5 : depth);
    qd_w32(q, pm + 38, format);
    uint32_t h_ = qd_malloc(q, 4);
    qd_w32(q, h_, pm);
    return h_;
}
static uint32_t new_port(qd_t *q, int w, int h, int depth, uint32_t format, uint32_t base, uint32_t rowbytes)
{
    uint32_t p = qd_malloc(q, PT_SIZE);
    memset(qd_ptr(q, p), 0, PT_SIZE);
    qd_w32(q, p + PT_MAGIC, PORT_MAGIC);
    qd_w32(q, p + PT_PIXMAP, new_pixmap(q, w, h, depth, format, base, rowbytes));
    put_rect(q, p + PT_RECT, 0, 0, h, w);
    return p;
}
static int is_port(qd_t *q, uint32_t p) { return p && p < QD_SPACE - PT_SIZE && qd_r32(q, p + PT_MAGIC) == PORT_MAGIC; }
int qd_port_size(qd_t *q, uint32_t port, int *w, int *h)
{
    if (!is_port(q, port)) return 0;
    int t, l, b, r;
    get_rect(q, port + PT_RECT, &t, &l, &b, &r);
    *w = r - l;
    *h = b - t;
    return 1;
}
static uint32_t gdevice(qd_t *q)
{
    if (!main_gdev) {
        int w, h;
        qd_host_screen(&w, &h);
        uint32_t gd = qd_malloc(q, 64);
        memset(qd_ptr(q, gd), 0, 64);
        qd_w16(q, gd + 4, 2);                                  /* directType */
        uint32_t pm = new_pixmap(q, 0, 0, 32, 0x20, 0, (uint32_t)w * 4);
        put_rect(q, pm + 6, 0, 0, h, w);    /* the screen's size, no pixels: Opera sizes windows from it */
        uint32_t pmh = qd_malloc(q, 4);
        qd_w32(q, pmh, pm);
        qd_w32(q, gd + 22, pmh);
        put_rect(q, gd + 34, 0, 0, h, w);
        main_gdev = qd_malloc(q, 4);
        qd_w32(q, main_gdev, gd);
    }
    return main_gdev;
}
static void update_gdevice(qd_t *q)
{
    int w, h;
    qd_host_screen(&w, &h);
    uint32_t gd = qd_r32(q, gdevice(q));
    put_rect(q, gd + 34, 0, 0, h, w);
    put_rect(q, qd_r32(q, qd_r32(q, gd + 22)) + 6, 0, 0, h, w);
}

static uint32_t format_for(int depth) { return depth == 32 ? 0x20 : depth == 16 ? 0x10 : depth == 24 ? 0x18 : (uint32_t)depth; }
/* NewGWorld(GWorldPtr *, depth, const Rect *, CTabHandle, GDHandle, flags) */
static void f_NewGWorld(qd_t *q)
{
    int depth = (int16_t)A(1), t, l, b, r;
    if (!depth) depth = 32;
    get_rect(q, A(2), &t, &l, &b, &r);
    uint32_t p = new_port(q, r - l, b - t, depth, format_for(depth), 0, 0);
    put_rect(q, p + PT_RECT, t, l, b, r);
    put_rect(q, qd_r32(q, qd_r32(q, p + PT_PIXMAP)) + 6, t, l, b, r);
    qd_w32(q, A(0), p);
    RET(noErr);
}
/* QTNewGWorldFromPtr(GWorldPtr *, pixelFormat, const Rect *, CTabHandle, GDHandle, flags, baseAddr, rowBytes) */
static void f_QTNewGWorldFromPtr(qd_t *q)
{
    uint32_t fmt = A(1);
    int depth = fmt == 0x20 || fmt == FOURCC('B', 'G', 'R', 'A') || fmt == FOURCC('R', 'G', 'B', 'A') || fmt == FOURCC('A', 'B', 'G', 'R') ? 32
              : fmt == 0x18 ? 24 : fmt == 0x10 || fmt == FOURCC('L', '5', '5', '5') ? 16 : (int)(fmt & 0xFF);
    int t, l, b, r;
    get_rect(q, A(2), &t, &l, &b, &r);
    uint32_t p = new_port(q, r - l, b - t, depth, fmt, A(6), A(7));
    put_rect(q, p + PT_RECT, t, l, b, r);
    qd_w32(q, A(0), p);
    RET(noErr);
}
static void f_NewGWorldFromPtr(qd_t *q)
{
    /* (GWorldPtr *, pixelFormat, rect, ctab, gdh, flags, baseAddr, rowBytes) - same as the QuickTime call */
    f_QTNewGWorldFromPtr(q);
}
static void f_DisposeGWorld(qd_t *q) { (void)q; }
static void f_GetGWorld(qd_t *q)
{
    if (A(0)) qd_w32(q, A(0), cur_port);
    if (A(1)) qd_w32(q, A(1), cur_gdev ? cur_gdev : gdevice(q));
}
static void f_SetGWorld(qd_t *q) { cur_port = A(0); cur_gdev = A(1); }
static void f_GetPort(qd_t *q) { if (A(0)) qd_w32(q, A(0), cur_port); }
static void f_SetPort(qd_t *q) { cur_port = A(0); }
static void f_GetQDGlobalsThePort(qd_t *q) { RET(cur_port); }
static void f_GetGWorldPixMap(qd_t *q) { RET(is_port(q, A(0)) ? qd_r32(q, A(0) + PT_PIXMAP) : 0); }
static void f_GetPortPixMap(qd_t *q) { f_GetGWorldPixMap(q); }
static void f_GetPixBaseAddr(qd_t *q) { RET(A(0) ? qd_r32(q, qd_r32(q, A(0))) : 0); }
static void f_GetPixRowBytes(qd_t *q) { RET(A(0) ? qd_r16(q, qd_r32(q, A(0)) + 4) & 0x3FFF : 0); }
static void f_GetPixDepth(qd_t *q) { RET(A(0) ? qd_r16(q, qd_r32(q, A(0)) + 32) : 0); }
static void f_GetPixBounds(qd_t *q)
{
    if (A(0) && A(1)) memcpy(qd_ptr(q, A(1)), qd_ptr(q, qd_r32(q, A(0)) + 6), 8);
    RET(A(1));
}
static void f_GetPortBitMapForCopyBits(qd_t *q) { RET(is_port(q, A(0)) ? qd_r32(q, qd_r32(q, A(0) + PT_PIXMAP)) : 0); }
static void f_GetPortBounds(qd_t *q)
{
    if (is_port(q, A(0)) && A(1)) memcpy(qd_ptr(q, A(1)), qd_ptr(q, A(0) + PT_RECT), 8);
    RET(A(1));
}
static void f_CreateNewPort(qd_t *q)
{
    int w, h;
    qd_host_screen(&w, &h);
    RET(new_port(q, w, h, 32, 0x20, 0, 0));
}
static void f_LockPixels(qd_t *q) { RET(1); }
static void f_GetMainDevice(qd_t *q) { RET(gdevice(q)); }
uint32_t qd_main_gdevice(qd_t *q) { return gdevice(q); }
static void f_GetGDevice(qd_t *q) { RET(cur_gdev ? cur_gdev : gdevice(q)); }
static void f_DMGetGDeviceByDisplayID(qd_t *q) { if (A(1)) qd_w32(q, A(1), gdevice(q)); RET(noErr); }
static void f_GetDeviceList(qd_t *q) { RET(gdevice(q)); }
static void f_GetNextDevice(qd_t *q) { RET(0); }
static void f_QDGetPixMapRect(qd_t *q) { (void)q; }

/* pixels of a pixel map in host order (0xAARRGGBB) */
typedef struct { uint8_t *base; int rowbytes, depth, w, h, t, l; uint32_t format; } pix_t;
static int get_pix(qd_t *q, uint32_t pm, pix_t *p)
{
    if (!pm) return 0;
    uint32_t base = qd_r32(q, pm);
    if (!base) return 0;
    p->base = qd_ptr(q, base);
    p->rowbytes = qd_r16(q, pm + 4) & 0x3FFF;
    int t, l, b, r;
    get_rect(q, pm + 6, &t, &l, &b, &r);
    p->t = t; p->l = l; p->w = r - l; p->h = b - t;
    p->depth = qd_r16(q, pm + 32);
    p->format = qd_r32(q, pm + 38);
    if (!p->format) p->format = format_for(p->depth);
    return 1;
}
static uint32_t pix_get(const pix_t *p, int x, int y)
{
    const uint8_t *s = p->base + (size_t)(y - p->t) * p->rowbytes;
    x -= p->l;
    switch (p->format) {
    case FOURCC('B', 'G', 'R', 'A'): s += 4 * x; return (uint32_t)s[3] << 24 | (uint32_t)s[2] << 16 | (uint32_t)s[1] << 8 | s[0];
    case FOURCC('R', 'G', 'B', 'A'): s += 4 * x; return (uint32_t)s[3] << 24 | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2];
    case 0x18: s += 3 * x; return 0xFF000000u | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2];
    case 0x10: case FOURCC('L', '5', '5', '5'): {
        s += 2 * x;
        uint16_t v = p->format == 0x10 ? (uint16_t)(s[0] << 8 | s[1]) : (uint16_t)(s[1] << 8 | s[0]);
        uint32_t r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;
        return (v & 0x8000 ? 0xFF000000u : 0xFF000000u) | (r << 19 | (r >> 2) << 16) | (g << 11 | (g >> 2) << 8) | (b << 3 | b >> 2);
    }
    default: s += 4 * x; return (uint32_t)s[0] << 24 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 8 | s[3];   /* ARGB */
    }
}
static void pix_put(const pix_t *p, int x, int y, uint32_t c)
{
    uint8_t *d = p->base + (size_t)(y - p->t) * p->rowbytes;
    x -= p->l;
    uint8_t a = (uint8_t)(c >> 24), r = (uint8_t)(c >> 16), g = (uint8_t)(c >> 8), b = (uint8_t)c;
    switch (p->format) {
    case FOURCC('B', 'G', 'R', 'A'): d += 4 * x; d[0] = b; d[1] = g; d[2] = r; d[3] = a; break;
    case FOURCC('R', 'G', 'B', 'A'): d += 4 * x; d[0] = r; d[1] = g; d[2] = b; d[3] = a; break;
    case 0x18: d += 3 * x; d[0] = r; d[1] = g; d[2] = b; break;
    case 0x10: case FOURCC('L', '5', '5', '5'): {
        uint16_t v = (uint16_t)((a >= 128) << 15 | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3);
        d += 2 * x;
        if (p->format == 0x10) { d[0] = (uint8_t)(v >> 8); d[1] = (uint8_t)v; }
        else { d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); }
        break;
    }
    default: d += 4 * x; d[0] = a; d[1] = r; d[2] = g; d[3] = b; break;
    }
}
/* copy (and scale) src rectangle to dst rectangle */
static void blit(const pix_t *s, int st, int sl, int sb, int sr, const pix_t *d, int dt, int dl, int db, int dr)
{
    int dw = dr - dl, dh = db - dt, sw = sr - sl, sh = sb - st;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    for (int y = 0; y < dh; y++) {
        int dy = dt + y, sy = st + (int)((int64_t)y * sh / dh);
        if (dy < d->t || dy >= d->t + d->h || sy < s->t || sy >= s->t + s->h) continue;
        for (int x = 0; x < dw; x++) {
            int dx = dl + x, sx = sl + (int)((int64_t)x * sw / dw);
            if (dx < d->l || dx >= d->l + d->w || sx < s->l || sx >= s->l + s->w) continue;
            pix_put(d, dx, dy, pix_get(s, sx, sy));
        }
    }
}
/* CopyBits(const BitMap *src, const BitMap *dst, const Rect *srcRect, const Rect *dstRect, mode, mask) */
static void f_CopyBits(qd_t *q)
{
    pix_t s, d;
    /* the BitMap pointers point at PixMaps (GetPortBitMapForCopyBits) */
    if (!get_pix(q, A(0), &s) || !get_pix(q, A(1), &d)) return;
    int st, sl, sb, sr, dt, dl, db, dr;
    get_rect(q, A(2), &st, &sl, &sb, &sr);
    get_rect(q, A(3), &dt, &dl, &db, &dr);
    blit(&s, st, sl, sb, sr, &d, dt, dl, db, dr);
}
static uint32_t fore = 0xFF000000u, back = 0xFFFFFFFFu;
static void f_ForeColor(qd_t *q) { fore = A(0) == 33 ? 0xFF000000u : A(0) == 30 ? 0xFFFFFFFFu : fore; }
static void f_BackColor(qd_t *q) { back = A(0) == 33 ? 0xFF000000u : A(0) == 30 ? 0xFFFFFFFFu : back; }
static uint32_t rgb(qd_t *q, uint32_t c) { return 0xFF000000u | (uint32_t)(qd_r16(q, c) >> 8) << 16 | (uint32_t)(qd_r16(q, c + 2) >> 8) << 8 | qd_r16(q, c + 4) >> 8; }
static void f_RGBForeColor(qd_t *q) { fore = rgb(q, A(0)); }
static void f_RGBBackColor(qd_t *q) { back = rgb(q, A(0)); }
static void fill_rect(qd_t *q, uint32_t rect, uint32_t c)
{
    pix_t d;
    if (!is_port(q, cur_port) || !get_pix(q, qd_r32(q, qd_r32(q, cur_port + PT_PIXMAP)), &d)) return;
    int t, l, b, r;
    get_rect(q, rect, &t, &l, &b, &r);
    for (int y = t > d.t ? t : d.t; y < b && y < d.t + d.h; y++)
        for (int x = l > d.l ? l : d.l; x < r && x < d.l + d.w; x++)
            pix_put(&d, x, y, c);
}
static void f_PaintRect(qd_t *q) { fill_rect(q, A(0), fore); }
/* SetOrigin(h, v): the port rectangle and the pixel map bounds move together */
static void f_SetOrigin(qd_t *q)
{
    if (!is_port(q, cur_port)) return;
    int t, l, b, r;
    get_rect(q, cur_port + PT_RECT, &t, &l, &b, &r);
    int dh = (int16_t)A(0) - l, dv = (int16_t)A(1) - t;
    if (!dh && !dv) return;
    put_rect(q, cur_port + PT_RECT, t + dv, l + dh, b + dv, r + dh);
    uint32_t pm = qd_r32(q, qd_r32(q, cur_port + PT_PIXMAP));
    if (pm) {
        get_rect(q, pm + 6, &t, &l, &b, &r);
        put_rect(q, pm + 6, t + dv, l + dh, b + dv, r + dh);
    }
}
static void f_LMGetMainDevice(qd_t *q) { RET(gdevice(q)); }
static void f_EraseRect(qd_t *q) { fill_rect(q, A(0), back); }

/* ======== windows, controls, menus, nibs ======== */
#define WIN_MAGIC FOURCC('Q', 'D', 'W', 'N')
static uint32_t new_window(qd_t *q, int t, int l, int b, int r)
{
    uint32_t w = qd_malloc(q, WN_SIZE);
    memset(qd_ptr(q, w), 0, WN_SIZE);
    qd_w32(q, w + WN_MAGIC, WIN_MAGIC);
    if (r <= l || b <= t) { int sw, sh; qd_host_screen(&sw, &sh); t = 0; l = 0; b = sh; r = sw; }
    uint32_t p = new_port(q, r - l, b - t, 32, 0x20, 0, 0);
    qd_w32(q, p + PT_WINDOW, w);
    qd_w32(q, w + WN_PORT, p);
    put_rect(q, w + WN_BOUNDS, t, l, b, r);
    /* white content, as a new Mac window shows before the program draws */
    uint32_t pm = qd_r32(q, qd_r32(q, p + PT_PIXMAP));
    memset(qd_ptr(q, qd_r32(q, pm)), 0xFF, (size_t)(qd_r16(q, pm + 4) & 0x3FFF) * (b - t));
    qd_w32(q, w + WN_CLASS, 6);            /* kDocumentWindowClass */
    if (nwins < MAX_WINS) wins[nwins++] = w;
    return w;
}
static int is_window(qd_t *q, uint32_t w) { return w && w < QD_SPACE - WN_SIZE && qd_r32(q, w) == WIN_MAGIC; }
/* the windows bottom to top, for the screen compositor (qd_gl.c) */
int qd_window_list(qd_t *q, uint32_t *out, int max)
{
    int n = 0;
    for (int i = 0; i < nwins && n < max; i++)
        if (is_window(q, wins[i]) && qd_r32(q, wins[i] + WN_VISIBLE)) out[n++] = wins[i];
    return n;
}
void qd_window_bounds(qd_t *q, uint32_t w, int *t, int *l, int *b, int *r) { get_rect(q, w + WN_BOUNDS, t, l, b, r); }
int qd_window_title_height(qd_t *q, uint32_t w) { return is_window(q, w) ? title_height(q, w) : 0; }
static void unlist_window(uint32_t w)
{
    for (int i = 0; i < nwins; i++)
        if (wins[i] == w) { memmove(wins + i, wins + i + 1, sizeof(uint32_t) * (nwins - i - 1)); nwins--; return; }
}
static void raise_window(uint32_t w)
{
    unlist_window(w);
    if (nwins < MAX_WINS) wins[nwins++] = w;
}
/* a port's pixels changed: the compositor shows them at the next pump */
void qd_port_dirty(qd_t *q, uint32_t port)
{
    if (is_port(q, port) && qd_r32(q, port + PT_WINDOW)) qd_host_mark_2d();
}
uint32_t qd_new_window(qd_t *q, int t, int l, int b, int r) { return new_window(q, t, l, b, r); }
uint32_t qd_window_port(qd_t *q, uint32_t w) { return is_window(q, w) ? qd_r32(q, w + WN_PORT) : 0; }
/* CreateNewWindow(class, attributes, const Rect *bounds, WindowRef *) */
static void f_CreateNewWindow(qd_t *q)
{
    int t, l, b, r;
    get_rect(q, A(2), &t, &l, &b, &r);
    uint32_t w = new_window(q, t, l, b, r);
    qd_w32(q, w + WN_CLASS, A(0));
    qd_w32(q, w + WN_ATTR, A(1));
    if (getenv("QRX_DARWIN_TRACE_UI"))
        fprintf(stderr, "qrx-darwin: CreateNewWindow class %u (%d,%d)-(%d,%d) -> %08x\n", A(0), l, t, r, b, w);
    if (A(3)) qd_w32(q, A(3), w);
    RET(noErr);
}
static void f_NewCWindow(qd_t *q)
{
    int t, l, b, r;
    get_rect(q, A(1), &t, &l, &b, &r);
    RET(new_window(q, t, l, b, r));
}
static void f_GetWindowPort(qd_t *q) { RET(is_window(q, A(0)) ? qd_r32(q, A(0) + WN_PORT) : 0); }
static void f_GetWindowFromPort(qd_t *q) { RET(is_port(q, A(0)) ? qd_r32(q, A(0) + PT_WINDOW) : 0); }
/* a window event to the window's target, queued */
static void post_window_event(qd_t *q, uint32_t w, uint32_t kind)
{
    uint32_t e = new_event(q, FOURCC('w', 'i', 'n', 'd'), kind);
    qd_w32(q, e + EV_WIN, w);
    qd_w32(q, e + EV_TARGET, w ^ 0x80000000u);
    post_event(e);
}
/* the update region, kept as its bounding box in global coordinates (empty: bottom <= top) */
static void upd_add(qd_t *q, uint32_t w, int t, int l, int b, int r)
{
    if (b <= t || r <= l) return;
    int ut, ul, ub, ur;
    get_rect(q, w + WN_UPD, &ut, &ul, &ub, &ur);
    if (ub > ut && ur > ul) { if (ut < t) t = ut; if (ul < l) l = ul; if (ub > b) b = ub; if (ur > r) r = ur; }
    put_rect(q, w + WN_UPD, t, l, b, r);
}
static void upd_sub(qd_t *q, uint32_t w, int t, int l, int b, int r)
{
    int ut, ul, ub, ur;
    get_rect(q, w + WN_UPD, &ut, &ul, &ub, &ur);
    if (ub <= ut || ur <= ul) return;
    if (t <= ut && l <= ul && b >= ub && r >= ur) { put_rect(q, w + WN_UPD, 0, 0, 0, 0); return; }
    /* a band across the whole width or height shrinks the box; other holes keep it */
    if (l <= ul && r >= ur) { if (t <= ut && b > ut) ut = b; else if (b >= ub && t < ub) ub = t; }
    else if (t <= ut && b >= ub) { if (l <= ul && r > ul) ul = r; else if (r >= ur && l < ur) ur = l; }
    if (ub <= ut || ur <= ul) ut = ul = ub = ur = 0;
    put_rect(q, w + WN_UPD, ut, ul, ub, ur);
}
static void upd_clear(qd_t *q, uint32_t w) { if (is_window(q, w)) put_rect(q, w + WN_UPD, 0, 0, 0, 0); }
static void upd_all(qd_t *q, uint32_t w)
{
    int t, l, b, r;
    get_rect(q, w + WN_BOUNDS, &t, &l, &b, &r);
    upd_add(q, w, t, l, b, r);
}
/* a rectangle in the window port's local coordinates, made global */
static void local_to_global_rect(qd_t *q, uint32_t w, int *t, int *l, int *b, int *r)
{
    int wt, wl, wb, wr, pt = 0, pl = 0, pb, pr;
    get_rect(q, w + WN_BOUNDS, &wt, &wl, &wb, &wr);
    uint32_t port = qd_r32(q, w + WN_PORT);
    if (port) get_rect(q, port + PT_RECT, &pt, &pl, &pb, &pr);
    *t += wt - pt; *b += wt - pt; *l += wl - pl; *r += wl - pl;
}
static void invalidate_window(qd_t *q, uint32_t w)
{
    if (!is_window(q, w) || !qd_r32(q, w + WN_VISIBLE)) return;
    int ut, ul, ub, ur;
    get_rect(q, w + WN_UPD, &ut, &ul, &ub, &ur);
    if (ub <= ut || ur <= ul) upd_all(q, w);           /* nothing pending yet: the whole window */
    for (int i = 0; i < posted_n; i++)                 /* one pending update per window */
        if (qd_r32(q, posted[i] + EV_KIND) == 1 && qd_r32(q, posted[i] + EV_WIN) == w &&
            qd_r32(q, posted[i] + EV_CLASS) == FOURCC('w', 'i', 'n', 'd')) return;
    post_window_event(q, w, 1);                        /* kEventWindowUpdate */
    qd_host_mark_2d();
}
static void f_ShowWindow(qd_t *q)
{
    if (!is_window(q, A(0)) || qd_r32(q, A(0) + WN_VISIBLE)) return;
    qd_w32(q, A(0) + WN_VISIBLE, 1);
    post_window_event(q, A(0), 24);        /* kEventWindowShown */
    invalidate_window(q, A(0));
}
/* kEventWindowBoundsChanged, sent at once as Carbon does for programmatic changes too:
 * attributes 1<<2 size changed, 1<<3 origin changed; the previous bounds ride in the event */
static void bounds_changed(qd_t *q, uint32_t w, const uint8_t prev[8])
{
    if (!is_window(q, w)) return;
    const uint8_t *cur = qd_ptr(q, w + WN_BOUNDS);
    int16_t p[4], c[4];
    for (int k = 0; k < 4; k++) { p[k] = (int16_t)(prev[2 * k] << 8 | prev[2 * k + 1]); c[k] = (int16_t)(cur[2 * k] << 8 | cur[2 * k + 1]); }
    uint32_t attr = 0;
    if (c[2] - c[0] != p[2] - p[0] || c[3] - c[1] != p[3] - p[1]) attr |= 1u << 2;
    if (c[0] != p[0] || c[1] != p[1]) attr |= 1u << 3;
    if (!attr) return;
    uint32_t e = new_event(q, FOURCC('w', 'i', 'n', 'd'), 27);
    qd_w32(q, e + EV_WIN, w);
    memcpy(qd_ptr(q, e + EV_KCOD), prev, 8);
    qd_w32(q, e + EV_KMOD, attr);
    dispatch_event(q, e, w ^ 0x80000000u);
    if (attr & (1u << 2)) invalidate_window(q, w);
    qd_host_mark_2d();
}
/* MoveWindow(window, h, v, front): global position of the content's top left */
static void f_MoveWindow(qd_t *q)
{
    if (!is_window(q, A(0))) return;
    int t, l, b, r;
    get_rect(q, A(0) + WN_BOUNDS, &t, &l, &b, &r);
    int h = (int16_t)A(1), v = (int16_t)A(2);
    uint8_t prev[8];
    memcpy(prev, qd_ptr(q, A(0) + WN_BOUNDS), 8);
    put_rect(q, A(0) + WN_BOUNDS, v, h, v + (b - t), h + (r - l));
    bounds_changed(q, A(0), prev);
}
/* Inval/Valid: rectangles and regions in the window port's local coordinates */
static void inval_local(qd_t *q, uint32_t w, int t, int l, int b, int r)
{
    if (!is_window(q, w) || b <= t || r <= l) return;
    local_to_global_rect(q, w, &t, &l, &b, &r);
    upd_add(q, w, t, l, b, r);
    invalidate_window(q, w);
}
static void valid_local(qd_t *q, uint32_t w, int t, int l, int b, int r)
{
    if (!is_window(q, w) || b <= t || r <= l) return;
    local_to_global_rect(q, w, &t, &l, &b, &r);
    upd_sub(q, w, t, l, b, r);
}
static void f_InvalWindowRect(qd_t *q)
{
    int t, l, b, r;
    if (A(1)) { get_rect(q, A(1), &t, &l, &b, &r); inval_local(q, A(0), t, l, b, r); }
    else invalidate_window(q, A(0));
    RET(noErr);
}
/* an empty region invalidates nothing */
static void f_InvalWindowRgn(qd_t *q)
{
    uint32_t p = A(1) ? qd_r32(q, A(1)) : 0;
    int t, l, b, r;
    if (p) { get_rect(q, p + 2, &t, &l, &b, &r); inval_local(q, A(0), t, l, b, r); }
    else invalidate_window(q, A(0));
    RET(noErr);
}
static void f_ValidWindowRect(qd_t *q)
{
    int t, l, b, r;
    if (A(1)) { get_rect(q, A(1), &t, &l, &b, &r); valid_local(q, A(0), t, l, b, r); }
    RET(noErr);
}
static void f_ValidWindowRgn(qd_t *q)
{
    uint32_t p = A(1) ? qd_r32(q, A(1)) : 0;
    int t, l, b, r;
    if (p) { get_rect(q, p + 2, &t, &l, &b, &r); valid_local(q, A(0), t, l, b, r); }
    RET(noErr);
}
/* BeginUpdate/EndUpdate: the update is being drawn, nothing stays pending */
static void f_BeginUpdate(qd_t *q) { upd_clear(q, A(0)); }
static void f_EndUpdate(qd_t *q) { upd_clear(q, A(0)); }
/* local <-> global points through the current port's window: global = local - portRect.topLeft + content.topLeft */
static void port_offset(qd_t *q, int *dv, int *dh)
{
    *dv = *dh = 0;
    if (!is_port(q, cur_port)) return;
    int t, l, b, r, wt, wl, wb, wr;
    get_rect(q, cur_port + PT_RECT, &t, &l, &b, &r);
    uint32_t w = qd_r32(q, cur_port + PT_WINDOW);
    if (is_window(q, w)) get_rect(q, w + WN_BOUNDS, &wt, &wl, &wb, &wr);
    else wt = wl = 0;
    *dv = wt - t;
    *dh = wl - l;
}
static void f_LocalToGlobal(qd_t *q)
{
    int dv, dh;
    port_offset(q, &dv, &dh);
    qd_w16(q, A(0), (uint16_t)((int16_t)qd_r16(q, A(0)) + dv));
    qd_w16(q, A(0) + 2, (uint16_t)((int16_t)qd_r16(q, A(0) + 2) + dh));
}
static void f_GlobalToLocal(qd_t *q)
{
    int dv, dh;
    port_offset(q, &dv, &dh);
    qd_w16(q, A(0), (uint16_t)((int16_t)qd_r16(q, A(0)) - dv));
    qd_w16(q, A(0) + 2, (uint16_t)((int16_t)qd_r16(q, A(0) + 2) - dh));
}
/* kWindowActivationScopeAll (2) for documents and dialogs, Independent (1) for floating, utility, help, toolbar and overlay windows */
static void f_GetWindowActivationScope(qd_t *q)
{
    uint32_t c = is_window(q, A(0)) ? qd_r32(q, A(0) + WN_CLASS) : 6;
    if (A(1)) qd_w32(q, A(1), c == 5 || c == 8 || c == 10 || c == 12 || c == 14 ? 1 : 2);
    RET(noErr);
}
static void f_HideWindow(qd_t *q) { if (is_window(q, A(0))) { qd_w32(q, A(0) + WN_VISIBLE, 0); qd_host_mark_2d(); } }
static void f_IsWindowVisible(qd_t *q) { RET(is_window(q, A(0)) && qd_r32(q, A(0) + WN_VISIBLE)); }
/* windows are never collapsed into the Dock here */
static void f_IsWindowCollapsed(qd_t *q) { RET(0); }
static void f_IsWindowCollapsable(qd_t *q) { RET(is_window(q, A(0))); }
static void f_CollapseWindow(qd_t *q) { RET(0); }
static void f_GetWindowBounds(qd_t *q)
{
    if (is_window(q, A(0)) && A(2)) memcpy(qd_ptr(q, A(2)), qd_ptr(q, A(0) + WN_BOUNDS), 8);
    RET(noErr);
}
/* a window's port follows its size: port rectangle at the origin, pixels grown when needed */
static void resize_window_port(qd_t *q, uint32_t w, int width, int height)
{
    uint32_t port = qd_r32(q, w + WN_PORT), pm = qd_r32(q, qd_r32(q, port + PT_PIXMAP));
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    put_rect(q, port + PT_RECT, 0, 0, height, width);
    int t, l, b, r;
    get_rect(q, pm + 6, &t, &l, &b, &r);
    uint32_t bpr = qd_r16(q, pm + 4) & 0x3FFF;
    if (r - l >= width && b - t >= height && (int)bpr >= width * 4) { put_rect(q, pm + 6, 0, 0, b - t, r - l); return; }
    int nw = width > r - l ? width : r - l, nh = height > b - t ? height : b - t;
    uint32_t nbpr = ((uint32_t)nw * 4 + 15) & ~15u;
    if (nbpr > 0x3FFF) nbpr = 0x3FF0;
    uint32_t base = qd_malloc(q, nbpr * (uint32_t)nh), old = qd_r32(q, pm);
    memset(qd_ptr(q, base), 0xFF, (size_t)nbpr * nh);
    for (int y = 0; y < b - t && old; y++) memcpy(qd_ptr(q, base + (uint32_t)y * nbpr), qd_ptr(q, old + (uint32_t)y * bpr), bpr < nbpr ? bpr : nbpr);
    qd_w32(q, pm, base);
    qd_w16(q, pm + 4, (uint16_t)(nbpr | 0x8000));
    put_rect(q, pm + 6, 0, 0, nh, nw);
}
static void f_SetWindowBounds(qd_t *q)
{
    if (!is_window(q, A(0)) || !A(2)) { RET(paramErr); return; }
    uint8_t prev[8];
    memcpy(prev, qd_ptr(q, A(0) + WN_BOUNDS), 8);
    memcpy(qd_ptr(q, A(0) + WN_BOUNDS), qd_ptr(q, A(2)), 8);
    int t, l, b, r;
    get_rect(q, A(2), &t, &l, &b, &r);
    resize_window_port(q, A(0), r - l, b - t);
    bounds_changed(q, A(0), prev);
    RET(noErr);
}
static void f_SizeWindow(qd_t *q)
{
    if (!is_window(q, A(0))) return;
    int t, l, b, r;
    uint8_t prev[8];
    memcpy(prev, qd_ptr(q, A(0) + WN_BOUNDS), 8);
    get_rect(q, A(0) + WN_BOUNDS, &t, &l, &b, &r);
    put_rect(q, A(0) + WN_BOUNDS, t, l, t + (int16_t)A(2), l + (int16_t)A(1));
    resize_window_port(q, A(0), (int16_t)A(1), (int16_t)A(2));
    bounds_changed(q, A(0), prev);
}
static void f_GetWRefCon(qd_t *q) { RET(is_window(q, A(0)) ? qd_r32(q, A(0) + WN_REFCON) : 0); }
static void f_SetWRefCon(qd_t *q) { if (is_window(q, A(0))) qd_w32(q, A(0) + WN_REFCON, A(1)); }
static uint32_t front_window;

/* window classes, structure, regions, focus */
static void rgn_rect(qd_t *q, uint32_t rgn, int t, int l, int b, int r)
{
    uint32_t p = rgn ? qd_r32(q, rgn) : 0;
    if (p) put_rect(q, p + 2, t, l, b, r);
}
void qd_rgn_rect(qd_t *q, uint32_t rgn, int t, int l, int b, int r) { rgn_rect(q, rgn, t, l, b, r); }
int qd_port_rect(qd_t *q, uint32_t port, int *t, int *l, int *b, int *r)
{
    if (!is_port(q, port)) return 0;
    get_rect(q, port + PT_RECT, t, l, b, r);
    return 1;
}
static void f_GetWindowClass(qd_t *q) { if (A(1)) qd_w32(q, A(1), is_window(q, A(0)) ? qd_r32(q, A(0) + WN_CLASS) : 0); RET(is_window(q, A(0)) ? noErr : (uint32_t)-5600); }
static void f_GetWindowAttributes(qd_t *q) { if (A(1)) qd_w32(q, A(1), is_window(q, A(0)) ? qd_r32(q, A(0) + WN_ATTR) : 0); RET(noErr); }
static void f_ChangeWindowAttributes(qd_t *q)
{
    if (is_window(q, A(0))) qd_w32(q, A(0) + WN_ATTR, (qd_r32(q, A(0) + WN_ATTR) | A(1)) & ~A(2));
    RET(noErr);
}
/* frame widths: a title bar on document windows (top 22), others have none */
static int title_height(qd_t *q, uint32_t w)
{
    uint32_t c = qd_r32(q, w + WN_CLASS);
    return c == 6 || c == 2 || c == 4 || c == 5 ? 22 : c == 8 ? 16 : 0;   /* document, alert-moveable, floating, utility */
}
static void f_GetWindowStructureWidths(qd_t *q)
{
    if (!is_window(q, A(0)) || !A(1)) { RET(paramErr); return; }
    put_rect(q, A(1), title_height(q, A(0)), 0, 0, 0);
    RET(noErr);
}
/* GetWindowRegion(window, code, rgn), global coordinates, as Aqua lays a window out: title bar 0, title text 1,
 * close/zoom/collapse buttons 2/3/7 (left in the title bar), drag 5 (the title bar), grow box 6 (15 x 15 in the
 * bottom right of a resizable window, else empty: programs keep their toolbars clear of it), proxy icon 8 (empty),
 * structure 32 and opaque 35 (title bar and content), content 33 and global port 40, update 34 (empty) */
static void f_GetWindowRegion(qd_t *q)
{
    if (!is_window(q, A(0))) { RET((uint32_t)-5600); return; }
    int t, l, b, r, th = title_height(q, A(0));
    get_rect(q, A(0) + WN_BOUNDS, &t, &l, &b, &r);
    int bt = t - th + (th - 14) / 2;                      /* the title bar buttons: 14 x 14, 7 apart */
    switch (A(1)) {
    case 0: case 5: rgn_rect(q, A(2), t - th, l, t, r); break;
    case 1: rgn_rect(q, A(2), t - th, l + 70, t, r - 70); break;
    case 2: rgn_rect(q, A(2), bt, l + 8, bt + 14, l + 22); break;
    case 7: rgn_rect(q, A(2), bt, l + 29, bt + 14, l + 43); break;
    case 3: rgn_rect(q, A(2), bt, l + 50, bt + 14, l + 64); break;
    case 6:
        if (qd_r32(q, A(0) + WN_ATTR) & 0x10) rgn_rect(q, A(2), b - 15, r - 15, b, r);   /* kWindowResizableAttribute */
        else rgn_rect(q, A(2), 0, 0, 0, 0);
        break;
    case 8: rgn_rect(q, A(2), 0, 0, 0, 0); break;
    case 34: {                                            /* kWindowUpdateRgn: what is invalid and not drawn yet */
        int ut, ul, ub, ur;
        get_rect(q, A(0) + WN_UPD, &ut, &ul, &ub, &ur);
        if (ub > ut && ur > ul) rgn_rect(q, A(2), ut, ul, ub, ur); else rgn_rect(q, A(2), 0, 0, 0, 0);
        break;
    }
    case 33: case 40: rgn_rect(q, A(2), t, l, b, r); break;
    default: rgn_rect(q, A(2), t - th, l, b, r); break;
    }
    RET(noErr);
}
static void f_GetAvailableWindowPositioningBounds(qd_t *q)
{
    int w, h;
    qd_host_screen(&w, &h);
    if (A(1)) put_rect(q, A(1), 22, 0, h, w);       /* below the menu bar */
    RET(noErr);
}
static void f_GetMaxDevice(qd_t *q) { RET(gdevice(q)); }
static void f_IsMenuBarVisible(qd_t *q) { RET(1); }
static uint32_t focus_window;
static void f_SetUserFocusWindow(qd_t *q) { focus_window = A(0) == 0xFFFFFFFFu ? 0 : A(0); RET(noErr); }
static void f_GetUserFocusWindow(qd_t *q) { RET(focus_window ? focus_window : front_window); }
static void f_IsWindowActive(qd_t *q) { RET(is_window(q, A(0)) && (qd_r32(q, A(0) + WN_ACTIVE) || A(0) == front_window)); }
static void f_ActivateWindow(qd_t *q) { if (is_window(q, A(0))) qd_w32(q, A(0) + WN_ACTIVE, A(1) & 0xFF); RET(noErr); }
static void f_GetFrontWindowOfClass(qd_t *q)    /* (class, mustBeVisible) */
{
    for (int i = nwins - 1; i >= 0; i--)
        if (is_window(q, wins[i]) && (A(0) == 0xFFFFFFFFu || qd_r32(q, wins[i] + WN_CLASS) == A(0)) &&
            (!(A(1) & 0xFF) || qd_r32(q, wins[i] + WN_VISIBLE))) { RET(wins[i]); return; }
    RET(0);
}
static void f_GetNextWindowOfClass(qd_t *q)     /* (window, class, mustBeVisible) */
{
    int i = nwins - 1;
    while (i >= 0 && wins[i] != A(0)) i--;
    for (i--; i >= 0; i--)
        if (is_window(q, wins[i]) && (A(1) == 0xFFFFFFFFu || qd_r32(q, wins[i] + WN_CLASS) == A(1)) &&
            (!(A(2) & 0xFF) || qd_r32(q, wins[i] + WN_VISIBLE))) { RET(wins[i]); return; }
    RET(0);
}
/* window groups: one per class plus created ones; levels are not modelled */
#define WGROUP_BASE 0x57470000u
static uint32_t wgroups;
static void f_CreateWindowGroup(qd_t *q) { if (A(1)) qd_w32(q, A(1), WGROUP_BASE + 0x100 + ++wgroups); RET(noErr); }
static void f_GetWindowGroupOfClass(qd_t *q) { RET(WGROUP_BASE + (A(0) & 0xFF)); }
static void f_SetWindowGroup(qd_t *q) { if (is_window(q, A(0))) qd_w32(q, A(0) + WN_GROUP, A(1)); RET(noErr); }
static void f_GetWindowGroup(qd_t *q)
{
    uint32_t g = is_window(q, A(0)) ? qd_r32(q, A(0) + WN_GROUP) : 0;
    RET(g ? g : WGROUP_BASE + (is_window(q, A(0)) ? qd_r32(q, A(0) + WN_CLASS) & 0xFF : 0));
}
static void f_GetWindowGroupLevel(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET(noErr); }
static void f_GetWindowGroupRetainCount(qd_t *q) { RET(1); }
static void f_GetWindowGroupAttributes(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET(noErr); }
/* window properties: (window, creator, tag) -> bytes */
#define MAX_WPROPS 512
static struct { uint32_t win, creator, tag, size, data; } wprops[MAX_WPROPS];
static int nwprops;
static int wprop_find(uint32_t w, uint32_t c, uint32_t t)
{
    for (int i = 0; i < nwprops; i++)
        if (wprops[i].win == w && wprops[i].creator == c && wprops[i].tag == t) return i;
    return -1;
}
static void f_SetWindowProperty(qd_t *q)         /* (window, creator, tag, size, const void *) */
{
    int i = wprop_find(A(0), A(1), A(2));
    if (i < 0) {
        if (nwprops >= MAX_WPROPS) { RET(memFullErr); return; }
        i = nwprops++;
        wprops[i].win = A(0); wprops[i].creator = A(1); wprops[i].tag = A(2); wprops[i].data = 0;
    }
    if (!wprops[i].data || wprops[i].size < A(3)) wprops[i].data = qd_malloc(q, A(3) ? A(3) : 1);
    wprops[i].size = A(3);
    if (A(3)) memcpy(qd_ptr(q, wprops[i].data), qd_ptr(q, A(4)), A(3));
    RET(noErr);
}
static void f_GetWindowProperty(qd_t *q)         /* (window, creator, tag, bufferSize, UInt32 *actual, void *) */
{
    int i = wprop_find(A(0), A(1), A(2));
    if (i < 0) { RET((uint32_t)-5603); return; }   /* errWindowPropertyNotFound */
    uint32_t n = wprops[i].size < A(3) ? wprops[i].size : A(3);
    if (A(4)) qd_w32(q, A(4), wprops[i].size);
    if (A(5) && n) memcpy(qd_ptr(q, A(5)), qd_ptr(q, wprops[i].data), n);
    RET(noErr);
}
static void f_GetWindowPropertySize(qd_t *q)
{
    int i = wprop_find(A(0), A(1), A(2));
    if (i < 0) { RET((uint32_t)-5603); return; }
    if (A(3)) qd_w32(q, A(3), wprops[i].size);
    RET(noErr);
}
static void f_RemoveWindowProperty(qd_t *q)
{
    int i = wprop_find(A(0), A(1), A(2));
    if (i >= 0) wprops[i] = wprops[--nwprops];
    RET(i < 0 ? (uint32_t)-5603 : noErr);
}
/* the root control of a window: a placeholder handle */
static void f_CreateRootControl(qd_t *q)
{
    if (!is_window(q, A(0))) { RET((uint32_t)-5600); return; }
    if (!qd_r32(q, A(0) + WN_ROOT)) qd_w32(q, A(0) + WN_ROOT, qd_new_handle(q, 64));
    if (A(1)) qd_w32(q, A(1), qd_r32(q, A(0) + WN_ROOT));
    RET(noErr);
}
static void f_GetRootControl(qd_t *q)
{
    uint32_t c = is_window(q, A(0)) ? qd_r32(q, A(0) + WN_ROOT) : 0;
    if (A(1)) qd_w32(q, A(1), c);
    RET(c ? noErr : (uint32_t)-30599);              /* errRootAlreadyExists is -30595; no root: -30599 */
}
/* Text Services Manager documents: input goes straight to the program as key events */
static void f_NewTSMDocument(qd_t *q) { static uint32_t n; if (A(2)) qd_w32(q, A(2), 0x54534D00u + ++n); RET(noErr); }
/* Drag Manager: handlers are accepted; no drags arrive */
static void f_NewDragHandlerUPP(qd_t *q) { RET(A(0)); }
static void select_window(qd_t *q, uint32_t w)
{
    if (front_window == w) return;
    if (is_window(q, front_window)) {
        qd_w32(q, front_window + WN_ACTIVE, 0);
        post_window_event(q, front_window, 6);        /* kEventWindowDeactivated */
    }
    front_window = w;
    raise_window(w);
    if (is_window(q, w)) {
        qd_w32(q, w + WN_ACTIVE, 1);
        post_window_event(q, w, 5);                   /* kEventWindowActivated */
    }
    qd_host_mark_2d();
}
static void f_SelectWindow(qd_t *q)
{
    if (getenv("QRX_DARWIN_NO_DEACTIVATE")) front_window = 0;
    select_window(q, A(0));
}
/* the topmost visible window at a global point; part: inContent 3, inDrag (title bar) 4 */
static uint32_t window_at(qd_t *q, int x, int y, int *part)
{
    for (int i = nwins - 1; i >= 0; i--) {
        uint32_t w = wins[i];
        if (!is_window(q, w) || !qd_r32(q, w + WN_VISIBLE)) continue;
        int t, l, b, r, tb = title_height(q, w);
        get_rect(q, w + WN_BOUNDS, &t, &l, &b, &r);
        if (x < l || x >= r || y < t - tb || y >= b) continue;
        if (part) *part = y < t ? 4 : 3;
        return w;
    }
    if (part) *part = 0;
    return 0;
}
static uint32_t key_focus_window(qd_t *q)
{
    uint32_t w = focus_window ? focus_window : front_window;
    return is_window(q, w) ? w : 0;
}
static void f_FrontWindow(qd_t *q) { RET(front_window); }
static void f_DisposeWindow(qd_t *q) { if (front_window == A(0)) front_window = 0; unlist_window(A(0)); qd_host_mark_2d(); }

/* nibs: the windows are created empty (games use them for settings dialogs, which are answered
 * with OK; see RunAppModalLoopForWindow) */
static void f_CreateNibReferenceWithCFBundle(qd_t *q)
{
    const char *n = qd_cf_cstr(q, A(1));
    if (getenv("QRX_DARWIN_TRACE_UI")) fprintf(stderr, "qrx-darwin: nib %s\n", n ? n : "?");
    if (A(2)) qd_w32(q, A(2), 0x514E4942u);
    RET(noErr);
}
static void f_CreateNibReference(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0x514E4942u); RET(noErr); }
static void f_CreateWindowFromNib(qd_t *q)
{
    const char *n = qd_cf_cstr(q, A(1));
    if (getenv("QRX_DARWIN_TRACE_UI")) fprintf(stderr, "qrx-darwin: window %s from nib\n", n ? n : "?");
    if (A(2)) qd_w32(q, A(2), nib_dialog = new_window(q, 0, 0, 400, 600));
    RET(noErr);
}
static void f_CreateMenuBarFromNib(qd_t *q) { RET(noErr); }
static void f_SetMenuBarFromNib(qd_t *q) { RET(noErr); }
static void f_CreateMenuFromNib(qd_t *q) { if (A(2)) qd_w32(q, A(2), 0x514D4E55u); RET(noErr); }

/* controls: one object per (window, signature, id); values are kept */
#define MAX_CONTROLS 512
static struct { uint32_t win, sig; int32_t id, value, min, max; uint32_t ref; } controls[MAX_CONTROLS];
static int ncontrols;
static int ctl_index(uint32_t ref)
{
    for (int i = 0; i < ncontrols; i++) if (controls[i].ref == ref) return i;
    return -1;
}
/* GetControlByID(window, const ControlID *, ControlRef *) */
static void f_GetControlByID(qd_t *q)
{
    uint32_t sig = qd_r32(q, A(1));
    int32_t id = (int32_t)qd_r32(q, A(1) + 4);
    for (int i = 0; i < ncontrols; i++)
        if (controls[i].win == A(0) && controls[i].sig == sig && controls[i].id == id) {
            qd_w32(q, A(2), controls[i].ref);
            RET(noErr);
            return;
        }
    if (ncontrols >= MAX_CONTROLS) { RET(errUnknownControl); return; }
    int i = ncontrols++;
    controls[i].win = A(0);
    controls[i].sig = sig;
    controls[i].id = id;
    controls[i].max = 1;
    controls[i].ref = qd_malloc(q, 16);
    memset(qd_ptr(q, controls[i].ref), 0, 16);
    qd_w32(q, A(2), controls[i].ref);
    RET(noErr);
}
static void f_GetControlValue(qd_t *q) { int i = ctl_index(A(0)); RET(i >= 0 ? controls[i].value : 0); }
static void f_SetControlValue(qd_t *q) { int i = ctl_index(A(0)); if (i >= 0) controls[i].value = (int16_t)A(1); }
static void f_GetControl32BitValue(qd_t *q) { f_GetControlValue(q); }
static void f_SetControl32BitValue(qd_t *q) { int i = ctl_index(A(0)); if (i >= 0) controls[i].value = (int32_t)A(1); }
static void f_SetControlMinimum(qd_t *q) { int i = ctl_index(A(0)); if (i >= 0) controls[i].min = (int16_t)A(1); }
static void f_SetControlMaximum(qd_t *q) { int i = ctl_index(A(0)); if (i >= 0) controls[i].max = (int16_t)A(1); }
static void f_GetControlMaximum(qd_t *q) { int i = ctl_index(A(0)); RET(i >= 0 ? controls[i].max : 0); }
static void f_GetControlMinimum(qd_t *q) { int i = ctl_index(A(0)); RET(i >= 0 ? controls[i].min : 0); }
static void f_GetControlBounds(qd_t *q) { if (A(1)) put_rect(q, A(1), 0, 0, 20, 100); RET(A(1)); }
static void f_GetControlData(qd_t *q) { if (A(5)) qd_w32(q, A(5), 0); RET(noErr); }
static void f_SetControlData(qd_t *q) { RET(noErr); }

/* menus: accepted and forgotten */
static void f_NewMenu(qd_t *q) { uint32_t m = qd_malloc(q, 16); memset(qd_ptr(q, m), 0, 16); RET(m); }
static void f_CountMenuItems(qd_t *q) { RET(0); }
static void f_CreateNewMenu(qd_t *q) { uint32_t m = qd_malloc(q, 16); memset(qd_ptr(q, m), 0, 16); qd_w16(q, m, (uint16_t)A(0)); if (A(2)) qd_w32(q, A(2), m); RET(noErr); }
static void f_GetMenuID(qd_t *q) { RET(A(0) ? (uint32_t)(int16_t)qd_r16(q, A(0)) : 0); }
static void f_CopyMenuItemTextAsCFString(qd_t *q) { if (A(2)) qd_w32(q, A(2), qd_cf_string(q, "")); RET(noErr); }
static void f_GetMenuItemAttributes(qd_t *q) { if (A(2)) qd_w32(q, A(2), 0); RET(noErr); }
static void f_GetIndMenuItemWithCommandID(qd_t *q)
{
    /* menu, commandID, index, MenuRef *outMenu, MenuItemIndex *outIndex: no such item (menus are not kept) */
    if (A(3)) qd_w32(q, A(3), 0);
    if (A(4)) qd_w16(q, A(4), 0);
    RET((uint32_t)-5620);               /* menuItemNotFoundErr */
}
static void f_HMGetHelpMenu(qd_t *q)
{
    static uint32_t m;
    if (!m) { m = qd_malloc(q, 16); memset(qd_ptr(q, m), 0, 16); }
    if (A(0)) qd_w32(q, A(0), m);
    if (A(1)) qd_w16(q, A(1), 1);
    RET(noErr);
}
/* GetProcessBundleLocation(psn, FSRef *): the application bundle */
static void f_GetProcessBundleLocation(qd_t *q)
{
    char b[4096];
    snprintf(b, sizeof b, "%s", q->exe_path ? q->exe_path : ".");
    char *m = strstr(b, "/Contents/MacOS/");
    if (m) *m = 0;
    RET(qd_fsref_from_path(q, A(1), b));
}
/* Icon Services: no icon art yet; every icon is a valid placeholder reference */
static uint32_t icon_seq;
static void put_iconref(qd_t *q, uint32_t out) { if (out) qd_w32(q, out, 0x49430000u + (++icon_seq & 0xffff)); }
static void f_GetIconRef(qd_t *q) { put_iconref(q, A(3)); RET(noErr); }                  /* (vRef, creator, type, IconRef *) */
static void f_RegisterIconRefFromFSRef(qd_t *q) { put_iconref(q, A(3)); RET(noErr); }    /* (creator, type, FSRef *, IconRef *) */
static void f_GetIconRefFromFile(qd_t *q) { put_iconref(q, A(1)); if (A(2)) qd_w16(q, A(2), 0); RET(noErr); }
static void f_GetIconRefFromFileInfo(qd_t *q) { put_iconref(q, A(7)); if (A(8)) qd_w16(q, A(8), 0); RET(noErr); }
static void f_GetIconRefFromTypeInfo(qd_t *q) { put_iconref(q, A(5)); RET(noErr); }
/* Appearance: Lucida Grande 13 for the system fonts, 11 for the small ones */
static void f_GetThemeFont(qd_t *q)    /* (ThemeFontID, ScriptCode, Str255 name, SInt16 *size, Style *) */
{
    static const char nm[] = "Lucida Grande";
    if (A(2)) { qd_ptr(q, A(2))[0] = sizeof nm - 1; memcpy(qd_ptr(q, A(2) + 1), nm, sizeof nm - 1); }
    uint32_t id = A(0);
    if (A(3)) qd_w16(q, A(3), id == 1 || id == 4 || id == 7 || id == 101 || id == 105 ? 11 : id == 5 ? 9 : 13);
    if (A(4)) *qd_ptr(q, A(4)) = 0;
    RET(noErr);
}
static void put_rgb(qd_t *q, uint32_t a, unsigned r, unsigned g, unsigned b)
{
    if (!a) return;
    qd_w16(q, a, r); qd_w16(q, a + 2, g); qd_w16(q, a + 4, b);
}
static void f_LMGetHiliteRGB(qd_t *q) { put_rgb(q, A(0), 0xB5B5, 0xD5D5, 0xFFFF); }
static void f_GetThemeBrushAsColor(qd_t *q)   /* (brush, depth, isColor, RGBColor *) */
{
    int32_t b = (int32_t)A(0);
    if (b == -3 || b == 19) put_rgb(q, A(3), 0xB5B5, 0xD5D5, 0xFFFF);        /* primary highlight, focus highlight */
    else if (b == -4) put_rgb(q, A(3), 0xD4D4, 0xD4D4, 0xD4D4);             /* secondary (inactive) highlight */
    else if (b == 3 || b == 4) put_rgb(q, A(3), 0xB5B5, 0xD5D5, 0xFFFF);
    else if (b == 2 || b == 6 || b == 52) put_rgb(q, A(3), 0, 0, 0);        /* black, primary text */
    else put_rgb(q, A(3), 0xFFFF, 0xFFFF, 0xFFFF);
    RET(noErr);
}
static void f_IsValidIconRef(qd_t *q) { RET(A(0) != 0); }
static void f_GetThemeTextColor(qd_t *q) { put_rgb(q, A(3), 0, 0, 0); RET(noErr); }
/* Authorization Services: no privileges to hand out */
static void f_AuthorizationCreate(qd_t *q) { if (A(3)) qd_w32(q, A(3), 0x41555448); RET(noErr); }
static void f_AuthorizationCopyRights(qd_t *q) { if (A(4)) qd_w32(q, A(4), 0); RET((uint32_t)-60005); } /* errAuthorizationDenied */
static void f_AuthorizationCopyInfo(qd_t *q) { if (A(2)) qd_w32(q, A(2), 0); RET((uint32_t)-60008); }
/* Launch Services handlers: none registered; setting one is accepted */
static void f_LSCopyDefaultRoleHandlerForContentType(qd_t *q) { RET(0); }
static void f_LSCopyDefaultHandlerForURLScheme(qd_t *q) { RET(0); }
static void f_LSSetDefaultRoleHandlerForContentType(qd_t *q) { RET(noErr); }
/* LSCopyItemAttribute(FSRef *, roles, attribute, CFTypeRef *value): no item attributes (kLSAttributeNotFoundErr) */
static void f_LSCopyItemAttribute(qd_t *q) { if (A(3)) qd_w32(q, A(3), 0); RET((uint32_t)-10813); }
static void f_LSCopyItemAttributes(qd_t *q) { if (A(3)) qd_w32(q, A(3), 0); RET((uint32_t)-10813); }
static void f_LSSetDefaultHandlerForURLScheme(qd_t *q) { RET(noErr); }
static void f_LSOpenApplication(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET((uint32_t)-10814); }
static void f_EnableSecureEventInput(qd_t *q) { RET(noErr); }
static void f_DisableSecureEventInput(qd_t *q) { RET(noErr); }
static void f_IsSecureEventInputEnabled(qd_t *q) { RET(0); }

/* Pasteboard Manager: one clipboard in the process; items hold (flavor type, CFData) pairs */
#define PB_ITEMS 16
#define PB_FLAVORS 16
static struct { uint32_t id, nflav, type[PB_FLAVORS], data[PB_FLAVORS]; } pb_item[PB_ITEMS];
static int pb_nitems;
static uint32_t pb_seed = 1;
#define PASTEBOARD_REF 0x50424F44u
static void f_PasteboardCreate(qd_t *q) { if (A(1)) qd_w32(q, A(1), PASTEBOARD_REF); RET(noErr); }
static void f_PasteboardSynchronize(qd_t *q) { RET(0); }               /* no changes from other processes */
static void f_PasteboardClear(qd_t *q) { pb_nitems = 0; pb_seed++; RET(noErr); }
static void f_PasteboardGetItemCount(qd_t *q) { if (A(1)) qd_w32(q, A(1), (uint32_t)pb_nitems); RET(noErr); }
static void f_PasteboardGetItemIdentifier(qd_t *q)    /* (pb, 1-based index, &id) */
{
    int i = (int)A(1) - 1;
    if (i < 0 || i >= pb_nitems) { RET((uint32_t)-25133); return; }   /* badPasteboardIndexErr */
    if (A(2)) qd_w32(q, A(2), pb_item[i].id);
    RET(noErr);
}
static int pb_find(uint32_t id) { for (int i = 0; i < pb_nitems; i++) if (pb_item[i].id == id) return i; return -1; }
static void f_PasteboardPutItemFlavor(qd_t *q)        /* (pb, id, flavorType, CFData, flags) */
{
    int i = pb_find(A(1));
    if (i < 0) {
        if (pb_nitems >= PB_ITEMS) { RET((uint32_t)-25130); return; }
        i = pb_nitems++;
        pb_item[i].id = A(1);
        pb_item[i].nflav = 0;
    }
    const char *t = qd_cf_cstr(q, A(2));
    uint32_t k;
    for (k = 0; k < pb_item[i].nflav; k++)
        if (t && qd_cf_cstr(q, pb_item[i].type[k]) && !strcmp(t, qd_cf_cstr(q, pb_item[i].type[k]))) break;
    if (k == pb_item[i].nflav) {
        if (k >= PB_FLAVORS) { RET((uint32_t)-25130); return; }
        pb_item[i].nflav++;
        pb_item[i].type[k] = qd_cf_string(q, t ? t : "");
    }
    pb_item[i].data[k] = A(3);
    RET(noErr);
}
static void f_PasteboardCopyItemFlavors(qd_t *q)      /* (pb, id, &CFArray of type strings) */
{
    int i = pb_find(A(1));
    if (i < 0) { RET((uint32_t)-25134); return; }     /* badPasteboardItemErr */
    uint32_t a = qd_cf_array(q);
    for (uint32_t k = 0; k < pb_item[i].nflav; k++) qd_cf_array_append(q, a, pb_item[i].type[k]);
    if (A(2)) qd_w32(q, A(2), a);
    RET(noErr);
}
static void f_PasteboardCopyItemFlavorData(qd_t *q)   /* (pb, id, flavorType, &CFData) */
{
    int i = pb_find(A(1));
    const char *t = qd_cf_cstr(q, A(2));
    if (i >= 0 && t)
        for (uint32_t k = 0; k < pb_item[i].nflav; k++)
            if (qd_cf_cstr(q, pb_item[i].type[k]) && !strcmp(t, qd_cf_cstr(q, pb_item[i].type[k]))) {
                if (A(3)) qd_w32(q, A(3), pb_item[i].data[k]);
                RET(noErr);
                return;
            }
    RET((uint32_t)-25135);                              /* badPasteboardFlavorErr */
}
static void f_PasteboardGetItemFlavorFlags(qd_t *q) { if (A(3)) qd_w32(q, A(3), 0); RET(noErr); }
static void f_PasteboardSetPromiseKeeper(qd_t *q) { RET(noErr); }
static void f_PasteboardResolvePromises(qd_t *q) { RET(noErr); }
static void f_NewDragWithPasteboard(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0x44524147u); RET(noErr); }
static void f_LSOpenFromRefSpec(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET((uint32_t)-10814); }   /* kLSApplicationNotFoundErr */
static void f_MPCurrentTaskID(qd_t *q) { RET(1); }
/* Text Encoding Converter on iconv. TextEncoding = base | variant << 16 | format << 26 */
static void f_CreateTextEncoding(qd_t *q) { RET((A(0) & 0xFFFF) | (A(1) & 0x3FF) << 16 | (A(2) & 0x3F) << 26); }
static const char *tec_name(uint32_t e)
{
    uint32_t base = e & 0xFFFF, fmt = e >> 26;
    switch (base) {
    case 0x0000: return "MACINTOSH";
    case 0x0100: case 0x0103: case 0x0104:          /* Unicode 2.0 / 3.x default */
        return fmt == 2 ? "UTF-8" : fmt == 1 ? "UTF-7" : "UTF-16BE";
    case 0x0201: return "ISO-8859-1";
    case 0x0202: return "ISO-8859-2";
    case 0x0205: return "ISO-8859-5";
    case 0x0207: return "ISO-8859-7";
    case 0x020F: return "ISO-8859-15";
    case 0x0500: return "WINDOWS-1252";
    case 0x0501: return "WINDOWS-1250";
    case 0x0502: return "WINDOWS-1251";
    case 0x0503: return "WINDOWS-1253";
    case 0x0600: return "ASCII";
    case 0x0A01: return "SHIFT_JIS";
    case 0x0920: return "EUC-JP";
    case 0x0930: return "EUC-KR";
    case 0x0631: return "GB2312";
    case 0x0A03: return "BIG5";
    case 0x0A02: return "KOI8-R";
    case 0x0001: return "SHIFT_JIS";                 /* kTextEncodingMacJapanese */
    default: return "MACINTOSH";
    }
}
#define MAX_TEC 64
static iconv_t tecs[MAX_TEC];
static void f_TECCreateConverter(qd_t *q)
{
    int i;
    for (i = 1; i < MAX_TEC && tecs[i]; i++) ;
    if (i >= MAX_TEC) { RET((uint32_t)-8783); return; }      /* kTECNoConversionPathErr */
    iconv_t c = iconv_open(tec_name(A(2)), tec_name(A(1)));
    if (c == (iconv_t)-1) { if (A(0)) qd_w32(q, A(0), 0); RET((uint32_t)-8783); return; }
    tecs[i] = c;
    if (A(0)) qd_w32(q, A(0), 0x54450000u | (uint32_t)i);
    RET(noErr);
}
static iconv_t tec_of(uint32_t h) { uint32_t i = h & 0xFFFF; return (h >> 16) == 0x5445 && i < MAX_TEC ? tecs[i] : 0; }
static void f_TECDisposeConverter(qd_t *q)
{
    iconv_t c = tec_of(A(0));
    if (c) { iconv_close(c); tecs[A(0) & 0xFFFF] = 0; }
    RET(noErr);
}
/* TECConvertText(conv, in, inLen, &inRead, out, outLen, &outLen) */
static void f_TECConvertText(qd_t *q)
{
    iconv_t c = tec_of(A(0));
    if (!c) { RET((uint32_t)-50); return; }
    char *in = (char *)qd_ptr(q, A(1)), *out = (char *)qd_ptr(q, A(4));
    size_t il = A(2), ol = A(5), il0 = il, ol0 = ol;
    size_t r = iconv(c, &in, &il, &out, &ol);
    int err = 0;
    while (r == (size_t)-1 && errno == EILSEQ && il && ol) {      /* unmappable: '?' and go on */
        *out++ = '?'; ol--; in++; il--;
        r = iconv(c, &in, &il, &out, &ol);
    }
    if (r == (size_t)-1 && errno == E2BIG) err = -8785;           /* kTECOutputBufferFullStatus */
    if (A(3)) qd_w32(q, A(3), (uint32_t)(il0 - il));
    if (A(6)) qd_w32(q, A(6), (uint32_t)(ol0 - ol));
    RET((uint32_t)err);
}
uint32_t qd_current_port(void) { return cur_port; }
static uint32_t gdevice(qd_t *q);
static void f_GetGWorldDevice(qd_t *q) { RET(gdevice(q)); }
/* PlotIconRefInContext(ctx, const CGRect *, align, transform, const RGBColor *, flags, IconRef): no icon art */
static void f_PlotIconRefInContext(qd_t *q) { RET(noErr); }
static void f_GetMenuHandle(qd_t *q) { static uint32_t m; if (!m) { m = qd_malloc(q, 16); memset(qd_ptr(q, m), 0, 16); } RET(m); }

/* alerts: printed; the default button is pressed */
static void pstr(qd_t *q, uint32_t a, char *out, size_t size)
{
    int n = a ? *qd_ptr(q, a) : 0;
    if ((size_t)n >= size) n = (int)size - 1;
    if (n) memcpy(out, qd_ptr(q, a + 1), n);
    out[n] = 0;
}
static void f_StandardAlert(qd_t *q)
{
    char a[256], b[256];
    pstr(q, A(1), a, sizeof a);
    pstr(q, A(2), b, sizeof b);
    fprintf(stderr, "qrx-darwin: alert: %s %s (type %d, from %08x)\n", a, b, (int16_t)A(0), q->p.cpu.lr);
    if (A(4)) qd_w16(q, A(4), 1);
    RET(noErr);
}
static void f_CreateStandardAlert(qd_t *q)
{
    const char *a = qd_cf_cstr(q, A(1)), *b = qd_cf_cstr(q, A(2));
    fprintf(stderr, "qrx-darwin: alert: %s %s\n", a ? a : "", b ? b : "");
    if (A(4)) qd_w32(q, A(4), 0x51414C54u);
    RET(noErr);
}
static void f_RunStandardAlert(qd_t *q) { if (A(2)) qd_w16(q, A(2), 1); RET(noErr); }
static void f_Alert(qd_t *q) { fprintf(stderr, "qrx-darwin: Alert %d\n", (int16_t)A(0)); RET(1); }
static void f_NumToString(qd_t *q)
{
    char b[32];
    int n = snprintf(b, sizeof b, "%d", (int32_t)A(0));
    *qd_ptr(q, A(1)) = (uint8_t)n;
    memcpy(qd_ptr(q, A(1) + 1), b, n);
}
static void f_StringToNum(qd_t *q)
{
    char b[256];
    pstr(q, A(0), b, sizeof b);
    qd_w32(q, A(1), (uint32_t)atoi(b));
}
/* ======== Apple events: installed handlers and the 'GURL' events of URLs given on the command line ========
 * an AppleEvent here is an AEDesc { 'aevt', 0x41450000 + index }; its direct object is the URL as text */
void qd_ae_queue_url(const char *url)
{
    if (n_ae_queue >= MAX_AE) return;
    ae_queue[n_ae_queue].cls = ae_queue[n_ae_queue].id = FOURCC('G', 'U', 'R', 'L');
    snprintf(ae_queue[n_ae_queue].text, sizeof ae_queue[0].text, "%s", url);
    n_ae_queue++;
}
static int ae_find_handler(uint32_t cls, uint32_t id)
{
    for (int i = n_ae_handlers - 1; i >= 0; i--)
        if ((ae_handlers[i].cls == cls || ae_handlers[i].cls == FOURCC('*', '*', '*', '*'))
            && (ae_handlers[i].id == id || ae_handlers[i].id == FOURCC('*', '*', '*', '*'))) return i;
    return -1;
}
/* waiting events whose handler now exists go out as kEventAppleEvent */
static void ae_post_ready(qd_t *q)
{
    for (int k = 0; k < n_ae_queue; k++)
        if (ae_queue[k].resend_at > 0 && now_s() >= ae_queue[k].resend_at) {
            ae_queue[k].resend_at = 0;
            uint32_t e = new_event(q, FOURCC('e', 'p', 'p', 'c'), 1);
            qd_w32(q, e + EV_CMD, (uint32_t)k + 1);
            post_event(e);
        }
    for (int k = 0; k < n_ae_queue; k++)
        if (!ae_queue[k].posted && ae_find_handler(ae_queue[k].cls, ae_queue[k].id) >= 0) {
            ae_queue[k].posted = 1;
            uint32_t e = new_event(q, FOURCC('e', 'p', 'p', 'c'), 1);
            qd_w32(q, e + EV_CMD, (uint32_t)k + 1);
            post_event(e);
        }
}
static uint32_t ae_run(qd_t *q, int k)
{
    if (k < 0 || k >= n_ae_queue || ae_queue[k].done) return (uint32_t)-1708;   /* errAEEventNotHandled */
    int h = ae_find_handler(ae_queue[k].cls, ae_queue[k].id);
    if (h < 0) return (uint32_t)-1708;
    ae_queue[k].done = 1;
    uint32_t d = qd_malloc(q, 16);
    qd_w32(q, d, FOURCC('a', 'e', 'v', 't')); qd_w32(q, d + 4, 0x41450000u + (uint32_t)k);
    qd_w32(q, d + 8, FOURCC('n', 'u', 'l', 'l')); qd_w32(q, d + 12, 0);
    if (getenv("QRX_DARWIN_TRACE_EVENTS")) fprintf(stderr, "qrx-darwin: apple event '%.4s' '%.4s' %s\n",
        (char *)&(uint32_t){ __builtin_bswap32(ae_queue[k].cls) }, (char *)&(uint32_t){ __builtin_bswap32(ae_queue[k].id) }, ae_queue[k].text);
    uint32_t args[3] = { d, d + 8, ae_handlers[h].refcon };
    return qd_call(q, ae_handlers[h].upp, 3, args);
}
static int ae_index(qd_t *q, uint32_t desc)
{
    if (!desc) return -1;
    uint32_t h = qd_r32(q, desc + 4);
    return (h & 0xFFFF0000u) == 0x41450000u && (h & 0xFFFF) < (uint32_t)n_ae_queue ? (int)(h & 0xFFFF) : -1;
}
/* AESend(ae, reply, mode, ...): an event the program sends to itself (descriptors made from a delivered one)
 * goes back into the queue as kEventAppleEvent; anything else is accepted and dropped */
static void f_AESend(qd_t *q)
{
    int k = ae_index(q, A(0));
    if (A(1)) { qd_w32(q, A(1), FOURCC('n', 'u', 'l', 'l')); qd_w32(q, A(1) + 4, 0); }
    if (k >= 0) {                       /* programs resend to themselves until they are ready: not at once */
        ae_queue[k].done = 0;
        ae_queue[k].resend_at = now_s() + 0.2;
    }
    RET(noErr);
}
/* AEInstallEventHandler(class, id, upp, refcon, isSystem) */
static void f_AEInstallEventHandler(qd_t *q)
{
    if (n_ae_handlers < 64) {
        ae_handlers[n_ae_handlers].cls = A(0); ae_handlers[n_ae_handlers].id = A(1);
        ae_handlers[n_ae_handlers].upp = A(2); ae_handlers[n_ae_handlers].refcon = A(3);
        n_ae_handlers++;
    }
    ae_post_ready(q);
    RET(noErr);
}
/* AERemoveEventHandler(class, id, upp, isSystem): errAEHandlerNotFound (-1717) when it was not installed */
static void f_AERemoveEventHandler(qd_t *q)
{
    for (int i = 0; i < n_ae_handlers; i++)
        if (ae_handlers[i].cls == A(0) && ae_handlers[i].id == A(1) && (!A(2) || ae_handlers[i].upp == A(2))) {
            ae_handlers[i] = ae_handlers[--n_ae_handlers];
            RET(noErr);
            return;
        }
    RET((uint32_t)-1717);
}
/* AEProcessAppleEvent(const EventRecord *): kHighLevelEvent with message = class, where = id */
static void f_AEProcessAppleEvent(qd_t *q)
{
    uint32_t er = A(0);
    if (!er || qd_r16(q, er) != 23) { RET((uint32_t)-1708); return; }
    uint32_t cls = qd_r32(q, er + 2), id = qd_r32(q, er + 10);
    for (int k = 0; k < n_ae_queue; k++)
        if (ae_queue[k].posted && !ae_queue[k].done && ae_queue[k].cls == cls && ae_queue[k].id == id) { RET(ae_run(q, k)); return; }
    RET((uint32_t)-1708);
}
static void put_ae_text(qd_t *q, int k, uint32_t type_out, uint32_t data, uint32_t max, uint32_t size_out)
{
    uint32_t n = (uint32_t)strlen(ae_queue[k].text);
    if (type_out) qd_w32(q, type_out, FOURCC('T', 'E', 'X', 'T'));
    if (data) memcpy(qd_ptr(q, data), ae_queue[k].text, n < max ? n : max);
    if (size_out) qd_w32(q, size_out, n);
}
/* AEGetParamPtr(ae, keyword, desiredType, &type, data, maxSize, &actualSize): only the direct object */
static void f_AEGetParamPtr(qd_t *q)
{
    int k = ae_index(q, A(0));
    if (k < 0 || A(1) != FOURCC('-', '-', '-', '-')) { RET((uint32_t)-1701); return; }
    put_ae_text(q, k, A(3), A(4), A(5), A(6));
    RET(noErr);
}
/* AEGetParamDesc(ae, keyword, desiredType, AEDesc *): a 'TEXT' descriptor that keeps the event's index */
static void f_AEGetParamDescTB(qd_t *q)
{
    int k = ae_index(q, A(0));
    if (k < 0 || A(1) != FOURCC('-', '-', '-', '-') || !A(3)) { RET((uint32_t)-1701); return; }
    qd_w32(q, A(3), FOURCC('T', 'E', 'X', 'T'));
    qd_w32(q, A(3) + 4, 0x41450000u + (uint32_t)k);
    RET(noErr);
}
static void f_AEGetDescDataSize(qd_t *q) { int k = ae_index(q, A(0)); RET(k < 0 ? 0 : (uint32_t)strlen(ae_queue[k].text)); }
static void f_AEGetDescData(qd_t *q)
{
    int k = ae_index(q, A(0));
    if (k < 0) { RET((uint32_t)-1701); return; }
    put_ae_text(q, k, 0, A(1), A(2), 0);
    RET(noErr);
}
/* AEGetAttributePtr: event class and id; nothing else is there (keyMissedKeywordAttr included) */
static void f_AEGetAttributePtr(qd_t *q)
{
    int k = ae_index(q, A(0));
    uint32_t v;
    if (k >= 0 && A(1) == FOURCC('e', 'v', 'c', 'l')) v = ae_queue[k].cls;
    else if (k >= 0 && A(1) == FOURCC('e', 'v', 'i', 'd')) v = ae_queue[k].id;
    else { RET((uint32_t)-1701); return; }
    if (A(3)) qd_w32(q, A(3), FOURCC('t', 'y', 'p', 'e'));
    if (A(4) && A(5) >= 4) qd_w32(q, A(4), v);
    if (A(6)) qd_w32(q, A(6), 4);
    RET(noErr);
}
/* ConvertEventRefToEventRecord: a kEventAppleEvent becomes a kHighLevelEvent record */
static void f_ConvertEventRefToEventRecordTB(qd_t *q)
{
    uint32_t e = A(0), er = A(1);
    if (!er) { RET(0); return; }
    memset(qd_ptr(q, er), 0, 16);
    if (is_event(q, e) && qd_r32(q, e + EV_CLASS) == FOURCC('e', 'p', 'p', 'c')) {
        int k = (int)qd_r32(q, e + EV_CMD) - 1;
        if (k >= 0 && k < n_ae_queue) {
            qd_w16(q, er, 23);
            qd_w32(q, er + 2, ae_queue[k].cls);
            qd_w32(q, er + 10, ae_queue[k].id);
            RET(1);
            return;
        }
    }
    RET(0);
}
/* AEDuplicateDesc(const AEDesc *, AEDesc *): descriptors here are values, so a copy is the same descriptor */
static void f_AEDuplicateDesc(qd_t *q)
{
    if (!A(1)) { RET(paramErr); return; }
    if (A(0)) { qd_w32(q, A(1), qd_r32(q, A(0))); qd_w32(q, A(1) + 4, qd_r32(q, A(0) + 4)); }
    else { qd_w32(q, A(1), FOURCC('n', 'u', 'l', 'l')); qd_w32(q, A(1) + 4, 0); }
    RET(noErr);
}
static uint32_t tsm_active;
static void f_ActivateTSMDocument(qd_t *q) { tsm_active = A(0); RET(noErr); }
static void f_DeactivateTSMDocument(qd_t *q) { if (tsm_active == A(0)) tsm_active = 0; RET(noErr); }
static void f_TSMGetActiveDocument(qd_t *q) { RET(tsm_active); }
static void f_NavError(qd_t *q) { RET(userCanceledErr); }
static void f_ICStart(qd_t *q) { RET(-108); }

/* ======== CoreGraphics displays ======== */
static uint32_t modes;
static uint32_t make_mode(qd_t *q, int w, int h, int i)
{
    uint32_t d = qd_cf_dict(q);
    qd_cf_dict_set(q, d, qd_cf_string(q, "Width"), qd_cf_number(q, w));
    qd_cf_dict_set(q, d, qd_cf_string(q, "Height"), qd_cf_number(q, h));
    qd_cf_dict_set(q, d, qd_cf_string(q, "BitsPerPixel"), qd_cf_number(q, 32));
    qd_cf_dict_set(q, d, qd_cf_string(q, "BitsPerSample"), qd_cf_number(q, 8));
    qd_cf_dict_set(q, d, qd_cf_string(q, "SamplesPerPixel"), qd_cf_number(q, 3));
    qd_cf_dict_set(q, d, qd_cf_string(q, "RefreshRate"), qd_cf_number(q, 60));
    qd_cf_dict_set(q, d, qd_cf_string(q, "Mode"), qd_cf_number(q, i));
    qd_cf_dict_set(q, d, qd_cf_string(q, "IOFlags"), qd_cf_number(q, 7));
    qd_cf_dict_set(q, d, qd_cf_string(q, "kCGDisplayBytesPerRow"), qd_cf_number(q, w * 4));
    qd_cf_dict_set(q, d, qd_cf_string(q, "UsableForDesktopGUI"), qd_cf_bool(q, 1));
    qd_cf_dict_set(q, d, qd_cf_string(q, "kCGDisplayModeIsSafeForHardware"), qd_cf_bool(q, 1));
    qd_cf_dict_set(q, d, qd_cf_string(q, "kCGDisplayModeIsStretched"), qd_cf_bool(q, 0));
    return d;
}
static const int mode_sizes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 1024 }, { 1920, 1080 } };
static uint32_t all_modes(qd_t *q)
{
    if (!modes) {
        modes = qd_cf_array(q);
        for (size_t i = 0; i < sizeof mode_sizes / sizeof *mode_sizes; i++)
            qd_cf_array_append(q, modes, make_mode(q, mode_sizes[i][0], mode_sizes[i][1], (int)i));
    }
    return modes;
}
static uint32_t current_mode(qd_t *q)
{
    int w, h;
    qd_host_screen(&w, &h);
    uint32_t a = all_modes(q);
    for (size_t i = 0; i < sizeof mode_sizes / sizeof *mode_sizes; i++)
        if (mode_sizes[i][0] == w && mode_sizes[i][1] == h)
            return qd_r32(q, qd_r32(q, a + 16) + 4 * i);
    return make_mode(q, w, h, 99);
}
static void f_CGMainDisplayID(qd_t *q) { RET(0x51440001u); }
/* the one display, for the display list queries: (max, CGDirectDisplayID *, CGDisplayCount *) */
static void one_display(qd_t *q, uint32_t max, uint32_t ids, uint32_t count)
{
    if (ids && max) qd_w32(q, ids, 0x51440001u);
    if (count) qd_w32(q, count, max ? 1 : 0);
    RET(0);
}
/* CGGetDisplaysWithRect(CGRect: 4 words, max, ids, count) */
static void f_CGGetDisplaysWithRect(qd_t *q) { one_display(q, A(4), A(5), A(6)); }
/* CGGetDisplaysWithOpenGLDisplayMask(mask, max, ids, count) */
static void f_CGGetDisplaysWithOpenGLDisplayMask(qd_t *q) { one_display(q, A(1), A(2), A(3)); }
static void f_CGDisplayIDToOpenGLDisplayMask(qd_t *q) { RET(1); }
static void f_CGDisplayBitsPerSample(qd_t *q) { RET(8); }
static void f_CGDisplaySamplesPerPixel(qd_t *q) { RET(3); }
static void f_CGDisplayBytesPerRow(qd_t *q) { int w, h; qd_host_screen(&w, &h); RET((uint32_t)w * 4); }
/* CGGetDisplayTransferByFormula(display, then min, max, gamma for red, green, blue): identity */
static void f_CGGetDisplayTransferByFormula(qd_t *q)
{
    for (int i = 0; i < 9; i++) {
        float v = i % 3 == 0 ? 0.0f : 1.0f;
        uint32_t w;
        memcpy(&w, &v, 4);
        if (qd_arg(q, 1 + i)) qd_w32(q, qd_arg(q, 1 + i), w);
    }
    RET(0);
}
static void f_CGShieldingWindowID(qd_t *q) { RET(1); }
static void f_CGDisplayBeamPosition(qd_t *q) { RET(0); }
/* CGGetDisplaysWithPoint(CGPoint (r3, r4 as a struct), max, CGDirectDisplayID *, CGDisplayCount *): one display */
static void f_CGGetDisplaysWithPoint(qd_t *q)
{
    one_display(q, A(2), A(3), A(4));
}
static void f_CGDisplayAvailableModes(qd_t *q) { RET(all_modes(q)); }
static void f_CGDisplayCurrentMode(qd_t *q) { RET(current_mode(q)); }
/* CGDisplayBestModeForParameters(display, bpp, width, height, boolean_t *exact) */
static uint32_t best_mode(qd_t *q, int w, int h, uint32_t exact)
{
    uint32_t a = all_modes(q), best = 0;
    long bd = 1L << 40;
    for (size_t i = 0; i < sizeof mode_sizes / sizeof *mode_sizes; i++) {
        long d = labs((long)mode_sizes[i][0] - w) + labs((long)mode_sizes[i][1] - h);
        if (mode_sizes[i][0] >= w && mode_sizes[i][1] >= h && d < bd) { bd = d; best = qd_r32(q, qd_r32(q, a + 16) + 4 * i); }
    }
    if (!best) best = make_mode(q, w, h, 98), bd = 0;
    if (exact) qd_w32(q, exact, bd == 0);
    return best;
}
static void f_CGDisplayBestModeForParameters(qd_t *q) { RET(best_mode(q, (int)A(2), (int)A(3), A(4))); }
static void f_CGDisplayBestModeForParametersAndRefreshRate(qd_t *q) { RET(best_mode(q, (int)A(2), (int)A(3), A(6))); }
static void f_CGDisplaySwitchToMode(qd_t *q)
{
    int w = (int)qd_cf_number_value(q, qd_cf_dict_get(q, A(1), "Width"));
    int h = (int)qd_cf_number_value(q, qd_cf_dict_get(q, A(1), "Height"));
    if (w > 0 && h > 0) {
        qd_host_set_screen(w, h);
        update_gdevice(q);
    }
    RET(0);
}
static void f_CGDisplayPixelsWide(qd_t *q) { int w, h; qd_host_screen(&w, &h); RET(w); }
static void f_CGDisplayPixelsHigh(qd_t *q) { int w, h; qd_host_screen(&w, &h); RET(h); }
static void f_CGDisplayBitsPerPixel(qd_t *q) { RET(32); }
static void f_CGDisplayBounds(qd_t *q)
{
    /* CGRect by value through r3: origin and size as floats */
    int w, h;
    qd_host_screen(&w, &h);
    float v[4] = { 0, 0, (float)w, (float)h };
    for (int i = 0; i < 4; i++) { uint32_t b; memcpy(&b, &v[i], 4); qd_w32(q, A(0) + 4 * i, b); }
}
/* CGGetDisplayTransferByTable(display, capacity, red, green, blue, uint32 *count): a linear ramp */
static void f_CGGetDisplayTransferByTable(qd_t *q)
{
    uint32_t n = A(1) < 256 ? A(1) : 256;
    for (uint32_t i = 0; i < n; i++) {
        float f = n > 1 ? (float)i / (n - 1) : 1;
        uint32_t b;
        memcpy(&b, &f, 4);
        for (int c = 0; c < 3; c++) if (A(2 + c)) qd_w32(q, A(2 + c) + 4 * i, b);
    }
    if (A(5)) qd_w32(q, A(5), n);
    RET(0);
}
static void f_CGGetActiveDisplayList(qd_t *q)
{
    if (A(1) && A(0)) qd_w32(q, A(1), 0x51440001u);
    if (A(2)) qd_w32(q, A(2), 1);
    RET(0);
}
/* CGWarpMouseCursorPosition(CGPoint): the point's two floats come in r3 and r4 */
static void f_CGWarpMouseCursorPosition(qd_t *q)
{
    float x, y;
    uint32_t a = A(0), b = A(1);
    memcpy(&x, &a, 4);
    memcpy(&y, &b, 4);
    qd_host_warp((int)x, (int)y);
    RET(0);
}
static void f_CGGetLastMouseDelta(qd_t *q) { if (A(0)) qd_w32(q, A(0), 0); if (A(1)) qd_w32(q, A(1), 0); }

/* ======== QuickTime: graphics importers and movies ======== */
typedef struct { int used; uint8_t *rgba; int w, h; uint32_t port; int bt, bl, bb, br; } gi_t;
#define MAX_GI 64
static gi_t gis[MAX_GI];
#define GI_BASE 0x51470000u

static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = n > 0 ? malloc(n) : NULL;
    if (b && fread(b, 1, n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    *len = b ? (size_t)n : 0;
    return b;
}

/* TIFF: strips, no compression or LZW, 8-bit RGB/RGBA/grey, horizontal predictor */
static uint8_t *tiff_decode(const uint8_t *f, size_t len, int *w, int *h)
{
    if (len < 8) return NULL;
    int le = f[0] == 'I';
    #define T16(p) (le ? (uint32_t)((f)[p] | (f)[(p) + 1] << 8) : (uint32_t)((f)[p] << 8 | (f)[(p) + 1]))
    #define T32(p) (le ? (uint32_t)((f)[p] | (f)[(p) + 1] << 8 | (f)[(p) + 2] << 16 | (uint32_t)(f)[(p) + 3] << 24) \
                       : (uint32_t)((uint32_t)(f)[p] << 24 | (f)[(p) + 1] << 16 | (f)[(p) + 2] << 8 | (f)[(p) + 3]))
    uint32_t ifd = T32(4);
    if (ifd + 2 > len) return NULL;
    int n = (int)T16(ifd), width = 0, height = 0, comp = 1, spp = 1, bps = 8, pred = 1, rps = 0, planar = 1;
    uint32_t so_off = 0, so_n = 0, so_type = 4, sc_off = 0, sc_type = 4;
    for (int i = 0; i < n && ifd + 2 + 12 * (i + 1) <= len; i++) {
        uint32_t e = ifd + 2 + 12 * i, tag = T16(e), type = T16(e + 2), cnt = T32(e + 4);
        uint32_t val = type == 3 && cnt == 1 ? T16(e + 8) : T32(e + 8);
        switch (tag) {
        case 256: width = (int)val; break;
        case 257: height = (int)val; break;
        case 258: bps = cnt == 1 ? (int)val : (int)T16(T32(e + 8)); break;
        case 259: comp = (int)val; break;
        case 273: so_n = cnt; so_type = type; so_off = cnt == 1 ? e + 8 : val; break;
        case 277: spp = (int)val; break;
        case 278: rps = (int)val; break;
        case 279: sc_type = type; sc_off = cnt == 1 ? e + 8 : val; break;
        case 284: planar = (int)val; break;
        case 317: pred = (int)val; break;
        }
    }
    if (!width || !height || bps != 8 || planar != 1 || (comp != 1 && comp != 5) || width > 16384 || height > 16384) return NULL;
    if (!rps || rps > height) rps = height;
    size_t row = (size_t)width * spp, total = row * height;
    uint8_t *raw = calloc(1, total), *out = malloc((size_t)width * height * 4);
    size_t pos = 0;
    for (uint32_t s = 0; s < so_n && pos < total; s++) {
        uint32_t off = so_type == 3 ? T16(so_off + 2 * s) : T32(so_off + 4 * s);
        uint32_t cnt = sc_type == 3 ? T16(sc_off + 2 * s) : T32(sc_off + 4 * s);
        if (so_n == 1 && so_off == 0) break;
        if (off + cnt > len) break;
        size_t want = row * rps;
        if (pos + want > total) want = total - pos;
        if (comp == 1) {
            memcpy(raw + pos, f + off, cnt < want ? cnt : want);
        } else {
            /* LZW, MSB-first codes, 9..12 bits */
            static uint16_t prefix[4096];
            static uint8_t suffix[4096], first[4096];
            static uint16_t lens[4096];
            uint8_t stack[4096];
            int next = 258, width_b = 9, old = -1;
            uint32_t bitbuf = 0;
            int bits = 0;
            size_t o = 0;
            const uint8_t *p = f + off, *e = f + off + cnt;
            for (int k = 0; k < 256; k++) { prefix[k] = 0xFFFF; suffix[k] = (uint8_t)k; first[k] = (uint8_t)k; lens[k] = 1; }
            while (o < want) {
                while (bits < width_b && p < e) { bitbuf = bitbuf << 8 | *p++; bits += 8; }
                if (bits < width_b) break;
                int code = (int)(bitbuf >> (bits - width_b)) & ((1 << width_b) - 1);
                bits -= width_b;
                if (code == 256) { next = 258; width_b = 9; old = -1; continue; }
                if (code == 257) break;
                int c = code, sp = 0;
                uint8_t fc;
                if (code < next && (code < 256 || code >= 258)) {
                    fc = first[code];
                } else if (old >= 0) {
                    fc = first[old];
                    stack[sp++] = fc;
                    c = old;
                } else break;
                while (c != 0xFFFF && sp < 4096) { stack[sp++] = suffix[c]; c = c < 256 ? 0xFFFF : prefix[c]; }
                while (sp && o < want) raw[pos + o++] = stack[--sp];
                if (old >= 0 && next < 4096) {
                    prefix[next] = (uint16_t)old;
                    suffix[next] = code < next && (code < 256 || code >= 258) ? first[code] : fc;
                    first[next] = first[old];
                    lens[next] = (uint16_t)(lens[old] + 1);
                    next++;
                    if (next + 1 >= (1 << width_b) && width_b < 12) width_b++;
                }
                old = code;
            }
        }
        pos += want;
    }
    if (pred == 2)
        for (int y = 0; y < height; y++)
            for (size_t x = spp; x < row; x++)
                raw[y * row + x] = (uint8_t)(raw[y * row + x] + raw[y * row + x - spp]);
    for (size_t i = 0; i < (size_t)width * height; i++) {
        const uint8_t *s = raw + i * spp;
        uint8_t *d = out + i * 4;
        if (spp >= 3) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = spp >= 4 ? s[3] : 255; }
        else { d[0] = d[1] = d[2] = s[0]; d[3] = spp == 2 ? s[1] : 255; }
    }
    free(raw);
    *w = width;
    *h = height;
    return out;
    #undef T16
    #undef T32
}
/* icns: the biggest picture it has. PNG entries (ic07..ic14) go to the PNG decoder; the classic ones are
 * 24-bit RGB, each channel packed (n < 0x80: n+1 literal bytes, else repeat the next byte n-125 times),
 * with an 8-bit mask beside them. JPEG 2000 entries are skipped. */
static int icns_unpack(const uint8_t *s, size_t n, uint8_t *rgba, int px)
{
    size_t o = 0;
    for (int ch = 0; ch < 3; ch++) {
        int k = 0;
        while (k < px) {
            if (o >= n) return 0;
            int b = s[o++];
            if (b < 0x80) {
                for (int i = 0; i <= b && k < px; i++) { if (o >= n) return 0; rgba[4 * k++ + ch] = s[o++]; }
            } else {
                if (o >= n) return 0;
                uint8_t v = s[o++];
                for (int i = 0; i < b - 125 && k < px; i++) rgba[4 * k++ + ch] = v;
            }
        }
    }
    return 1;
}
static uint8_t *icns_decode(const uint8_t *d, size_t len, int *w, int *h)
{
    static const struct { char rgb[5], mask[5]; int size, skip; } classic[] = {
        { "it32", "t8mk", 128, 4 }, { "ih32", "h8mk", 48, 0 }, { "il32", "l8mk", 32, 0 }, { "is32", "s8mk", 16, 0 },
    };
    const uint8_t *best_png = NULL;
    size_t best_png_n = 0;
    int best_png_side = 0;
    for (size_t o = 8; o + 8 <= len;) {
        uint32_t n = (uint32_t)d[o + 4] << 24 | (uint32_t)d[o + 5] << 16 | (uint32_t)d[o + 6] << 8 | d[o + 7];
        if (n < 8 || o + n > len) break;
        if (n > 16 && !memcmp(d + o + 8, "\x89PNG", 4)) {
            int side = (int)((uint32_t)d[o + 24] << 24 | (uint32_t)d[o + 25] << 16 | (uint32_t)d[o + 26] << 8 | d[o + 27]);
            if (side > best_png_side && side <= 1024) { best_png = d + o + 8; best_png_n = n - 8; best_png_side = side; }
        }
        o += n;
    }
    if (best_png) {
        int c;
        uint8_t *px = stbi_load_from_memory(best_png, (int)best_png_n, w, h, &c, 4);
        if (px) return px;
    }
    for (unsigned t = 0; t < sizeof classic / sizeof *classic; t++) {
        const uint8_t *rgb = NULL, *mask = NULL;
        size_t rgb_n = 0, mask_n = 0;
        for (size_t o = 8; o + 8 <= len;) {
            uint32_t n = (uint32_t)d[o + 4] << 24 | (uint32_t)d[o + 5] << 16 | (uint32_t)d[o + 6] << 8 | d[o + 7];
            if (n < 8 || o + n > len) break;
            if (!memcmp(d + o, classic[t].rgb, 4)) { rgb = d + o + 8; rgb_n = n - 8; }
            if (!memcmp(d + o, classic[t].mask, 4)) { mask = d + o + 8; mask_n = n - 8; }
            o += n;
        }
        int side = classic[t].size, px = side * side;
        if (!rgb || rgb_n <= (size_t)classic[t].skip) continue;
        uint8_t *out = malloc((size_t)px * 4);
        if (!out) return NULL;
        for (int i = 0; i < px; i++) out[4 * i + 3] = mask && mask_n >= (size_t)px ? mask[i] : 255;
        const uint8_t *src = rgb + classic[t].skip;
        size_t sn = rgb_n - (size_t)classic[t].skip;
        int ok = 1;
        if (sn == (size_t)px * 3)                       /* stored unpacked */
            for (int i = 0; i < px; i++) { out[4 * i] = src[3 * i]; out[4 * i + 1] = src[3 * i + 1]; out[4 * i + 2] = src[3 * i + 2]; }
        else ok = icns_unpack(src, sn, out, px);
        if (!ok) { free(out); continue; }
        *w = *h = side;
        return out;
    }
    return NULL;
}
static uint8_t *decode_image(const uint8_t *data, size_t len, int *w, int *h)
{
    if (len > 4 && ((data[0] == 'M' && data[1] == 'M') || (data[0] == 'I' && data[1] == 'I')))
        return tiff_decode(data, len, w, h);
    if (len > 16 && !memcmp(data, "icns", 4)) return icns_decode(data, len, w, h);
    int c;
    return stbi_load_from_memory(data, (int)len, w, h, &c, 4);
}
/* for ImageIO and NSImage: PNG, JPEG, GIF, BMP, TGA, TIFF -> straight RGBA (malloc'ed) */
uint8_t *qd_decode_image(const uint8_t *data, size_t len, int *w, int *h) { return decode_image(data, len, w, h); }
static void open_importer(qd_t *q, const char *path, uint32_t out)
{
    size_t len;
    uint8_t *d = path ? read_file(path, &len) : NULL;
    int w = 0, h = 0;
    uint8_t *img = d ? decode_image(d, len, &w, &h) : NULL;
    free(d);
    if (!img) {
        fprintf(stderr, "qrx-darwin: cannot decode image %s\n", path ? path : "?");
        if (out) qd_w32(q, out, 0);
        RET(couldNotResolveDataRef);
        return;
    }
    for (int i = 0; i < MAX_GI; i++)
        if (!gis[i].used) {
            gis[i] = (gi_t){ 1, img, w, h, 0, 0, 0, h, w };
            if (out) qd_w32(q, out, GI_BASE + (uint32_t)i);
            RET(noErr);
            return;
        }
    free(img);
    RET(memFullErr);
}
static gi_t *gi_of(uint32_t ci)
{
    uint32_t i = ci - GI_BASE;
    return i < MAX_GI && gis[i].used ? &gis[i] : NULL;
}
static void f_GetGraphicsImporterForFile(qd_t *q)
{
    char path[4096];
    open_importer(q, qd_fsspec_path(q, A(0), path, sizeof path), A(1));
}
static void f_GetGraphicsImporterForFileWithFlags(qd_t *q) { f_GetGraphicsImporterForFile(q); }
static void f_GraphicsImportGetNaturalBounds(qd_t *q)
{
    gi_t *g = gi_of(A(0));
    if (!g) { RET(paramErr); return; }
    put_rect(q, A(1), 0, 0, g->h, g->w);
    RET(noErr);
}
static void f_GraphicsImportGetBoundsRect(qd_t *q)
{
    gi_t *g = gi_of(A(0));
    if (!g) { RET(paramErr); return; }
    put_rect(q, A(1), g->bt, g->bl, g->bb, g->br);
    RET(noErr);
}
static void f_GraphicsImportSetBoundsRect(qd_t *q)
{
    gi_t *g = gi_of(A(0));
    if (!g) { RET(paramErr); return; }
    get_rect(q, A(1), &g->bt, &g->bl, &g->bb, &g->br);
    RET(noErr);
}
static void f_GraphicsImportSetGWorld(qd_t *q)
{
    gi_t *g = gi_of(A(0));
    if (!g) { RET(paramErr); return; }
    g->port = A(1) ? A(1) : cur_port;
    RET(noErr);
}
static void f_GraphicsImportDraw(qd_t *q)
{
    gi_t *g = gi_of(A(0));
    pix_t d;
    if (!g) { RET(paramErr); return; }
    uint32_t port = g->port ? g->port : cur_port;
    if (!is_port(q, port) || !get_pix(q, qd_r32(q, qd_r32(q, port + PT_PIXMAP)), &d)) { RET(paramErr); return; }
    int dw = g->br - g->bl, dh = g->bb - g->bt;
    for (int y = 0; y < dh; y++) {
        int dy = g->bt + y, sy = (int)((int64_t)y * g->h / dh);
        if (dy < d.t || dy >= d.t + d.h) continue;
        for (int x = 0; x < dw; x++) {
            int dx = g->bl + x, sx = (int)((int64_t)x * g->w / dw);
            if (dx < d.l || dx >= d.l + d.w) continue;
            const uint8_t *s = g->rgba + ((size_t)sy * g->w + sx) * 4;
            pix_put(&d, dx, dy, (uint32_t)s[3] << 24 | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2]);
        }
    }
    RET(noErr);
}
static uint32_t image_description(qd_t *q, uint32_t ctype, int w, int h, int depth)
{
    uint32_t hd = qd_new_handle(q, 86), d = qd_r32(q, hd);
    memset(qd_ptr(q, d), 0, 86);
    qd_w32(q, d, 86);
    qd_w32(q, d + 4, ctype);
    qd_w16(q, d + 32, (uint16_t)w);
    qd_w16(q, d + 34, (uint16_t)h);
    qd_w32(q, d + 36, 72 << 16);
    qd_w32(q, d + 40, 72 << 16);
    qd_w16(q, d + 48, 1);
    qd_w16(q, d + 82, (uint16_t)depth);
    qd_w16(q, d + 84, 0xFFFF);
    return hd;
}
static void f_GraphicsImportGetImageDescription(qd_t *q)
{
    gi_t *g = gi_of(A(0));
    if (!g) { RET(paramErr); return; }
    qd_w32(q, A(1), image_description(q, FOURCC('r', 'a', 'w', ' '), g->w, g->h, 32));
    RET(noErr);
}
static void f_GraphicsImportSetQuality(qd_t *q) { RET(noErr); }
static void f_CloseComponent(qd_t *q)
{
    gi_t *g = gi_of(A(0));
    if (g) { free(g->rgba); g->used = 0; }
    RET(noErr);
}
/* DecompressImage(data, ImageDescriptionHandle, PixMapHandle dst, srcRect, dstRect, mode, mask) */
static void f_DecompressImage(qd_t *q)
{
    uint32_t desc = qd_r32(q, A(1)), ctype = qd_r32(q, desc + 4), size = qd_r32(q, desc + 44);
    int iw = (int16_t)qd_r16(q, desc + 32), ih = (int16_t)qd_r16(q, desc + 34), depth = (int16_t)qd_r16(q, desc + 82);
    pix_t d;
    if (!A(2) || !get_pix(q, qd_r32(q, A(2)), &d)) { RET(paramErr); return; }
    int dt, dl, db, dr;
    if (A(4)) get_rect(q, A(4), &dt, &dl, &db, &dr);
    else { dt = d.t; dl = d.l; db = d.t + d.h; dr = d.l + d.w; }
    int w = 0, h = 0;
    uint8_t *img = NULL;
    if (ctype == FOURCC('r', 'a', 'w', ' ')) {
        pix_t s = { qd_ptr(q, A(0)), (int)(((uint32_t)iw * depth / 8 + 3) & ~3u), depth, iw, ih, 0, 0, format_for(depth) };
        blit(&s, 0, 0, ih, iw, &d, dt, dl, db, dr);
        RET(noErr);
        return;
    }
    img = decode_image(qd_ptr(q, A(0)), size ? size : 16u << 20, &w, &h);
    if (!img) {
        static int told;
        if (!told++) fprintf(stderr, "qrx-darwin: codec '%.4s' is not supported\n", (char *)&(uint32_t){ __builtin_bswap32(ctype) });
        RET(-8961);   /* codecErr */
        return;
    }
    pix_t s = { img, w * 4, 32, w, h, 0, 0, FOURCC('R', 'G', 'B', 'A') };
    blit(&s, 0, 0, h, w, &d, dt, dl, db, dr);
    free(img);
    RET(noErr);
}

/* movies: timed by the clock; their sound plays as a stream of qd_sound.c */
typedef struct { int used; double duration, start, stop_at; int playing; uint32_t scale, dur; int stream; } movie_t;
#define MAX_MOVIES 32
static movie_t movies[MAX_MOVIES];
static char movie_files[MAX_MOVIES][1024];
#define MOVIE_BASE 0x514D0000u
static movie_t *movie_of(uint32_t m) { uint32_t i = m - MOVIE_BASE; return i < MAX_MOVIES && movies[i].used ? &movies[i] : NULL; }
static void f_EnterMovies(qd_t *q) { RET(noErr); }
/* OpenMovieFile(const FSSpec *, short *resRefNum, permission) */
static void f_OpenMovieFile(qd_t *q)
{
    char path[4096];
    struct stat st;
    if (!qd_fsspec_path(q, A(0), path, sizeof path) || stat(path, &st) || !S_ISREG(st.st_mode)) { RET(fnfErr); return; }
    for (int i = 0; i < MAX_MOVIES; i++)
        if (!movie_files[i][0]) {
            snprintf(movie_files[i], sizeof movie_files[i], "%s", path);
            if (A(1)) qd_w16(q, A(1), (uint16_t)(2000 + i));
            RET(noErr);
            return;
        }
    RET(-108);
}
static void f_CloseMovieFile(qd_t *q)
{
    int i = (int16_t)A(0) - 2000;
    if (i >= 0 && i < MAX_MOVIES) movie_files[i][0] = 0;
    RET(noErr);
}
/* the length from the 'mvhd' atom */
static double movie_length(const char *path, uint32_t *scale, uint32_t *dur)
{
    size_t len;
    uint8_t *d = read_file(path, &len);
    double r = 0;
    *scale = 600;
    *dur = 0;
    for (size_t i = 4; d && i + 24 < len; i++)
        if (!memcmp(d + i, "mvhd", 4)) {
            const uint8_t *p = d + i + 4;
            if (p[0] == 0) {
                *scale = (uint32_t)p[12] << 24 | p[13] << 16 | p[14] << 8 | p[15];
                *dur = (uint32_t)p[16] << 24 | p[17] << 16 | p[18] << 8 | p[19];
            }
            if (*scale) r = (double)*dur / *scale;
            break;
        }
    free(d);
    return r;
}
/* NewMovieFromFile(Movie *, resRefNum, short *resId, StringPtr name, flags, Boolean *changed) */
static void f_NewMovieFromFile(qd_t *q)
{
    int f = (int16_t)A(1) - 2000;
    if (f < 0 || f >= MAX_MOVIES || !movie_files[f][0]) { RET(-2048); return; }   /* noMovieFound */
    for (int i = 0; i < MAX_MOVIES; i++)
        if (!movies[i].used) {
            movies[i] = (movie_t){ 1, 0, 0, 0, 0, 600, 0, -1 };
            movies[i].stream = qd_stream_open(movie_files[f]);
            movies[i].duration = movie_length(movie_files[f], &movies[i].scale, &movies[i].dur);
            if (movies[i].duration <= 0) movies[i].duration = 1;
            qd_w32(q, A(0), MOVIE_BASE + (uint32_t)i);
            if (A(5)) *qd_ptr(q, A(5)) = 0;
            RET(noErr);
            return;
        }
    RET(-108);
}
static void f_DisposeMovie(qd_t *q) { movie_t *m = movie_of(A(0)); if (m) { qd_stream_close(m->stream); m->used = 0; } }
static void f_StartMovie(qd_t *q)
{
    movie_t *m = movie_of(A(0));
    if (!m) return;
    m->start = now_s();
    m->playing = 1;
    qd_stream_rewind(m->stream);
    qd_stream_play(m->stream, 1);
}
static void f_StopMovie(qd_t *q) { movie_t *m = movie_of(A(0)); if (m) { m->playing = 0; qd_stream_play(m->stream, 0); } }
static void f_GoToBeginningOfMovie(qd_t *q) { movie_t *m = movie_of(A(0)); if (m) { m->start = now_s(); qd_stream_rewind(m->stream); } }
/* SetMovieVolume(movie, short volume): 0x100 = full */
static void f_SetMovieVolume(qd_t *q) { movie_t *m = movie_of(A(0)); if (m) qd_stream_volume(m->stream, (int16_t)A(1)); }
static void f_IsMovieDone(qd_t *q)
{
    movie_t *m = movie_of(A(0));
    RET(!m || (m->playing && now_s() - m->start >= m->duration));
}
static void f_GetMovieDuration(qd_t *q) { movie_t *m = movie_of(A(0)); RET(m ? m->dur : 0); }
static void f_GetMovieTimeScale(qd_t *q) { movie_t *m = movie_of(A(0)); RET(m ? m->scale : 600); }
static void f_GetMovieTime(qd_t *q)
{
    movie_t *m = movie_of(A(0));
    uint32_t t = m && m->playing ? (uint32_t)((now_s() - m->start) * m->scale) : 0;
    if (m && t > m->dur) t = m->dur;
    RET(t);
}
static void f_GetMoviePreferredRate(qd_t *q) { RET(0x10000); }
static void f_GetMovieIndTrack(qd_t *q) { RET(A(0) + 0x100); }
static void f_GetTrackMedia(qd_t *q) { RET(A(0) + 0x100); }
static void f_GetMoviesError(qd_t *q) { RET(noErr); }

/* ======== Sound Manager: sounds in qd_sound.c ======== */
/* GetSoundHeaderOffset(SndListHandle, long *offset) */
static void f_GetSoundHeaderOffset(qd_t *q)
{
    uint32_t p = qd_r32(q, A(0));
    uint16_t fmt = qd_r16(q, p);
    uint32_t o;
    if (fmt == 1) {
        uint16_t nmods = qd_r16(q, p + 2);
        o = 4 + 6 * nmods;
    } else {
        o = 4;
    }
    uint16_t ncmds = qd_r16(q, p + o);
    for (int i = 0; i < ncmds; i++) {
        uint32_t c = p + o + 2 + 8 * i;
        uint16_t cmd = qd_r16(q, c);
        if ((cmd & 0x7FFF) == 80 || (cmd & 0x7FFF) == 81) {
            qd_w32(q, A(1), qd_r32(q, c + 4));
            RET(noErr);
            return;
        }
    }
    qd_w32(q, A(1), o + 2 + 8 * ncmds);
    RET(noErr);
}

/* ======== misc ======== */
static void f_dtox80(qd_t *q)
{
    /* double -> 80-bit extended (big-endian: sign/exponent 16 bits, mantissa 64 bits) */
    uint64_t b = (uint64_t)qd_r32(q, A(0)) << 32 | qd_r32(q, A(0) + 4);
    uint32_t out = A(1);
    int sign = (int)(b >> 63), e = (int)((b >> 52) & 0x7FF);
    uint64_t m = b & ((1ull << 52) - 1);
    uint16_t se;
    uint64_t mant;
    if (!e && !m) { se = (uint16_t)(sign << 15); mant = 0; }
    else if (e == 0x7FF) { se = (uint16_t)(sign << 15 | 0x7FFF); mant = m ? 1ull << 63 | m << 11 : 1ull << 63; }
    else { se = (uint16_t)(sign << 15 | (e - 1023 + 16383)); mant = 1ull << 63 | m << 11; }
    qd_w16(q, out, se);
    put64(q, out + 2, mant);
}
static void f_x80tod(qd_t *q)
{
    uint32_t in = A(0);
    uint16_t se = qd_r16(q, in);
    uint64_t mant = (uint64_t)qd_r32(q, in + 2) << 32 | qd_r32(q, in + 6);
    double d = ldexp((double)mant, (se & 0x7FFF) - 16383 - 63);
    qd_fret(q, se & 0x8000 ? -d : d);
}
static void f_OTInetGetInterfaceInfo(qd_t *q) { RET(-3201); }   /* kOTNotFoundErr */
/* Security: a keychain with nothing in it (errSecItemNotFound), so searches end at once */
static void sec_notfound(qd_t *q) { RET((uint32_t)-25300); }
static void f_SecKeychainCopySearchList(qd_t *q) { if (A(0)) qd_w32(q, A(0), qd_cf_array(q)); RET(0); }
static void f_SecKeychainSearchCreateFromAttributes(qd_t *q) { if (A(3)) qd_w32(q, A(3), qd_cf_array(q)); RET(0); }
static void f_SecKeychainSearchCopyNext(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET((uint32_t)-25300); }

/* ---- DiskArbitration, FSEvents and Carbon file notifications: sessions and streams that exist but
 * never report anything (no disks come and go, no folder changes are watched) ---- */
uint32_t qd_cf_new(qd_t *q, uint32_t tid, uint32_t size);
static void cf_dummy(qd_t *q) { RET(qd_cf_new(q, 61, 8)); }              /* DASessionCreate, FSEventStreamCreate ... */
static void f_FNSubscribe(qd_t *q) { if (A(4)) qd_w32(q, A(4), qd_cf_new(q, 61, 8)); RET(0); }   /* (..., FNSubscriptionRef *) */
static void f_IsValidPort(qd_t *q) { RET(A(0) != 0); }

#define X(n) { "_" #n, f_##n }
#define Z(n) { "_" #n, ret0 }
#define N(n) { "_" #n, noop }
const qd_export_t qd_toolbox[] = {
    /* time */
    X(TickCount), X(GetDateTime), X(UpTime), X(Microseconds), X(AbsoluteToNanoseconds), X(NanosecondsToAbsolute),
    X(AbsoluteToDuration), X(AddDurationToAbsolute), X(SubAbsoluteFromAbsolute), X(MPDelayUntil), X(Delay),
    /* system */
    X(Gestalt), X(GetCurrentProcess), { "_GetFrontProcess", f_GetCurrentProcess }, X(SameProcess),
    X(GetProcessInformation), X(CopyProcessName), X(ProcessInformationCopyDictionary), Z(SetFrontProcess), X(ExitToShell), Z(AutoSleepControl), Z(UpdateSystemActivity),
    Z(GetScriptManagerVariable), Z(SetScriptManagerVariable), Z(SetWindowModality), Z(CFPlugInCreate), Z(GetScriptVariable), X(dtox80), X(x80tod), X(OTInetGetInterfaceInfo),
    { "_mach_port_deallocate", ret0 }, { "_bootstrap_port", NULL, 4 },
    Z(GetApplicationTextEncoding),                  /* kTextEncodingMacRoman */
    /* Security: an empty keychain */
    X(SecKeychainCopySearchList), X(SecKeychainSearchCreateFromAttributes), X(SecKeychainSearchCopyNext),
    { "_SecKeychainItemCopyContent", sec_notfound }, { "_SecKeychainFindGenericPassword", sec_notfound },
    { "_SecKeychainFindInternetPassword", sec_notfound }, { "_SecKeychainItemCopyAttributesAndData", sec_notfound },
    { "_SecKeychainAddGenericPassword", sec_notfound }, { "_SecKeychainAddInternetPassword", sec_notfound },
    { "_SecKeychainItemFreeContent", ret0 }, { "_SecKeychainItemFreeAttributesAndData", ret0 },
    { "_SecKeychainCopyDefault", sec_notfound }, { "_SecKeychainSetUserInteractionAllowed", ret0 },
    /* events */
    X(ReceiveNextEvent), X(GetEventDispatcherTarget), X(GetApplicationEventTarget), X(GetWindowEventTarget),
    X(GetControlEventTarget), X(GetMenuEventTarget), X(GetCurrentEventLoop), X(GetMainEventLoop), X(GetMainEventQueue),
    { "_GetCurrentEventQueue", f_GetMainEventQueue }, X(GetEventClass), X(GetEventKind), X(GetEventTime),
    X(GetCurrentEventTime), X(GetLastUserEventTime), X(CreateEvent), X(PostEventToQueue), X(GetEventParameter),
    X(SetEventParameter), X(InstallEventHandler), X(RemoveEventHandler), X(AddEventTypesToHandler),
    { "_NewEventHandlerUPP", f_NewUPP }, N(DisposeEventHandlerUPP), { "_NewEventLoopTimerUPP", f_NewUPP },
    N(DisposeEventLoopTimerUPP), { "_NewEventLoopIdleTimerUPP", f_NewUPP }, X(SendEventToEventTarget),
    X(CallNextEventHandler), X(ReleaseEvent), X(RetainEvent), X(FlushEventQueue), X(FlushEventsMatchingListFromQueue),
    X(InstallEventLoopTimer), X(RemoveEventLoopTimer), X(SetEventLoopTimerNextFireTime), X(RunApplicationEventLoop),
    X(QuitApplicationEventLoop), X(RunAppModalLoopForWindow), X(QuitAppModalLoopForWindow),
    X(GetNextEvent), X(WaitNextEvent), X(EventAvail), X(FlushEvents), X(GetKeys), X(Button), { "_StillDown", f_Button },
    { "_GetCurrentButtonState", f_Button }, { "_GetCurrentEventButtonState", f_Button },   /* bit 0: the primary button */
    X(GetMouse), X(GetCurrentKeyModifiers), X(KLGetCurrentKeyboardLayout), X(KLGetKeyboardLayoutProperty), X(UCKeyTranslate), X(UCCompareTextDefault), X(LMGetKbdType), { "_GetCurrentEventKeyModifiers", f_GetCurrentKeyModifiers },
    Z(SetEventMask), Z(SetMouseCoalescingEnabled),
    /* QuickDraw */
    X(NewGWorld), X(QTNewGWorldFromPtr), X(NewGWorldFromPtr), X(DisposeGWorld), X(GetGWorld), X(SetGWorld), X(GetPort),
    X(SetPort), { "_MacSetPort", f_SetPort }, X(GetQDGlobalsThePort), X(GetGWorldPixMap), X(GetPortPixMap),
    X(GetPixBaseAddr), X(GetPixRowBytes), X(GetPixDepth), X(GetPixBounds), X(GetPortBitMapForCopyBits), X(GetPortBounds),
    X(CreateNewPort), N(DisposePort), X(LockPixels), N(UnlockPixels), Z(GetPixelsState), N(SetPixelsState),
    N(NoPurgePixels), N(AllowPurgePixels), Z(UpdateGWorld), X(GetMainDevice), X(GetGDevice), N(SetGDevice),
    X(DMGetGDeviceByDisplayID), X(GetDeviceList), X(GetNextDevice), X(CopyBits), X(ForeColor), X(BackColor),
    X(RGBForeColor), X(RGBBackColor), X(PaintRect), X(EraseRect), N(FrameRect), N(MoveTo), N(LineTo), N(TextFont),
    N(TextSize), N(TextFace), N(TextMode), N(DrawString), N(DrawText), Z(StringWidth), N(PenNormal), N(PenSize),
    X(SetRect), X(OffsetRect), X(InsetRect), X(SectRect), X(UnionRect), N(InitCursor), N(HideCursor), N(ShowCursor), N(ObscureCursor),
    N(SetCursor), N(SetThemeCursor), N(QDFlushPortBuffer), Z(QDIsPortBuffered), X(ValidWindowRect),
    /* windows, controls, menus */
    X(CreateNewWindow), X(NewCWindow), X(GetWindowPort), X(GetWindowFromPort), X(ShowWindow), X(HideWindow),
    X(IsWindowVisible), X(IsWindowCollapsed), X(IsWindowCollapsable), X(CollapseWindow), X(GetWindowBounds), X(SetWindowBounds), X(SizeWindow), X(MoveWindow), X(InvalWindowRect), X(LocalToGlobal), X(GlobalToLocal), X(GetWindowActivationScope), Z(SetWindowActivationScope), X(ValidWindowRgn),
    Z(SetPortVisibleRegion), Z(TSMSetDocumentProperty), Z(TSMGetDocumentProperty), Z(TSMRemoveDocumentProperty), X(InvalWindowRgn), X(GetWRefCon),
    X(SetWRefCon), X(SelectWindow), { "_BringToFront", noop }, X(FrontWindow), { "_ActiveNonFloatingWindow", f_FrontWindow },
    X(DisposeWindow), N(SetWTitle), Z(SetWindowTitleWithCFString), Z(RepositionWindow), Z(ChangeWindowAttributes),
    Z(SetWindowAlpha), Z(SetWindowModified), N(DrawControls), N(DrawGrowIcon), X(BeginUpdate), X(EndUpdate),
    X(CreateNibReferenceWithCFBundle), X(CreateNibReference), X(CreateWindowFromNib), X(CreateMenuBarFromNib),
    X(SetMenuBarFromNib), X(CreateMenuFromNib), N(DisposeNibReference),
    X(GetControlByID), X(GetControlValue), X(SetControlValue), X(GetControl32BitValue), X(SetControl32BitValue),
    X(SetControlMinimum), X(SetControlMaximum), X(GetControlMinimum), X(GetControlMaximum),
    { "_SetControl32BitMinimum", f_SetControlMinimum }, { "_SetControl32BitMaximum", f_SetControlMaximum },
    X(GetControlBounds), X(GetControlData), X(SetControlData), N(ShowControl), N(HideControl), Z(EnableControl),
    Z(DisableControl), Z(ActivateControl), Z(DeactivateControl), N(Draw1Control), Z(SetControlTitleWithCFString),
    Z(SetControlFontStyle), Z(SetKeyboardFocus), { "_NewControlUserPaneDrawUPP", f_NewUPP },
    N(DisposeControlUserPaneDrawUPP), { "_NewControlActionUPP", f_NewUPP },
    X(CreateNewMenu), X(GetMenuID), X(CopyMenuItemTextAsCFString), X(GetMenuItemAttributes),
    X(GetIndMenuItemWithCommandID), X(HMGetHelpMenu), X(GetProcessBundleLocation), X(AuthorizationCreate),
    X(LSCopyItemAttribute), X(LSCopyItemAttributes), X(LSCopyDefaultRoleHandlerForContentType), X(LSCopyDefaultHandlerForURLScheme), X(LSSetDefaultRoleHandlerForContentType),
    X(LSSetDefaultHandlerForURLScheme), X(LSOpenApplication), X(EnableSecureEventInput), X(DisableSecureEventInput),
    X(IsSecureEventInputEnabled), X(PasteboardCreate), X(PasteboardSynchronize), X(PasteboardClear), X(PasteboardGetItemCount),
    X(PasteboardGetItemIdentifier), X(PasteboardPutItemFlavor), X(PasteboardCopyItemFlavors), X(PasteboardCopyItemFlavorData),
    X(PasteboardGetItemFlavorFlags), X(PasteboardSetPromiseKeeper), X(PasteboardResolvePromises), X(NewDragWithPasteboard),
    X(AuthorizationCopyRights), X(AuthorizationCopyInfo), X(LSOpenFromRefSpec), X(MPCurrentTaskID),
    Z(AuthorizationFree), Z(AuthorizationFreeItemSet), { "_AuthorizationExecuteWithPrivileges", f_AuthorizationCopyRights },
    N(SetMenuItemIconHandle), Z(InsertMenuItemTextWithCFString), Z(ChangeMenuItemAttributes), N(DeleteMenu),
    Z(SetApplicationDockTileMenu), Z(SetMenuTitleWithCFString), Z(CountMenuItemsWithCommandID), N(SetItemMark),
    N(InvalidateMenuEnabling), X(CreateTextEncoding), X(TECCreateConverter), X(TECDisposeConverter), X(TECConvertText),
    X(GetWindowClass), X(GetWindowAttributes), X(ChangeWindowAttributes), X(GetWindowStructureWidths), X(GetWindowRegion),
    X(GetAvailableWindowPositioningBounds), X(GetMaxDevice), X(IsMenuBarVisible), X(SetUserFocusWindow), X(GetUserFocusWindow),
    X(IsWindowActive), X(ActivateWindow), X(GetFrontWindowOfClass), X(GetNextWindowOfClass), X(CreateWindowGroup),
    X(GetWindowGroupOfClass), X(SetWindowGroup), X(GetWindowGroup), X(GetWindowGroupLevel), X(GetWindowGroupRetainCount),
    X(GetWindowGroupAttributes), Z(SetWindowGroupParent), Z(SetWindowGroupLevel), Z(SetWindowGroupName), Z(ReleaseWindowGroup),
    Z(RetainWindowGroup), Z(SetWindowGroupOwner), Z(ChangeWindowGroupAttributes), Z(SendWindowGroupBehind),
    X(SetWindowProperty), X(GetWindowProperty), X(GetWindowPropertySize), X(RemoveWindowProperty),
    X(CreateRootControl), X(GetRootControl), X(NewTSMDocument), X(ActivateTSMDocument), X(DeactivateTSMDocument), X(TSMGetActiveDocument), X(AEDuplicateDesc), { "_KeyScript", noop },
    Z(DeleteTSMDocument), Z(FixTSMDocument), { "_NewDragTrackingHandlerUPP", f_NewDragHandlerUPP },
    { "_NewDragReceiveHandlerUPP", f_NewDragHandlerUPP }, Z(InstallTrackingHandler), Z(InstallReceiveHandler),
    Z(RemoveTrackingHandler), Z(RemoveReceiveHandler), Z(DisposeDragTrackingHandlerUPP), Z(DisposeDragReceiveHandlerUPP),
    X(SetOrigin), X(LMGetMainDevice), X(GetGWorldDevice), X(PlotIconRefInContext), X(GetIconRef), X(RegisterIconRefFromFSRef), X(GetIconRefFromFile), X(GetIconRefFromFileInfo),
    X(GetIconRefFromTypeInfo), Z(ReleaseIconRef), Z(AcquireIconRef), Z(UnregisterIconRef), Z(PlotIconRef),
    X(IsValidIconRef), X(GetThemeFont), Z(GetApplicationScript), X(LMGetHiliteRGB), X(GetThemeBrushAsColor),
    X(GetThemeTextColor), Z(SCDynamicStoreCopyProxies), Z(SCDynamicStoreCreate), Z(SCDynamicStoreCopyValue),
    Z(RegisterAppearanceClient),
    Z(RestoreApplicationDockTileImage), Z(OverlayApplicationDockTileImage), Z(InitContextualMenus),
    X(NewMenu), N(AppendMenu), Z(AppendMenuItemTextWithCFString), X(CountMenuItems), N(DeleteMenuItems),
    N(DeleteMenuItem), X(GetMenuHandle), N(InsertMenu), N(DrawMenuBar), N(EnableMenuCommand), N(DisableMenuCommand),
    N(EnableMenuItem), N(DisableMenuItem), N(CheckMenuItem), N(SetMenuItemText), Z(SetMenuItemTextWithCFString),
    N(HiliteMenu), N(ClearMenuBar), N(HideMenuBar), N(ShowMenuBar), Z(SetSystemUIMode), Z(GetMenuBarHeight),
    X(StandardAlert), X(CreateStandardAlert), X(RunStandardAlert), X(Alert), { "_StopAlert", f_Alert },
    { "_CautionAlert", f_Alert }, { "_NoteAlert", f_Alert }, N(ParamText), N(SysBeep), N(AlertSoundPlay),
    X(NumToString), X(StringToNum),
    { "_NavGetDefaultDialogOptions", ret0 }, { "_NavGetFile", f_NavError }, { "_NavPutFile", f_NavError },
    { "_NavCompleteSave", ret0 }, { "_NavDisposeReply", ret0 }, { "_ICStart", f_ICStart }, Z(ICStop),
    { "_ICLaunchURL", f_ICStart },
    { "_AECountItems", f_NavError }, { "_AECreateDesc", f_NavError }, Z(AEDisposeDesc), { "_AEGetNthPtr", f_NavError },
    { "_DASessionCreate", cf_dummy }, { "_DAApprovalSessionCreate", cf_dummy }, Z(DASessionScheduleWithRunLoop),
    Z(DASessionUnscheduleFromRunLoop), Z(DAApprovalSessionScheduleWithRunLoop), Z(DAApprovalSessionUnscheduleFromRunLoop),
    Z(DARegisterDiskAppearedCallback), Z(DARegisterDiskDisappearedCallback), Z(DARegisterDiskDescriptionChangedCallback),
    Z(DARegisterDiskMountApprovalCallback), Z(DARegisterDiskUnmountApprovalCallback), Z(DARegisterDiskEjectApprovalCallback),
    Z(DAUnregisterCallback), Z(DAUnregisterApprovalCallback),
    { "_FSEventStreamCreate", cf_dummy }, { "_FSEventStreamCreateRelativeToDevice", cf_dummy }, Z(FSEventStreamScheduleWithRunLoop),
    Z(FSEventStreamUnscheduleFromRunLoop), { "_FSEventStreamStart", ret1 }, Z(FSEventStreamStop), Z(FSEventStreamInvalidate),
    Z(FSEventStreamRelease), Z(FSEventStreamFlushSync), Z(FSEventStreamFlushAsync), Z(FSEventStreamGetLatestEventId),
    Z(FSEventsGetCurrentEventId), X(FNSubscribe), { "_FNSubscribeByPath", f_FNSubscribe }, Z(FNUnsubscribe), X(IsValidPort),
    X(AEInstallEventHandler), Z(AEInstallCoercionHandler), Z(AERemoveCoercionHandler), X(AESend), { "_NewAEEventHandlerUPP", f_NewUPP }, X(AERemoveEventHandler), Z(DisposeAEEventHandlerUPP), X(AEProcessAppleEvent), X(AEGetParamPtr),
    { "_AEGetParamDesc", f_AEGetParamDescTB }, X(AEGetDescDataSize), X(AEGetDescData), X(AEGetAttributePtr),
    { "_ConvertEventRefToEventRecord", f_ConvertEventRefToEventRecordTB },
    /* CoreGraphics */
    X(CGGetDisplaysWithRect), X(CGGetDisplaysWithOpenGLDisplayMask), X(CGDisplayIDToOpenGLDisplayMask),
    X(CGDisplayBitsPerSample), X(CGDisplaySamplesPerPixel), X(CGDisplayBytesPerRow), X(CGGetDisplayTransferByFormula),
    X(CGShieldingWindowID), X(CGDisplayBeamPosition), Z(CGDisplayBaseAddress), Z(CGDisplayAddressForPosition),
    Z(CGDisplayCanSetPalette), Z(CGDisplaySetPalette), Z(CGDisplayWaitForBeamPositionOutsideLines),
    Z(CGSetLocalEventsSuppressionInterval), 
    /* CGContext drawing: qd_cg.c; text drawing through CGFont is not done yet */
    N(CGContextDrawPDFDocument), N(CGContextBeginPage), N(CGContextEndPage),
    X(CGMainDisplayID), X(CGGetDisplaysWithPoint), X(CGDisplayAvailableModes), X(CGDisplayCurrentMode), X(CGDisplayBestModeForParameters),
    X(CGDisplayBestModeForParametersAndRefreshRate), X(CGDisplaySwitchToMode), X(CGDisplayPixelsWide),
    X(CGDisplayPixelsHigh), X(CGDisplayBitsPerPixel), X(CGDisplayBounds), Z(CGDisplayCapture), Z(CGDisplayRelease),
    Z(CGCaptureAllDisplays), Z(CGReleaseAllDisplays), Z(CGDisplayIOServicePort), X(CGGetDisplayTransferByTable),
    Z(CGSetDisplayTransferByTable), Z(CGSetDisplayTransferByFormula), Z(CGDisplayRestoreColorSyncSettings),
    Z(CGDisplayHideCursor), Z(CGDisplayShowCursor), Z(CGAssociateMouseAndMouseCursorPosition),
    X(CGWarpMouseCursorPosition), Z(CGDisplayMoveCursorToPoint), X(CGGetActiveDisplayList), X(CGGetLastMouseDelta),
    { "_CGDisplayIsCaptured", ret0 }, { "_CGShieldingWindowLevel", ret0 }, { "_CGDisplayIsMain", ret1 },
    /* QuickTime */
    X(EnterMovies), N(ExitMovies), X(GetGraphicsImporterForFile), X(GetGraphicsImporterForFileWithFlags),
    X(GraphicsImportGetNaturalBounds), X(GraphicsImportGetBoundsRect), X(GraphicsImportSetBoundsRect),
    X(GraphicsImportSetGWorld), X(GraphicsImportDraw), X(GraphicsImportGetImageDescription), X(GraphicsImportSetQuality),
    { "_GraphicsImportSetMatrix", ret0 }, X(CloseComponent), X(DecompressImage),
    X(OpenMovieFile), X(CloseMovieFile), X(NewMovieFromFile), X(DisposeMovie), X(StartMovie), X(StopMovie),
    X(GoToBeginningOfMovie), X(IsMovieDone), X(GetMovieDuration), X(GetMovieTimeScale), X(GetMovieTime),
    X(GetMoviePreferredRate), X(GetMovieIndTrack), X(GetTrackMedia), X(GetMoviesError), N(MoviesTask),
    Z(PrerollMovie), Z(PrePrerollMovie), N(SetMoviePlayHints), X(SetMovieVolume), Z(LoadMovieIntoRam),
    Z(LoadMediaIntoRam), N(SetMovieRate), N(SetMovieGWorld), N(SetMovieActive), N(SetMovieTimeValue),
    /* Sound Manager */
    X(GetSoundHeaderOffset), { "_NewSndCallBackUPP", f_NewUPP }, N(DisposeSndCallBackUPP),
    { NULL, NULL },
};

__attribute__((constructor)) static void toolbox_init(void) { boot_s = now_s(); }

/* ---- the window and event layer for AppKit (qd_appkit.c) ----
 * NSWindows are toolbox windows (same composition on QRXDesktop); AppKit takes the raw input events and
 * gets the menu bar's choices through hooks instead of Carbon events. */
void (*qd_appkit_menu_hook)(qd_t *q, uint32_t cmd, uint32_t menu, int index);
void (*qd_appkit_menu_open_hook)(qd_t *q, uint32_t menu);

uint32_t qd_tb_window_new(qd_t *q, int t, int l, int b, int r, int wclass)
{
    uint32_t w = new_window(q, t, l, b, r);
    qd_w32(q, w + WN_CLASS, (uint32_t)wclass);
    return w;
}
int qd_tb_title_height(qd_t *q, uint32_t w) { return is_window(q, w) ? title_height(q, w) : 0; }
void qd_tb_window_show(qd_t *q, uint32_t w, int on)
{
    if (!is_window(q, w)) return;
    qd_w32(q, w + WN_VISIBLE, on ? 1 : 0);
    if (on) invalidate_window(q, w);
    qd_host_mark_2d();
}
void qd_tb_window_set_bounds(qd_t *q, uint32_t w, int t, int l, int b, int r)
{
    if (!is_window(q, w)) return;
    put_rect(q, w + WN_BOUNDS, t, l, b, r);
    resize_window_port(q, w, r - l, b - t);
    qd_host_mark_2d();
}
void qd_tb_window_dispose(qd_t *q, uint32_t w)
{
    if (!is_window(q, w)) return;
    if (front_window == w) front_window = 0;
    if (focus_window == w) focus_window = 0;
    unlist_window(w);
    qd_host_mark_2d();
}
void qd_tb_window_select(qd_t *q, uint32_t w) { if (is_window(q, w)) select_window(q, w); }
uint32_t qd_tb_front_window(void) { return front_window; }

/* the next raw input event: 0 none; kinds 1 mouse down, 2 up, 5 moved, 6 dragged, 10 key down, 11 key up,
 * 20 quit requested. Menu bar clicks are handled before (and reach qd_appkit_menu_hook). */
int qd_tb_poll(qd_t *q, qd_tb_event_t *ev)
{
    appkit_mouse = 1;
    memset(ev, 0, sizeof *ev);
    fire_timers(q);
    uint32_t e = next_event(q);
    if (!e) return 0;
    uint32_t cls = qd_r32(q, e + EV_CLASS), kind = qd_r32(q, e + EV_KIND);
    ev->x = (int)qd_r32(q, e + EV_MX);
    ev->y = (int)qd_r32(q, e + EV_MY);
    ev->mods = qd_r32(q, e + EV_KMOD);
    ev->window = qd_r32(q, e + EV_WIN);
    if (cls == FOURCC('m', 'o', 'u', 's')) {
        ev->kind = (int)kind;
        ev->clicks = (int)qd_r32(q, e + EV_KCOD);
    } else if (cls == FOURCC('k', 'e', 'y', 'b')) {
        ev->kind = kind == 1 ? 10 : 11;
        ev->code = (int)qd_r32(q, e + EV_KCOD);
        ev->ch = (int)qd_r32(q, e + EV_KCHR);
        uint32_t t = qd_r32(q, e + EV_TARGET);
        ev->window = t ? t ^ 0x80000000u : 0;
    } else if (cls == FOURCC('a', 'p', 'p', 'l') && kind == 3) {
        ev->kind = 20;
    } else if (cls == FOURCC('w', 'i', 'n', 'd')) {
        ev->kind = kind == 1 ? 30 : kind == 6 ? 31 : 0;     /* update, deactivated */
        if (kind == 1) upd_clear(q, ev->window);
    }
    qd_free(q, e);
    return ev->kind ? 1 : -1;
}
