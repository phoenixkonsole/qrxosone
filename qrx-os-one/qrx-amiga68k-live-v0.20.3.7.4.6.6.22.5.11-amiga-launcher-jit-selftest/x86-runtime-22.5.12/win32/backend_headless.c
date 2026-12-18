/* QRX OS One 22.5.12 - qrx-win32 headless backend: deterministic virtual clock,
 * input from a test script, PPM snapshots of all top-level windows.
 *
 * Script commands (one per line, '#' comments):
 *   wait MS            advance the virtual clock (timers fire, painting happens)
 *   click X Y [l|r|m]  mouse click at client coordinates of the active window
 *   down X Y [b] / up X Y [b] / move X Y
 *   rmove DX DY / rdown [b] / rup [b]   relative to the pointer (games that re-centre it)
 *   clickid ID         click the centre of dialog control ID in the active window
 *   key VK [CHAR]      key press (VK hex like 0x0D or decimal), optional character
 *   type TEXT          type characters (digits, letters, + - * / . = etc.)
 *   menu ID            WM_COMMAND ID to the active window (menu selection)
 *   menubar X          click the menu bar of the active window at X (opens the popup;
 *                      a following "click X Y" selects an item in the popup window)
 *   snap FILE.ppm      render all windows (relative to the output directory)
 *   text ID            print the text of control ID (0 = active window title)
 *   expect ID TEXT     compare the text of control ID, counted as OK / FAIL
 *   settext ID TEXT    WM_SETTEXT to control ID, looked for in every window
 *   peek ADDR [N]      log N dwords of guest memory (ADDR may be *P+OFF: the dword at P, plus OFF)
 *   close              WM_CLOSE to the active window
 *   quit               post WM_QUIT
 */
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "qrxwin.h"

typedef struct hl {
    FILE *script;
    uint64_t now;
    uint64_t pending;
    uint64_t ic;                          /* guest instructions already turned into time */
    int script_done;                      /* the script has ended */
    int line;
    char typebuf[256];
    char waitfor[128];                    /* waitfor TITLE: the script holds until such a window shows */
    int typepos, typeup;
    uint8_t *fb[2];                       /* RTG-direct test double: display buffers */
    int fbn, fbpitch, fbw, fbh;
} hl;

static hl g_hl;
static qevent *hl_pending_up;             /* second half of click / key */

int headless_set_script(qwin *w, const char *path)
{
    (void)w;
    g_hl.script = fopen(path, "r");
    return g_hl.script != NULL;
}

static int hl_init(qwin *w) { (void)w; g_hl.now = 1000; return 1; }
static void hl_create(qwin *w, qwnd *t) { (void)w; t->be = (void *)1; }
static void hl_fb_close(qwin *w, qwnd *t);
static void hl_destroy(qwin *w, qwnd *t) { if (g_hl.fbn) { if (w->fb_lost) w->fb_lost(w, t); hl_fb_close(w, t); } t->be = NULL; }
static void hl_reopen(qwin *w, qwnd *t) { (void)w; (void)t; }   /* the "own screen" is the window itself */

/* display buffers like an RTG card's: pitch wider than the visible line, not page aligned */
static int hl_fb_open(qwin *w, qwnd *t, int nbuf, uint8_t **buf, int *pitch)
{
    int i;
    (void)w;
    if (g_hl.fbn || nbuf < 1 || nbuf > 2 || t->fs_bpp != 8) return 0;
    g_hl.fbw = t->fs_w; g_hl.fbh = t->fs_h;
    g_hl.fbpitch = (t->fs_w + 64) & ~63;      /* always wider than the line */
    for (i = 0; i < nbuf; i++) {
        uint8_t *m = (uint8_t *)calloc(1, (size_t)g_hl.fbpitch * (size_t)g_hl.fbh + 4096u + 100u);
        if (!m) { while (i--) free(g_hl.fb[i]); return 0; }
        g_hl.fb[i] = m;
        buf[i] = m + 100;
    }
    g_hl.fbn = nbuf;
    *pitch = g_hl.fbpitch;
    return nbuf;
}
/* "displaying" = converting the buffer into the window surface that snapshots read */
static uint8_t *hl_fb_show(qwin *w, qwnd *t, int i, const uint32_t *pal)
{
    int x, y, ww, hh;
    const uint8_t *b;
    if (i < 0 || i >= g_hl.fbn) return NULL;
    b = g_hl.fb[i] + 100;
    surf_resize(&t->surf, t->cw, t->ch);
    ww = g_hl.fbw < t->surf.w ? g_hl.fbw : t->surf.w;
    hh = g_hl.fbh < t->surf.h ? g_hl.fbh : t->surf.h;
    for (y = 0; y < hh; y++)
        for (x = 0; x < ww; x++) t->surf.pix[(size_t)y * (size_t)t->surf.w + (size_t)x] = pal[b[(size_t)y * (size_t)g_hl.fbpitch + (size_t)x]];
    t->present = 1;
    (void)w;
    return g_hl.fb[i] + 100;
}
static void hl_fb_close(qwin *w, qwnd *t)
{
    int i;
    (void)w; (void)t;
    for (i = 0; i < g_hl.fbn; i++) { free(g_hl.fb[i]); g_hl.fb[i] = NULL; }
    g_hl.fbn = 0;
}
static void hl_present(qwin *w, qwnd *t) { (void)w; (void)t; }
static void hl_title(qwin *w, qwnd *t) { (void)w; (void)t; }
static void hl_menu(qwin *w, qwnd *t) { (void)w; (void)t; }
/* deterministic virtual clock: script waits plus executed guest instructions
 * (HL_IPMS per millisecond), so busy game loops (PeekMessage + GetTickCount) see
 * time pass and scripted events still arrive */
