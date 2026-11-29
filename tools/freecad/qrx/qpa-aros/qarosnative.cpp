// Copyright (C) 2026 QRX OS One contributors
// SPDX-License-Identifier: LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
//
// The Intuition side of Qt's AROS platform plugin (QRX OS One 64), after the GDK backend of the
// GIMP port (tools/gimp/qrx/gdk-aros/gdkaros-server.c):
//  - every Qt toplevel is an Intuition window on the public screen; normal windows have AmigaOS
//    borders, Qt's popups, menus, tooltips and frameless windows are borderless and never take the
//    input focus;
//  - all windows share one message port; Intuition reports the mouse to the active window only,
//    so the window under the pointer is found from the screen's layers, and a pressed button keeps
//    sending to the window it was pressed in (implicit grab, as Qt expects);
//  - pixels go in with WritePixelArray (RECTFMT_ARGB is the byte order of QImage::Format_RGB32 /
//    ARGB32_Premultiplied on this big-endian CPU), no conversion and no extra copy;
//  - time comes from the board's microsecond clock ($300) when the board is there.
#define QRX_AROS_NATIVE 1
#include <exec/types.h>
#include <exec/ports.h>
#include <exec/memory.h>
#include <devices/timer.h>
#include <devices/inputevent.h>
#include <devices/rawkeycodes.h>
#include <intuition/intuition.h>
#include <intuition/intuitionbase.h>
#include <intuition/screens.h>
#include <graphics/layers.h>
#include <graphics/gfxbase.h>
#include <cybergraphx/cybergraphics.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/layers.h>
#include <proto/keymap.h>
#include <proto/cybergraphics.h>

#include <string.h>
#include <stdlib.h>
#include "qarosnative.h"

struct Library *KeymapBase;
struct Library *CyberGfxBase;
struct Library *LayersBase;

struct qa_window {
    struct Window *win;
    void *user;
    int borderless;
    char *title;            // Latin-1 copy, Intuition keeps the pointer
    int minw, minh, maxw, maxh;
};

static struct Screen *screen;
static struct MsgPort *port;
static struct MsgPort *timer_port;
static struct timerequest *timer_req;
static int timer_open;
static qa_window *grab;     // implicit grab: the window a button was pressed in
static unsigned buttons;
static qa_window *open_windows[256];
static int nopen;

#define QA_BOARD 0xFFFFFFFF00000000ULL
static int board_present(void)
{
    static int present = -1;
    if (present < 0) {
        // the board answers "QRXEC64B" at offset 0; the window exists in long mode only, which is the
        // only mode this program runs in
        present = (*(volatile uint64_t *)(QA_BOARD + 0x000) == 0x5152584543363442ULL);
    }
    return present;
}

uint32_t qa_time_ms(void)
{
    if (board_present())
        return (uint32_t)(*(volatile uint64_t *)(QA_BOARD + 0x300) / 1000);
    struct DateStamp ds;
    DateStamp(&ds);
    return (uint32_t)(ds.ds_Days * 86400000u + ds.ds_Minute * 60000u + ds.ds_Tick * 20u);
}

int qa_cpu_count(void)
{
    if (!board_present())
        return 1;
    int n = (int)*(volatile uint32_t *)(QA_BOARD + 0x31C);
    // tasks spread over the cores only when the kernel says so ($3C0 reads 1)
    if (n > 1 && *(volatile uint32_t *)(QA_BOARD + 0x3C0) != 1)
        return 1;
    return n > 0 ? n : 1;
}

int qa_init(void)
{
    if (port)
        return 1;
    if (!KeymapBase) KeymapBase = OpenLibrary((CONST_STRPTR)"keymap.library", 0);
    if (!CyberGfxBase) CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 0);
    if (!LayersBase) LayersBase = OpenLibrary((CONST_STRPTR)"layers.library", 0);
    if (!CyberGfxBase || !LayersBase)
        return 0;
    screen = LockPubScreen(NULL);
    if (!screen)
        return 0;
    port = CreateMsgPort();
    timer_port = CreateMsgPort();
    if (timer_port)
        timer_req = (struct timerequest *)CreateIORequest(timer_port, sizeof(struct timerequest));
    if (timer_req && OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)timer_req, 0) == 0)
        timer_open = 1;
    return port != NULL;
}

