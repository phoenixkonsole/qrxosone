/* QRX OS One - qrx-x64's X server on QRX OS One 64 (AROS): each mapped top-level window is an Intuition
 * window on the public screen (QRXDesktop); override-redirect ones (menus, tooltips) without a frame.
 * Pictures go out with WritePixelArray; mouse, keys, the close gadget and activation come back as
 * X events. Included by qrx_xsrv.c. */
#include <cybergraphx/cybergraphics.h>
#include <devices/inputevent.h>
#include <exec/types.h>
#include <intuition/intuition.h>
#include <proto/cybergraphics.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
struct Library *CyberGfxBase;
typedef struct { struct Window *win; struct Screen *screen; } xnative;
static int native_trace(void) { static int t = -1; if (t < 0) t = getenv("QRX_XSRV_TRACE") != NULL; return t; }
#define NT(...) do { if (native_trace()) { fprintf(stderr, "[qrx-xsrv aros] " __VA_ARGS__); fflush(stderr); } } while (0)

static void native_screen_size(int *w, int *h)
{
    struct Screen *s = LockPubScreen(NULL);
    if (s) { *w = s->Width; *h = s->Height; UnlockPubScreen(NULL, s); }
}
static void native_title(win *w)
{
    xnative *b = (xnative *)w->native;
    prop *p = prop_find(w, 39);                                   /* WM_NAME */
    static char t[128];
    if (!b || !p || p->format != 8) return;
    snprintf(t, sizeof t, "%.*s", (int)(p->n < 127 ? p->n : 127), (const char *)p->data);
    SetWindowTitles(b->win, (CONST_STRPTR)t, (CONST_STRPTR)-1);
}
static void native_open(win *w)
{
    xnative *b;
    if (w->native || w->inputonly) return;
    if (!CyberGfxBase) CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 40);
    if (!(b = (xnative *)calloc(1, sizeof *b))) return;
    NT("open window %#x %dx%d at %d,%d%s\n", (unsigned)w->id, w->w, w->h, w->x, w->y, w->override ? " (override)" : "");
    if (!(b->screen = LockPubScreen(NULL))) { free(b); return; }
    if (w->override)
        b->win = OpenWindowTags(NULL, WA_PubScreen, (IPTR)b->screen, WA_Left, (ULONG)(w->x < 0 ? 0 : w->x), WA_Top, (ULONG)(w->y < 0 ? 0 : w->y),
                                WA_Width, (ULONG)w->w, WA_Height, (ULONG)w->h, WA_Borderless, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                                WA_SimpleRefresh, TRUE, WA_IDCMP, IDCMP_REFRESHWINDOW | IDCMP_RAWKEY | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE, TAG_DONE);
    else
        b->win = OpenWindowTags(NULL, WA_PubScreen, (IPTR)b->screen, WA_Title, (IPTR)"X", WA_Left, (ULONG)(w->x < 0 ? 0 : w->x),
                                WA_Top, (ULONG)(w->y < 0 ? 0 : w->y), WA_InnerWidth, (ULONG)w->w, WA_InnerHeight, (ULONG)w->h,
                                WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE,
                                WA_ReportMouse, TRUE, WA_SimpleRefresh, TRUE,
                                WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW | IDCMP_RAWKEY | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE |
                                          IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW, TAG_DONE);
    NT("window %#x: %s\n", (unsigned)w->id, b->win ? "open" : "OpenWindowTags failed");
    if (!b->win) { UnlockPubScreen(NULL, b->screen); free(b); return; }
    w->native = b; w->dirty = 1; g_dirty = 1;
    native_title(w);
}
static void native_close(win *w)
{
    xnative *b = (xnative *)w->native;
    if (!b) return;
    NT("close window %#x\n", (unsigned)w->id);
    CloseWindow(b->win);
    UnlockPubScreen(NULL, b->screen);
    free(b); w->native = NULL;
}
static void native_present(win *top, const uint32_t *img)
{
    xnative *b = (xnative *)top->native;
    if (!b) return;
    NT("present %#x %dx%d\n", (unsigned)top->id, top->w, top->h);
    WritePixelArray((APTR)img, 0, 0, (UWORD)(top->w * 4), b->win->RPort, b->win->BorderLeft, b->win->BorderTop,
                    (UWORD)top->w, (UWORD)top->h, RECTFMT_ARGB);
    NT("presented %#x\n", (unsigned)top->id);
}
/* Amiga raw key codes to the X keycodes of keysyms() */
static int amiga_to_x(int raw)
{
    static const uint8_t t[0x68] = {
        49, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 51, 0, 0,          /* 00: ` 1..0 - = \ */
        24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 0, 0, 0, 0,            /* 10: q..] */
        38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 0, 0, 0, 0, 0,             /* 20: a..' */
        0, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 0, 0, 0, 0, 0,              /* 30: z../ */
        65, 22, 23, 36, 36, 9, 119, 0, 0, 0, 0, 0, 111, 116, 114, 113,          /* 40: space bs tab enter enter esc del, cursor */
        67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 0, 0, 0, 0, 0, 0,              /* 50: F1..F10 */
        50, 62, 66, 37, 64, 108, 133, 134 };                                    /* 60: shifts, caps, ctrl, alts, amigas */
    return raw >= 0 && raw < 0x68 ? t[raw] : 0;
}
static win *pick(win *w, int x, int y, int *ox, int *oy)         /* the deepest mapped window at x, y (relative to w) */
{
    win *c, *hit = NULL;
    for (c = w->child; c; c = c->next) if (c->mapped && x >= c->x && y >= c->y && x < c->x + c->w && y < c->y + c->h) hit = c;
    if (!hit) { *ox = x; *oy = y; return w; }
    return pick(hit, x - hit->x, y - hit->y, ox, oy);
}
static uint16_t g_state;                                          /* modifier and button state */
static void pointer_event(win *top, int type, int detail, int x, int y, uint32_t mask)
{
    int ex, ey;
    win *w = pick(top, x, y, &ex, &ey);
    for (; w && w != &g_root; w = w->parent) {
        int i;
        for (i = 0; i < w->nsel; i++) if (w->sel[i].mask & mask) break;
        if (i < w->nsel) {
            uint8_t e[32] = { 0 };
            int ax, ay;
            abs_pos(w, &ax, &ay);
            e[0] = (uint8_t)type; e[1] = (uint8_t)detail; w32(e + 4, now_ms()); w32(e + 8, XS_ROOT); w32(e + 12, w->id);
            w16(e + 20, (uint32_t)(ax + ex)); w16(e + 22, (uint32_t)(ay + ey)); w16(e + 24, (uint32_t)ex); w16(e + 26, (uint32_t)ey);
            w16(e + 28, g_state); e[30] = 1;
            deliver(w, mask, e);
            return;
        }
        ex += w->x; ey += w->y;
    }
}
static void native_input(void)
{
    win *t;
    for (t = g_root.child; t; t = t->next) {
        xnative *b = (xnative *)t->native;
        struct IntuiMessage *m;
        if (!b) continue;
        while ((m = (struct IntuiMessage *)GetMsg(b->win->UserPort))) {
            ULONG cls = m->Class; UWORD code = m->Code, q = m->Qualifier;
            int x = m->MouseX - b->win->BorderLeft, y = m->MouseY - b->win->BorderTop;
            ReplyMsg((struct Message *)m);
            g_state = (uint16_t)((g_state & 0xFF00) | ((q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) ? 1 : 0) | ((q & IEQUALIFIER_CAPSLOCK) ? 2 : 0) |
                                 ((q & IEQUALIFIER_CONTROL) ? 4 : 0) | ((q & (IEQUALIFIER_LALT | IEQUALIFIER_RALT)) ? 8 : 0));
            switch (cls) {
            case IDCMP_MOUSEMOVE: pointer_event(t, 6, 0, x, y, (1u << 6) | ((g_state & 0x700) ? (1u << 13) : 0)); break;
            case IDCMP_MOUSEBUTTONS: {
                int btn = (code & ~IECODE_UP_PREFIX) == SELECTDOWN ? 1 : (code & ~IECODE_UP_PREFIX) == MIDDLEDOWN ? 2 : 3, up = (code & IECODE_UP_PREFIX) != 0;
                if (!up) g_state |= (uint16_t)(0x100 << (btn - 1));
                pointer_event(t, up ? 5 : 4, btn, x, y, up ? (1u << 3) : (1u << 2));
                if (up) g_state &= (uint16_t)~(0x100 << (btn - 1));
                break; }
            case IDCMP_RAWKEY: {
                int up = (code & IECODE_UP_PREFIX) != 0, kc = amiga_to_x(code & 0x7F);
                win *f = win_of(g_focus > 1 ? g_focus : t->id);
                if (kc && f) {
                    uint8_t e[32] = { 0 };
                    e[0] = (uint8_t)(up ? 3 : 2); e[1] = (uint8_t)kc; w32(e + 4, now_ms()); w32(e + 8, XS_ROOT); w32(e + 12, f->id);
                    w16(e + 28, g_state); e[30] = 1;
                    deliver(f, up ? (1u << 1) : 1u, e);
                }
                break; }
            case IDCMP_CLOSEWINDOW: {                                /* WM_DELETE_WINDOW, as a window manager sends it */
                uint8_t e[32] = { 33 };
                e[1] = 32; w32(e + 4, t->id); w32(e + 8, atom_intern("WM_PROTOCOLS", 0)); w32(e + 12, atom_intern("WM_DELETE_WINDOW", 0)); w32(e + 16, now_ms());
                if (g_cl[t->owner]) event_to(g_cl[t->owner], e);
                break; }
            case IDCMP_REFRESHWINDOW: BeginRefresh(b->win); EndRefresh(b->win, TRUE); t->dirty = 1; g_dirty = 1; break;
            case IDCMP_ACTIVEWINDOW: { uint8_t e[32] = { 9 }; w32(e + 4, t->id); g_focus = t->id; deliver(t, 1u << 21, e); break; }
            case IDCMP_INACTIVEWINDOW: { uint8_t e[32] = { 10 }; w32(e + 4, t->id); deliver(t, 1u << 21, e); break; }
            }
        }
    }
}