#define HL_IPMS 10000u
static uint64_t hl_ipms(void)       /* QRX_HL_IPMS: other CPU/clock ratios (e.g. an emulator in warp mode) */
{
    static uint64_t v;
    if (!v) { const char *e = getenv("QRX_HL_IPMS"); v = e && strtoul(e, NULL, 0) ? strtoul(e, NULL, 0) : HL_IPMS; }
    return v;
}
/* Without a script nothing drives the clock but the program, and one that only sleeps would wait
 * forever: then time is the real time, as on QRX OS One 64 where this is the only backend. */
#if defined(__m68k64__)
static uint64_t real_ms(void) { return *(volatile uint64_t *)0xFFFFFFFF00000300ull / 1000u; }   /* board clock */
uint64_t qw_real_us(void) { return *(volatile uint64_t *)0xFFFFFFFF00000300ull; }
#else
#include <time.h>
static uint64_t real_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u; }
uint64_t qw_real_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u; }
#endif
/* QRX_HL_REALTIME=1: the clock is the real one also while a script runs, and its waits take
 * real time. Benchmarks then measure what this machine does (the emulator, the renderer), not
 * a virtual CPU of 10 million instructions a second with a GPU of QRX_HG_MPIXELS. */
#define real_ms_fwd real_ms
static int hl_realtime(void)
{
    static int v = -1;
    if (v < 0) { const char *e = getenv("QRX_HL_REALTIME"); v = e && atoi(e) > 0; }
    return v;
}
static void hl_sleep_ms(uint64_t ms)
{
#if defined(__m68k64__)
    uint64_t end = real_ms_fwd() + ms;
    while (real_ms_fwd() < end) ;
#else
    struct timespec t;
    t.tv_sec = (time_t)(ms / 1000u); t.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&t, NULL);
#endif
}
static void hl_tick(qwin *w)
{
    if (hl_realtime() && g_hl.script && !g_hl.script_done) {
        static uint64_t base;
        uint64_t r = real_ms(), nn;
        if (!base) base = r - g_hl.now;
        nn = r - base;
        if (nn > g_hl.now) {
            uint64_t d = nn - g_hl.now;
            g_hl.now = nn;
            g_hl.pending = g_hl.pending > d ? g_hl.pending - d : 0;
        }
        qw_ec64_mix(w);
        return;
    }
    if (!g_hl.script || g_hl.script_done) {
        static uint64_t base;
        uint64_t r = real_ms();
        if (!base) base = r - g_hl.now;
        if (r - base > g_hl.now) g_hl.now = r - base;
        qw_ec64_mix(w);
        return;
    }
    uint64_t ipms = hl_ipms(), d = (x86_icount(&w->cpu) - g_hl.ic) / ipms;
    if (qw_gpu_pixels && !hl_realtime()) {
        /* The GPU takes time too: its pixels at QRX_HG_MPIXELS million per second (200, a
           graphics card of 1999). Otherwise a program sees an infinitely fast one, and a
           fill-rate test draws thousands of frames in its few seconds. 0 turns it off. */
        static uint64_t mpix = ~0ull, last, rest;
        uint64_t p = qw_gpu_pixels();
        if (mpix == ~0ull) { const char *e = getenv("QRX_HG_MPIXELS"); mpix = e ? strtoull(e, NULL, 0) : 200u; }
        if (mpix && p > last) {
            uint64_t ms;
            rest += p - last;
            ms = rest / (mpix * 1000u);
            rest -= ms * mpix * 1000u;
            if (ms) { g_hl.now += ms; g_hl.pending = g_hl.pending > ms ? g_hl.pending - ms : 0; }
        }
        last = p;
    }
    if (!d) return;
    g_hl.ic += d * ipms;
    g_hl.now += d;
    g_hl.pending = g_hl.pending > d ? g_hl.pending - d : 0;
    qw_ec64_mix(w);
}
static uint64_t hl_now(qwin *w) { hl_tick(w); return g_hl.now; }