void qa_screen_info(int *width, int *height, int *depth, int *dpi)
{
    *width = screen ? screen->Width : 800;
    *height = screen ? screen->Height : 600;
    *depth = screen ? (int)GetCyberMapAttr(screen->RastPort.BitMap, CYBRMATTR_DEPTH) : 32;
    if (*depth < 15) *depth = 32;
    *dpi = 96;
}

void qa_frame_guess(int borderless, int *l, int *t, int *r, int *b)
{
    if (borderless || !screen) { *l = *t = *r = *b = 0; return; }
    *l = screen->WBorLeft;
    *t = screen->WBorTop + (screen->Font ? screen->Font->ta_YSize : 8) + 1;
    *r = screen->WBorRight;
    *b = screen->WBorBottom + 8;   // the size gadget in the bottom border
}

static char *latin1(const char *utf8)
{
    if (!utf8) utf8 = "";
    size_t n = strlen(utf8);
    char *out = (char *)malloc(n + 1), *o = out;
    const unsigned char *s = (const unsigned char *)utf8;
    while (*s) {
        unsigned c = *s++;
        if (c >= 0x80) {
            int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
            c &= 0x3F >> more;
            while (more-- && (*s & 0xC0) == 0x80) c = (c << 6) | (*s++ & 0x3F);
            if (c > 0xFF) c = '?';
        }
        *o++ = (char)c;
    }
    *o = 0;
    return out;
}

#define QA_IDCMP (IDCMP_MOUSEMOVE | IDCMP_MOUSEBUTTONS | IDCMP_RAWKEY | IDCMP_ACTIVEWINDOW | \
                  IDCMP_INACTIVEWINDOW | IDCMP_NEWSIZE | IDCMP_CHANGEWINDOW | IDCMP_CLOSEWINDOW | \
                  IDCMP_REFRESHWINDOW)

qa_window *qa_open_window(void *user, int x, int y, int w, int h, int borderless, int resizable,
                          int activate, const char *utf8_title)
{
    if (!qa_init() || nopen >= (int)(sizeof open_windows / sizeof open_windows[0]))
        return NULL;
    qa_window *qw = (qa_window *)calloc(1, sizeof *qw);
    qw->user = user;
    qw->borderless = borderless;
    qw->title = latin1(utf8_title);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    struct Window *win;
    if (borderless) {
        win = OpenWindowTags(NULL, WA_PubScreen, (IPTR)screen, WA_Left, x, WA_Top, y, WA_Width, w, WA_Height, h,
                             WA_Borderless, TRUE, WA_Activate, activate ? TRUE : FALSE, WA_RMBTrap, TRUE,
                             WA_ReportMouse, TRUE, WA_SimpleRefresh, TRUE, WA_NoCareRefresh, FALSE,
                             WA_AutoAdjust, TRUE, WA_IDCMP, 0, TAG_DONE);
    } else {
        int l, t, r, b;
        qa_frame_guess(0, &l, &t, &r, &b);
        win = OpenWindowTags(NULL, WA_PubScreen, (IPTR)screen,
                             WA_Left, x - l > 0 ? x - l : 0, WA_Top, y - t > 0 ? y - t : 0,
                             WA_InnerWidth, w, WA_InnerHeight, h, WA_Title, (IPTR)qw->title,
                             WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE,
                             WA_SizeGadget, resizable ? TRUE : FALSE, WA_SizeBBottom, resizable ? TRUE : FALSE,
                             WA_MinWidth, 64, WA_MinHeight, 32, WA_MaxWidth, ~0, WA_MaxHeight, ~0,
                             WA_Activate, activate ? TRUE : FALSE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                             WA_SimpleRefresh, TRUE, WA_NoCareRefresh, FALSE, WA_NewLookMenus, TRUE,
                             WA_AutoAdjust, TRUE, WA_IDCMP, 0, TAG_DONE);
    }
    if (!win) {
        free(qw->title);
        free(qw);
        return NULL;
    }
    win->UserPort = port;
    win->UserData = (APTR)qw;
    ModifyIDCMP(win, QA_IDCMP);
    qw->win = win;
    open_windows[nopen++] = qw;
    return qw;
}

static int is_ours(qa_window *qw)
{
    for (int i = 0; i < nopen; i++)
        if (open_windows[i] == qw)
            return 1;
    return 0;
}

void qa_close_window(qa_window *qw)
{
    if (!qw)
        return;
    struct Window *win = qw->win;
    // its waiting messages go first: the port is shared
    Forbid();
    struct IntuiMessage *msg = (struct IntuiMessage *)win->UserPort->mp_MsgList.lh_Head;
    struct Node *succ;
    while ((succ = msg->ExecMessage.mn_Node.ln_Succ)) {
        if (msg->IDCMPWindow == win) {
            Remove((struct Node *)msg);
            ReplyMsg((struct Message *)msg);
        }
        msg = (struct IntuiMessage *)succ;
    }
    win->UserPort = NULL;
    ModifyIDCMP(win, 0);
    Permit();
    CloseWindow(win);
    for (int i = 0; i < nopen; i++)
        if (open_windows[i] == qw) {
            open_windows[i] = open_windows[--nopen];
            break;
        }
    if (grab == qw) { grab = NULL; buttons = 0; }
    free(qw->title);
    free(qw);
}

void qa_set_title(qa_window *qw, const char *utf8_title)
{
    if (!qw || qw->borderless)
        return;
    char *t = latin1(utf8_title);
    SetWindowTitles(qw->win, (CONST_STRPTR)t, (CONST_STRPTR)~0);
    free(qw->title);
    qw->title = t;
}

void qa_borders(qa_window *qw, int *l, int *t, int *r, int *b)
{
    struct Window *w = qw->win;
    *l = w->BorderLeft; *t = w->BorderTop; *r = w->BorderRight; *b = w->BorderBottom;
}

void qa_inner_geometry(qa_window *qw, int *x, int *y, int *w, int *h)
{
    struct Window *win = qw->win;
    *x = win->LeftEdge + win->BorderLeft;
    *y = win->TopEdge + win->BorderTop;
    *w = win->Width - win->BorderLeft - win->BorderRight;
    *h = win->Height - win->BorderTop - win->BorderBottom;
}

void qa_set_geometry(qa_window *qw, int x, int y, int w, int h)
{
    struct Window *win = qw->win;
    int l = win->BorderLeft, t = win->BorderTop;
    int ow = w + l + win->BorderRight, oh = h + t + win->BorderBottom;
    int ox = x - l, oy = y - t;
    if (ox < 0) ox = 0;
    if (oy < 0) oy = 0;
    if (ow > screen->Width) ow = screen->Width;
    if (oh > screen->Height) oh = screen->Height;
    if (ox + ow > screen->Width) ox = screen->Width - ow;
    if (oy + oh > screen->Height) oy = screen->Height - oh;
    ChangeWindowBox(win, ox, oy, ow, oh);
}

void qa_set_limits(qa_window *qw, int minw, int minh, int maxw, int maxh)
{
    struct Window *win = qw->win;
    int bw = win->BorderLeft + win->BorderRight, bh = win->BorderTop + win->BorderBottom;
    WindowLimits(win, minw > 0 ? minw + bw : 0, minh > 0 ? minh + bh : 0,
                 maxw > 0 && maxw < 16384 ? maxw + bw : (UWORD)~0, maxh > 0 && maxh < 16384 ? maxh + bh : (UWORD)~0);
}

void qa_activate(qa_window *qw) { if (qw && !qw->borderless) ActivateWindow(qw->win); }
void qa_to_front(qa_window *qw) { if (qw) WindowToFront(qw->win); }
void qa_to_back(qa_window *qw) { if (qw) WindowToBack(qw->win); }
void qa_set_busy(qa_window *qw, int busy) { if (qw) SetWindowPointer(qw->win, WA_BusyPointer, busy ? TRUE : FALSE, TAG_DONE); }