static int vk_of_char(int ch)
{
    if (ch >= 'a' && ch <= 'z') return ch - 32;
    if (ch >= 'A' && ch <= 'Z') return ch;
    if (ch >= '0' && ch <= '9') return ch;
    switch (ch) {
    case '+': return 0x6B; case '-': return 0x6D; case '*': return 0x6A; case '/': return 0x6F;
    case '.': return 0x6E; case ',': return 0xBC; case '=': return 0xBB; case '\n': return 0x0D;
    case ' ': return 0x20; case 8: return 0x08; case 27: return 0x1B;
    default: return 0;
    }
}

static int hl_wait(qwin *w, uint32_t timeout, qevent *ev)
{
    char line[512], *cmd, *rest;
    hl_tick(w);
    for (;;) {
        if (g_hl.waitfor[0]) {
            if (!qw_user_has_window(w, g_hl.waitfor)) {
                if (hl_realtime()) { hl_sleep_ms(timeout < 20u ? timeout : 20u); hl_tick(w); return 0; }
                g_hl.now += timeout; return 0;
            }
            qw_log(w, "script: window \"%s\" is there", g_hl.waitfor);
            g_hl.waitfor[0] = 0;
        }
        if (g_hl.pending) {
            uint64_t adv = timeout < g_hl.pending ? timeout : g_hl.pending;
            if (hl_realtime()) { hl_sleep_ms(adv < 20u ? adv : 20u); hl_tick(w); return 0; }
            g_hl.now += adv;
            g_hl.pending -= adv;
            return 0;
        }
        if (g_hl.typebuf[g_hl.typepos]) {            /* typing in progress: down, then up */
            int ch = (unsigned char)g_hl.typebuf[g_hl.typepos];
            ev->vk = vk_of_char(ch);
            ev->ch = ch;
            if (!g_hl.typeup) { ev->type = QE_KEYDOWN; g_hl.typeup = 1; }
            else { ev->type = QE_KEYUP; g_hl.typeup = 0; g_hl.typepos++; g_hl.pending = 30; }
            return 1;
        }
        if (!g_hl.script || !fgets(line, sizeof(line), g_hl.script)) {
            if (g_hl.script) g_hl.script_done = 1;      /* from now on the clock is the real one */
            return -1;
        }
        g_hl.line++;
        line[strcspn(line, "\r\n")] = 0;
        cmd = line;
        while (isspace((unsigned char)*cmd)) cmd++;
        if (!*cmd || *cmd == '#') continue;
        rest = cmd;
        while (*rest && !isspace((unsigned char)*rest)) rest++;
        if (*rest) *rest++ = 0;
        while (isspace((unsigned char)*rest)) rest++;
        memset(ev, 0, sizeof(*ev));
        if (!strcmp(cmd, "wait")) { g_hl.pending = strtoull(rest, NULL, 0); if (!g_hl.pending) g_hl.pending = 1; continue; }
        if (!strcmp(cmd, "rmove") || !strcmp(cmd, "rdown") || !strcmp(cmd, "rup")) {   /* relative to where the pointer is */
            char b = 'l';
            if (cmd[1] == 'm') sscanf(rest, "%d %d", &ev->x, &ev->y); else sscanf(rest, "%c", &b);
            ev->button = b == 'r' ? 2 : b == 'm' ? 3 : 1;
            ev->arg[0] = 'r';
            ev->type = cmd[1] == 'm' ? QE_MOUSEMOVE : cmd[1] == 'd' ? QE_MOUSEDOWN : QE_MOUSEUP;
            return 1;
        }
        if (!strcmp(cmd, "click") || !strcmp(cmd, "down") || !strcmp(cmd, "up") || !strcmp(cmd, "move")) {
            char b = 'l';
            sscanf(rest, "%d %d %c", &ev->x, &ev->y, &b);
            ev->button = b == 'r' ? 2 : b == 'm' ? 3 : 1;
            if (!strcmp(cmd, "click")) {             /* button down now, button up on the next call */
                static qevent up;
                ev->type = QE_MOUSEDOWN;
                up = *ev;
                up.type = QE_MOUSEUP;
                hl_pending_up = &up;
                return 1;
            }
            ev->type = !strcmp(cmd, "down") ? QE_MOUSEDOWN : !strcmp(cmd, "up") ? QE_MOUSEUP : QE_MOUSEMOVE;
            return 1;
        }
        if (!strcmp(cmd, "clickid")) { ev->type = QE_CLICKID; ev->id = atoi(rest); return 1; }
        if (!strcmp(cmd, "key")) {
            char *e;
            ev->vk = (int)strtol(rest, &e, 0);
            while (isspace((unsigned char)*e)) e++;
            ev->ch = *e ? (unsigned char)*e : 0;
            ev->type = QE_KEYDOWN;
            {
                static qevent ku;
                ku = *ev; ku.type = QE_KEYUP;
                hl_pending_up = &ku;
            }
            return 1;
        }
        if (!strcmp(cmd, "keydown") || !strcmp(cmd, "keyup")) {   /* held keys: games read several at once */
            ev->vk = (int)strtol(rest, NULL, 0);
            ev->type = cmd[3] == 'd' ? QE_KEYDOWN : QE_KEYUP;
            return 1;
        }
        if (!strcmp(cmd, "type")) { snprintf(g_hl.typebuf, sizeof(g_hl.typebuf), "%s", rest); g_hl.typepos = 0; g_hl.typeup = 0; continue; }
        if (!strcmp(cmd, "menubar")) { ev->type = QE_MENUBAR; ev->x = atoi(rest); return 1; }
        if (!strcmp(cmd, "menu")) { ev->type = QE_MENU; ev->id = (int)strtol(rest, NULL, 0); return 1; }
        if (!strcmp(cmd, "settext")) {                /* settext ID TEXT: WM_SETTEXT to that control (any window) */
            char *e;
            ev->id = (int)strtol(rest, &e, 0);
            while (isspace((unsigned char)*e)) e++;
            snprintf(ev->arg, sizeof(ev->arg), "%s", e);
            ev->type = QE_SETTEXT;
            return 1;
        }
        if (!strcmp(cmd, "peek")) { ev->type = QE_PEEK; snprintf(ev->arg, sizeof(ev->arg), "%s", rest); return 1; }
        if (!strcmp(cmd, "snap")) {
            ev->type = QE_SNAP;
            if (rest[0] == '/') snprintf(ev->arg, sizeof(ev->arg), "%s", rest);
            else {
                /* AmigaDOS: no '/' after "VOL:"; "" is the current directory */
                const char *od = w->outdir;
                size_t L = strlen(od);
                if (!L || !strcmp(od, ".")) snprintf(ev->arg, sizeof(ev->arg), "%s", rest);
                else if (od[L - 1] == '/' || od[L - 1] == ':') snprintf(ev->arg, sizeof(ev->arg), "%s%s", od, rest);
                else snprintf(ev->arg, sizeof(ev->arg), "%s/%s", od, rest);
            }
            return 1;
        }
        if (!strcmp(cmd, "text")) { ev->type = QE_TEXT; ev->id = atoi(rest); return 1; }
        if (!strcmp(cmd, "expect")) {
            char *e;
            ev->type = QE_EXPECT;
            ev->id = (int)strtol(rest, &e, 0);
            while (isspace((unsigned char)*e)) e++;
            snprintf(ev->arg, sizeof(ev->arg), "%s", e);
            return 1;
        }
        if (!strcmp(cmd, "trace")) { w->trace = atoi(rest); continue; }   /* API trace from here on (-T) */
        if (!strcmp(cmd, "waitfor")) { snprintf(g_hl.waitfor, sizeof(g_hl.waitfor), "%s", rest); continue; }
        if (!strcmp(cmd, "close")) { ev->type = QE_CLOSE; return 1; }
        if (!strcmp(cmd, "quit")) { ev->type = QE_QUIT; return 1; }
        qw_log(w, "script line %d: unknown command '%s'", g_hl.line, cmd);
    }
}

static int hl_wait_outer(qwin *w, uint32_t timeout, qevent *ev)
{
    if (hl_pending_up) { *ev = *hl_pending_up; hl_pending_up = NULL; return 1; }
    return hl_wait(w, timeout, ev);
}

static void hl_shutdown(qwin *w) { (void)w; if (g_hl.script) fclose(g_hl.script); g_hl.script = NULL; }

const qbackend qw_headless = { "headless", hl_init, hl_create, hl_destroy, hl_present, hl_title, hl_menu, hl_wait_outer, hl_now, hl_shutdown, NULL, hl_reopen,
                                  hl_fb_open, hl_fb_show, hl_fb_close };