void qa_blit(qa_window *qw, const void *pixels, int stride, int sx, int sy, int x, int y, int w, int h)
{
    struct Window *win = qw->win;
    int iw = win->Width - win->BorderLeft - win->BorderRight;
    int ih = win->Height - win->BorderTop - win->BorderBottom;
    if (x < 0) { sx -= x; w += x; x = 0; }
    if (y < 0) { sy -= y; h += y; y = 0; }
    if (x + w > iw) w = iw - x;
    if (y + h > ih) h = ih - y;
    if (w <= 0 || h <= 0)
        return;
    WritePixelArray((APTR)pixels, sx, sy, stride, win->RPort, win->BorderLeft + x, win->BorderTop + y, w, h,
                    RECTFMT_ARGB);
}

// our window at a screen position, from the layers (they know the order); its inner area only
static qa_window *window_at(int rx, int ry)
{
    LockLayerInfo(&screen->LayerInfo);
    struct Layer *layer = WhichLayer(&screen->LayerInfo, rx, ry);
    UnlockLayerInfo(&screen->LayerInfo);
    if (!layer || !layer->Window)
        return NULL;
    qa_window *qw = (qa_window *)((struct Window *)layer->Window)->UserData;
    if (!qw || !is_ours(qw) || qw->win != layer->Window)
        return NULL;
    int x, y, w, h;
    qa_inner_geometry(qw, &x, &y, &w, &h);
    if (rx < x || ry < y || rx >= x + w || ry >= y + h)
        return NULL;
    return qw;
}

void *qa_window_at(int rx, int ry)
{
    qa_window *qw = screen ? window_at(rx, ry) : NULL;
    return qw ? qw->user : NULL;
}

void qa_mouse_position(int *rx, int *ry)
{
    *rx = screen ? screen->MouseX : 0;
    *ry = screen ? screen->MouseY : 0;
}

static unsigned qual_of(UWORD q)
{
    unsigned m = 0;
    if (q & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) m |= QA_MOD_SHIFT;
    if (q & IEQUALIFIER_CONTROL) m |= QA_MOD_CONTROL;
    if (q & (IEQUALIFIER_LALT | IEQUALIFIER_RALT)) m |= QA_MOD_ALT;
    if (q & (IEQUALIFIER_LCOMMAND | IEQUALIFIER_RCOMMAND)) m |= QA_MOD_META;
    if (q & IEQUALIFIER_NUMERICPAD) m |= QA_MOD_KEYPAD;
    return m;
}

static int special_key(UWORD code)
{
    switch (code) {
    case RAWKEY_ESCAPE: return QA_KEY_ESCAPE;
    case RAWKEY_BACKSPACE: return QA_KEY_BACKSPACE;
    case RAWKEY_TAB: return QA_KEY_TAB;
    case RAWKEY_RETURN: return QA_KEY_RETURN;
    case RAWKEY_KP_ENTER: return QA_KEY_ENTER;
    case RAWKEY_DELETE: return QA_KEY_DELETE;
    case RAWKEY_INSERT: return QA_KEY_INSERT;
    case RAWKEY_HOME: return QA_KEY_HOME;
    case RAWKEY_END: return QA_KEY_END;
    case RAWKEY_PAGEUP: return QA_KEY_PAGEUP;
    case RAWKEY_PAGEDOWN: return QA_KEY_PAGEDOWN;
    case RAWKEY_HELP: return QA_KEY_HELP;
    case RAWKEY_UP: return QA_KEY_UP;
    case RAWKEY_DOWN: return QA_KEY_DOWN;
    case RAWKEY_LEFT: return QA_KEY_LEFT;
    case RAWKEY_RIGHT: return QA_KEY_RIGHT;
    case RAWKEY_F1: return QA_KEY_F1;
    case RAWKEY_F2: return QA_KEY_F2;
    case RAWKEY_F3: return QA_KEY_F3;
    case RAWKEY_F4: return QA_KEY_F4;
    case RAWKEY_F5: return QA_KEY_F5;
    case RAWKEY_F6: return QA_KEY_F6;
    case RAWKEY_F7: return QA_KEY_F7;
    case RAWKEY_F8: return QA_KEY_F8;
    case RAWKEY_F9: return QA_KEY_F9;
    case RAWKEY_F10: return QA_KEY_F10;
    case RAWKEY_F11: return QA_KEY_F11;
    case RAWKEY_F12: return QA_KEY_F12;
    case RAWKEY_LSHIFT: case RAWKEY_RSHIFT: return QA_KEY_SHIFT;
    case RAWKEY_CONTROL: return QA_KEY_CONTROL;
    case RAWKEY_LALT: case RAWKEY_RALT: return QA_KEY_ALT;
    case RAWKEY_LAMIGA: case RAWKEY_RAMIGA: return QA_KEY_META;
    case RAWKEY_CAPSLOCK: return QA_KEY_CAPSLOCK;
    case RAWKEY_PAUSE: return QA_KEY_PAUSE;
    case RAWKEY_PRTSCREEN: return QA_KEY_PRINT;
    case RAWKEY_SCRLOCK: return QA_KEY_SCROLLLOCK;
    case RAWKEY_NUMLOCK: return QA_KEY_NUMLOCK;
    default: return 0;
    }
}

static unsigned key_char(UWORD code, UWORD qual)
{
    if (!KeymapBase)
        return 0;
    struct InputEvent ie;
    char buf[8];
    memset(&ie, 0, sizeof ie);
    ie.ie_Class = IECLASS_RAWKEY;
    ie.ie_Code = code;
    // the character with Shift, Caps Lock and AltGr-like Alt only; Control is a modifier for Qt
    ie.ie_Qualifier = qual & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT | IEQUALIFIER_CAPSLOCK |
                              IEQUALIFIER_NUMERICPAD | IEQUALIFIER_RALT);
    LONG n = MapRawKey(&ie, (STRPTR)buf, sizeof buf, NULL);
    if (n == 1) {
        unsigned char c = (unsigned char)buf[0];   // the keymap gives Latin-1
        if (c >= 0x20 && c != 0x7F)
            return c;
    }
    return 0;
}

int qa_pending(void)
{
    return port && !IsListEmpty(&port->mp_MsgList);
}

static void fill_pointer(qa_event *ev, qa_window *target)
{
    ev->win = target;
    ev->user = target ? target->user : NULL;
    if (target) {
        int x, y, w, h;
        qa_inner_geometry(target, &x, &y, &w, &h);
        ev->x = ev->rx - x;
        ev->y = ev->ry - y;
    }
}

int qa_next_event(qa_event *ev)
{
    struct IntuiMessage *im;
    while (port && (im = (struct IntuiMessage *)GetMsg(port))) {
        struct Window *win = im->IDCMPWindow;
        ULONG cls = im->Class;
        UWORD code = im->Code, qual = im->Qualifier;
        WORD mx = im->MouseX, my = im->MouseY;
        qa_window *qw = (qa_window *)win->UserData;
        if (cls == IDCMP_REFRESHWINDOW) {
            BeginRefresh(win);
            EndRefresh(win, TRUE);
        }
        ReplyMsg((struct Message *)im);
        if (!qw || !is_ours(qw))
            continue;
        memset(ev, 0, sizeof *ev);
        ev->time_ms = qa_time_ms();
        ev->qual = qual_of(qual);
        ev->win = qw;
        ev->user = qw->user;
        switch (cls) {
        case IDCMP_MOUSEMOVE:
        case IDCMP_MOUSEBUTTONS: {
            ev->rx = win->LeftEdge + mx;
            ev->ry = win->TopEdge + my;
            qa_window *under = window_at(ev->rx, ev->ry);
            qa_window *target = grab ? grab : under ? under : qw;
            if (cls == IDCMP_MOUSEMOVE) {
                ev->type = QA_EV_MOUSE_MOVE;
                fill_pointer(ev, target);
                return 1;
            }
            int b = 0, down = 0;
            switch (code) {
            case SELECTDOWN: b = 1; down = 1; break;
            case SELECTUP: b = 1; break;
            case MIDDLEDOWN: b = 2; down = 1; break;
            case MIDDLEUP: b = 2; break;
            case MENUDOWN: b = 3; down = 1; break;
            case MENUUP: b = 3; break;
            default: continue;
            }
            if (down) {
                if (!buttons)
                    grab = target;
                buttons |= 1u << b;
            } else {
                buttons &= ~(1u << b);
            }
            ev->type = QA_EV_BUTTON;
            ev->button = b;
            ev->down = down;
            fill_pointer(ev, target);
            if (!buttons)
                grab = NULL;
            return 1;
        }
        case IDCMP_RAWKEY: {
            UWORD c = code & ~IECODE_UP_PREFIX;
            int up = (code & IECODE_UP_PREFIX) != 0;
            if (c == RAWKEY_NM_WHEEL_UP || c == RAWKEY_NM_WHEEL_DOWN ||
                c == RAWKEY_NM_WHEEL_LEFT || c == RAWKEY_NM_WHEEL_RIGHT) {
                if (up)
                    continue;
                ev->type = QA_EV_WHEEL;
                qa_mouse_position(&ev->rx, &ev->ry);
                qa_window *under = window_at(ev->rx, ev->ry);
                fill_pointer(ev, under ? under : qw);
                if (c == RAWKEY_NM_WHEEL_UP) ev->wheel = 1;
                else if (c == RAWKEY_NM_WHEEL_DOWN) ev->wheel = -1;
                else if (c == RAWKEY_NM_WHEEL_LEFT) ev->hwheel = 1;
                else ev->hwheel = -1;
                return 1;
            }
            ev->type = QA_EV_KEY;
            ev->down = !up;
            ev->key = special_key(c);
            if (!ev->key)
                ev->ch = key_char(c, qual);
            if (!ev->key && !ev->ch)
                continue;
            return 1;
        }
        case IDCMP_ACTIVEWINDOW:
        case IDCMP_INACTIVEWINDOW:
            ev->type = QA_EV_ACTIVE;
            ev->down = cls == IDCMP_ACTIVEWINDOW;
            return 1;
        case IDCMP_NEWSIZE:
        case IDCMP_CHANGEWINDOW:
            ev->type = QA_EV_RESIZED;
            qa_inner_geometry(qw, &ev->x, &ev->y, &ev->w, &ev->h);
            return 1;
        case IDCMP_CLOSEWINDOW:
            ev->type = QA_EV_CLOSE;
            return 1;
        case IDCMP_REFRESHWINDOW: {
            ev->type = QA_EV_REFRESH;
            int x, y;
            qa_inner_geometry(qw, &x, &y, &ev->w, &ev->h);
            return 1;
        }
        default:
            continue;
        }
    }
    return 0;
}

void qa_wait(int ms)
{
    if (!port) {
        Delay(1);
        return;
    }
    if (qa_pending())
        return;
    ULONG sigs = (1UL << port->mp_SigBit) | SIGBREAKF_CTRL_C;
    if (ms < 0 || ms > 10)
        ms = 10;   // a slice: the caller polls its descriptors between slices
    if (timer_open && ms > 0) {
        timer_req->tr_node.io_Command = TR_ADDREQUEST;
        timer_req->tr_time.tv_secs = 0;
        timer_req->tr_time.tv_micro = ms * 1000;
        SendIO((struct IORequest *)timer_req);
        sigs |= 1UL << timer_port->mp_SigBit;
        ULONG got = Wait(sigs);
        if (!CheckIO((struct IORequest *)timer_req))
            AbortIO((struct IORequest *)timer_req);
        WaitIO((struct IORequest *)timer_req);
        if (got & SIGBREAKF_CTRL_C)
            SetSignal(0, SIGBREAKF_CTRL_C);
    } else if (ms > 0) {
        Delay(1);
    }
}
