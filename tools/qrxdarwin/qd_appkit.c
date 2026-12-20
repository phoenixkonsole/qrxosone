/* QRXDarwin: AppKit natively on the host.
 *
 * NSApplication runs the event loop over the toolbox's raw input (qd_toolbox.c); NSWindows are toolbox
 * windows composed on QRXDesktop, NSViews draw with Quartz (qd_cg.c) into the window's pixels, NSMenus
 * become the toolbox's menus (qd_menu.c) so that the shared menu bar shows them. Nibs (keyedobjects.nib)
 * are read with the keyed unarchiver (qd_nscoder.c).
 *
 * The programs subclass AppKit classes and their ivars follow Apple's instance sizes, so the state of
 * the native classes is kept on the host, in a table by object address (ak_t), never in the object.
 *
 * Coordinates: Cocoa screen space has its origin at the bottom left of the screen, y up; a window's
 * frame includes its title bar; window base coordinates start at the bottom left of the content.
 * Written from Apple's public AppKit documentation. See docs/QRXDARWIN.md. */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/stat.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))
#define SELF A(0)
#define ARG(i) A(2 + (i))
#define SELF_ST A(1)              /* self of a method returning a structure (A(0) is the result) */
#define ARG_ST(i) A(3 + (i))

/* ---- helpers ---- */
static float wf(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
static uint32_t fw(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }
static uint32_t C(qd_t *q, const char *n) { uint32_t c = qd_objc_class(q, n); return c ? c : qd_objc_native_class(q, n); }
static const char *S(qd_t *q, uint32_t o) { const char *s = qd_ns_cstr(q, o); return s ? s : ""; }
static uint32_t str(qd_t *q, const char *s) { return qd_ns_string(q, s); }
static uint32_t retain(qd_t *q, uint32_t o) { return o ? qd_objc_retain(q, o) : 0; }
static void release(qd_t *q, uint32_t o) { if (o) qd_objc_release(q, o); }
static uint32_t ar(qd_t *q, uint32_t o) { return o ? qd_objc_autorelease(q, o) : 0; }
static uint32_t send0(qd_t *q, uint32_t o, const char *s) { return o ? qd_objc_send0(q, o, s) : 0; }
static uint32_t send1(qd_t *q, uint32_t o, const char *s, uint32_t a) { return o ? qd_objc_send1(q, o, s, a) : 0; }
static uint32_t send2(qd_t *q, uint32_t o, const char *s, uint32_t a, uint32_t b)
{
    uint32_t v[2] = { a, b };
    return o ? qd_objc_send(q, o, s, 2, v) : 0;
}
static int responds(qd_t *q, uint32_t o, const char *s) { return o && qd_objc_responds(q, o, s); }
static void put_pt(qd_t *q, uint32_t a, double x, double y) { qd_w32(q, a, fw((float)x)); qd_w32(q, a + 4, fw((float)y)); }
static void put_rect(qd_t *q, uint32_t a, double x, double y, double w, double h)
{
    put_pt(q, a, x, y);
    put_pt(q, a + 8, w, h);
}
static double now_ref(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec - 978307200.0 + tv.tv_usec / 1e6;
}
static void self_ret(qd_t *q) { RET(SELF); }
static void nil_ret(qd_t *q) { RET(0); }
static void yes_ret(qd_t *q) { RET(1); }
static void noop(qd_t *q) { (void)q; }
static void zero_rect_ret(qd_t *q) { put_rect(q, A(0), 0, 0, 0, 0); }
static void one_f(qd_t *q) { qd_fret(q, 1.0); }
static void zero_f(qd_t *q) { qd_fret(q, 0.0); }

static int screen_w(void) { int w, h; qd_host_screen(&w, &h); return w; }
static int screen_h(void) { int w, h; qd_host_screen(&w, &h); return h; }
#define MENU_BAR_H 22

/* a mutable array (retained) and its elements */
static uint32_t arr_new(qd_t *q) { return send0(q, send0(q, C(q, "NSMutableArray"), "alloc"), "init"); }
static uint32_t arr_n(qd_t *q, uint32_t a) { return a ? qd_cf_array_count(q, a) : 0; }
static uint32_t arr_at(qd_t *q, uint32_t a, uint32_t i) { return qd_cf_array_get(q, a, i); }
static int arr_index(qd_t *q, uint32_t a, uint32_t o)
{
    for (uint32_t i = 0, n = arr_n(q, a); i < n; i++)
        if (arr_at(q, a, i) == o) return (int)i;
    return -1;
}

/* ---- host state of AppKit objects ---- */
typedef struct ak {
    uint32_t self;
    struct ak *hnext;
    uint32_t next;                     /* NSResponder */
    /* NSView */
    float f[4], b[4];
    uint32_t superview, window, subviews, menu, tooltip, next_key;
    int tag, hidden, needs_display, autoresize, no_autoresize_subviews, posts_frame;
    /* NSWindow */
    uint32_t wref, content, delegate, first, title, ctrl, initial, bg, toolbar, autosave, default_cell, field_editor, tbview;
    float wfr[4], minsz[2], maxsz[2], alpha;
    int style, visible, level, release_closed, is_key, is_main, edited, mouse_moved, views_dirty, closing;
    uint32_t mouse_view;               /* the view that got the mouse down */
    /* NSControl / NSCell */
    uint32_t cell, target, action, value, image, alt_image, font, color, bgcolor, alt_title, key_equiv, control_view, represented;
    int state, disabled, cell_type, bordered, bezeled, editable, selectable, align, button_type, highlighted, draws_bg, scrollable;
    double dvalue;
    /* NSMenu / NSMenuItem / NSTabView */
    uint32_t items, supermenu, cmenu, mtitle, submenu, parent, ident, label, sel_item, tabview, mdelegate;
    int mods, separator, mhidden, noautoenable, indent, alternate;
    /* NSWindowController / NSDocument */
    uint32_t nib_name, owner, document, controllers, file_type, file_url, display_name;
    int nib_loaded, cascade, close_doc;
    /* misc */
    uint32_t extra[4];
    double dextra[4];
    /* controls (qd_controls.inc) */
    uint32_t placeholder, formatter, tracking;
    int ctl_size, line_break, continuous, allows_mixed, bg_style, refuses_first, secure, search, combo, sel_index, pulls_down;
    int bezel_style, image_pos, transparent, indeterminate, displayed_stopped, animating, spinning, box_type, border_type;
    int title_pos, vertical, has_v, has_h, autohides, posts_bounds, tracking_mode;
    double dmin, dmax;
    uint32_t img_data, cgimg;          /* NSImage / NSImageRep: encoded data, decoded CGImage */
    int img_tried;
} ak_t;

#define AK_BUCKETS 16384
static ak_t *ak_tab[AK_BUCKETS];
static ak_t *akx(uint32_t o)
{
    for (ak_t *a = ak_tab[(o >> 3) & (AK_BUCKETS - 1)]; a; a = a->hnext)
        if (a->self == o) return a;
    return NULL;
}
/* noipa: the record outlives the call; GCC must not infer a malloc attribute from the calloc below and then
   drop stores through the result as dead (it did: -[NSScrollView setContentView:] lost its clip view) */
__attribute__((noipa)) static ak_t *ak(qd_t *q, uint32_t o)
{
    static ak_t scratch;
    (void)q;
    ak_t *a = akx(o);
    if (a) return a;
    if (!o) { memset(&scratch, 0, sizeof scratch); return &scratch; }   /* nil: a scratch record nobody keeps */
    a = calloc(1, sizeof *a);
    a->self = o;
    a->tag = -1;
    a->alpha = 1;
    a->maxsz[0] = a->maxsz[1] = 1e30f;
    a->hnext = ak_tab[(o >> 3) & (AK_BUCKETS - 1)];
    ak_tab[(o >> 3) & (AK_BUCKETS - 1)] = a;
    return a;
}
static void ak_drop(uint32_t o)
{
    ak_t **p = &ak_tab[(o >> 3) & (AK_BUCKETS - 1)];
    for (; *p; p = &(*p)->hnext)
        if ((*p)->self == o) {
            ak_t *a = *p;
            *p = a->hnext;
            free(a);
            return;
        }
}

/* ---- the application ---- */
static uint32_t nsapp, app_delegate, main_menu, windows_menu, services_menu, current_event;
static int app_running, app_launched, menus_dirty, app_active = 1;
static uint32_t wins[256];
static int nwins;
static uint32_t key_win, main_win;

static void set_nsapp(qd_t *q, uint32_t a)
{
    nsapp = a;
    qd_w32(q, qd_system_symbol(q, "_NSApp"), a);
}

static uint32_t sel_of(qd_t *q, uint32_t sel) { (void)q; return sel; }
static int SEL_IS_STROKE(qd_t *q);
static uint32_t SEL_ENDSHEET_CODE(qd_t *q);
static int SEL_HAS_OWNER(qd_t *q);
static const char *sel_name(qd_t *q, uint32_t sel) { return sel ? qd_str(q, sel) : ""; }

/* post a notification and tell the delegate (as the delegate's registration for it would) */
static void notify(qd_t *q, const char *name, uint32_t obj, uint32_t delegate, const char *dsel)
{
    uint32_t n = qd_ns_notification(q, str(q, name), obj, 0);
    qd_objc_send1(q, qd_ns_default_center(q), "postNotification:", n);
    if (delegate && dsel && responds(q, delegate, dsel))
        send1(q, delegate, dsel, n);
}

/* ---- geometry of views ---- */
typedef struct { double a, b, c, d, tx, ty; } xf_t;
static xf_t xf_mul(xf_t m, xf_t n)       /* m then n */
{
    xf_t r = { m.a * n.a + m.b * n.c, m.a * n.b + m.b * n.d, m.c * n.a + m.d * n.c, m.c * n.b + m.d * n.d,
               m.tx * n.a + m.ty * n.c + n.tx, m.tx * n.b + m.ty * n.d + n.ty };
    return r;
}
static xf_t xf_inv(xf_t m)
{
    double det = m.a * m.d - m.b * m.c;
    if (fabs(det) < 1e-12) det = 1;
    xf_t r = { m.d / det, -m.b / det, -m.c / det, m.a / det, 0, 0 };
    r.tx = -(m.tx * r.a + m.ty * r.c);
    r.ty = -(m.tx * r.b + m.ty * r.d);
    return r;
}
static void xf_pt(const xf_t *m, double x, double y, double *ox, double *oy)
{
    *ox = m->a * x + m->c * y + m->tx;
    *oy = m->b * x + m->d * y + m->ty;
}
static const xf_t xf_id = { 1, 0, 0, 1, 0, 0 };

static int is_flipped(qd_t *q, uint32_t v) { return v && (send0(q, v, "isFlipped") & 0xFF); }

/* the view's coordinates -> its superview's (or window base for the content view) */
static xf_t view_local(qd_t *q, uint32_t v)
{
    ak_t *a = ak(q, v);
    int fl = is_flipped(q, v), sfl = a->superview ? is_flipped(q, a->superview) : 0;
    xf_t t = { 1, 0, 0, 1, -a->b[0], -a->b[1] };
    double sx = a->b[2] > 0 && a->f[2] > 0 ? a->f[2] / a->b[2] : 1, sy = a->b[3] > 0 && a->f[3] > 0 ? a->f[3] / a->b[3] : 1;
    xf_t s = { sx, 0, 0, sy, 0, 0 };
    t = xf_mul(t, s);
    if (fl == sfl) {
        xf_t o = { 1, 0, 0, 1, a->f[0], a->f[1] };
        return xf_mul(t, o);
    }
    xf_t o = { 1, 0, 0, -1, a->f[0], a->f[1] + a->f[3] };
    return xf_mul(t, o);
}
/* the view's coordinates -> window base */
static xf_t view_to_base(qd_t *q, uint32_t v)
{
    xf_t m = xf_id;
    for (int d = 0; v && d < 64; d++) {
        m = xf_mul(m, view_local(q, v));
        v = ak(q, v)->superview;
    }
    return m;
}

static uint32_t view_window(qd_t *q, uint32_t v) { ak_t *a = akx(v); return a ? a->window : 0; }

static void mark_window_dirty(qd_t *q, uint32_t w)
{
    if (!w) return;
    ak(q, w)->views_dirty = 1;
}

/* ---- NSResponder ---- */
static void r_nextResponder(qd_t *q) { RET(ak(q, SELF)->next); }
static void r_setNextResponder(qd_t *q) { ak(q, SELF)->next = ARG(0); }
static void r_pass(qd_t *q)               /* events go up the chain */
{
    uint32_t n = ak(q, SELF)->next;
    if (n) send1(q, n, sel_name(q, A(1)), ARG(0));
}
static void r_tryToPerform(qd_t *q)
{
    const char *s = sel_name(q, ARG(0));
    for (uint32_t r = SELF, d = 0; r && d < 64; r = ak(q, r)->next, d++)
        if (responds(q, r, s)) { send1(q, r, s, ARG(1)); RET(1); return; }
    RET(0);
}
static void r_noResponderFor(qd_t *q) { (void)q; }
static void r_doCommandBySelector(qd_t *q)
{
    const char *s = sel_name(q, ARG(0));
    for (uint32_t r = SELF, d = 0; r && d < 64; r = ak(q, r)->next, d++)
        if (responds(q, r, s)) { send1(q, r, s, 0); return; }
}
/* interpretKeyEvents: characters become insertText: or the standard key bindings */
static const char *key_binding(int ch, uint32_t mods)
{
    switch (ch) {
    case 0x0D: case 0x03: return "insertNewline:";
    case 0x09: return mods & (1u << 17) ? "insertBacktab:" : "insertTab:";
    case 0x19: return "insertBacktab:";
    case 0x7F: case 0x08: return "deleteBackward:";
    case 0x1B: return "cancelOperation:";
    case 0xF700: return mods & (1u << 20) ? "moveToBeginningOfDocument:" : "moveUp:";
    case 0xF701: return mods & (1u << 20) ? "moveToEndOfDocument:" : "moveDown:";
    case 0xF702: return mods & (1u << 20) ? "moveToBeginningOfLine:" : mods & (1u << 17) ? "moveLeftAndModifySelection:" : "moveLeft:";
    case 0xF703: return mods & (1u << 20) ? "moveToEndOfLine:" : mods & (1u << 17) ? "moveRightAndModifySelection:" : "moveRight:";
    case 0xF728: return "deleteForward:";
    case 0xF729: return "scrollToBeginningOfDocument:";
    case 0xF72B: return "scrollToEndOfDocument:";
    case 0xF72C: return "scrollPageUp:";
    case 0xF72D: return "scrollPageDown:";
    }
    return NULL;
}
static void r_interpretKeyEvents(qd_t *q)
{
    uint32_t arr = ARG(0);
    for (uint32_t i = 0, n = arr_n(q, arr); i < n; i++) {
        uint32_t e = arr_at(q, arr, i);
        uint32_t chars = send0(q, e, "characters"), mods = send0(q, e, "modifierFlags");
        uint32_t len = send0(q, chars, "length");
        int ch = len ? (int)(send1(q, chars, "characterAtIndex:", 0) & 0xFFFF) : 0;
        const char *b = key_binding(ch, mods);
        if (b) send1(q, SELF, "doCommandBySelector:", qd_objc_sel(q, b));
        else if (len && ch >= 0x20 && (ch < 0xF700 || ch > 0xF8FF)) send1(q, SELF, "insertText:", chars);
    }
}

static const qd_objc_method_t m_NSResponder[] = {
    { "-nextResponder", r_nextResponder }, { "-setNextResponder:", r_setNextResponder },
    { "-acceptsFirstResponder", nil_ret }, { "-becomeFirstResponder", yes_ret }, { "-resignFirstResponder", yes_ret },
    { "-mouseDown:", r_pass }, { "-mouseUp:", r_pass }, { "-mouseDragged:", r_pass }, { "-mouseMoved:", r_pass },
    { "-mouseEntered:", r_pass }, { "-mouseExited:", r_pass }, { "-rightMouseDown:", r_pass }, { "-rightMouseUp:", r_pass },
    { "-rightMouseDragged:", r_pass }, { "-otherMouseDown:", r_pass }, { "-otherMouseUp:", r_pass },
    { "-otherMouseDragged:", r_pass }, { "-scrollWheel:", r_pass }, { "-keyDown:", r_pass }, { "-keyUp:", r_pass },
    { "-flagsChanged:", r_pass }, { "-cursorUpdate:", r_pass },
    { "-tryToPerform:with:", r_tryToPerform }, { "-noResponderFor:", r_noResponderFor },
    { "-doCommandBySelector:", r_doCommandBySelector }, { "-interpretKeyEvents:", r_interpretKeyEvents },
    { "-performKeyEquivalent:", nil_ret }, { "-performMnemonic:", nil_ret }, { "-undoManager", nil_ret },
    { "-menu", nil_ret }, { "-setMenu:", noop }, { "-validRequestorForSendType:returnType:", nil_ret },
    { "-presentError:", nil_ret }, { "-shouldBeTreatedAsInkEvent:", nil_ret }, { "-helpRequested:", noop },
    { "-flushBufferedKeyEvents", noop }, { "-encodeWithCoder:", noop },
    { "-initWithCoder:", self_ret },
    { NULL }
};

/* ---- NSEvent: isa, type, x, y, modifiers, window, keyCode, characters, clicks, time (double), raw chars,
 * deltaX, deltaY, repeat ---- */
enum { EV_TYPE = 4, EV_X = 8, EV_Y = 12, EV_MODS = 16, EV_WIN = 20, EV_KEY = 24, EV_CHARS = 28, EV_CLICKS = 32,
       EV_TIME = 36, EV_RAW = 44, EV_DX = 48, EV_DY = 52, EV_REPEAT = 56, EV_DATA1 = 60, EV_DATA2 = 64, EV_SUB = 68,
       EV_SIZE = 72 };
static void dput(qd_t *q, uint32_t a, double d) { uint64_t b; memcpy(&b, &d, 8); qd_w32(q, a, (uint32_t)(b >> 32)); qd_w32(q, a + 4, (uint32_t)b); }
static double dget(qd_t *q, uint32_t a) { uint64_t b = (uint64_t)qd_r32(q, a) << 32 | qd_r32(q, a + 4); double d; memcpy(&d, &b, 8); return d; }

static double uptime(void)
{
    static double t0;
    double t = now_ref();
    if (!t0) t0 = t - 1000;
    return t - t0;
}

static uint32_t event_new(qd_t *q, int type, double x, double y, uint32_t mods, uint32_t win)
{
    uint32_t e = qd_objc_alloc(q, C(q, "NSEvent"), 0);
    qd_w32(q, e + EV_TYPE, (uint32_t)type);
    qd_w32(q, e + EV_X, fw((float)x));
    qd_w32(q, e + EV_Y, fw((float)y));
    qd_w32(q, e + EV_MODS, mods);
    qd_w32(q, e + EV_WIN, win);
    dput(q, e + EV_TIME, uptime());
    return ar(q, e);
}

static void e_type(qd_t *q) { RET(qd_r32(q, SELF + EV_TYPE)); }
static void e_location(qd_t *q) { qd_w32(q, A(0), qd_r32(q, SELF_ST + EV_X)); qd_w32(q, A(0) + 4, qd_r32(q, SELF_ST + EV_Y)); }
static void e_mods(qd_t *q) { RET(qd_r32(q, SELF + EV_MODS)); }
static void e_window(qd_t *q) { RET(qd_r32(q, SELF + EV_WIN)); }
static void e_windowNumber(qd_t *q)
{
    uint32_t w = qd_r32(q, SELF + EV_WIN);
    for (int i = 0; i < nwins; i++) if (wins[i] == w) { RET(i + 1); return; }
    RET(0);
}
static void e_keyCode(qd_t *q) { RET(qd_r32(q, SELF + EV_KEY) & 0xFFFF); }
static void e_chars(qd_t *q) { RET(qd_r32(q, SELF + EV_CHARS)); }
static void e_raw(qd_t *q) { uint32_t r = qd_r32(q, SELF + EV_RAW); RET(r ? r : qd_r32(q, SELF + EV_CHARS)); }
static void e_clicks(qd_t *q) { RET(qd_r32(q, SELF + EV_CLICKS)); }
static void e_time(qd_t *q) { qd_fret(q, dget(q, SELF + EV_TIME)); }
static void e_dx(qd_t *q) { qd_fret(q, wf(qd_r32(q, SELF + EV_DX))); }
static void e_dy(qd_t *q) { qd_fret(q, wf(qd_r32(q, SELF + EV_DY))); }
static void e_repeat(qd_t *q) { RET(qd_r32(q, SELF + EV_REPEAT)); }
static void e_data1(qd_t *q) { RET(qd_r32(q, SELF + EV_DATA1)); }
static void e_data2(qd_t *q) { RET(qd_r32(q, SELF + EV_DATA2)); }
static void e_subtype(qd_t *q) { RET(qd_r32(q, SELF + EV_SUB)); }
static void e_button(qd_t *q) { uint32_t t = qd_r32(q, SELF + EV_TYPE); RET(t == 3 || t == 4 || t == 7 ? 1 : t >= 25 && t <= 27 ? 2 : 0); }
static void e_dealloc(qd_t *q) { release(q, qd_r32(q, SELF + EV_CHARS)); release(q, qd_r32(q, SELF + EV_RAW)); }
static void e_pressure(qd_t *q) { uint32_t t = qd_r32(q, SELF + EV_TYPE); qd_fret(q, t == 1 || t == 6 ? 1.0 : 0.0); }

static int mouse_gx, mouse_gy;           /* last mouse position, global (top-left origin) */
static void ec_mouseLocation(qd_t *q) { put_pt(q, A(0), mouse_gx, screen_h() - mouse_gy); }
static uint32_t cur_mods;
static void ec_modifierFlags(qd_t *q) { RET(cur_mods); }
static void ec_pressedMouseButtons(qd_t *q) { int x, y, d; qd_host_mouse(&x, &y, &d); RET(d ? 1 : 0); }

/* +otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:
 * words: type 2, location 3-4, flags 5, timestamp (double: f1, words 6-7), window number 8, context 9,
 * subtype 10, data1 11, data2 12 */
static uint32_t win_by_number(int n) { return n >= 1 && n <= nwins ? wins[n - 1] : 0; }
static void ec_otherEvent(qd_t *q)
{
    uint32_t e = event_new(q, (int)A(2), wf(A(3)), wf(A(4)), A(5), win_by_number((int)A(8)));
    dput(q, e + EV_TIME, qd_farg(q, 0));
    qd_w32(q, e + EV_SUB, A(10) & 0xFFFF);
    qd_w32(q, e + EV_DATA1, A(11));
    qd_w32(q, e + EV_DATA2, A(12));
    RET(e);
}
/* +keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:characters:
 *  charactersIgnoringModifiers:isARepeat:keyCode: (words 2..13 as above, chars 10, raw 11, repeat 12, code 13) */
static void ec_keyEvent(qd_t *q)
{
    uint32_t e = event_new(q, (int)A(2), wf(A(3)), wf(A(4)), A(5), win_by_number((int)A(8)));
    qd_w32(q, e + EV_CHARS, retain(q, send0(q, A(10), "copy")));
    qd_w32(q, e + EV_RAW, retain(q, send0(q, A(11), "copy")));
    qd_w32(q, e + EV_REPEAT, A(12) & 0xFF);
    qd_w32(q, e + EV_KEY, A(13) & 0xFFFF);
    RET(e);
}
/* +mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure: */
static void ec_mouseEvent(qd_t *q)
{
    uint32_t e = event_new(q, (int)A(2), wf(A(3)), wf(A(4)), A(5), win_by_number((int)A(8)));
    qd_w32(q, e + EV_CLICKS, A(11));
    RET(e);
}

static const qd_objc_method_t m_NSEvent[] = {
    { "-type", e_type }, { "-locationInWindow", e_location }, { "-modifierFlags", e_mods }, { "-window", e_window },
    { "-windowNumber", e_windowNumber }, { "-keyCode", e_keyCode }, { "-characters", e_chars },
    { "-charactersIgnoringModifiers", e_raw }, { "-clickCount", e_clicks }, { "-timestamp", e_time },
    { "-deltaX", e_dx }, { "-deltaY", e_dy }, { "-deltaZ", zero_f }, { "-isARepeat", e_repeat },
    { "-data1", e_data1 }, { "-data2", e_data2 }, { "-subtype", e_subtype }, { "-buttonNumber", e_button },
    { "-pressure", e_pressure }, { "-eventNumber", nil_ret }, { "-trackingNumber", nil_ret }, { "-userData", nil_ret },
    { "-context", nil_ret }, { "-dealloc", e_dealloc }, { "-trackingArea", nil_ret }, { "-isEnteringProximity", nil_ret },
    { "-_eventRef", nil_ret }, { "-CGEvent", nil_ret }, { "-hasPreciseScrollingDeltas", nil_ret },
    { "+mouseLocation", ec_mouseLocation }, { "+modifierFlags", ec_modifierFlags },
    { "+pressedMouseButtons", ec_pressedMouseButtons },
    { "+otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:", ec_otherEvent },
    { "+keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:characters:charactersIgnoringModifiers:isARepeat:keyCode:", ec_keyEvent },
    { "+mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:", ec_mouseEvent },
    { "+startPeriodicEventsAfterDelay:withPeriod:", noop }, { "+stopPeriodicEvents", noop },
    { "+doubleClickInterval", e_dy },
    { NULL }
};

/* ---- the graphics context ---- */
typedef struct { uint32_t ctx; int flipped; uint32_t obj; } gctx_t;
static gctx_t gstack[64];
static int gsp;
static uint32_t gctx_current_obj;

static void gctx_push(qd_t *q, uint32_t ctx, int flipped)
{
    if (gsp < 64) { gstack[gsp].ctx = ctx; gstack[gsp].flipped = flipped; gstack[gsp].obj = 0; gsp++; }
}
static void gctx_pop(void) { if (gsp) gsp--; }
static uint32_t cur_ctx(void) { return gsp ? gstack[gsp - 1].ctx : 0; }

/* NSGraphicsContext objects: isa, CGContextRef, flipped */
static uint32_t gctx_obj(qd_t *q, uint32_t ctx, int flipped)
{
    uint32_t o = qd_objc_alloc(q, C(q, "NSGraphicsContext"), 8);
    qd_w32(q, o + 4, ctx);
    qd_w32(q, o + 8, (uint32_t)flipped);
    return ar(q, o);
}
static void gc_current(qd_t *q)
{
    if (!gsp) { RET(0); return; }
    gctx_t *g = &gstack[gsp - 1];
    if (!g->obj) g->obj = retain(q, gctx_obj(q, g->ctx, g->flipped));
    RET(g->obj);
}
static void gc_setCurrent(qd_t *q)
{
    uint32_t o = ARG(0);
    if (!o) { gctx_current_obj = 0; return; }
    if (gsp) { gstack[gsp - 1].ctx = qd_r32(q, o + 4); gstack[gsp - 1].flipped = (int)qd_r32(q, o + 8); gstack[gsp - 1].obj = retain(q, o); }
    else { gctx_push(q, qd_r32(q, o + 4), (int)qd_r32(q, o + 8)); gstack[gsp - 1].obj = retain(q, o); }
}
static void gc_save(qd_t *q) { uint32_t c = cur_ctx(); if (c) { qd_cg_gsave(q, c); } gctx_push(q, c, gsp ? gstack[gsp - 1].flipped : 0); }
static void gc_restore(qd_t *q) { gctx_pop(); uint32_t c = cur_ctx(); if (c) qd_cg_grestore(q, c); }
static void gc_port(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void gc_flipped(qd_t *q) { RET(qd_r32(q, SELF + 8)); }
static void gc_withPort(qd_t *q) { RET(gctx_obj(q, ARG(0), (int)(ARG(1) & 0xFF))); }
static void gc_withWindow(qd_t *q);
static void gc_isDrawingToScreen(qd_t *q) { RET(1); }
static void gc_m_save(qd_t *q) { qd_cg_gsave(q, qd_r32(q, SELF + 4)); }
static void gc_m_restore(qd_t *q) { qd_cg_grestore(q, qd_r32(q, SELF + 4)); }

static const qd_objc_method_t m_NSGraphicsContext[] = {
    { "+currentContext", gc_current }, { "+setCurrentContext:", gc_setCurrent },
    { "+saveGraphicsState", gc_save }, { "+restoreGraphicsState", gc_restore },
    { "+graphicsContextWithGraphicsPort:flipped:", gc_withPort }, { "+graphicsContextWithWindow:", gc_withWindow },
    { "+currentContextDrawingToScreen", yes_ret },
    { "-graphicsPort", gc_port }, { "-isFlipped", gc_flipped }, { "-isDrawingToScreen", gc_isDrawingToScreen },
    { "-saveGraphicsState", gc_m_save }, { "-restoreGraphicsState", gc_m_restore }, { "-flushGraphics", noop },
    { "-setShouldAntialias:", noop }, { "-shouldAntialias", yes_ret }, { "-setImageInterpolation:", noop },
    { "-imageInterpolation", nil_ret }, { "-setCompositingOperation:", noop }, { "-compositingOperation", nil_ret },
    { "-setPatternPhase:", noop }, { "-focusStack", nil_ret }, { "-setFocusStack:", noop }, { "-attributes", nil_ret },
    { "-CIContext", nil_ret }, { "-setColorRenderingIntent:", noop },
    { NULL }
};

/* ---- NSColor: isa, r, g, b, a (floats), catalog name ---- */
static uint32_t color_new(qd_t *q, double r, double g, double b, double a)
{
    uint32_t o = qd_objc_alloc(q, C(q, "NSColor"), 20);
    qd_w32(q, o + 4, fw((float)r)); qd_w32(q, o + 8, fw((float)g)); qd_w32(q, o + 12, fw((float)b)); qd_w32(q, o + 16, fw((float)a));
    return o;
}
static void color_rgba(qd_t *q, uint32_t c, double v[4])
{
    v[0] = v[1] = v[2] = 0; v[3] = 1;
    if (!c || !qd_objc_is_kind(q, c, C(q, "NSColor"))) return;
    for (int i = 0; i < 4; i++) v[i] = wf(qd_r32(q, c + 4 + 4 * i));
}
static void cc_rgb(qd_t *q) { RET(ar(q, color_new(q, qd_farg(q, 0), qd_farg(q, 1), qd_farg(q, 2), qd_farg(q, 3)))); }
static void cc_white(qd_t *q) { double w = qd_farg(q, 0); RET(ar(q, color_new(q, w, w, w, qd_farg(q, 1)))); }
static void cc_hsb(qd_t *q)
{
    double h = qd_farg(q, 0) * 6, s = qd_farg(q, 1), v = qd_farg(q, 2), a = qd_farg(q, 3);
    int i = (int)floor(h) % 6;
    double f = h - floor(h), p = v * (1 - s), qq = v * (1 - s * f), t = v * (1 - s * (1 - f)), r, g, b;
    switch (i) { case 0: r = v; g = t; b = p; break; case 1: r = qq; g = v; b = p; break; case 2: r = p; g = v; b = t; break;
                 case 3: r = p; g = qq; b = v; break; case 4: r = t; g = p; b = v; break; default: r = v; g = p; b = qq; }
    RET(ar(q, color_new(q, r, g, b, a)));
}
static const struct { const char *n; float r, g, b, a; } named_colors[] = {
    { "blackColor", 0, 0, 0, 1 }, { "whiteColor", 1, 1, 1, 1 }, { "clearColor", 0, 0, 0, 0 },
    { "redColor", 1, 0, 0, 1 }, { "greenColor", 0, 1, 0, 1 }, { "blueColor", 0, 0, 1, 1 },
    { "yellowColor", 1, 1, 0, 1 }, { "cyanColor", 0, 1, 1, 1 }, { "magentaColor", 1, 0, 1, 1 },
    { "orangeColor", 1, .5f, 0, 1 }, { "purpleColor", .5f, 0, .5f, 1 }, { "brownColor", .6f, .4f, .2f, 1 },
    { "grayColor", .5f, .5f, .5f, 1 }, { "lightGrayColor", 2 / 3.f, 2 / 3.f, 2 / 3.f, 1 }, { "darkGrayColor", 1 / 3.f, 1 / 3.f, 1 / 3.f, 1 },
    { "controlColor", .93f, .93f, .93f, 1 }, { "controlBackgroundColor", 1, 1, 1, 1 }, { "windowBackgroundColor", .91f, .91f, .91f, 1 },
    { "controlTextColor", 0, 0, 0, 1 }, { "disabledControlTextColor", .5f, .5f, .5f, 1 }, { "textColor", 0, 0, 0, 1 },
    { "textBackgroundColor", 1, 1, 1, 1 }, { "selectedTextColor", 0, 0, 0, 1 }, { "selectedTextBackgroundColor", .71f, .84f, 1, 1 },
    { "selectedControlColor", .71f, .84f, 1, 1 }, { "selectedControlTextColor", 0, 0, 0, 1 },
    { "alternateSelectedControlColor", .22f, .46f, .84f, 1 }, { "alternateSelectedControlTextColor", 1, 1, 1, 1 },
    { "secondarySelectedControlColor", .83f, .83f, .83f, 1 }, { "selectedMenuItemColor", .22f, .46f, .84f, 1 },
    { "selectedMenuItemTextColor", 1, 1, 1, 1 }, { "gridColor", .8f, .8f, .8f, 1 }, { "headerColor", .9f, .9f, .9f, 1 },
    { "headerTextColor", 0, 0, 0, 1 }, { "controlHighlightColor", 1, 1, 1, 1 }, { "controlLightHighlightColor", 1, 1, 1, 1 },
    { "controlShadowColor", .5f, .5f, .5f, 1 }, { "controlDarkShadowColor", 0, 0, 0, 1 }, { "shadowColor", 0, 0, 0, 1 },
    { "highlightColor", 1, 1, 1, 1 }, { "keyboardFocusIndicatorColor", .5f, .7f, 1, 1 }, { "knobColor", .6f, .6f, .6f, 1 },
    { "scrollBarColor", .9f, .9f, .9f, 1 }, { "windowFrameColor", .7f, .7f, .7f, 1 }, { "windowFrameTextColor", 0, 0, 0, 1 },
    { "selectedKnobColor", .5f, .5f, .5f, 1 }, { "alternateSelectedControlColor", .22f, .46f, .84f, 1 },
    { NULL, 0, 0, 0, 0 }
};
static uint32_t named_color(qd_t *q, const char *n)
{
    static uint32_t cache[64];
    for (int i = 0; named_colors[i].n; i++)
        if (!strcmp(named_colors[i].n, n)) {
            if (!cache[i]) cache[i] = color_new(q, named_colors[i].r, named_colors[i].g, named_colors[i].b, named_colors[i].a);
            return cache[i];
        }
    return 0;
}
static void cc_named(qd_t *q) { uint32_t c = named_color(q, sel_name(q, A(1))); RET(c ? c : named_color(q, "blackColor")); }
static void cc_catalog(qd_t *q)          /* +colorWithCatalogName:colorName: */
{
    uint32_t c = named_color(q, S(q, ARG(1)));
    RET(c ? c : named_color(q, "controlColor"));
}
static void c_set(qd_t *q)
{
    double v[4];
    color_rgba(q, SELF, v);
    uint32_t c = cur_ctx();
    if (!c) return;
    if (!SEL_IS_STROKE(q)) qd_cg_set_fill(q, c, v[0], v[1], v[2], v[3]);
    if (strcmp(sel_name(q, A(1)), "setFill")) qd_cg_set_stroke(q, c, v[0], v[1], v[2], v[3]);
}
static int SEL_IS_STROKE(qd_t *q) { return !strcmp(sel_name(q, A(1)), "setStroke"); }
static void c_comp(qd_t *q)
{
    double v[4];
    color_rgba(q, SELF, v);
    const char *s = sel_name(q, A(1));
    int i = !strcmp(s, "redComponent") ? 0 : !strcmp(s, "greenComponent") ? 1 : !strcmp(s, "blueComponent") ? 2 :
            !strcmp(s, "alphaComponent") ? 3 : -1;
    qd_fret(q, i >= 0 ? v[i] : (v[0] + v[1] + v[2]) / 3);
}
static void c_getRGBA(qd_t *q)
{
    double v[4];
    color_rgba(q, SELF, v);
    for (int i = 0; i < 4; i++) if (ARG(i)) qd_w32(q, ARG(i), fw((float)v[i]));
}
static void c_withAlpha(qd_t *q)
{
    double v[4];
    color_rgba(q, SELF, v);
    RET(ar(q, color_new(q, v[0], v[1], v[2], qd_farg(q, 0))));
}
static void c_blended(qd_t *q)          /* -blendedColorWithFraction:ofColor: */
{
    double a[4], b[4], f = qd_farg(q, 0);
    color_rgba(q, SELF, a);
    color_rgba(q, ARG(1), b);
    RET(ar(q, color_new(q, a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f, a[3] + (b[3] - a[3]) * f)));
}
static void c_colorSpaceName(qd_t *q) { RET(str(q, "NSCalibratedRGBColorSpace")); }
static void c_numberOfComponents(qd_t *q) { RET(4); }
static void c_isEqual(qd_t *q)
{
    double a[4], b[4];
    if (!ARG(0) || !qd_objc_is_kind(q, ARG(0), C(q, "NSColor"))) { RET(0); return; }
    color_rgba(q, SELF, a);
    color_rgba(q, ARG(0), b);
    RET(!memcmp(a, b, sizeof a));
}
static void c_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0), self = SELF;
    int space = (int)send1(q, coder, "decodeIntForKey:", str(q, "NSColorSpace"));
    double v[4] = { 0, 0, 0, 1 };
    uint32_t len = 0, p = 0;
    if (space == 1 || space == 2) {
        p = send2(q, coder, "decodeBytesForKey:returnedLength:", str(q, "NSRGB"), qd_data_alloc(q, 4, 4));
        sscanf(p ? (const char *)qd_ptr(q, p) : "", "%lf %lf %lf %lf", &v[0], &v[1], &v[2], &v[3]);
    } else if (space == 3 || space == 4) {
        double w = 0, a = 1;
        p = send2(q, coder, "decodeBytesForKey:returnedLength:", str(q, "NSWhite"), qd_data_alloc(q, 4, 4));
        int n = sscanf(p ? (const char *)qd_ptr(q, p) : "", "%lf %lf", &w, &a);
        if (n < 2) a = 1;
        v[0] = v[1] = v[2] = w; v[3] = a;
    } else if (space == 6) {
        uint32_t c = named_color(q, S(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSColorName"))));
        if (!c) c = send1(q, coder, "decodeObjectForKey:", str(q, "NSColor"));
        if (c) color_rgba(q, c, v);
    }
    (void)len;
    for (int i = 0; i < 4; i++) qd_w32(q, self + 4 + 4 * i, fw((float)v[i]));
    RET(self);
}
static void c_CGColor(qd_t *q) { RET(0); }
static void c_description(qd_t *q)
{
    double v[4];
    char b[128];
    color_rgba(q, SELF, v);
    snprintf(b, sizeof b, "NSCalibratedRGBColorSpace %g %g %g %g", v[0], v[1], v[2], v[3]);
    RET(str(q, b));
}
static void c_brightness(qd_t *q) { double v[4]; color_rgba(q, SELF, v); qd_fret(q, fmax(v[0], fmax(v[1], v[2]))); }
static void c_patternImage(qd_t *q) { RET(0); }

static const qd_objc_method_t m_NSColor[] = {
    { "+colorWithCalibratedRed:green:blue:alpha:", cc_rgb }, { "+colorWithDeviceRed:green:blue:alpha:", cc_rgb },
    { "+colorWithSRGBRed:green:blue:alpha:", cc_rgb }, { "+colorWithCalibratedWhite:alpha:", cc_white },
    { "+colorWithDeviceWhite:alpha:", cc_white }, { "+colorWithCalibratedHue:saturation:brightness:alpha:", cc_hsb },
    { "+colorWithDeviceHue:saturation:brightness:alpha:", cc_hsb }, { "+colorWithCatalogName:colorName:", cc_catalog },
    { "+colorWithPatternImage:", c_patternImage },
    { "+blackColor", cc_named }, { "+whiteColor", cc_named }, { "+clearColor", cc_named }, { "+redColor", cc_named },
    { "+greenColor", cc_named }, { "+blueColor", cc_named }, { "+yellowColor", cc_named }, { "+cyanColor", cc_named },
    { "+magentaColor", cc_named }, { "+orangeColor", cc_named }, { "+purpleColor", cc_named }, { "+brownColor", cc_named },
    { "+grayColor", cc_named }, { "+lightGrayColor", cc_named }, { "+darkGrayColor", cc_named },
    { "+controlColor", cc_named }, { "+controlBackgroundColor", cc_named }, { "+windowBackgroundColor", cc_named },
    { "+controlTextColor", cc_named }, { "+disabledControlTextColor", cc_named }, { "+textColor", cc_named },
    { "+textBackgroundColor", cc_named }, { "+selectedTextColor", cc_named }, { "+selectedTextBackgroundColor", cc_named },
    { "+selectedControlColor", cc_named }, { "+selectedControlTextColor", cc_named },
    { "+alternateSelectedControlColor", cc_named }, { "+alternateSelectedControlTextColor", cc_named },
    { "+secondarySelectedControlColor", cc_named }, { "+selectedMenuItemColor", cc_named },
    { "+selectedMenuItemTextColor", cc_named }, { "+gridColor", cc_named }, { "+headerColor", cc_named },
    { "+headerTextColor", cc_named }, { "+controlHighlightColor", cc_named }, { "+controlLightHighlightColor", cc_named },
    { "+controlShadowColor", cc_named }, { "+controlDarkShadowColor", cc_named }, { "+shadowColor", cc_named },
    { "+highlightColor", cc_named }, { "+keyboardFocusIndicatorColor", cc_named }, { "+knobColor", cc_named },
    { "+scrollBarColor", cc_named }, { "+windowFrameColor", cc_named }, { "+windowFrameTextColor", cc_named },
    { "+selectedKnobColor", cc_named },
    { "-set", c_set }, { "-setFill", c_set }, { "-setStroke", c_set },
    { "-redComponent", c_comp }, { "-greenComponent", c_comp }, { "-blueComponent", c_comp }, { "-alphaComponent", c_comp },
    { "-whiteComponent", c_comp }, { "-brightnessComponent", c_brightness },
    { "-getRed:green:blue:alpha:", c_getRGBA }, { "-colorWithAlphaComponent:", c_withAlpha },
    { "-blendedColorWithFraction:ofColor:", c_blended }, { "-colorUsingColorSpaceName:", self_ret },
    { "-colorUsingColorSpaceName:device:", self_ret }, { "-colorUsingColorSpace:", self_ret },
    { "-colorSpaceName", c_colorSpaceName }, { "-numberOfComponents", c_numberOfComponents },
    { "-isEqual:", c_isEqual }, { "-initWithCoder:", c_initWithCoder }, { "-encodeWithCoder:", noop },
    { "-copyWithZone:", self_ret }, { "-copy", self_ret }, { "-CGColor", c_CGColor }, { "-description", c_description },
    { "-highlightWithLevel:", self_ret }, { "-shadowWithLevel:", self_ret }, { "-colorSpace", nil_ret },
    { NULL }
};

/* ---- NSFont: isa, name (NSString), size (float), bold ---- */
static uint32_t font_new(qd_t *q, const char *name, double size)
{
    static struct { char n[64]; float s; uint32_t o; } cache[64];
    static int nc;
    if (size <= 0) size = 13;
    for (int i = 0; i < nc; i++) if (cache[i].s == (float)size && !strcmp(cache[i].n, name)) return cache[i].o;
    uint32_t o = qd_objc_alloc(q, C(q, "NSFont"), 12);
    qd_w32(q, o + 4, retain(q, str(q, name)));
    qd_w32(q, o + 8, fw((float)size));
    qd_w32(q, o + 12, strstr(name, "Bold") != NULL);
    if (nc < 64) { snprintf(cache[nc].n, sizeof cache[nc].n, "%s", name); cache[nc].s = (float)size; cache[nc++].o = o; }
    return o;
}
static double font_size(qd_t *q, uint32_t f) { return f && qd_objc_is_kind(q, f, C(q, "NSFont")) ? wf(qd_r32(q, f + 8)) : 13; }
static int font_bold(qd_t *q, uint32_t f) { return f && qd_objc_is_kind(q, f, C(q, "NSFont")) ? (int)qd_r32(q, f + 12) : 0; }
static const char *font_family(qd_t *q, uint32_t f)
{
    const char *n = f && qd_objc_is_kind(q, f, C(q, "NSFont")) ? S(q, qd_r32(q, f + 4)) : "LucidaGrande";
    if (!strncmp(n, "LucidaGrande", 12) || !strncmp(n, "Lucida Grande", 13)) return "Lucida Grande";
    if (!strncmp(n, "Helvetica", 9)) return "Helvetica";
    if (!strncmp(n, "Times", 5)) return "Times";
    if (!strncmp(n, "Courier", 7)) return "Courier";
    if (!strncmp(n, "Monaco", 6)) return "Monaco";
    return n;
}
/* for CoreText (qd_coretext.c): NSFont and NSColor objects, which are toll-free bridged with CTFont and CGColor there */
int qd_ns_font_info(qd_t *q, uint32_t f, const char **family, double *size, int *bold)
{
    if (!f || !qd_objc_is_object(q, f) || !qd_objc_is_kind(q, f, C(q, "NSFont"))) return 0;
    *family = font_family(q, f);
    *size = font_size(q, f);
    *bold = font_bold(q, f);
    return 1;
}
int qd_ns_color_rgba(qd_t *q, uint32_t c, float rgba[4])
{
    if (!c || !qd_objc_is_object(q, c) || !qd_objc_is_kind(q, c, C(q, "NSColor"))) return 0;
    double v[4];
    color_rgba(q, c, v);
    for (int i = 0; i < 4; i++) rgba[i] = (float)v[i];
    return 1;
}
static double fsz(qd_t *q, int i) { double s = qd_farg(q, i); return s > 0 ? s : 13; }
static void fc_withName(qd_t *q) { RET(font_new(q, S(q, ARG(0)), fsz(q, 0))); }
static void fc_system(qd_t *q) { RET(font_new(q, "LucidaGrande", fsz(q, 0))); }
static void fc_bold(qd_t *q) { RET(font_new(q, "LucidaGrande-Bold", fsz(q, 0))); }
static void fc_user(qd_t *q) { RET(font_new(q, "Helvetica", fsz(q, 0))); }
static void fc_userFixed(qd_t *q) { RET(font_new(q, "Monaco", fsz(q, 0))); }
static void fc_systemSize(qd_t *q) { qd_fret(q, 13); }
static void fc_smallSize(qd_t *q) { qd_fret(q, 11); }
static void fc_labelSize(qd_t *q) { qd_fret(q, 10); }
static void fc_sizeForControlSize(qd_t *q) { qd_fret(q, A(2) == 1 ? 11 : A(2) == 2 ? 9 : 13); }
static void f_name(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void f_size(qd_t *q) { qd_fret(q, wf(qd_r32(q, SELF + 8))); }
static void f_metric(qd_t *q)
{
    double asc = 0, desc = 0, s = wf(qd_r32(q, SELF + 8));
    qd_text_draw(q, 0, 0, 0, "", font_family(q, SELF), s, font_bold(q, SELF), NULL, &asc, &desc);
    const char *n = sel_name(q, A(1));
    if (!strcmp(n, "ascender")) qd_fret(q, asc);
    else if (!strcmp(n, "descender")) qd_fret(q, -desc);
    else if (!strcmp(n, "capHeight")) qd_fret(q, s * 0.72);
    else if (!strcmp(n, "xHeight")) qd_fret(q, s * 0.53);
    else if (!strcmp(n, "leading")) qd_fret(q, 0);
    else if (!strcmp(n, "underlinePosition")) qd_fret(q, -s * 0.1);
    else if (!strcmp(n, "underlineThickness")) qd_fret(q, 1);
    else if (!strcmp(n, "italicAngle")) qd_fret(q, 0);
    else qd_fret(q, ceil(asc) + ceil(desc));         /* defaultLineHeightForFont */
}
static void f_set(qd_t *q) { (void)q; }
static void f_bbox(qd_t *q)
{
    double s = wf(qd_r32(q, SELF_ST + 8));
    put_rect(q, A(0), 0, -s * 0.25, s, s * 1.25);
}
static void f_advance(qd_t *q)           /* -advancementForGlyph: (stret NSSize) */
{
    put_pt(q, A(0), wf(qd_r32(q, SELF_ST + 8)) * 0.55, 0);
}
static void f_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    uint32_t name = send1(q, coder, "decodeObjectForKey:", str(q, "NSName"));
    double size;
    qd_objc_send1(q, coder, "decodeDoubleForKey:", str(q, "NSSize"));   /* the result is in f1 */
    size = qd_call_fret(q);
    if (!(size > 0 && size < 1000)) size = 13;
    uint32_t f = font_new(q, name ? S(q, name) : "LucidaGrande", size);
    RET(retain(q, f));
}
/* -matrix: const CGFloat[6], the font size as a scale */
static void f_matrix(qd_t *q)
{
    static struct { uint32_t font, m; } cache[128];
    static int n;
    for (int i = 0; i < n; i++) if (cache[i].font == SELF) { RET(cache[i].m); return; }
    float sz = (float)font_size(q, SELF);
    uint32_t m = qd_data_alloc(q, 24, 4);
    qd_w32(q, m, fw(sz)); qd_w32(q, m + 4, 0); qd_w32(q, m + 8, 0); qd_w32(q, m + 12, fw(sz)); qd_w32(q, m + 16, 0); qd_w32(q, m + 20, 0);
    if (n < 128) { cache[n].font = SELF; cache[n++].m = m; }
    RET(m);
}
static void f_isFixedPitch(qd_t *q) { const char *n = S(q, qd_r32(q, SELF + 4)); RET(strstr(n, "Monaco") || strstr(n, "Courier")); }
static void f_familyName(qd_t *q) { RET(str(q, font_family(q, SELF))); }
static void f_numberOfGlyphs(qd_t *q) { RET(256); }
static void f_mostCompatible(qd_t *q) { RET(0); }

static const qd_objc_method_t m_NSFont[] = {
    { "+fontWithName:size:", fc_withName }, { "+systemFontOfSize:", fc_system }, { "+boldSystemFontOfSize:", fc_bold },
    { "+labelFontOfSize:", fc_system }, { "+userFontOfSize:", fc_user }, { "+userFixedPitchFontOfSize:", fc_userFixed },
    { "+messageFontOfSize:", fc_system }, { "+menuFontOfSize:", fc_system }, { "+menuBarFontOfSize:", fc_system },
    { "+toolTipsFontOfSize:", fc_system }, { "+controlContentFontOfSize:", fc_system }, { "+titleBarFontOfSize:", fc_bold },
    { "+paletteFontOfSize:", fc_system }, { "+systemFontSize", fc_systemSize }, { "+smallSystemFontSize", fc_smallSize },
    { "+labelFontSize", fc_labelSize }, { "+systemFontSizeForControlSize:", fc_sizeForControlSize },
    { "+setUserFont:", noop }, { "+setUserFixedPitchFont:", noop },
    { "-fontName", f_name }, { "-displayName", f_name }, { "-familyName", f_familyName }, { "-pointSize", f_size },
    { "-ascender", f_metric }, { "-descender", f_metric }, { "-capHeight", f_metric }, { "-xHeight", f_metric },
    { "-leading", f_metric }, { "-defaultLineHeightForFont", f_metric }, { "-underlinePosition", f_metric },
    { "-underlineThickness", f_metric }, { "-italicAngle", f_metric },
    { "-set", f_set }, { "-setInContext:", f_set }, { "-boundingRectForFont", f_bbox }, { "-advancementForGlyph:", f_advance },
    { "-isFixedPitch", f_isFixedPitch }, { "-screenFont", self_ret }, { "-printerFont", self_ret },
    { "-screenFontWithRenderingMode:", self_ret }, { "-numberOfGlyphs", f_numberOfGlyphs },
    { "-initWithCoder:", f_initWithCoder }, { "-encodeWithCoder:", noop }, { "-copyWithZone:", self_ret }, { "-copy", self_ret },
    { "-fontDescriptor", nil_ret }, { "-coveredCharacterSet", nil_ret }, { "-mostCompatibleStringEncoding", f_mostCompatible },
    { "-renderingMode", nil_ret }, { "-matrix", f_matrix }, { "-textTransform", f_matrix }, { "-isVertical", nil_ret }, { "-verticalFont", self_ret },
    { "-glyphWithName:", nil_ret }, { "-_atsFontID", nil_ret },
    { NULL }
};

/* NSFontManager: one shared object; font traits are approximated by names */
static void fm_shared(qd_t *q) { static uint32_t m; if (!m) m = qd_objc_alloc(q, C(q, "NSFontManager"), 4); RET(m); }
static void fm_fontWithFamily(qd_t *q)   /* fontWithFamily:traits:weight:size: */
{
    const char *fam = S(q, ARG(0));
    int bold = (ARG(1) & 2) || ARG(2) >= 9;
    char n[128];
    snprintf(n, sizeof n, "%s%s", fam, bold ? "-Bold" : "");
    RET(font_new(q, n, qd_farg(q, 0)));
}
static void fm_convertSize(qd_t *q) { RET(font_new(q, S(q, qd_r32(q, ARG(0) + 4)), qd_farg(q, 0))); }
static void fm_convertTrait(qd_t *q)
{
    const char *n = S(q, qd_r32(q, ARG(0) + 4));
    char b[128];
    snprintf(b, sizeof b, "%s%s", n, (ARG(1) & 2) && !strstr(n, "Bold") ? "-Bold" : "");
    RET(font_new(q, b, font_size(q, ARG(0))));
}
static void fm_traits(qd_t *q) { RET(font_bold(q, ARG(0)) ? 2 : 0); }
static void fm_weight(qd_t *q) { RET(font_bold(q, ARG(0)) ? 9 : 5); }
/* the Mac font families programs look for, with their PostScript names (regular, bold, italic, bold italic);
   qd_text.c draws each with a sans, serif or monospaced host face */
static const struct { const char *family, *ps[4]; } mac_fonts[] = {
    { "Lucida Grande", { "LucidaGrande", "LucidaGrande-Bold", NULL, NULL } },
    { "Helvetica", { "Helvetica", "Helvetica-Bold", "Helvetica-Oblique", "Helvetica-BoldOblique" } },
    { "Helvetica Neue", { "HelveticaNeue", "HelveticaNeue-Bold", "HelveticaNeue-Italic", "HelveticaNeue-BoldItalic" } },
    { "Arial", { "ArialMT", "Arial-BoldMT", "Arial-ItalicMT", "Arial-BoldItalicMT" } },
    { "Verdana", { "Verdana", "Verdana-Bold", "Verdana-Italic", "Verdana-BoldItalic" } },
    { "Geneva", { "Geneva", NULL, NULL, NULL } },
    { "Times", { "Times-Roman", "Times-Bold", "Times-Italic", "Times-BoldItalic" } },
    { "Times New Roman", { "TimesNewRomanPSMT", "TimesNewRomanPS-BoldMT", "TimesNewRomanPS-ItalicMT", "TimesNewRomanPS-BoldItalicMT" } },
    { "Georgia", { "Georgia", "Georgia-Bold", "Georgia-Italic", "Georgia-BoldItalic" } },
    { "Courier", { "Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique" } },
    { "Courier New", { "CourierNewPSMT", "CourierNewPS-BoldMT", "CourierNewPS-ItalicMT", "CourierNewPS-BoldItalicMT" } },
    { "Monaco", { "Monaco", NULL, NULL, NULL } },
};
static void fm_families(qd_t *q)
{
    uint32_t a = ar(q, arr_new(q));
    for (size_t i = 0; i < sizeof mac_fonts / sizeof mac_fonts[0]; i++) send1(q, a, "addObject:", str(q, mac_fonts[i].family));
    RET(a);
}
static void fm_fonts(qd_t *q)
{
    uint32_t a = ar(q, arr_new(q));
    for (size_t i = 0; i < sizeof mac_fonts / sizeof mac_fonts[0]; i++)
        for (int k = 0; k < 4; k++) if (mac_fonts[i].ps[k]) send1(q, a, "addObject:", str(q, mac_fonts[i].ps[k]));
    RET(a);
}
/* -availableMembersOfFontFamily: -> ( (PostScript name, style name, weight, traits), ... ) */
static void fm_members(qd_t *q)
{
    const char *fam = ARG(0) ? S(q, ARG(0)) : "";
    static const char *const style[4] = { "Regular", "Bold", "Italic", "Bold Italic" };
    for (size_t i = 0; i < sizeof mac_fonts / sizeof mac_fonts[0]; i++) {
        if (strcasecmp(fam, mac_fonts[i].family)) continue;
        uint32_t a = ar(q, arr_new(q));
        for (int k = 0; k < 4; k++) {
            if (!mac_fonts[i].ps[k]) continue;
            uint32_t m = arr_new(q);
            send1(q, m, "addObject:", str(q, mac_fonts[i].ps[k]));
            send1(q, m, "addObject:", str(q, style[k]));
            send1(q, m, "addObject:", qd_cf_number(q, (k & 1) ? 9 : 5));
            send1(q, m, "addObject:", qd_cf_number(q, ((k & 1) ? 2 : 0) | ((k & 2) ? 1 : 0)));   /* NSBoldFontMask, NSItalicFontMask */
            send1(q, a, "addObject:", m);
            release(q, m);
        }
        RET(a);
        return;
    }
    RET(0);
}
static const qd_objc_method_t m_NSFontManager[] = {
    { "+sharedFontManager", fm_shared }, { "-fontWithFamily:traits:weight:size:", fm_fontWithFamily },
    { "-convertFont:toSize:", fm_convertSize }, { "-convertFont:toHaveTrait:", fm_convertTrait },
    { "-convertFont:toNotHaveTrait:", fm_convertSize }, { "-traitsOfFont:", fm_traits }, { "-weightOfFont:", fm_weight },
    { "-availableFontFamilies", fm_families }, { "-availableFonts", fm_fonts }, { "-availableMembersOfFontFamily:", fm_members },
    { "-setDelegate:", noop }, { "-delegate", nil_ret }, { "-setAction:", noop }, { "-setTarget:", noop },
    { "-setSelectedFont:isMultiple:", noop }, { "-selectedFont", nil_ret }, { "-convertFont:", self_ret },
    { "-fontMenu:", nil_ret }, { "-setFontMenu:", noop }, { "-localizedNameForFamily:face:", self_ret },
    { "-initWithCoder:", fm_shared },
    { NULL }
};

/* ---- text drawing for strings ---- */
static void attrs_style(qd_t *q, uint32_t attrs, uint32_t *font, float col[4])
{
    *font = attrs ? send1(q, attrs, "objectForKey:", str(q, "NSFont")) : 0;
    uint32_t c = attrs ? send1(q, attrs, "objectForKey:", str(q, "NSColor")) : 0;
    double v[4] = { 0, 0, 0, 1 };
    if (c) color_rgba(q, c, v);
    for (int i = 0; i < 4; i++) col[i] = (float)v[i];
    if (!c) col[3] = 1;
}
static double text_width(qd_t *q, const char *s, uint32_t font)
{
    return qd_text_draw(q, 0, 0, 0, s, font_family(q, font), font_size(q, font), font_bold(q, font), NULL, NULL, NULL);
}
/* a string at a point of the current view: the top left in flipped views, the bottom left otherwise */
static double draw_text(qd_t *q, const char *s, double x, double y, uint32_t font, const float col[4])
{
    uint32_t ctx = cur_ctx();
    if (!ctx) return 0;
    double asc = 0, desc = 0, sz = font_size(q, font);
    const char *fam = font_family(q, font);
    qd_text_draw(q, 0, 0, 0, "", fam, sz, font_bold(q, font), NULL, &asc, &desc);
    int fl = gsp ? gstack[gsp - 1].flipped : 0;
    double base = fl ? y + asc : y + desc;
    float c[4] = { col[0], col[1], col[2], col[3] > 0 ? col[3] : 1 };
    if (!c[0] && !c[1] && !c[2]) c[3] = col[3] > 0 ? col[3] : 1;      /* black: not "the fill colour" */
    float cc[4] = { c[0], c[1], c[2], c[3] };
    if (!cc[0] && !cc[1] && !cc[2]) cc[0] = 1e-6f;
    return qd_text_draw(q, ctx, x, base, s, fam, sz, font_bold(q, font), cc, NULL, NULL);
}
static void s_drawAtPoint(qd_t *q)       /* -drawAtPoint:withAttributes: */
{
    uint32_t font;
    float col[4];
    attrs_style(q, ARG(2), &font, col);
    draw_text(q, S(q, SELF), wf(ARG(0)), wf(ARG(1)), font, col);
}
static void s_drawInRect(qd_t *q)        /* -drawInRect:withAttributes: */
{
    uint32_t font;
    float col[4];
    attrs_style(q, ARG(4), &font, col);
    draw_text(q, S(q, SELF), wf(ARG(0)), wf(ARG(1)) + (gsp && gstack[gsp - 1].flipped ? 0 : wf(ARG(3)) - font_size(q, font) * 1.25), font, col);
}
static void s_sizeWithAttributes(qd_t *q)    /* stret */
{
    uint32_t font;
    float col[4];
    attrs_style(q, ARG_ST(0), &font, col);
    double asc = 0, desc = 0;
    double w = qd_text_draw(q, 0, 0, 0, S(q, SELF_ST), font_family(q, font), font_size(q, font), font_bold(q, font), NULL, &asc, &desc);
    put_pt(q, A(0), ceil(w), ceil(asc + desc));
}
static const qd_objc_method_t m_NSString_drawing[] = {
    { "-drawAtPoint:withAttributes:", s_drawAtPoint }, { "-drawInRect:withAttributes:", s_drawInRect },
    { "-sizeWithAttributes:", s_sizeWithAttributes },
    { NULL }
};

/* ---- drawing primitives ---- */
static void f_NSRectFill(qd_t *q)
{
    uint32_t c = cur_ctx();
    if (c) qd_cg_fill_rect(q, c, wf(A(0)), wf(A(1)), wf(A(2)), wf(A(3)));
}
static void f_NSRectFillUsingOperation(qd_t *q) { f_NSRectFill(q); }
static void f_NSRectFillList(qd_t *q)
{
    uint32_t c = cur_ctx();
    for (uint32_t i = 0, a = A(0); c && i < A(1); i++, a += 16)
        qd_cg_fill_rect(q, c, wf(qd_r32(q, a)), wf(qd_r32(q, a + 4)), wf(qd_r32(q, a + 8)), wf(qd_r32(q, a + 12)));
}
static void f_NSFrameRect(qd_t *q)
{
    uint32_t c = cur_ctx();
    if (!c) return;
    double x = wf(A(0)), y = wf(A(1)), w = wf(A(2)), h = wf(A(3));
    qd_cg_fill_rect(q, c, x, y, w, 1); qd_cg_fill_rect(q, c, x, y + h - 1, w, 1);
    qd_cg_fill_rect(q, c, x, y, 1, h); qd_cg_fill_rect(q, c, x + w - 1, y, 1, h);
}
static void f_NSFrameRectWithWidth(qd_t *q)
{
    uint32_t c = cur_ctx();
    if (!c) return;
    double x = wf(A(0)), y = wf(A(1)), w = wf(A(2)), h = wf(A(3)), t = qd_farg(q, 0);
    qd_cg_fill_rect(q, c, x, y, w, t); qd_cg_fill_rect(q, c, x, y + h - t, w, t);
    qd_cg_fill_rect(q, c, x, y, t, h); qd_cg_fill_rect(q, c, x + w - t, y, t, h);
}
static void f_NSRectClip(qd_t *q) { uint32_t c = cur_ctx(); if (c) qd_cg_clip_rect(q, c, wf(A(0)), wf(A(1)), wf(A(2)), wf(A(3))); }
static void f_NSEraseRect(qd_t *q)
{
    uint32_t c = cur_ctx();
    if (!c) return;
    qd_cg_gsave(q, c);
    qd_cg_set_fill(q, c, 1, 1, 1, 1);
    qd_cg_fill_rect(q, c, wf(A(0)), wf(A(1)), wf(A(2)), wf(A(3)));
    qd_cg_grestore(q, c);
}
static void f_NSBeep(qd_t *q) { (void)q; }
static void f_NSDrawWindowBackground(qd_t *q)
{
    uint32_t c = cur_ctx();
    if (!c) return;
    qd_cg_gsave(q, c);
    qd_cg_set_fill(q, c, .91, .91, .91, 1);
    qd_cg_fill_rect(q, c, wf(A(0)), wf(A(1)), wf(A(2)), wf(A(3)));
    qd_cg_grestore(q, c);
}

/* ---- NSView ---- */
static void view_set_window(qd_t *q, uint32_t v, uint32_t w)
{
    ak_t *a = ak(q, v);
    if (a->window == w) return;
    if (responds(q, v, "viewWillMoveToWindow:")) send1(q, v, "viewWillMoveToWindow:", w);
    a->window = w;
    for (uint32_t i = 0, n = arr_n(q, a->subviews); i < n; i++)
        view_set_window(q, arr_at(q, a->subviews, i), w);
    if (responds(q, v, "viewDidMoveToWindow")) send0(q, v, "viewDidMoveToWindow");
    a->needs_display = 1;
    mark_window_dirty(q, w);
}

static void v_initWithFrame(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    for (int i = 0; i < 4; i++) a->f[i] = wf(ARG(i));
    a->b[0] = a->b[1] = 0;
    a->b[2] = a->f[2];
    a->b[3] = a->f[3];
    a->needs_display = 1;
    RET(SELF);
}
static void v_init(qd_t *q)
{
    uint32_t w[4] = { 0, 0, 0, 0 };
    RET(qd_objc_send(q, SELF, "initWithFrame:", 4, w));
}
static void post_frame_changed(qd_t *q, uint32_t v)
{
    ak_t *a = ak(q, v);
    if (a->posts_frame) qd_ns_post(q, "NSViewFrameDidChangeNotification", v, 0);
}
static void resize_subviews(qd_t *q, uint32_t v, double ow, double oh);
static void view_set_frame(qd_t *q, uint32_t v, double x, double y, double w, double h)
{
    ak_t *a = ak(q, v);
    double ow = a->f[2], oh = a->f[3];
    if (a->f[0] == x && a->f[1] == y && ow == w && oh == h) return;
    a->f[0] = (float)x; a->f[1] = (float)y; a->f[2] = (float)w; a->f[3] = (float)h;
    a->b[2] = (float)w; a->b[3] = (float)h;
    a->needs_display = 1;
    mark_window_dirty(q, a->window);
    if ((ow != w || oh != h) && !a->no_autoresize_subviews) {
        uint32_t s[2] = { fw((float)ow), fw((float)oh) };
        qd_objc_send(q, v, "resizeSubviewsWithOldSize:", 2, s);
    }
    post_frame_changed(q, v);
}
static void v_setFrame(qd_t *q)
{
    uint32_t w[2] = { ARG(2), ARG(3) };
    qd_objc_send(q, SELF, "setFrameOrigin:", 2, (uint32_t[]){ ARG(0), ARG(1) });
    qd_objc_send(q, SELF, "setFrameSize:", 2, w);
}
static void v_setFrameSize(qd_t *q) { ak_t *a = ak(q, SELF); view_set_frame(q, SELF, a->f[0], a->f[1], wf(ARG(0)), wf(ARG(1))); }
static void v_setFrameOrigin(qd_t *q) { ak_t *a = ak(q, SELF); view_set_frame(q, SELF, wf(ARG(0)), wf(ARG(1)), a->f[2], a->f[3]); }
static void v_frame(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_rect(q, A(0), a->f[0], a->f[1], a->f[2], a->f[3]); }
static void v_bounds(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_rect(q, A(0), a->b[0], a->b[1], a->b[2], a->b[3]); }
static void v_setBounds(qd_t *q) { ak_t *a = ak(q, SELF); for (int i = 0; i < 4; i++) a->b[i] = wf(ARG(i)); a->needs_display = 1; mark_window_dirty(q, a->window); }
static void v_setBoundsOrigin(qd_t *q) { ak_t *a = ak(q, SELF); a->b[0] = wf(ARG(0)); a->b[1] = wf(ARG(1)); a->needs_display = 1; mark_window_dirty(q, a->window); }
static void v_setBoundsSize(qd_t *q) { ak_t *a = ak(q, SELF); a->b[2] = wf(ARG(0)); a->b[3] = wf(ARG(1)); a->needs_display = 1; }
static void v_translateOrigin(qd_t *q) { ak_t *a = ak(q, SELF); a->b[0] -= wf(ARG(0)); a->b[1] -= wf(ARG(1)); }
static void v_superview(qd_t *q) { RET(ak(q, SELF)->superview); }
static void v_subviews(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (!a->subviews) a->subviews = arr_new(q);
    RET(a->subviews);
}
static void v_window(qd_t *q) { RET(ak(q, SELF)->window); }
static void view_remove(qd_t *q, uint32_t v);
static void view_add(qd_t *q, uint32_t sup, uint32_t v, int pos, uint32_t rel)
{
    if (!v || v == sup) return;
    ak_t *s = ak(q, sup), *a = ak(q, v);
    retain(q, v);
    if (a->superview) view_remove(q, v);
    if (!s->subviews) s->subviews = arr_new(q);
    if (responds(q, v, "viewWillMoveToSuperview:")) send1(q, v, "viewWillMoveToSuperview:", sup);
    int ri = rel ? arr_index(q, s->subviews, rel) : -1;
    uint32_t n = arr_n(q, s->subviews);
    uint32_t at = pos == -1 ? (ri >= 0 ? (uint32_t)ri : 0) : (ri >= 0 ? (uint32_t)ri + 1 : n);   /* NSWindowBelow -1, Above 1 */
    send2(q, s->subviews, "insertObject:atIndex:", v, at > n ? n : at);
    release(q, v);
    a->superview = sup;
    a->next = sup;
    view_set_window(q, v, s->window);
    if (responds(q, v, "viewDidMoveToSuperview")) send0(q, v, "viewDidMoveToSuperview");
    if (responds(q, sup, "didAddSubview:")) send1(q, sup, "didAddSubview:", v);
    a->needs_display = 1;
    mark_window_dirty(q, s->window);
}
static void view_remove(qd_t *q, uint32_t v)
{
    ak_t *a = ak(q, v);
    uint32_t sup = a->superview;
    if (!sup) return;
    ak_t *s = ak(q, sup);
    if (responds(q, sup, "willRemoveSubview:")) send1(q, sup, "willRemoveSubview:", v);
    if (responds(q, v, "viewWillMoveToSuperview:")) send1(q, v, "viewWillMoveToSuperview:", 0);
    mark_window_dirty(q, s->window);
    if (s->window) {
        ak_t *w = ak(q, s->window);
        for (uint32_t r = w->first, d = 0; r && d < 64; r = ak(q, r)->superview, d++)
            if (r == v) { w->first = s->window; break; }
        if (w->mouse_view == v) w->mouse_view = 0;
    }
    retain(q, v);
    a->superview = 0;
    a->next = 0;
    view_set_window(q, v, 0);
    int i = arr_index(q, s->subviews, v);
    if (i >= 0) send1(q, s->subviews, "removeObjectAtIndex:", (uint32_t)i);
    if (responds(q, v, "viewDidMoveToSuperview")) send0(q, v, "viewDidMoveToSuperview");
    qd_objc_autorelease(q, v);
}
static void v_addSubview(qd_t *q) { view_add(q, SELF, ARG(0), 1, 0); }
static void v_addSubviewPositioned(qd_t *q) { view_add(q, SELF, ARG(0), (int)ARG(1), ARG(2)); }
static void v_removeFromSuperview(qd_t *q) { view_remove(q, SELF); }
static void v_replaceSubview(qd_t *q)
{
    uint32_t old = ARG(0), nv = ARG(1);
    ak_t *s = ak(q, SELF);
    int i = arr_index(q, s->subviews, old);
    if (i < 0) { view_add(q, SELF, nv, 1, 0); return; }
    retain(q, old);
    view_remove(q, old);
    view_add(q, SELF, nv, 1, 0);
    int j = arr_index(q, s->subviews, nv);
    if (j >= 0 && j != i) {
        retain(q, nv);
        send1(q, s->subviews, "removeObjectAtIndex:", (uint32_t)j);
        send2(q, s->subviews, "insertObject:atIndex:", nv, (uint32_t)i);
        release(q, nv);
    }
    release(q, old);
}
static void v_setSubviews(qd_t *q)
{
    ak_t *s = ak(q, SELF);
    while (arr_n(q, s->subviews)) view_remove(q, arr_at(q, s->subviews, arr_n(q, s->subviews) - 1));
    for (uint32_t i = 0, n = arr_n(q, ARG(0)); i < n; i++) view_add(q, SELF, arr_at(q, ARG(0), i), 1, 0);
}
static void v_isDescendantOf(qd_t *q)
{
    for (uint32_t v = SELF, d = 0; v && d < 128; v = ak(q, v)->superview, d++)
        if (v == ARG(0)) { RET(1); return; }
    RET(0);
}
static void v_viewWithTag(qd_t *q)
{
    uint32_t stack[512];
    int sp = 0;
    stack[sp++] = SELF;
    while (sp) {
        uint32_t v = stack[--sp];
        if ((int)send0(q, v, "tag") == (int)ARG(0)) { RET(v); return; }
        ak_t *a = ak(q, v);
        for (uint32_t i = 0, n = arr_n(q, a->subviews); i < n && sp < 512; i++) stack[sp++] = arr_at(q, a->subviews, i);
    }
    RET(0);
}
static void v_tag(qd_t *q) { RET((uint32_t)ak(q, SELF)->tag); }
static void v_setTag(qd_t *q) { ak(q, SELF)->tag = (int)ARG(0); }
static void v_isHidden(qd_t *q) { RET(ak(q, SELF)->hidden); }
static void v_setHidden(qd_t *q) { ak_t *a = ak(q, SELF); a->hidden = ARG(0) & 0xFF; mark_window_dirty(q, a->window); if (a->superview) ak(q, a->superview)->needs_display = 1; }
static void v_hiddenOrAncestor(qd_t *q)
{
    for (uint32_t v = SELF, d = 0; v && d < 128; v = ak(q, v)->superview, d++)
        if (ak(q, v)->hidden) { RET(1); return; }
    RET(0);
}
static void v_setNeedsDisplay(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (!(ARG(0) & 0xFF)) return;
    a->needs_display = 1;
    mark_window_dirty(q, a->window);
}
static void v_setNeedsDisplayInRect(qd_t *q) { ak_t *a = ak(q, SELF); a->needs_display = 1; mark_window_dirty(q, a->window); }
static void v_needsDisplay(qd_t *q) { RET(ak(q, SELF)->needs_display); }
static void display_window(qd_t *q, uint32_t w, int force);
static void v_display(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    a->needs_display = 1;
    if (a->window) display_window(q, a->window, 0);
}
static void v_displayIfNeeded(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (a->window && ak(q, a->window)->views_dirty) display_window(q, a->window, 0);
}
static void v_visibleRect(qd_t *q)
{
    ak_t *a = ak(q, SELF_ST);
    double x = a->b[0], y = a->b[1], w = a->b[2], h = a->b[3];
    /* clipped by the superviews' bounds */
    uint32_t v = SELF_ST;
    xf_t m = xf_id;
    for (int d = 0; v && ak(q, v)->superview && d < 64; d++) {
        m = xf_mul(m, view_local(q, v));
        uint32_t s = ak(q, v)->superview;
        ak_t *sa = ak(q, s);
        xf_t inv = xf_inv(m);
        double x0, y0, x1, y1;
        xf_pt(&inv, sa->b[0], sa->b[1], &x0, &y0);
        xf_pt(&inv, sa->b[0] + sa->b[2], sa->b[1] + sa->b[3], &x1, &y1);
        double lx = fmin(x0, x1), ly = fmin(y0, y1), hx = fmax(x0, x1), hy = fmax(y0, y1);
        double nx = fmax(x, lx), ny = fmax(y, ly), mx = fmin(x + w, hx), my = fmin(y + h, hy);
        x = nx; y = ny; w = mx > nx ? mx - nx : 0; h = my > ny ? my - ny : 0;
        v = s;
    }
    put_rect(q, A(0), x, y, w, h);
}
/* point conversion: from another view (or window base for nil) into this one */
static void conv_pt(qd_t *q, uint32_t from, uint32_t to, double x, double y, double *ox, double *oy)
{
    xf_t a = from ? view_to_base(q, from) : xf_id, b = to ? view_to_base(q, to) : xf_id;
    double bx, by;
    xf_pt(&a, x, y, &bx, &by);
    xf_t inv = xf_inv(b);
    xf_pt(&inv, bx, by, ox, oy);
}
static void v_convertPointFrom(qd_t *q) { double x, y; conv_pt(q, ARG_ST(2), SELF_ST, wf(ARG_ST(0)), wf(ARG_ST(1)), &x, &y); put_pt(q, A(0), x, y); }
static void v_convertPointTo(qd_t *q) { double x, y; conv_pt(q, SELF_ST, ARG_ST(2), wf(ARG_ST(0)), wf(ARG_ST(1)), &x, &y); put_pt(q, A(0), x, y); }
static void conv_rect(qd_t *q, uint32_t from, uint32_t to, uint32_t ret, uint32_t r0)
{
    double x = wf(A(r0)), y = wf(A(r0 + 1)), w = wf(A(r0 + 2)), h = wf(A(r0 + 3)), x0, y0, x1, y1;
    conv_pt(q, from, to, x, y, &x0, &y0);
    conv_pt(q, from, to, x + w, y + h, &x1, &y1);
    put_rect(q, ret, fmin(x0, x1), fmin(y0, y1), fabs(x1 - x0), fabs(y1 - y0));
}
static void v_convertRectFrom(qd_t *q) { conv_rect(q, ARG_ST(4), SELF_ST, A(0), 3); }
static void v_convertRectTo(qd_t *q) { conv_rect(q, SELF_ST, ARG_ST(4), A(0), 3); }
static void v_convertSize(qd_t *q) { put_pt(q, A(0), fabs(wf(ARG_ST(0))), fabs(wf(ARG_ST(1)))); }
/* hitTest: a point in the superview's coordinates */
static void v_hitTest(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (a->hidden) { RET(0); return; }
    xf_t inv = xf_inv(view_local(q, SELF));
    double x, y;
    xf_pt(&inv, wf(ARG(0)), wf(ARG(1)), &x, &y);
    if (a->superview && (x < a->b[0] || y < a->b[1] || x >= a->b[0] + a->b[2] || y >= a->b[1] + a->b[3])) { RET(0); return; }
    uint32_t sv = a->subviews;
    for (int i = (int)arr_n(q, sv) - 1; i >= 0; i--) {
        uint32_t p[2] = { fw((float)x), fw((float)y) };
        uint32_t h = qd_objc_send(q, arr_at(q, sv, (uint32_t)i), "hitTest:", 2, p);
        if (h) { RET(h); return; }
    }
    RET(SELF);
}
static void v_mouseInRect(qd_t *q)       /* -mouse:inRect: */
{
    double x = wf(ARG(0)), y = wf(ARG(1)), rx = wf(ARG(2)), ry = wf(ARG(3)), rw = wf(ARG(4)), rh = wf(ARG(5));
    RET(x >= rx && x < rx + rw && y >= ry && y < ry + rh);
}
static void v_autoresizingMask(qd_t *q) { RET(ak(q, SELF)->autoresize); }
static void v_setAutoresizingMask(qd_t *q) { ak(q, SELF)->autoresize = (int)ARG(0); }
static void v_autoresizesSubviews(qd_t *q) { RET(!ak(q, SELF)->no_autoresize_subviews); }
static void v_setAutoresizesSubviews(qd_t *q) { ak(q, SELF)->no_autoresize_subviews = !(ARG(0) & 0xFF); }
/* the springs and struts: NSViewMinXMargin 1, WidthSizable 2, MaxXMargin 4, MinYMargin 8, HeightSizable 16, MaxYMargin 32 */
static void autoresize(qd_t *q, uint32_t v, double ow, double oh, double nw, double nh)
{
    ak_t *a = ak(q, v);
    int m = a->autoresize;
    double x = a->f[0], y = a->f[1], w = a->f[2], h = a->f[3];
    double dw = nw - ow, dh = nh - oh;
    int nx = !!(m & 1) + !!(m & 2) + !!(m & 4), ny = !!(m & 8) + !!(m & 16) + !!(m & 32);
    if (nx) { double s = dw / nx; if (m & 1) x += s; if (m & 2) w += s; }
    if (ny) { double s = dh / ny; if (m & 8) y += s; if (m & 16) h += s; }
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    /* a flipped superview keeps the top: MinYMargin moves from the top there */
    view_set_frame(q, v, x, y, w, h);
}
static void resize_subviews(qd_t *q, uint32_t v, double ow, double oh)
{
    ak_t *a = ak(q, v);
    for (uint32_t i = 0, n = arr_n(q, a->subviews); i < n; i++) {
        uint32_t s[2] = { fw((float)ow), fw((float)oh) };
        qd_objc_send(q, arr_at(q, a->subviews, i), "resizeWithOldSuperviewSize:", 2, s);
    }
}
static void v_resizeSubviews(qd_t *q) { resize_subviews(q, SELF, wf(ARG(0)), wf(ARG(1))); }
static void v_resizeWithOld(qd_t *q)
{
    ak_t *a = ak(q, SELF), *s = ak(q, a->superview);
    if (!a->superview) return;
    autoresize(q, SELF, wf(ARG(0)), wf(ARG(1)), s->f[2], s->f[3]);
}
static void v_enclosingScrollView(qd_t *q)
{
    uint32_t sc = C(q, "NSScrollView");
    for (uint32_t v = ak(q, SELF)->superview, d = 0; v && d < 64; v = ak(q, v)->superview, d++)
        if (qd_objc_is_kind(q, v, sc)) { RET(v); return; }
    RET(0);
}
static void v_lockFocus(qd_t *q)
{
    uint32_t v = SELF, w = view_window(q, v);
    ak_t *wa = w ? ak(q, w) : NULL;
    uint32_t ctx = wa && wa->wref ? qd_cg_context_for_port(q, qd_window_port(q, wa->wref)) : 0;
    gctx_push(q, ctx, is_flipped(q, v));
    if (ctx) {
        xf_t m = view_to_base(q, v);
        qd_cg_concat(q, ctx, m.a, m.b, m.c, m.d, m.tx, m.ty);
    }
}
static void v_lockFocusIfCanDraw(qd_t *q)
{
    uint32_t w = view_window(q, SELF);
    if (!w || !ak(q, w)->wref) { RET(0); return; }
    v_lockFocus(q);
    RET(1);
}
static void v_unlockFocus(qd_t *q)
{
    uint32_t c = cur_ctx();
    gctx_pop();
    if (c) qd_cg_release(q, c);
    qd_host_mark_2d();
}
static void v_canDraw(qd_t *q) { uint32_t w = view_window(q, SELF); RET(w && ak(q, w)->visible); }
static void v_menu(qd_t *q) { RET(ak(q, SELF)->menu); }
static void v_setMenu(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->menu; a->menu = retain(q, ARG(0)); release(q, o); }
static void v_toolTip(qd_t *q) { RET(ak(q, SELF)->tooltip); }
static void v_setToolTip(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->tooltip; a->tooltip = retain(q, send0(q, ARG(0), "copy")); release(q, o); }
static void v_nextKeyView(qd_t *q) { RET(ak(q, SELF)->next_key); }
static void v_setNextKeyView(qd_t *q) { ak(q, SELF)->next_key = ARG(0); }
static void v_postsFrame(qd_t *q) { RET(ak(q, SELF)->posts_frame); }
static void v_setPostsFrame(qd_t *q) { ak(q, SELF)->posts_frame = ARG(0) & 0xFF; }
static uint32_t tracking_tag = 1;
static void v_addTrackingRect(qd_t *q) { RET(tracking_tag++); }
static void v_gState(qd_t *q) { RET(0); }
static void v_dealloc(qd_t *q)
{
    ak_t *a = akx(SELF);
    if (a) {
        for (uint32_t i = 0, n = arr_n(q, a->subviews); i < n; i++) {
            ak_t *s = akx(arr_at(q, a->subviews, i));
            if (s) { s->superview = 0; s->next = 0; }
        }
        release(q, a->subviews);
        release(q, a->menu);
        release(q, a->tooltip);
        ak_drop(SELF);
    }
}
static void v_scrollRectToVisible(qd_t *q) { RET(0); }
static void v_isOpaque(qd_t *q) { RET(0); }
static void v_alphaValue(qd_t *q) { qd_fret(q, 1); }
static void v_opaqueAncestor(qd_t *q)
{
    for (uint32_t v = SELF, d = 0; v && d < 64; v = ak(q, v)->superview, d++)
        if (send0(q, v, "isOpaque") & 0xFF) { RET(v); return; }
    RET(SELF);
}
static void v_getRectsBeingDrawn(qd_t *q) { if (ARG(0)) qd_w32(q, ARG(0), 0); if (ARG(1)) qd_w32(q, ARG(1), 0); }
static void v_ancestorShared(qd_t *q)
{
    for (uint32_t a = SELF, d = 0; a && d < 64; a = ak(q, a)->superview, d++)
        for (uint32_t b = ARG(0), e = 0; b && e < 64; b = ak(q, b)->superview, e++)
            if (a == b) { RET(a); return; }
    RET(0);
}
static void v_sortSubviews(qd_t *q) { (void)q; }

/* -initWithCoder: frame, subviews, flags */
static void scan_rect(const char *s, float *v, int n)
{
    int k = 0;
    while (*s && k < n) {
        while (*s && !(isdigit((unsigned char)*s) || *s == '-' || *s == '.')) s++;
        if (!*s) break;
        char *e;
        v[k++] = strtof(s, &e);
        s = e;
    }
    while (k < n) v[k++] = 0;
}
static void view_decode(qd_t *q, uint32_t v, uint32_t coder)
{
    ak_t *a = ak(q, v);
    float r[4] = { 0, 0, 0, 0 };
    uint32_t fr = send1(q, coder, "decodeObjectForKey:", str(q, "NSFrame"));
    if (fr) scan_rect(S(q, fr), r, 4);
    else {
        uint32_t fs = send1(q, coder, "decodeObjectForKey:", str(q, "NSFrameSize"));
        if (fs) scan_rect(S(q, fs), r + 2, 2);
    }
    memcpy(a->f, r, sizeof r);
    a->b[0] = a->b[1] = 0;
    a->b[2] = r[2]; a->b[3] = r[3];
    uint32_t flags = send1(q, coder, "decodeIntForKey:", str(q, "NSvFlags"));
    a->autoresize = (int)(flags & 0x3F);
    a->no_autoresize_subviews = !(flags & 0x100);
    a->hidden = (flags & 0x80000000u) != 0;
    a->needs_display = 1;
    uint32_t subs = send1(q, coder, "decodeObjectForKey:", str(q, "NSSubviews"));
    for (uint32_t i = 0, n = arr_n(q, subs); i < n; i++) {
        uint32_t s = arr_at(q, subs, i);
        if (s && qd_objc_is_kind(q, s, C(q, "NSView")) && ak(q, s)->superview != v) view_add(q, v, s, 1, 0);
    }
    uint32_t nk = send1(q, coder, "decodeObjectForKey:", str(q, "NSNextKeyView"));
    if (nk) a->next_key = nk;
}
static void v_initWithCoder(qd_t *q) { view_decode(q, SELF, ARG(0)); RET(SELF); }

static const qd_objc_method_t m_NSView[] = {
    { "-initWithFrame:", v_initWithFrame }, { "-init", v_init }, { "-initWithCoder:", v_initWithCoder },
    { "-frame", v_frame }, { "-bounds", v_bounds }, { "-setFrame:", v_setFrame }, { "-setFrameSize:", v_setFrameSize },
    { "-setFrameOrigin:", v_setFrameOrigin }, { "-setBounds:", v_setBounds }, { "-setBoundsOrigin:", v_setBoundsOrigin },
    { "-setBoundsSize:", v_setBoundsSize }, { "-translateOriginToPoint:", v_translateOrigin },
    { "-superview", v_superview }, { "-subviews", v_subviews }, { "-window", v_window },
    { "-addSubview:", v_addSubview }, { "-addSubview:positioned:relativeTo:", v_addSubviewPositioned },
    { "-removeFromSuperview", v_removeFromSuperview }, { "-removeFromSuperviewWithoutNeedingDisplay", v_removeFromSuperview },
    { "-replaceSubview:with:", v_replaceSubview }, { "-setSubviews:", v_setSubviews },
    { "-isDescendantOf:", v_isDescendantOf }, { "-ancestorSharedWithView:", v_ancestorShared },
    { "-viewWithTag:", v_viewWithTag }, { "-tag", v_tag }, { "-setTag:", v_setTag },
    { "-isHidden", v_isHidden }, { "-setHidden:", v_setHidden }, { "-isHiddenOrHasHiddenAncestor", v_hiddenOrAncestor },
    { "-setNeedsDisplay:", v_setNeedsDisplay }, { "-setNeedsDisplayInRect:", v_setNeedsDisplayInRect },
    { "-needsDisplay", v_needsDisplay }, { "-display", v_display }, { "-displayIfNeeded", v_displayIfNeeded },
    { "-displayRect:", v_display }, { "-displayIfNeededInRect:", v_displayIfNeeded },
    { "-displayIfNeededIgnoringOpacity", v_displayIfNeeded }, { "-displayRectIgnoringOpacity:", v_display },
    { "-displayIfNeededInRectIgnoringOpacity:", v_displayIfNeeded },
    { "-drawRect:", noop }, { "-isOpaque", v_isOpaque }, { "-isFlipped", nil_ret },
    { "-lockFocus", v_lockFocus }, { "-unlockFocus", v_unlockFocus }, { "-lockFocusIfCanDraw", v_lockFocusIfCanDraw },
    { "-canDraw", v_canDraw }, { "-visibleRect", v_visibleRect },
    { "-convertPoint:fromView:", v_convertPointFrom }, { "-convertPoint:toView:", v_convertPointTo },
    { "-convertRect:fromView:", v_convertRectFrom }, { "-convertRect:toView:", v_convertRectTo },
    { "-convertSize:fromView:", v_convertSize }, { "-convertSize:toView:", v_convertSize },
    { "-convertPointToBase:", v_convertPointTo }, { "-convertPointFromBase:", v_convertPointFrom },
    { "-convertRectToBase:", v_convertRectTo }, { "-convertRectFromBase:", v_convertRectFrom },
    { "-hitTest:", v_hitTest }, { "-mouse:inRect:", v_mouseInRect },
    { "-autoresizingMask", v_autoresizingMask }, { "-setAutoresizingMask:", v_setAutoresizingMask },
    { "-autoresizesSubviews", v_autoresizesSubviews }, { "-setAutoresizesSubviews:", v_setAutoresizesSubviews },
    { "-resizeSubviewsWithOldSize:", v_resizeSubviews }, { "-resizeWithOldSuperviewSize:", v_resizeWithOld },
    { "-enclosingScrollView", v_enclosingScrollView }, { "-scrollRectToVisible:", v_scrollRectToVisible },
    { "-scrollPoint:", noop }, { "-scrollRect:by:", noop }, { "-autoscroll:", nil_ret },
    { "-menu", v_menu }, { "-setMenu:", v_setMenu }, { "-menuForEvent:", v_menu },
    { "-toolTip", v_toolTip }, { "-setToolTip:", v_setToolTip }, { "-addToolTipRect:owner:userData:", v_addTrackingRect },
    { "-removeAllToolTips", noop }, { "-removeToolTip:", noop },
    { "-nextKeyView", v_nextKeyView }, { "-setNextKeyView:", v_setNextKeyView }, { "-previousKeyView", nil_ret },
    { "-nextValidKeyView", v_nextKeyView }, { "-previousValidKeyView", nil_ret },
    { "-postsFrameChangedNotifications", v_postsFrame }, { "-setPostsFrameChangedNotifications:", v_setPostsFrame },
    { "-postsBoundsChangedNotifications", nil_ret }, { "-setPostsBoundsChangedNotifications:", noop },
    { "-addTrackingRect:owner:userData:assumeInside:", v_addTrackingRect }, { "-removeTrackingRect:", noop },
    { "-addTrackingArea:", noop }, { "-removeTrackingArea:", noop }, { "-trackingAreas", nil_ret },
    { "-updateTrackingAreas", noop }, { "-addCursorRect:cursor:", noop }, { "-removeCursorRect:cursor:", noop },
    { "-discardCursorRects", noop }, { "-resetCursorRects", noop },
    { "-registerForDraggedTypes:", noop }, { "-unregisterDraggedTypes", noop }, { "-registeredDraggedTypes", nil_ret },
    { "-acceptsFirstMouse:", nil_ret }, { "-acceptsFirstResponder", nil_ret }, { "-needsPanelToBecomeKey", nil_ret },
    { "-shouldDelayWindowOrderingForEvent:", nil_ret }, { "-mouseDownCanMoveWindow", nil_ret },
    { "-allocateGState", noop }, { "-releaseGState", noop }, { "-gState", v_gState }, { "-setUpGState", noop },
    { "-renewGState", noop }, { "-setFocusRingType:", noop }, { "-focusRingType", nil_ret },
    { "-setKeyboardFocusRingNeedsDisplayInRect:", noop }, { "-inLiveResize", nil_ret }, { "-preservesContentDuringLiveResize", nil_ret },
    { "-viewWillStartLiveResize", noop }, { "-viewDidEndLiveResize", noop },
    { "-wantsLayer", nil_ret }, { "-setWantsLayer:", noop }, { "-layer", nil_ret }, { "-setLayer:", noop },
    { "-alphaValue", v_alphaValue }, { "-setAlphaValue:", noop }, { "-frameRotation", zero_f }, { "-boundsRotation", zero_f },
    { "-setFrameRotation:", noop }, { "-isRotatedFromBase", nil_ret }, { "-isRotatedOrScaledFromBase", nil_ret },
    { "-scaleUnitSquareToSize:", noop }, { "-sortSubviewsUsingFunction:context:", v_sortSubviews },
    { "-getRectsBeingDrawn:count:", v_getRectsBeingDrawn }, { "-needsToDrawRect:", yes_ret },
    { "-opaqueAncestor", v_opaqueAncestor }, { "-wantsDefaultClipping", yes_ret },
    { "-viewWillMoveToWindow:", noop }, { "-viewDidMoveToWindow", noop }, { "-viewWillMoveToSuperview:", noop },
    { "-viewDidMoveToSuperview", noop }, { "-didAddSubview:", noop }, { "-willRemoveSubview:", noop },
    { "-viewDidHide", noop }, { "-viewDidUnhide", noop }, { "-setNeedsLayout:", noop }, { "-layout", noop },
    { "-dealloc", v_dealloc }, { "-encodeWithCoder:", noop }, { "-print:", noop },
    { "-dataWithPDFInsideRect:", nil_ret }, { "-dataWithEPSInsideRect:", nil_ret }, { "-heightAdjustLimit", zero_f },
    { "-widthAdjustLimit", zero_f }, { "-knowsPageRange:", nil_ret }, { "-pageHeader", nil_ret }, { "-pageFooter", nil_ret },
    { "-enterFullScreenMode:withOptions:", nil_ret }, { "-isInFullScreenMode", nil_ret },
    { "-shouldDrawColor", yes_ret }, { "-userSpaceScaleFactor", one_f },
    { NULL }
};

/* ---- NSWindow ---- */
static int title_h(int style) { return style & 1 ? 22 : 0; }     /* NSTitledWindowMask */
/* the toolbar strip sits between the title bar and the content view (qd_controls.inc lays it out) */
#define TOOLBAR_H 36
/* toolbar height by display mode (cell_type): icon only 36, label only 28, icon and label 56 (small size 46) */
static int toolbar_mode_h(ak_t *t) { return t->cell_type == 2 ? TOOLBAR_H : t->cell_type == 3 ? 28 : t->align == 2 ? 46 : 56; }
static int toolbar_h(qd_t *q, ak_t *a) { return a->toolbar && akx(a->toolbar) && akx(a->toolbar)->visible ? toolbar_mode_h(akx(a->toolbar)) : 0; }
static int frame_top(qd_t *q, ak_t *a) { return title_h(a->style) + toolbar_h(q, a); }
static void win_toolbar_layout(qd_t *q, uint32_t w);
static void win_apply_frame(qd_t *q, uint32_t w)
{
    ak_t *a = ak(q, w);
    int H = screen_h(), th = title_h(a->style);
    int t = H - (int)lround(a->wfr[1] + a->wfr[3]) + th, l = (int)lround(a->wfr[0]);
    int b = H - (int)lround(a->wfr[1]), r = l + (int)lround(a->wfr[2]);
    if (b <= t) b = t + 1;
    if (a->wref) qd_tb_window_set_bounds(q, a->wref, t, l, b, r);
    if (a->content) view_set_frame(q, a->content, 0, 0, a->wfr[2], a->wfr[3] - frame_top(q, a));
    if (a->toolbar) win_toolbar_layout(q, w);
    a->views_dirty = 1;
}
static void win_ensure_ref(qd_t *q, uint32_t w)
{
    ak_t *a = ak(q, w);
    if (a->wref) return;
    int H = screen_h(), th = title_h(a->style);
    int t = H - (int)lround(a->wfr[1] + a->wfr[3]) + th, l = (int)lround(a->wfr[0]);
    int b = H - (int)lround(a->wfr[1]), r = l + (int)lround(a->wfr[2]);
    if (b <= t) b = t + 1;
    if (r <= l) r = l + 1;
    a->wref = qd_tb_window_new(q, t, l, b, r, th ? 6 : 3 /* document / plain */);
}
static uint32_t win_for_ref(uint32_t wref)
{
    for (int i = 0; i < nwins; i++) {
        ak_t *a = akx(wins[i]);
        if (a && a->wref == wref) return wins[i];
    }
    return 0;
}
static void win_list_add(uint32_t w)
{
    for (int i = 0; i < nwins; i++) if (wins[i] == w) return;
    if (nwins < 256) wins[nwins++] = w;
}
static void win_list_remove(uint32_t w)
{
    for (int i = 0; i < nwins; i++) if (wins[i] == w) { memmove(wins + i, wins + i + 1, (size_t)(nwins - i - 1) * 4); nwins--; return; }
}

static void w_init(qd_t *q, uint32_t self, double x, double y, double cw, double ch, int style)
{
    ak_t *a = ak(q, self);
    a->style = style;
    int th = title_h(style);
    a->wfr[0] = (float)x; a->wfr[1] = (float)y; a->wfr[2] = (float)cw; a->wfr[3] = (float)(ch + th);
    a->release_closed = 1;
    a->first = self;
    a->bg = 0;
    win_list_add(self);
    uint32_t cv = send0(q, send0(q, C(q, "NSView"), "alloc"), "init");
    send1(q, self, "setContentView:", cv);
    release(q, cv);
}
static void w_initWithContentRect(qd_t *q)    /* -initWithContentRect:styleMask:backing:defer:(screen:) */
{
    w_init(q, SELF, wf(ARG(0)), wf(ARG(1)), wf(ARG(2)), wf(ARG(3)), (int)ARG(4));
    RET(SELF);
}
static void w_init0(qd_t *q) { w_init(q, SELF, 100, 100, 400, 300, 15); RET(SELF); }
static void w_contentView(qd_t *q) { RET(ak(q, SELF)->content); }
static void w_setContentView(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t old = a->content, v = ARG(0);
    if (old == v) return;
    if (old) { view_set_window(q, old, 0); ak(q, old)->next = 0; }
    a->content = retain(q, v);
    if (v) {
        ak_t *va = ak(q, v);
        if (va->superview) view_remove(q, v);
        va->next = SELF;
        view_set_frame(q, v, 0, 0, a->wfr[2], a->wfr[3] - frame_top(q, a));
        view_set_window(q, v, SELF);
        va->autoresize = 18;
    }
    if (a->first == old || !a->first) a->first = SELF;
    release(q, old);
    a->views_dirty = 1;
}
static void w_frame(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_rect(q, A(0), a->wfr[0], a->wfr[1], a->wfr[2], a->wfr[3]); }
static void w_set_frame(qd_t *q, uint32_t w, double x, double y, double fw_, double fh)
{
    ak_t *a = ak(q, w);
    int resized = a->wfr[2] != (float)fw_ || a->wfr[3] != (float)fh, moved = a->wfr[0] != (float)x || a->wfr[1] != (float)y;
    a->wfr[0] = (float)x; a->wfr[1] = (float)y; a->wfr[2] = (float)fw_; a->wfr[3] = (float)fh;
    win_apply_frame(q, w);
    if (resized) notify(q, "NSWindowDidResizeNotification", w, a->delegate, "windowDidResize:");
    if (moved) notify(q, "NSWindowDidMoveNotification", w, a->delegate, "windowDidMove:");
}
static void w_setFrameDisplay(qd_t *q)
{
    if (getenv("QRX_DARWIN_TRACE_UI"))
        fprintf(stderr, "qrx-darwin: window %x setFrame %.0f,%.0f %.0fx%.0f (lr %x)\n", SELF, wf(ARG(0)), wf(ARG(1)), wf(ARG(2)), wf(ARG(3)), q->p.cpu.lr);
    w_set_frame(q, SELF, wf(ARG(0)), wf(ARG(1)), wf(ARG(2)), wf(ARG(3)));
}
static void w_setFrameOrigin(qd_t *q) { ak_t *a = ak(q, SELF); w_set_frame(q, SELF, wf(ARG(0)), wf(ARG(1)), a->wfr[2], a->wfr[3]); }
static void w_setFrameTopLeft(qd_t *q) { ak_t *a = ak(q, SELF); w_set_frame(q, SELF, wf(ARG(0)), wf(ARG(1)) - a->wfr[3], a->wfr[2], a->wfr[3]); }
static void w_cascade(qd_t *q)           /* -cascadeTopLeftFromPoint: (stret) */
{
    ak_t *a = ak(q, SELF_ST);
    double x = wf(ARG_ST(0)), y = wf(ARG_ST(1));
    if (x == 0 && y == 0) { x = a->wfr[0]; y = a->wfr[1] + a->wfr[3]; }
    else { x += 20; y -= 20; }
    if (y > screen_h() - MENU_BAR_H) y = screen_h() - MENU_BAR_H;
    if (y - a->wfr[3] < 0) y = screen_h() - MENU_BAR_H;
    if (x + a->wfr[2] > screen_w()) x = 20;
    w_set_frame(q, SELF_ST, x, y - a->wfr[3], a->wfr[2], a->wfr[3]);
    put_pt(q, A(0), x, y);
}
static void w_setContentSize(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    double h = wf(ARG(1)) + frame_top(q, a);
    w_set_frame(q, SELF, a->wfr[0], a->wfr[1] + a->wfr[3] - h, wf(ARG(0)), h);
}
static void w_contentRectForFrame(qd_t *q)
{
    ak_t *a = ak(q, SELF_ST);
    put_rect(q, A(0), wf(ARG_ST(0)), wf(ARG_ST(1)), wf(ARG_ST(2)), wf(ARG_ST(3)) - frame_top(q, a));
}
static void w_frameRectForContent(qd_t *q)
{
    ak_t *a = ak(q, SELF_ST);
    put_rect(q, A(0), wf(ARG_ST(0)), wf(ARG_ST(1)), wf(ARG_ST(2)), wf(ARG_ST(3)) + frame_top(q, a));
}
static void wc_contentRectForFrame(qd_t *q) { put_rect(q, A(0), wf(ARG_ST(0)), wf(ARG_ST(1)), wf(ARG_ST(2)), wf(ARG_ST(3)) - title_h((int)ARG_ST(4))); }
static void wc_frameRectForContent(qd_t *q) { put_rect(q, A(0), wf(ARG_ST(0)), wf(ARG_ST(1)), wf(ARG_ST(2)), wf(ARG_ST(3)) + title_h((int)ARG_ST(4))); }
static void w_center(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    double x = (screen_w() - a->wfr[2]) / 2, y = (screen_h() - MENU_BAR_H - a->wfr[3]) * 2 / 3;
    w_set_frame(q, SELF, floor(x), floor(y < 0 ? 0 : y), a->wfr[2], a->wfr[3]);
}
static void make_key(qd_t *q, uint32_t w);
static void w_orderFront(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    win_ensure_ref(q, SELF);
    if (!a->visible) {
        a->visible = 1;
        qd_tb_window_show(q, a->wref, 1);
        a->views_dirty = 1;
        notify(q, "NSWindowDidUpdateNotification", SELF, 0, NULL);
    }
    qd_tb_window_select(q, a->wref);
    win_list_remove(SELF);
    win_list_add(SELF);
}
static void w_makeKeyAndOrderFront(qd_t *q)
{
    w_orderFront(q);
    if (send0(q, SELF, "canBecomeKeyWindow") & 0xFF) make_key(q, SELF);
    display_window(q, SELF, 1);
}
static void resign_key(qd_t *q)
{
    if (!key_win) return;
    uint32_t w = key_win;
    key_win = 0;
    ak(q, w)->is_key = 0;
    send0(q, w, "resignKeyWindow");
}
static void make_key(qd_t *q, uint32_t w)
{
    if (key_win == w) return;
    resign_key(q);
    key_win = w;
    ak(q, w)->is_key = 1;
    send0(q, w, "becomeKeyWindow");
    if (main_win != w && (send0(q, w, "canBecomeMainWindow") & 0xFF)) {
        uint32_t old = main_win;
        main_win = w;
        if (old) { ak(q, old)->is_main = 0; send0(q, old, "resignMainWindow"); }
        ak(q, w)->is_main = 1;
        send0(q, w, "becomeMainWindow");
    }
    menus_dirty = 1;
}
static void w_makeKeyWindow(qd_t *q) { make_key(q, SELF); }
static void w_makeMainWindow(qd_t *q)
{
    if (main_win == SELF) return;
    uint32_t old = main_win;
    main_win = SELF;
    if (old) { ak(q, old)->is_main = 0; send0(q, old, "resignMainWindow"); }
    ak(q, SELF)->is_main = 1;
    send0(q, SELF, "becomeMainWindow");
}
static void w_becomeKey(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    /* a view first responder hears about it; the window itself is its own first responder at first */
    if (a->first && a->first != SELF && !qd_objc_is_kind(q, a->first, C(q, "NSWindow")) && responds(q, a->first, "becomeKeyWindow"))
        send0(q, a->first, "becomeKeyWindow");
    notify(q, "NSWindowDidBecomeKeyNotification", SELF, a->delegate, "windowDidBecomeKey:");
}
static void w_resignKey(qd_t *q) { ak_t *a = ak(q, SELF); notify(q, "NSWindowDidResignKeyNotification", SELF, a->delegate, "windowDidResignKey:"); }
static void w_becomeMain(qd_t *q) { ak_t *a = ak(q, SELF); notify(q, "NSWindowDidBecomeMainNotification", SELF, a->delegate, "windowDidBecomeMain:"); }
static void w_resignMain(qd_t *q) { ak_t *a = ak(q, SELF); notify(q, "NSWindowDidResignMainNotification", SELF, a->delegate, "windowDidResignMain:"); }
static void w_orderOut(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (!a->visible) return;
    a->visible = 0;
    if (a->wref) qd_tb_window_show(q, a->wref, 0);
    if (key_win == SELF) {
        resign_key(q);
        for (int i = nwins - 1; i >= 0; i--)
            if (wins[i] != SELF && ak(q, wins[i])->visible && (send0(q, wins[i], "canBecomeKeyWindow") & 0xFF)) { make_key(q, wins[i]); break; }
    }
    if (main_win == SELF) { main_win = 0; a->is_main = 0; send0(q, SELF, "resignMainWindow"); }
}
static void w_close(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (a->closing) return;
    a->closing = 1;
    retain(q, SELF);
    notify(q, "NSWindowWillCloseNotification", SELF, a->delegate, "windowWillClose:");
    w_orderOut(q);
    win_list_remove(SELF);
    if (a->wref) { qd_tb_window_dispose(q, a->wref); a->wref = 0; }
    if (a->release_closed) release(q, SELF);
    a->closing = 0;
    qd_objc_autorelease(q, SELF);
}
static void w_performClose(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (a->delegate && responds(q, a->delegate, "windowShouldClose:") && !(send1(q, a->delegate, "windowShouldClose:", SELF) & 0xFF)) return;
    if (responds(q, SELF, "windowShouldClose:") && !(send1(q, SELF, "windowShouldClose:", SELF) & 0xFF)) return;
    if (a->ctrl && responds(q, a->ctrl, "document")) {
        uint32_t doc = send0(q, a->ctrl, "document");
        if (doc && arr_n(q, send0(q, doc, "windowControllers")) <= 1) { send0(q, doc, "close"); return; }
    }
    send0(q, SELF, "close");
}
static void w_isVisible(qd_t *q) { RET(ak(q, SELF)->visible); }
static void w_title(qd_t *q) { uint32_t t = ak(q, SELF)->title; RET(t ? t : str(q, "")); }
static void w_setTitle(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->title; a->title = retain(q, send0(q, ARG(0), "copy")); release(q, o); menus_dirty = 1; }
static void w_delegate(qd_t *q) { RET(ak(q, SELF)->delegate); }
static void w_setDelegate(qd_t *q) { ak(q, SELF)->delegate = ARG(0); }
static void w_firstResponder(qd_t *q) { RET(ak(q, SELF)->first); }
static void w_makeFirstResponder(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t r = ARG(0) ? ARG(0) : SELF;
    if (a->first == r) { RET(1); return; }
    if (a->first && a->first != SELF && !(send0(q, a->first, "resignFirstResponder") & 0xFF)) { RET(0); return; }
    if (r != SELF && !(send0(q, r, "acceptsFirstResponder") & 0xFF)) { a->first = SELF; RET(0); return; }
    a->first = SELF;
    if (r != SELF && !(send0(q, r, "becomeFirstResponder") & 0xFF)) { RET(0); return; }
    a->first = r;
    RET(1);
}
static void w_initialFirstResponder(qd_t *q) { RET(ak(q, SELF)->initial); }
static void w_setInitialFirstResponder(qd_t *q) { ak(q, SELF)->initial = ARG(0); }
static void w_styleMask(qd_t *q) { RET(ak(q, SELF)->style); }
static void w_setStyleMask(qd_t *q) { ak(q, SELF)->style = (int)ARG(0); }
static void w_windowNumber(qd_t *q)
{
    for (int i = 0; i < nwins; i++) if (wins[i] == SELF) { RET(i + 1); return; }
    RET(0);
}
static void w_level(qd_t *q) { RET(ak(q, SELF)->level); }
static void w_setLevel(qd_t *q) { ak(q, SELF)->level = (int)ARG(0); }
static void w_display(qd_t *q) { display_window(q, SELF, 1); }
static void w_displayIfNeeded(qd_t *q) { if (ak(q, SELF)->views_dirty) display_window(q, SELF, 0); }
static void w_setViewsNeedDisplay(qd_t *q) { ak(q, SELF)->views_dirty = ARG(0) & 0xFF; }
static void w_viewsNeedDisplay(qd_t *q) { RET(ak(q, SELF)->views_dirty); }
static void w_isKeyWindow(qd_t *q) { RET(key_win == SELF); }
static void w_isMainWindow(qd_t *q) { RET(main_win == SELF); }
static void w_releasedWhenClosed(qd_t *q) { RET(ak(q, SELF)->release_closed); }
static void w_setReleasedWhenClosed(qd_t *q) { ak(q, SELF)->release_closed = ARG(0) & 0xFF; }
static void w_windowController(qd_t *q) { RET(ak(q, SELF)->ctrl); }
static void w_setWindowController(qd_t *q) { ak(q, SELF)->ctrl = ARG(0); }
static void w_setMinSize(qd_t *q) { ak_t *a = ak(q, SELF); a->minsz[0] = wf(ARG(0)); a->minsz[1] = wf(ARG(1)); }
static void w_setMaxSize(qd_t *q) { ak_t *a = ak(q, SELF); a->maxsz[0] = wf(ARG(0)); a->maxsz[1] = wf(ARG(1)); }
static void w_minSize(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_pt(q, A(0), a->minsz[0], a->minsz[1]); }
static void w_maxSize(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_pt(q, A(0), a->maxsz[0], a->maxsz[1]); }
static void w_autosaveName(qd_t *q) { RET(ak(q, SELF)->autosave); }
static void w_setAutosaveName(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->autosave; a->autosave = retain(q, send0(q, ARG(0), "copy")); release(q, o); RET(1); }
static void w_backgroundColor(qd_t *q) { uint32_t c = ak(q, SELF)->bg; RET(c ? c : named_color(q, "windowBackgroundColor")); }
static void w_setBackgroundColor(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->bg; a->bg = retain(q, ARG(0)); release(q, o); a->views_dirty = 1; }
static void w_alphaValue(qd_t *q) { qd_fret(q, ak(q, SELF)->alpha); }
static void w_setAlphaValue(qd_t *q) { ak(q, SELF)->alpha = (float)qd_farg(q, 0); }
static void w_toolbar(qd_t *q) { RET(ak(q, SELF)->toolbar); }
static void w_setToolbar(qd_t *q)
{
    uint32_t self = SELF;
    ak_t *a = ak(q, self);
    uint32_t o = a->toolbar;
    a->toolbar = retain(q, ARG(0));
    if (ARG(0)) ak(q, ARG(0))->window = self;
    release(q, o);
    win_apply_frame(q, self);
}
static void w_screen(qd_t *q) { RET(send0(q, C(q, "NSScreen"), "mainScreen")); }
static void w_graphicsContext(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    win_ensure_ref(q, SELF);
    RET(gctx_obj(q, qd_cg_context_for_port(q, qd_window_port(q, a->wref)), 0));
}
static void gc_withWindow(qd_t *q)
{
    uint32_t w = ARG(0);
    ak_t *a = ak(q, w);
    win_ensure_ref(q, w);
    RET(gctx_obj(q, qd_cg_context_for_port(q, qd_window_port(q, a->wref)), 0));
}
static void w_acceptsMouseMoved(qd_t *q) { RET(ak(q, SELF)->mouse_moved); }
static void w_setAcceptsMouseMoved(qd_t *q) { ak(q, SELF)->mouse_moved = ARG(0) & 0xFF; }
static void w_isDocumentEdited(qd_t *q) { RET(ak(q, SELF)->edited); }
static void w_setDocumentEdited(qd_t *q) { ak(q, SELF)->edited = ARG(0) & 0xFF; }
static void w_defaultButtonCell(qd_t *q) { RET(ak(q, SELF)->default_cell); }
static void w_setDefaultButtonCell(qd_t *q) { ak(q, SELF)->default_cell = ARG(0); }
static void w_currentEvent(qd_t *q) { RET(current_event); }
static void w_mouseLocation(qd_t *q)
{
    ak_t *a = ak(q, SELF_ST);
    put_pt(q, A(0), mouse_gx - a->wfr[0], screen_h() - mouse_gy - a->wfr[1]);
}
static void w_baseToScreen(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_pt(q, A(0), wf(ARG_ST(0)) + a->wfr[0], wf(ARG_ST(1)) + a->wfr[1]); }
static void w_screenToBase(qd_t *q) { ak_t *a = ak(q, SELF_ST); put_pt(q, A(0), wf(ARG_ST(0)) - a->wfr[0], wf(ARG_ST(1)) - a->wfr[1]); }
static void w_fieldEditor(qd_t *q) { RET(0); }
static void w_windowRef(qd_t *q) { win_ensure_ref(q, SELF); RET(ak(q, SELF)->wref); }
static void w_dealloc(qd_t *q)
{
    ak_t *a = akx(SELF);
    win_list_remove(SELF);
    if (key_win == SELF) key_win = 0;
    if (main_win == SELF) main_win = 0;
    if (a) {
        if (a->content) { view_set_window(q, a->content, 0); release(q, a->content); }
        if (a->wref) qd_tb_window_dispose(q, a->wref);
        release(q, a->title);
        ak_drop(SELF);
    }
}
static void w_userSpaceScale(qd_t *q) { qd_fret(q, 1.0); }
static void w_animationResizeTime(qd_t *q) { qd_fret(q, 0.2); }
static void w_frameString(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    char b[128];
    snprintf(b, sizeof b, "%d %d %d %d 0 0 %d %d ", (int)a->wfr[0], (int)a->wfr[1], (int)a->wfr[2], (int)a->wfr[3], screen_w(), screen_h());
    RET(str(q, b));
}
static void w_setFrameFromString(qd_t *q)
{
    float v[4];
    scan_rect(S(q, ARG(0)), v, 4);
    if (v[2] > 0 && v[3] > 0) w_set_frame(q, SELF, v[0], v[1], v[2], v[3]);
}
static void w_zoom(qd_t *q)
{
    w_set_frame(q, SELF, 0, 0, screen_w(), screen_h() - MENU_BAR_H);
}
static void w_update(qd_t *q) { notify(q, "NSWindowDidUpdateNotification", SELF, 0, NULL); }

/* events in a window: mouse to the view under it (and the following drags and the up to that view),
 * keys to the first responder */
static uint32_t win_hit(qd_t *q, ak_t *a, uint32_t *p)
{
    if (a->tbview && toolbar_h(q, a) && wf(p[1]) >= a->wfr[3] - frame_top(q, a)) {
        uint32_t v = qd_objc_send(q, a->tbview, "hitTest:", 2, p);
        if (v && v != a->tbview) return v;
    }
    return a->content ? qd_objc_send(q, a->content, "hitTest:", 2, p) : 0;
}
static void w_sendEvent(qd_t *q)
{
    uint32_t e = ARG(0), self = SELF;
    ak_t *a = ak(q, self);
    int type = (int)qd_r32(q, e + EV_TYPE);
    if (type == 1 || type == 3 || type == 25) {
        uint32_t p[2] = { qd_r32(q, e + EV_X), qd_r32(q, e + EV_Y) };
        uint32_t v = win_hit(q, a, p);
        a = ak(q, self);
        a->mouse_view = v;
        if (key_win != self && (send0(q, self, "canBecomeKeyWindow") & 0xFF)) make_key(q, self);
        if (v && v != a->first && (send0(q, v, "acceptsFirstResponder") & 0xFF)) send1(q, self, "makeFirstResponder:", v);
        if (v) send1(q, v, type == 1 ? "mouseDown:" : type == 3 ? "rightMouseDown:" : "otherMouseDown:", e);
    } else if (type == 2 || type == 4 || type == 26 || type == 6 || type == 7 || type == 27) {
        uint32_t v = a->mouse_view;
        const char *s = type == 2 ? "mouseUp:" : type == 4 ? "rightMouseUp:" : type == 26 ? "otherMouseUp:" :
                        type == 6 ? "mouseDragged:" : type == 7 ? "rightMouseDragged:" : "otherMouseDragged:";
        if (v) send1(q, v, s, e);
        if (type == 2 || type == 4 || type == 26) a->mouse_view = 0;
    } else if (type == 5) {
        if (a->mouse_moved && a->first) send1(q, a->first, "mouseMoved:", e);
    } else if (type == 22) {
        uint32_t p[2] = { qd_r32(q, e + EV_X), qd_r32(q, e + EV_Y) };
        uint32_t v = win_hit(q, a, p);
        if (v) send1(q, v, "scrollWheel:", e);
    } else if (type == 10) {
        uint32_t r = a->first ? a->first : self;
        if (r == self) { if (a->content && (send1(q, a->content, "performKeyEquivalent:", e) & 0xFF)) return; }
        send1(q, r, "keyDown:", e);
    } else if (type == 11) {
        send1(q, a->first ? a->first : self, "keyUp:", e);
    } else if (type == 12) {
        if (a->first) send1(q, a->first, "flagsChanged:", e);
    }
}
static void w_keyDown(qd_t *q)
{
    /* Escape and Return reach the default button */
    ak_t *a = ak(q, SELF);
    uint32_t chars = send0(q, ARG(0), "characters");
    int ch = send0(q, chars, "length") ? (int)(send1(q, chars, "characterAtIndex:", 0) & 0xFFFF) : 0;
    if ((ch == 13 || ch == 3) && a->default_cell) send1(q, a->default_cell, "performClick:", SELF);
}
static void w_initWithCoder(qd_t *q) { RET(SELF); }
static void w_cacheImage(qd_t *q) { (void)q; }
static void w_childWindows(qd_t *q) { RET(0); }
static void w_deepestScreen(qd_t *q) { w_screen(q); }

static const qd_objc_method_t m_NSWindow[] = {
    { "-initWithContentRect:styleMask:backing:defer:", w_initWithContentRect },
    { "-initWithContentRect:styleMask:backing:defer:screen:", w_initWithContentRect },
    { "-init", w_init0 }, { "-initWithCoder:", w_initWithCoder },
    { "-contentView", w_contentView }, { "-setContentView:", w_setContentView },
    { "-frame", w_frame }, { "-setFrame:display:", w_setFrameDisplay }, { "-setFrame:display:animate:", w_setFrameDisplay },
    { "-setFrameOrigin:", w_setFrameOrigin }, { "-setFrameTopLeftPoint:", w_setFrameTopLeft },
    { "-cascadeTopLeftFromPoint:", w_cascade }, { "-setContentSize:", w_setContentSize },
    { "-contentRectForFrameRect:", w_contentRectForFrame }, { "-frameRectForContentRect:", w_frameRectForContent },
    { "+contentRectForFrameRect:styleMask:", wc_contentRectForFrame }, { "+frameRectForContentRect:styleMask:", wc_frameRectForContent },
    { "+minFrameWidthWithTitle:styleMask:", nil_ret }, { "+defaultDepthLimit", nil_ret },
    { "-center", w_center }, { "-orderFront:", w_orderFront }, { "-orderFrontRegardless", w_orderFront },
    { "-orderBack:", w_orderFront }, { "-orderOut:", w_orderOut }, { "-orderWindow:relativeTo:", w_orderFront },
    { "-makeKeyAndOrderFront:", w_makeKeyAndOrderFront }, { "-makeKeyWindow", w_makeKeyWindow },
    { "-makeMainWindow", w_makeMainWindow }, { "-becomeKeyWindow", w_becomeKey }, { "-resignKeyWindow", w_resignKey },
    { "-becomeMainWindow", w_becomeMain }, { "-resignMainWindow", w_resignMain },
    { "-canBecomeKeyWindow", yes_ret }, { "-canBecomeMainWindow", yes_ret }, { "-isKeyWindow", w_isKeyWindow },
    { "-isMainWindow", w_isMainWindow }, { "-close", w_close }, { "-performClose:", w_performClose },
    { "-miniaturize:", noop }, { "-performMiniaturize:", noop }, { "-deminiaturize:", noop }, { "-isMiniaturized", nil_ret },
    { "-zoom:", w_zoom }, { "-performZoom:", w_zoom }, { "-isZoomed", nil_ret }, { "-isVisible", w_isVisible },
    { "-isOnActiveSpace", yes_ret },
    { "-title", w_title }, { "-setTitle:", w_setTitle }, { "-setTitleWithRepresentedFilename:", w_setTitle },
    { "-setRepresentedFilename:", noop }, { "-representedFilename", nil_ret }, { "-setRepresentedURL:", noop },
    { "-representedURL", nil_ret }, { "-miniwindowTitle", w_title }, { "-setMiniwindowTitle:", noop },
    { "-setMiniwindowImage:", noop },
    { "-delegate", w_delegate }, { "-setDelegate:", w_setDelegate },
    { "-firstResponder", w_firstResponder }, { "-makeFirstResponder:", w_makeFirstResponder },
    { "-initialFirstResponder", w_initialFirstResponder }, { "-setInitialFirstResponder:", w_setInitialFirstResponder },
    { "-styleMask", w_styleMask }, { "-setStyleMask:", w_setStyleMask }, { "-windowNumber", w_windowNumber },
    { "-level", w_level }, { "-setLevel:", w_setLevel },
    { "-display", w_display }, { "-displayIfNeeded", w_displayIfNeeded }, { "-setViewsNeedDisplay:", w_setViewsNeedDisplay },
    { "-viewsNeedDisplay", w_viewsNeedDisplay }, { "-update", w_update }, { "-sendEvent:", w_sendEvent },
    { "-keyDown:", w_keyDown }, { "-currentEvent", w_currentEvent },
    { "-mouseLocationOutsideOfEventStream", w_mouseLocation },
    { "-convertBaseToScreen:", w_baseToScreen }, { "-convertScreenToBase:", w_screenToBase },
    { "-isReleasedWhenClosed", w_releasedWhenClosed }, { "-setReleasedWhenClosed:", w_setReleasedWhenClosed },
    { "-windowController", w_windowController }, { "-setWindowController:", w_setWindowController },
    { "-setMinSize:", w_setMinSize }, { "-setMaxSize:", w_setMaxSize }, { "-minSize", w_minSize }, { "-maxSize", w_maxSize },
    { "-setContentMinSize:", w_setMinSize }, { "-setContentMaxSize:", w_setMaxSize },
    { "-contentMinSize", w_minSize }, { "-contentMaxSize", w_maxSize },
    { "-setFrameAutosaveName:", w_setAutosaveName }, { "-frameAutosaveName", w_autosaveName },
    { "-setFrameUsingName:", nil_ret }, { "-setFrameUsingName:force:", nil_ret }, { "-saveFrameUsingName:", noop },
    { "-stringWithSavedFrame", w_frameString }, { "-setFrameFromString:", w_setFrameFromString },
    { "-backgroundColor", w_backgroundColor }, { "-setBackgroundColor:", w_setBackgroundColor },
    { "-setOpaque:", noop }, { "-isOpaque", yes_ret }, { "-alphaValue", w_alphaValue }, { "-setAlphaValue:", w_setAlphaValue },
    { "-setHasShadow:", noop }, { "-hasShadow", yes_ret }, { "-invalidateShadow", noop },
    { "-toolbar", w_toolbar }, { "-setToolbar:", w_setToolbar }, { "-toggleToolbarShown:", noop },
    { "-setShowsToolbarButton:", noop }, { "-showsToolbarButton", nil_ret },
    { "-screen", w_screen }, { "-deepestScreen", w_deepestScreen }, { "-graphicsContext", w_graphicsContext },
    { "-fieldEditor:forObject:", w_fieldEditor }, { "-endEditingFor:", noop },
    { "-setAcceptsMouseMovedEvents:", w_setAcceptsMouseMoved }, { "-acceptsMouseMovedEvents", w_acceptsMouseMoved },
    { "-setIgnoresMouseEvents:", noop }, { "-ignoresMouseEvents", nil_ret },
    { "-isDocumentEdited", w_isDocumentEdited }, { "-setDocumentEdited:", w_setDocumentEdited },
    { "-setHidesOnDeactivate:", noop }, { "-hidesOnDeactivate", nil_ret }, { "-worksWhenModal", nil_ret },
    { "-isSheet", nil_ret }, { "-attachedSheet", nil_ret }, { "-parentWindow", nil_ret }, { "-setParentWindow:", noop },
    { "-childWindows", w_childWindows }, { "-addChildWindow:ordered:", noop }, { "-removeChildWindow:", noop },
    { "-setAutodisplay:", noop }, { "-isAutodisplay", yes_ret }, { "-setOneShot:", noop }, { "-isOneShot", nil_ret },
    { "-disableFlushWindow", noop }, { "-enableFlushWindow", noop }, { "-flushWindow", noop },
    { "-flushWindowIfNeeded", noop }, { "-isFlushWindowDisabled", nil_ret },
    { "-disableCursorRects", noop }, { "-enableCursorRects", noop }, { "-invalidateCursorRectsForView:", noop },
    { "-resetCursorRects", noop }, { "-discardCursorRects", noop }, { "-areCursorRectsEnabled", yes_ret },
    { "-setMovableByWindowBackground:", noop }, { "-setMovable:", noop }, { "-setCollectionBehavior:", noop },
    { "-collectionBehavior", nil_ret }, { "-setDefaultButtonCell:", w_setDefaultButtonCell },
    { "-defaultButtonCell", w_defaultButtonCell }, { "-standardWindowButton:", nil_ret },
    { "-setShowsResizeIndicator:", noop }, { "-setPreservesContentDuringLiveResize:", noop },
    { "-setAllowsToolTipsWhenApplicationIsInactive:", noop }, { "-userSpaceScaleFactor", w_userSpaceScale },
    { "-setBackingType:", noop }, { "-backingType", nil_ret }, { "-setExcludedFromWindowsMenu:", noop },
    { "-isExcludedFromWindowsMenu", nil_ret }, { "-keyViewSelectionDirection", nil_ret }, { "-selectNextKeyView:", noop },
    { "-selectPreviousKeyView:", noop }, { "-selectKeyViewFollowingView:", noop }, { "-recalculateKeyViewLoop", noop },
    { "-setAutorecalculatesKeyViewLoop:", noop }, { "-gState", nil_ret }, { "-windowRef", w_windowRef },
    { "-setContentBorderThickness:forEdge:", noop }, { "-contentBorderThicknessForEdge:", zero_f },
    { "-setAutorecalculatesContentBorderThickness:forEdge:", noop }, { "-animationResizeTime:", w_animationResizeTime },
    { "-setDisplaysWhenScreenProfileChanges:", noop }, { "-cacheImageInRect:", w_cacheImage },
    { "-restoreCachedImage", noop }, { "-discardCachedImage", noop }, { "-registerForDraggedTypes:", noop },
    { "-unregisterDraggedTypes", noop }, { "-canHide", yes_ret }, { "-setCanHide:", noop }, { "-orderedIndex", nil_ret },
    { "-setHasShadow:", noop }, { "-setCanBecomeVisibleWithoutLogin:", noop }, { "-setSharingType:", noop },
    { "-setPreferredBackingLocation:", noop }, { "-setAllowsConcurrentViewDrawing:", noop },
    { "-dealloc", w_dealloc }, { "-encodeWithCoder:", noop }, { "-validRequestorForSendType:returnType:", nil_ret },
    { "-windowShouldClose:", yes_ret }, { "-useOptimizedDrawing:", noop }, { "-setDepthLimit:", noop },
    { "-dragImage:at:offset:event:pasteboard:source:slideBack:", noop }, { "-print:", noop },
    { "-runToolbarCustomizationPalette:", noop }, { "-disableKeyEquivalentForDefaultButtonCell", noop },
    { "-enableKeyEquivalentForDefaultButtonCell", noop }, { "-setWindowsMenuItemTitle:", noop },
    { NULL }
};

/* NSPanel */
static void p_init(qd_t *q) { w_init(q, SELF, wf(ARG(0)), wf(ARG(1)), wf(ARG(2)), wf(ARG(3)), (int)ARG(4)); ak(q, SELF)->release_closed = 0; RET(SELF); }
static const qd_objc_method_t m_NSPanel[] = {
    { "-initWithContentRect:styleMask:backing:defer:", p_init }, { "-initWithContentRect:styleMask:backing:defer:screen:", p_init },
    { "-setFloatingPanel:", noop }, { "-isFloatingPanel", nil_ret }, { "-setBecomesKeyOnlyIfNeeded:", noop },
    { "-becomesKeyOnlyIfNeeded", nil_ret }, { "-setWorksWhenModal:", noop }, { "-canBecomeMainWindow", nil_ret },
    { NULL }
};

/* ---- drawing windows ---- */
static void draw_view(qd_t *q, uint32_t v, uint32_t ctx)
{
    ak_t *a = ak(q, v);
    if (a->hidden) return;
    xf_t m = view_local(q, v);
    qd_cg_gsave(q, ctx);
    qd_cg_concat(q, ctx, m.a, m.b, m.c, m.d, m.tx, m.ty);
    qd_cg_clip_rect(q, ctx, a->b[0], a->b[1], a->b[2], a->b[3]);
    int fl = is_flipped(q, v);
    gctx_push(q, ctx, fl);
    uint32_t r[4] = { fw(a->b[0]), fw(a->b[1]), fw(a->b[2]), fw(a->b[3]) };
    qd_objc_send(q, v, "drawRect:", 4, r);
    gctx_pop();
    a->needs_display = 0;
    retain(q, a->subviews);
    uint32_t subs = a->subviews;
    for (uint32_t i = 0; i < arr_n(q, subs); i++)
        draw_view(q, arr_at(q, subs, i), ctx);
    release(q, subs);
    qd_cg_grestore(q, ctx);
}
static int displaying;
static uint32_t displaying_win;
/* QRX_DARWIN_DUMP_VIEWS=file: the view tree of the window last displayed (class, frame, bounds,
 * autoresizing mask), rewritten at most once a second */
static void dump_view(qd_t *q, FILE *f, uint32_t v, int depth)
{
    ak_t *a = akx(v);
    if (!a || depth > 40) return;
    fprintf(f, "%*s%s %08x frame %.0f,%.0f %.0fx%.0f bounds %.0f,%.0f mask %d%s\n", depth * 2, "", qd_objc_class_name(q, v), v,
            a->f[0], a->f[1], a->f[2], a->f[3], a->b[0], a->b[1], a->autoresize, a->hidden ? " hidden" : "");
    for (uint32_t i = 0, n = arr_n(q, a->subviews); i < n; i++) dump_view(q, f, arr_at(q, ak(q, v)->subviews, i), depth + 1);
}
static void dump_views(qd_t *q, uint32_t w)
{
    static time_t last;
    const char *path = getenv("QRX_DARWIN_DUMP_VIEWS");
    if (!path || time(NULL) == last) return;
    last = time(NULL);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "window %08x %s\n", w, qd_objc_class_name(q, w));
    dump_view(q, f, ak(q, w)->content, 1);
    fclose(f);
}
static void display_window(qd_t *q, uint32_t w, int force)
{
    dump_views(q, w);
    ak_t *a = ak(q, w);
    if (!a->visible || displaying) {
        if (getenv("QRX_DARWIN_TRACE_UI") && a->visible) fprintf(stderr, "qrx-darwin: display_window %08x skipped: already displaying %08x\n", w, displaying_win);
        return;
    }
    (void)force;
    win_ensure_ref(q, w);
    uint32_t port = qd_window_port(q, a->wref);
    uint32_t ctx = port ? qd_cg_context_for_port(q, port) : 0;
    if (!ctx) { if (getenv("QRX_DARWIN_TRACE_UI")) fprintf(stderr, "qrx-darwin: display_window %08x: no context (port %08x)\n", w, port); return; }
    if (getenv("QRX_DARWIN_TRACE_UI")) fprintf(stderr, "qrx-darwin: display_window %08x\n", w);
    displaying = 1;
    displaying_win = w;
    a->views_dirty = 0;
    double bg[4] = { .91, .91, .91, 1 };
    if (a->bg) color_rgba(q, a->bg, bg);
    qd_cg_set_fill(q, ctx, bg[0], bg[1], bg[2], 1);
    qd_cg_fill_rect(q, ctx, 0, 0, a->wfr[2], a->wfr[3]);
    if (a->tbview && toolbar_h(q, a)) {
        float tw = a->wfr[2], ty = a->wfr[3] - frame_top(q, a);
        qd_cg_set_fill(q, ctx, .80, .80, .80, 1);
        qd_cg_fill_rect(q, ctx, 0, ty, tw, toolbar_h(q, a));
        qd_cg_set_fill(q, ctx, .55, .55, .55, 1);
        qd_cg_fill_rect(q, ctx, 0, ty, tw, 1);
        draw_view(q, a->tbview, ctx);
    }
    if (a->content) draw_view(q, a->content, ctx);
    qd_cg_release(q, ctx);
    displaying = 0;
    qd_host_mark_2d();
}
static void display_all(qd_t *q)
{
    for (int i = 0; i < nwins; i++) {
        ak_t *a = akx(wins[i]);
        if (a && a->visible && a->views_dirty) display_window(q, wins[i], 0);
    }
}

/* ---- NSScreen ---- */
static void sc_main(qd_t *q) { static uint32_t s; if (!s) s = qd_objc_alloc(q, C(q, "NSScreen"), 4); RET(s); }
static void sc_screens(qd_t *q)
{
    static uint32_t a;
    if (!a) {
        a = arr_new(q);
        sc_main(q);
        send1(q, a, "addObject:", q->p.cpu.gpr[3]);
    }
    RET(a);
}
static void sc_frame(qd_t *q) { put_rect(q, A(0), 0, 0, screen_w(), screen_h()); }
static void sc_visibleFrame(qd_t *q) { put_rect(q, A(0), 0, 0, screen_w(), screen_h() - MENU_BAR_H); }
static void sc_depth(qd_t *q) { RET(0x208); }
static void sc_deviceDescription(qd_t *q)
{
    uint32_t d = send0(q, C(q, "NSMutableDictionary"), "dictionary");
    send2(q, d, "setObject:forKey:", qd_cf_number(q, 1), str(q, "NSScreenNumber"));
    uint32_t sz = send2(q, C(q, "NSValue"), "valueWithBytes:objCType:", 0, 0);
    (void)sz;
    send2(q, d, "setObject:forKey:", qd_cf_number(q, 72), str(q, "NSDeviceResolution"));
    RET(d);
}
static const qd_objc_method_t m_NSScreen[] = {
    { "+mainScreen", sc_main }, { "+deepestScreen", sc_main }, { "+screens", sc_screens },
    { "+screensHaveSeparateSpaces", nil_ret },
    { "-frame", sc_frame }, { "-visibleFrame", sc_visibleFrame }, { "-depth", sc_depth },
    { "-deviceDescription", sc_deviceDescription }, { "-userSpaceScaleFactor", one_f }, { "-colorSpace", nil_ret },
    { "-supportedWindowDepths", nil_ret }, { "-backingScaleFactor", one_f },
    { NULL }
};

/* ---- NSMenu and NSMenuItem ---- */
static void mark_menus(void) { menus_dirty = 1; }
static void mn_initWithTitle(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    a->mtitle = retain(q, send0(q, ARG(0), "copy"));
    a->items = arr_new(q);
    RET(SELF);
}
static void mn_init(qd_t *q) { RET(send1(q, SELF, "initWithTitle:", str(q, ""))); }
static uint32_t menu_items(qd_t *q, uint32_t m) { ak_t *a = ak(q, m); if (!a->items) a->items = arr_new(q); return a->items; }
static void mn_title(qd_t *q) { uint32_t t = ak(q, SELF)->mtitle; RET(t ? t : str(q, "")); }
static void mn_setTitle(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->mtitle; a->mtitle = retain(q, send0(q, ARG(0), "copy")); release(q, o); mark_menus(); }
static void mn_insertItem(qd_t *q, uint32_t m, uint32_t it, uint32_t at)
{
    if (!it) return;
    uint32_t items = menu_items(q, m);
    uint32_t n = arr_n(q, items);
    send2(q, items, "insertObject:atIndex:", it, at > n ? n : at);
    ak(q, it)->parent = m;
    uint32_t sub = ak(q, it)->submenu;
    if (sub) ak(q, sub)->supermenu = m;
    mark_menus();
}
static void mn_addItem(qd_t *q) { mn_insertItem(q, SELF, ARG(0), 0xFFFFFFFFu); }
static void mn_insertItemAt(qd_t *q) { mn_insertItem(q, SELF, ARG(0), ARG(1)); }
static uint32_t item_new(qd_t *q, uint32_t title, uint32_t action, uint32_t key)
{
    uint32_t it = send0(q, C(q, "NSMenuItem"), "alloc");
    uint32_t a[3] = { title, action, key };
    return qd_objc_send(q, it, "initWithTitle:action:keyEquivalent:", 3, a);
}
static void mn_addItemWithTitle(qd_t *q)
{
    uint32_t it = item_new(q, ARG(0), ARG(1), ARG(2));
    mn_insertItem(q, SELF, it, 0xFFFFFFFFu);
    release(q, it);
    RET(it);
}
static void mn_insertItemWithTitle(qd_t *q)
{
    uint32_t it = item_new(q, ARG(0), ARG(1), ARG(2));
    mn_insertItem(q, SELF, it, ARG(3));
    release(q, it);
    RET(it);
}
static void mn_removeItemAtIndex(qd_t *q)
{
    uint32_t items = menu_items(q, SELF);
    if (ARG(0) < arr_n(q, items)) {
        uint32_t it = arr_at(q, items, ARG(0));
        ak(q, it)->parent = 0;
        send1(q, items, "removeObjectAtIndex:", ARG(0));
    }
    mark_menus();
}
static void mn_removeItem(qd_t *q)
{
    int i = arr_index(q, menu_items(q, SELF), ARG(0));
    if (i >= 0) { ak(q, ARG(0))->parent = 0; send1(q, menu_items(q, SELF), "removeObjectAtIndex:", (uint32_t)i); }
    mark_menus();
}
static void mn_removeAll(qd_t *q) { send0(q, menu_items(q, SELF), "removeAllObjects"); mark_menus(); }
static void mn_itemArray(qd_t *q) { RET(menu_items(q, SELF)); }
static void mn_numberOfItems(qd_t *q) { RET(arr_n(q, menu_items(q, SELF))); }
static void mn_itemAtIndex(qd_t *q) { uint32_t it = menu_items(q, SELF); RET(ARG(0) < arr_n(q, it) ? arr_at(q, it, ARG(0)) : 0); }
static void mn_indexOfItem(qd_t *q) { RET((uint32_t)arr_index(q, menu_items(q, SELF), ARG(0))); }
static int item_find(qd_t *q, uint32_t m, int how, uint32_t key, uint32_t key2)
{
    uint32_t items = menu_items(q, m);
    for (uint32_t i = 0, n = arr_n(q, items); i < n; i++) {
        ak_t *it = ak(q, arr_at(q, items, i));
        if (how == 0 && it->tag == (int)key) return (int)i;
        if (how == 1 && it->mtitle && !strcmp(S(q, it->mtitle), S(q, key))) return (int)i;
        if (how == 2 && it->submenu == key) return (int)i;
        if (how == 3 && it->target == key && it->action == key2) return (int)i;
        if (how == 4 && it->represented == key) return (int)i;
    }
    return -1;
}
static void mn_indexOfItemWithTag(qd_t *q) { RET((uint32_t)item_find(q, SELF, 0, ARG(0), 0)); }
static void mn_indexOfItemWithTitle(qd_t *q) { RET((uint32_t)item_find(q, SELF, 1, ARG(0), 0)); }
static void mn_indexOfItemWithSubmenu(qd_t *q) { RET((uint32_t)item_find(q, SELF, 2, ARG(0), 0)); }
static void mn_indexOfItemWithTarget(qd_t *q) { RET((uint32_t)item_find(q, SELF, 3, ARG(0), ARG(1))); }
static void mn_indexOfItemWithRep(qd_t *q) { RET((uint32_t)item_find(q, SELF, 4, ARG(0), 0)); }
static void mn_itemWithTag(qd_t *q) { int i = item_find(q, SELF, 0, ARG(0), 0); RET(i >= 0 ? arr_at(q, menu_items(q, SELF), (uint32_t)i) : 0); }
static void mn_itemWithTitle(qd_t *q) { int i = item_find(q, SELF, 1, ARG(0), 0); RET(i >= 0 ? arr_at(q, menu_items(q, SELF), (uint32_t)i) : 0); }
static void mn_setSubmenuForItem(qd_t *q) { send1(q, ARG(1), "setSubmenu:", ARG(0)); }
static void mn_supermenu(qd_t *q) { RET(ak(q, SELF)->supermenu); }
static void mn_setSupermenu(qd_t *q) { ak(q, SELF)->supermenu = ARG(0); }
static void mn_autoenables(qd_t *q) { RET(!ak(q, SELF)->noautoenable); }
static void mn_setAutoenables(qd_t *q) { ak(q, SELF)->noautoenable = !(ARG(0) & 0xFF); }
static void mn_delegate(qd_t *q) { RET(ak(q, SELF)->mdelegate); }
static void mn_setDelegate(qd_t *q) { ak(q, SELF)->mdelegate = ARG(0); }
static void mn_menuBarHeight(qd_t *q) { qd_fret(q, MENU_BAR_H); }
static void mn_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    ak_t *a = ak(q, SELF);
    a->mtitle = retain(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSTitle")));
    a->items = arr_new(q);
    a->noautoenable = send1(q, coder, "decodeBoolForKey:", str(q, "NSNoAutoenable")) & 0xFF;
    uint32_t items = send1(q, coder, "decodeObjectForKey:", str(q, "NSMenuItems"));
    for (uint32_t i = 0, n = arr_n(q, items); i < n; i++) mn_insertItem(q, SELF, arr_at(q, items, i), 0xFFFFFFFFu);
    const char *name = S(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSName")));
    if (!strcmp(name, "_NSWindowsMenu")) windows_menu = SELF;
    else if (!strcmp(name, "_NSServicesMenu")) services_menu = SELF;
    RET(SELF);
}
static void mn_dealloc(qd_t *q) { ak_t *a = akx(SELF); if (a) { release(q, a->items); release(q, a->mtitle); ak_drop(SELF); } }
static int validate_item(qd_t *q, uint32_t it);
static void mn_update(qd_t *q)
{
    uint32_t items = menu_items(q, SELF);
    if (ak(q, SELF)->noautoenable) return;
    for (uint32_t i = 0, n = arr_n(q, items); i < n; i++) {
        uint32_t it = arr_at(q, items, i);
        ak(q, it)->disabled = !validate_item(q, it);
    }
}
static uint32_t target_for_action(qd_t *q, uint32_t action, uint32_t to, uint32_t from);
static void perform_item(qd_t *q, uint32_t it);
static void mn_performActionForItemAtIndex(qd_t *q)
{
    uint32_t items = menu_items(q, SELF);
    if (ARG(0) < arr_n(q, items)) perform_item(q, arr_at(q, items, ARG(0)));
}
/* a key equivalent anywhere in the menu */
static int key_matches(qd_t *q, uint32_t it, uint32_t e)
{
    ak_t *a = ak(q, it);
    if (!a->key_equiv || a->disabled || a->separator) return 0;
    const char *k = S(q, a->key_equiv);
    if (!*k) return 0;
    const char *c = S(q, send0(q, e, "charactersIgnoringModifiers"));
    uint32_t mods = qd_r32(q, e + EV_MODS) & 0x1E0000u;
    uint32_t want = (uint32_t)a->mods & 0x1E0000u;
    int upper = isupper((unsigned char)k[0]);
    if (upper) want |= 1u << 17;
    if (tolower((unsigned char)k[0]) != tolower((unsigned char)c[0]) || strlen(k) != 1) return 0;
    return want == mods;
}
static int menu_key(qd_t *q, uint32_t m, uint32_t e)
{
    uint32_t items = menu_items(q, m);
    if (getenv("QRX_DARWIN_TRACE_MENU")) {
        uint32_t d = ak(q, m)->mdelegate;
        fprintf(stderr, "qrx-darwin: menu \"%s\" %u items delegate %s\n", S(q, ak(q, m)->mtitle), arr_n(q, items), d ? qd_objc_class_name(q, d) : "-");
    }
    for (uint32_t i = 0, n = arr_n(q, items); i < n; i++) {
        uint32_t it = arr_at(q, items, i);
        ak_t *a = ak(q, it);
        if (a->submenu) {
            send0(q, a->submenu, "update");
            if (menu_key(q, a->submenu, e)) return 1;
        } else if (getenv("QRX_DARWIN_TRACE_MENU") && a->key_equiv && *S(q, a->key_equiv)) {
            fprintf(stderr, "qrx-darwin: menu key '%s' mods %x on \"%s\" action %s disabled %d matches %d\n", S(q, a->key_equiv),
                    (unsigned)a->mods, S(q, a->mtitle), sel_name(q, a->action), a->disabled, key_matches(q, it, e));
            if (key_matches(q, it, e) && validate_item(q, it)) { perform_item(q, it); return 1; }
        } else if (key_matches(q, it, e) && validate_item(q, it)) {
            perform_item(q, it);
            return 1;
        }
    }
    return 0;
}
static void mn_performKeyEquivalent(qd_t *q) { RET(menu_key(q, SELF, ARG(0))); }
static void mnc_setMenuBarVisible(qd_t *q) { (void)q; }
static void mnc_menuBarVisible(qd_t *q) { RET(1); }
static void mn_popUp(qd_t *q) { (void)q; }

static const qd_objc_method_t m_NSMenu[] = {
    { "-initWithTitle:", mn_initWithTitle }, { "-init", mn_init }, { "-initWithCoder:", mn_initWithCoder },
    { "-title", mn_title }, { "-setTitle:", mn_setTitle }, { "-addItem:", mn_addItem }, { "-insertItem:atIndex:", mn_insertItemAt },
    { "-addItemWithTitle:action:keyEquivalent:", mn_addItemWithTitle },
    { "-insertItemWithTitle:action:keyEquivalent:atIndex:", mn_insertItemWithTitle },
    { "-removeItemAtIndex:", mn_removeItemAtIndex }, { "-removeItem:", mn_removeItem }, { "-removeAllItems", mn_removeAll },
    { "-itemArray", mn_itemArray }, { "-numberOfItems", mn_numberOfItems }, { "-itemAtIndex:", mn_itemAtIndex },
    { "-indexOfItem:", mn_indexOfItem }, { "-indexOfItemWithTag:", mn_indexOfItemWithTag },
    { "-indexOfItemWithTitle:", mn_indexOfItemWithTitle }, { "-indexOfItemWithSubmenu:", mn_indexOfItemWithSubmenu },
    { "-indexOfItemWithTarget:andAction:", mn_indexOfItemWithTarget },
    { "-indexOfItemWithRepresentedObject:", mn_indexOfItemWithRep },
    { "-itemWithTag:", mn_itemWithTag }, { "-itemWithTitle:", mn_itemWithTitle },
    { "-setSubmenu:forItem:", mn_setSubmenuForItem }, { "-supermenu", mn_supermenu }, { "-setSupermenu:", mn_setSupermenu },
    { "-autoenablesItems", mn_autoenables }, { "-setAutoenablesItems:", mn_setAutoenables },
    { "-delegate", mn_delegate }, { "-setDelegate:", mn_setDelegate }, { "-update", mn_update },
    { "-performKeyEquivalent:", mn_performKeyEquivalent }, { "-performActionForItemAtIndex:", mn_performActionForItemAtIndex },
    { "-setMenuChangedMessagesEnabled:", noop }, { "-menuChangedMessagesEnabled", yes_ret }, { "-sizeToFit", noop },
    { "-itemChanged:", noop }, { "-menuBarHeight", mn_menuBarHeight }, { "-setShowsStateColumn:", noop },
    { "-setAllowsContextMenuPlugIns:", noop }, { "-highlightedItem", nil_ret }, { "-attachedMenu", nil_ret },
    { "-isTornOff", nil_ret }, { "-isAttached", nil_ret }, { "-font", nil_ret }, { "-setFont:", noop },
    { "-cancelTracking", noop }, { "-popUpMenuPositioningItem:atLocation:inView:", nil_ret },
    { "-dealloc", mn_dealloc }, { "-encodeWithCoder:", noop }, { "-_setMenuName:", noop }, { "-_menuName", nil_ret },
    { "+setMenuBarVisible:", mnc_setMenuBarVisible }, { "+menuBarVisible", mnc_menuBarVisible },
    { "+popUpContextMenu:withEvent:forView:", mn_popUp }, { "+popUpContextMenu:withEvent:forView:withFont:", mn_popUp },
    { NULL }
};

static void mi_initWithTitle(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    a->mtitle = retain(q, send0(q, ARG(0) ? ARG(0) : str(q, ""), "copy"));
    a->action = ARG(1);
    a->key_equiv = retain(q, send0(q, ARG(2) ? ARG(2) : str(q, ""), "copy"));
    a->mods = 1 << 20;
    a->tag = 0;
    RET(SELF);
}
static void mi_init(qd_t *q) { uint32_t a[3] = { str(q, ""), 0, str(q, "") }; RET(qd_objc_send(q, SELF, "initWithTitle:action:keyEquivalent:", 3, a)); }
static void mic_separator(qd_t *q)
{
    uint32_t it = item_new(q, str(q, ""), 0, str(q, ""));
    ak(q, it)->separator = 1;
    RET(ar(q, it));
}
static void mi_title(qd_t *q) { uint32_t t = ak(q, SELF)->mtitle; RET(t ? t : str(q, "")); }
static void mi_setTitle(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->mtitle; a->mtitle = retain(q, send0(q, ARG(0), "copy")); release(q, o); mark_menus(); }
static void mi_action(qd_t *q) { RET(ak(q, SELF)->action); }
static void mi_setAction(qd_t *q) { ak(q, SELF)->action = ARG(0); }
static void mi_target(qd_t *q) { RET(ak(q, SELF)->target); }
static void mi_setTarget(qd_t *q) { ak(q, SELF)->target = ARG(0); }
static void mi_tag(qd_t *q) { RET((uint32_t)ak(q, SELF)->tag); }
static void mi_setTag(qd_t *q) { ak(q, SELF)->tag = (int)ARG(0); }
static void mi_keyEquivalent(qd_t *q) { uint32_t k = ak(q, SELF)->key_equiv; RET(k ? k : str(q, "")); }
static void mi_setKeyEquivalent(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->key_equiv; a->key_equiv = retain(q, send0(q, ARG(0), "copy")); release(q, o); mark_menus(); }
static void mi_mods(qd_t *q) { RET((uint32_t)ak(q, SELF)->mods); }
static void mi_setMods(qd_t *q) { ak(q, SELF)->mods = (int)ARG(0); mark_menus(); }
static void mi_state(qd_t *q) { RET((uint32_t)ak(q, SELF)->state); }
static void mi_setState(qd_t *q) { ak(q, SELF)->state = (int)ARG(0); mark_menus(); }
static void mi_isEnabled(qd_t *q) { RET(!ak(q, SELF)->disabled); }
static void mi_setEnabled(qd_t *q) { ak(q, SELF)->disabled = !(ARG(0) & 0xFF); }
static void mi_submenu(qd_t *q) { RET(ak(q, SELF)->submenu); }
static void mi_setSubmenu(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t o = a->submenu;
    a->submenu = retain(q, ARG(0));
    if (ARG(0)) ak(q, ARG(0))->supermenu = a->parent;
    release(q, o);
    mark_menus();
}
static void mi_hasSubmenu(qd_t *q) { RET(ak(q, SELF)->submenu != 0); }
static void mi_menu(qd_t *q) { RET(ak(q, SELF)->parent); }
static void mi_setMenu(qd_t *q) { ak(q, SELF)->parent = ARG(0); }
static void mi_rep(qd_t *q) { RET(ak(q, SELF)->represented); }
static void mi_setRep(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->represented; a->represented = retain(q, ARG(0)); release(q, o); }
static void mi_isSeparator(qd_t *q) { RET(ak(q, SELF)->separator); }
static void mi_image(qd_t *q) { RET(ak(q, SELF)->image); }
static void mi_setImage(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->image; a->image = retain(q, ARG(0)); release(q, o); }
static void mi_isHidden(qd_t *q) { RET(ak(q, SELF)->mhidden); }
static void mi_setHidden(qd_t *q) { ak(q, SELF)->mhidden = ARG(0) & 0xFF; mark_menus(); }
static void mi_isAlternate(qd_t *q) { RET(ak(q, SELF)->alternate); }
static void mi_setAlternate(qd_t *q) { ak(q, SELF)->alternate = ARG(0) & 0xFF; mark_menus(); }
static void mi_indent(qd_t *q) { RET((uint32_t)ak(q, SELF)->indent); }
static void mi_setIndent(qd_t *q) { ak(q, SELF)->indent = (int)ARG(0); }
static void mi_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    ak_t *a = ak(q, SELF);
    a->mtitle = retain(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSTitle")));
    a->key_equiv = retain(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSKeyEquiv")));
    a->mods = (int)send1(q, coder, "decodeIntForKey:", str(q, "NSKeyEquivModMask"));
    a->tag = (int)send1(q, coder, "decodeIntForKey:", str(q, "NSTag"));
    a->state = (int)send1(q, coder, "decodeIntForKey:", str(q, "NSState"));
    a->disabled = send1(q, coder, "decodeBoolForKey:", str(q, "NSIsDisabled")) & 0xFF;
    a->separator = send1(q, coder, "decodeBoolForKey:", str(q, "NSIsSeparator")) & 0xFF;
    a->mhidden = send1(q, coder, "decodeBoolForKey:", str(q, "NSIsHidden")) & 0xFF;
    a->alternate = send1(q, coder, "decodeBoolForKey:", str(q, "NSIsAlternate")) & 0xFF;
    a->indent = (int)send1(q, coder, "decodeIntForKey:", str(q, "NSIndent"));
    uint32_t act = send1(q, coder, "decodeObjectForKey:", str(q, "NSAction"));
    if (act) a->action = qd_objc_sel(q, S(q, act));
    a->target = send1(q, coder, "decodeObjectForKey:", str(q, "NSTarget"));
    a->parent = send1(q, coder, "decodeObjectForKey:", str(q, "NSMenu"));
    uint32_t sub = send1(q, coder, "decodeObjectForKey:", str(q, "NSSubmenu"));
    if (sub) { a->submenu = retain(q, sub); ak(q, sub)->supermenu = a->parent; }
    RET(SELF);
}
static void mi_dealloc(qd_t *q)
{
    ak_t *a = akx(SELF);
    if (a) { release(q, a->mtitle); release(q, a->key_equiv); release(q, a->submenu); release(q, a->represented); ak_drop(SELF); }
}
static void mi_userKeyEquivalent(qd_t *q) { RET(str(q, "")); }
static void mi_copy(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t it = item_new(q, a->mtitle, a->action, a->key_equiv);
    ak_t *b = ak(q, it);
    b->target = a->target; b->tag = a->tag; b->mods = a->mods; b->state = a->state; b->separator = a->separator;
    b->disabled = a->disabled; b->represented = retain(q, a->represented);
    RET(it);
}

static const qd_objc_method_t m_NSMenuItem[] = {
    { "-initWithTitle:action:keyEquivalent:", mi_initWithTitle }, { "-init", mi_init }, { "-initWithCoder:", mi_initWithCoder },
    { "+separatorItem", mic_separator }, { "+setUsesUserKeyEquivalents:", noop }, { "+usesUserKeyEquivalents", nil_ret },
    { "-title", mi_title }, { "-setTitle:", mi_setTitle }, { "-action", mi_action }, { "-setAction:", mi_setAction },
    { "-target", mi_target }, { "-setTarget:", mi_setTarget }, { "-tag", mi_tag }, { "-setTag:", mi_setTag },
    { "-keyEquivalent", mi_keyEquivalent }, { "-setKeyEquivalent:", mi_setKeyEquivalent },
    { "-keyEquivalentModifierMask", mi_mods }, { "-setKeyEquivalentModifierMask:", mi_setMods },
    { "-userKeyEquivalent", mi_userKeyEquivalent },
    { "-state", mi_state }, { "-setState:", mi_setState }, { "-isEnabled", mi_isEnabled }, { "-setEnabled:", mi_setEnabled },
    { "-submenu", mi_submenu }, { "-setSubmenu:", mi_setSubmenu }, { "-hasSubmenu", mi_hasSubmenu },
    { "-menu", mi_menu }, { "-setMenu:", mi_setMenu }, { "-representedObject", mi_rep }, { "-setRepresentedObject:", mi_setRep },
    { "-isSeparatorItem", mi_isSeparator }, { "-image", mi_image }, { "-setImage:", mi_setImage },
    { "-isHidden", mi_isHidden }, { "-setHidden:", mi_setHidden }, { "-isHiddenOrHasHiddenAncestor", mi_isHidden },
    { "-isAlternate", mi_isAlternate }, { "-setAlternate:", mi_setAlternate },
    { "-indentationLevel", mi_indent }, { "-setIndentationLevel:", mi_setIndent },
    { "-setOnStateImage:", noop }, { "-setOffStateImage:", noop }, { "-setMixedStateImage:", noop },
    { "-onStateImage", nil_ret }, { "-setToolTip:", noop }, { "-toolTip", nil_ret }, { "-setAttributedTitle:", noop },
    { "-attributedTitle", nil_ret }, { "-setMnemonicLocation:", noop }, { "-mnemonicLocation", nil_ret },
    { "-setTitleWithMnemonic:", mi_setTitle }, { "-setView:", noop }, { "-view", nil_ret }, { "-isHighlighted", nil_ret },
    { "-dealloc", mi_dealloc }, { "-encodeWithCoder:", noop }, { "-copyWithZone:", mi_copy }, { "-copy", mi_copy },
    { NULL }
};

/* actions: the responder chain of the key window, then the main window's, the application, its
 * delegate and the document controller */
static uint32_t chain_find(qd_t *q, uint32_t w, const char *s)
{
    if (!w) return 0;
    ak_t *a = ak(q, w);
    for (uint32_t r = a->first ? a->first : w, d = 0; r && d < 128; r = send0(q, r, "nextResponder"), d++) {
        if (responds(q, r, s)) return r;
        if (r == w) break;
    }
    if (responds(q, w, s)) return w;
    if (a->delegate && responds(q, a->delegate, s)) return a->delegate;
    if (a->ctrl && a->ctrl != a->delegate && responds(q, a->ctrl, s)) return a->ctrl;
    if (a->ctrl) {
        uint32_t doc = responds(q, a->ctrl, "document") ? send0(q, a->ctrl, "document") : 0;
        if (doc && responds(q, doc, s)) return doc;
    }
    return 0;
}
static uint32_t target_for_action(qd_t *q, uint32_t action, uint32_t to, uint32_t from)
{
    (void)from;
    const char *s = sel_name(q, action);
    if (!action) return 0;
    if (to) return responds(q, to, s) ? to : 0;
    uint32_t t = chain_find(q, key_win, s);
    if (!t && main_win != key_win) t = chain_find(q, main_win, s);
    if (!t && nsapp && responds(q, nsapp, s)) t = nsapp;
    if (!t && app_delegate && responds(q, app_delegate, s)) t = app_delegate;
    if (!t) {
        uint32_t dc = qd_objc_class(q, "NSDocumentController") ? send0(q, C(q, "NSDocumentController"), "sharedDocumentController") : 0;
        if (dc && responds(q, dc, s)) t = dc;
    }
    return t;
}
static int send_action(qd_t *q, uint32_t action, uint32_t to, uint32_t from)
{
    uint32_t t = target_for_action(q, action, to, from);
    if (getenv("QRX_DARWIN_TRACE_ACTIONS"))
        fprintf(stderr, "qrx-darwin: action %s -> %s\n", sel_name(q, action), t ? qd_objc_class_name(q, t) : "(nobody)");
    if (!t) return 0;
    send1(q, t, sel_name(q, action), from);
    return 1;
}
static int validate_item(qd_t *q, uint32_t it)
{
    ak_t *a = ak(q, it);
    if (a->submenu) return 1;
    if (a->parent && ak(q, a->parent)->noautoenable) return !a->disabled;
    if (!a->action) return 0;
    uint32_t t = target_for_action(q, a->action, a->target, it);
    if (!t) return 0;
    if (responds(q, t, "validateMenuItem:")) return send1(q, t, "validateMenuItem:", it) & 0xFF;
    if (responds(q, t, "validateUserInterfaceItem:")) return send1(q, t, "validateUserInterfaceItem:", it) & 0xFF;
    return 1;
}
static void perform_item(qd_t *q, uint32_t it)
{
    ak_t *a = ak(q, it);
    if (a->parent && responds(q, a->parent, "performActionForItemAtIndex:") && 0) return;
    send_action(q, a->action, a->target, it);
}

/* the main menu as toolbox menus: items carry their NSMenuItem as command */
typedef struct { uint32_t cmenu, nsmenu; } cmap_t;
static cmap_t cmaps[256];
static int ncmaps;
static uint32_t carbon_menu(qd_t *q, uint32_t m, const char *title, int depth)
{
    ak_t *a = ak(q, m);
    if (!a->cmenu) {
        a->cmenu = qd_menu_new(q, title);
        if (ncmaps < 256) { cmaps[ncmaps].cmenu = a->cmenu; cmaps[ncmaps++].nsmenu = m; }
    }
    qd_menu_set_title_c(q, a->cmenu, title);
    qd_menu_clear(q, a->cmenu);
    uint32_t items = menu_items(q, m);
    for (uint32_t i = 0, n = arr_n(q, items); i < n; i++) {
        uint32_t it = arr_at(q, items, i);
        ak_t *ia = ak(q, it);
        if (ia->mhidden || ia->alternate) continue;
        const char *t = ia->separator ? "-" : S(q, ia->mtitle);
        uint32_t sub = ia->submenu && depth < 6 ? carbon_menu(q, ia->submenu, t, depth + 1) : 0;
        const char *k = ia->key_equiv ? S(q, ia->key_equiv) : "";
        int key = (unsigned char)k[0], mods = 0;
        if (k[0] && k[1]) key = 0;
        if (key) {
            if (isupper(key)) mods |= 1;
            if (ia->mods & (1 << 17)) mods |= 1;
            if (ia->mods & (1 << 19)) mods |= 2;
            if (ia->mods & (1 << 18)) mods |= 4;
            if (!(ia->mods & (1 << 20))) mods |= 8;
        }
        qd_menu_add(q, a->cmenu, t, key, mods, it, sub, !ia->disabled, ia->state == 1);
    }
    return a->cmenu;
}
static void sync_menus(qd_t *q)
{
    if (!menus_dirty || !main_menu) return;
    menus_dirty = 0;
    uint32_t items = menu_items(q, main_menu), bar[32];
    int nb = 0;
    for (uint32_t i = 0, n = arr_n(q, items); i < n && nb < 32; i++) {
        ak_t *ia = ak(q, arr_at(q, items, i));
        if (!ia->submenu || ia->mhidden) continue;
        const char *t = S(q, ak(q, ia->submenu)->mtitle);
        if (!*t) t = S(q, ia->mtitle);
        if (i == 0) {                        /* the application menu: the program's name */
            uint32_t info = send0(q, qd_ns_main_bundle(q), "infoDictionary");
            uint32_t nm = info ? send1(q, info, "objectForKey:", str(q, "CFBundleName")) : 0;
            t = nm ? S(q, nm) : t;
        }
        bar[nb++] = carbon_menu(q, ia->submenu, t, 0);
    }
    qd_menu_set_bar(q, bar, nb);
}
static void menu_hook(qd_t *q, uint32_t cmd, uint32_t menu, int index)
{
    (void)menu; (void)index;
    if (cmd && qd_objc_is_object(q, cmd)) {
        uint32_t ae[1] = { 0 };
        (void)ae;
        perform_item(q, cmd);
        menus_dirty = 1;
    }
}
static void menu_open_hook(qd_t *q, uint32_t cmenu)
{
    for (int i = 0; i < ncmaps; i++)
        if (cmaps[i].cmenu == cmenu) {
            uint32_t m = cmaps[i].nsmenu;
            ak_t *ma = ak(q, m);
            if (ma->mdelegate && responds(q, ma->mdelegate, "menuNeedsUpdate:")) {
                send1(q, ma->mdelegate, "menuNeedsUpdate:", m);
                menus_dirty = 1;
                sync_menus(q);
            }
            uint32_t items = menu_items(q, m);
            int k = 1;
            for (uint32_t j = 0, n = arr_n(q, items); j < n; j++) {
                uint32_t it = arr_at(q, items, j);
                ak_t *ia = ak(q, it);
                if (ia->mhidden || ia->alternate) continue;
                if (!ma->noautoenable) ia->disabled = !validate_item(q, it);
                qd_menu_set_enabled(q, cmenu, k++, !ia->disabled);
            }
            return;
        }
}

/* ---- NSApplication ---- */
static void app_shared(qd_t *q)
{
    if (!nsapp) {
        uint32_t a = send0(q, SELF, "alloc");
        set_nsapp(q, a);
        send0(q, a, "init");
    }
    RET(nsapp);
}
static void app_init(qd_t *q)
{
    if (!nsapp) set_nsapp(q, SELF);
    qd_appkit_menu_hook = menu_hook;
    qd_appkit_menu_open_hook = menu_open_hook;
    RET(SELF);
}
static void app_delegate_(qd_t *q) { RET(app_delegate); }
static void app_setDelegate(qd_t *q) { app_delegate = ARG(0); }
static void app_mainMenu(qd_t *q) { RET(main_menu); }
static void app_setMainMenu(qd_t *q) { uint32_t o = main_menu; main_menu = retain(q, ARG(0)); release(q, o); menus_dirty = 1; }
static void app_windowsMenu(qd_t *q) { RET(windows_menu); }
static void app_setWindowsMenu(qd_t *q) { windows_menu = ARG(0); }
static void app_servicesMenu(qd_t *q) { RET(services_menu); }
static void app_setServicesMenu(qd_t *q) { services_menu = ARG(0); }
static void app_windows(qd_t *q)
{
    uint32_t a = ar(q, arr_new(q));
    for (int i = 0; i < nwins; i++) send1(q, a, "addObject:", wins[i]);
    RET(a);
}
static void app_keyWindow(qd_t *q) { RET(key_win); }
static void app_mainWindow(qd_t *q) { RET(main_win); }
static void app_windowWithNumber(qd_t *q) { RET(win_by_number((int)ARG(0))); }
static void app_makeWindowsPerform(qd_t *q)
{
    const char *s = sel_name(q, ARG(0));
    for (int i = nwins - 1; i >= 0; i--) {
        uint32_t r = send0(q, wins[i], s);
        if (r) { RET(wins[i]); return; }
    }
    RET(0);
}
static void app_sendAction(qd_t *q) { RET(send_action(q, ARG(0), ARG(1), ARG(2))); }
static void app_targetForAction(qd_t *q) { RET(target_for_action(q, ARG(0), 0, 0)); }
static void app_targetForActionToFrom(qd_t *q) { RET(target_for_action(q, ARG(0), ARG(1), ARG(2))); }
static void app_tryToPerform(qd_t *q)
{
    const char *s = sel_name(q, ARG(0));
    if (responds(q, SELF, s)) { send1(q, SELF, s, ARG(1)); RET(1); return; }
    if (app_delegate && responds(q, app_delegate, s)) { send1(q, app_delegate, s, ARG(1)); RET(1); return; }
    RET(0);
}

/* events */
static uint32_t posted_events[64];
static int nposted;
static uint32_t carbon_to_ns_mods(uint32_t m)
{
    uint32_t r = 0;
    if (m & 0x100) r |= 1u << 20;
    if (m & 0x200) r |= 1u << 17;
    if (m & 0x400) r |= 1u << 16;
    if (m & 0x800) r |= 1u << 19;
    if (m & 0x1000) r |= 1u << 18;
    return r;
}
static int special_key(int code)
{
    switch (code) {
    case 0x7E: return 0xF700; case 0x7D: return 0xF701; case 0x7B: return 0xF702; case 0x7C: return 0xF703;
    case 0x33: return 0x7F; case 0x24: case 0x4C: return 0x0D; case 0x30: return 0x09; case 0x35: return 0x1B;
    case 0x75: return 0xF728; case 0x73: return 0xF729; case 0x77: return 0xF72B; case 0x74: return 0xF72C; case 0x79: return 0xF72D;
    case 0x7A: return 0xF704; case 0x78: return 0xF705; case 0x63: return 0xF706; case 0x76: return 0xF707;
    }
    return 0;
}
static uint32_t make_event(qd_t *q, const qd_tb_event_t *ev)
{
    uint32_t mods = carbon_to_ns_mods(ev->mods);
    cur_mods = mods;
    if (ev->kind >= 1 && ev->kind <= 6) {
        mouse_gx = ev->x;
        mouse_gy = ev->y;
        uint32_t w = win_for_ref(ev->window);
        if (!w && ev->kind != 5) return 0;
        ak_t *a = w ? ak(q, w) : NULL;
        double x = a ? ev->x - a->wfr[0] : ev->x, y = a ? screen_h() - ev->y - a->wfr[1] : screen_h() - ev->y;
        int type = ev->kind == 1 ? 1 : ev->kind == 2 ? 2 : ev->kind == 6 ? 6 : 5;
        if (type == 5 && !w) {
            w = key_win;
            a = w ? ak(q, w) : NULL;
            if (a) { x = ev->x - a->wfr[0]; y = screen_h() - ev->y - a->wfr[1]; }
        }
        uint32_t e = event_new(q, type, x, y, mods, w);
        qd_w32(q, e + EV_CLICKS, (uint32_t)(ev->clicks ? ev->clicks : (type == 1 || type == 2 ? 1 : 0)));
        return e;
    }
    if (ev->kind == 10 || ev->kind == 11) {
        int ch = special_key(ev->code);
        if (!ch) ch = ev->ch;
        char u[8];
        uint32_t chars;
        if (ch >= 0x80) {
            uint16_t c16 = (uint16_t)ch;
            chars = send2(q, C(q, "NSString"), "stringWithCharacters:length:", qd_data_alloc(q, 2, 2), 1);
            qd_w16(q, qd_r32(q, 0), 0);
            (void)c16;
            u[0] = (char)(0xE0 | (ch >> 12)); u[1] = (char)(0x80 | ((ch >> 6) & 0x3F)); u[2] = (char)(0x80 | (ch & 0x3F)); u[3] = 0;
            chars = str(q, u);
        } else {
            u[0] = (char)ch; u[1] = 0;
            chars = str(q, u);
        }
        uint32_t w = key_win;
        ak_t *a = w ? ak(q, w) : NULL;
        int kind = ev->kind;
        if (ev->code >= 0x37 && ev->code <= 0x3E) { kind = 12; chars = str(q, ""); u[0] = 0; ch = 0; }   /* modifier keys: NSFlagsChanged */
        uint32_t e = event_new(q, kind, a ? mouse_gx - a->wfr[0] : 0, a ? screen_h() - mouse_gy - a->wfr[1] : 0, mods, w);
        qd_w32(q, e + EV_CHARS, retain(q, chars));
        char lo[8];
        snprintf(lo, sizeof lo, "%s", u);
        if (ch < 0x80 && isalpha(ch)) lo[0] = (char)tolower(ch);
        qd_w32(q, e + EV_RAW, retain(q, str(q, lo)));
        qd_w32(q, e + EV_KEY, (uint32_t)ev->code);
        return e;
    }
    return 0;
}

static void app_postEvent(qd_t *q)
{
    if (nposted >= 64) return;
    uint32_t e = retain(q, ARG(0));
    if (ARG(1) & 0xFF) { memmove(posted_events + 1, posted_events, (size_t)nposted * 4); posted_events[0] = e; nposted++; }
    else posted_events[nposted++] = e;
}
static void app_discardEvents(qd_t *q) { (void)q; }

static int quit_requested;
static uint32_t next_event(qd_t *q, uint32_t mask, double until, int dequeue)
{
    for (;;) {
        sync_menus(q);
        display_all(q);
        if (nposted) qd_host_pump(q);       /* a program that keeps posting its own events still gets its screen shown */
        for (int i = 0; i < nposted; i++) {
            uint32_t e = posted_events[i];
            if (mask & (1u << (qd_r32(q, e + EV_TYPE) & 31))) {
                if (dequeue) {
                    memmove(posted_events + i, posted_events + i + 1, (size_t)(nposted - i - 1) * 4);
                    nposted--;
                    ar(q, e);
                }
                return e;
            }
        }
        qd_nsurl_pump(q);                   /* connections deliver on the main run loop */
        qd_ns_run_timers(q);
        qd_tb_event_t ev;
        int r = qd_tb_poll(q, &ev);
        if (r > 0) {
            if (ev.kind == 20) { quit_requested = 1; return 0; }
            if (ev.kind == 30 || ev.kind == 31) {
                uint32_t w = win_for_ref(ev.window);
                if (w) ak(q, w)->views_dirty = 1;
                continue;
            }
            uint32_t e = make_event(q, &ev);
            if (e && (mask & (1u << (qd_r32(q, e + EV_TYPE) & 31)))) {
                if (!dequeue && nposted < 64) posted_events[nposted++] = retain(q, e);
                return e;
            }
            continue;
        }
        if (r < 0) continue;
        if (q->exited || now_ref() >= until) return 0;
        qd_yield(q, 0.005);
    }
}
static void app_nextEvent(qd_t *q)        /* nextEventMatchingMask:untilDate:inMode:dequeue: */
{
    double until = ARG(1) ? qd_ns_date_value(q, ARG(1)) : 0;
    uint32_t e = next_event(q, ARG(0), until, ARG(3) & 0xFF);
    RET(e);
}
static void app_currentEvent(qd_t *q) { RET(current_event); }
static void app_sendEvent(qd_t *q)
{
    uint32_t e = ARG(0);
    if (!e) return;
    uint32_t old = current_event;
    current_event = retain(q, e);
    int type = (int)qd_r32(q, e + EV_TYPE);
    if (type == 10 && getenv("QRX_DARWIN_TRACE_KEYS"))
        fprintf(stderr, "qrx-darwin: keyDown \"%s\" mods %x\n", S(q, send0(q, e, "charactersIgnoringModifiers")), qd_r32(q, e + EV_MODS));
    if (type == 10 && (qd_r32(q, e + EV_MODS) & (1u << 20))) {
        uint32_t w = key_win;
        int done = 0;
        if (w && ak(q, w)->content) done = send1(q, ak(q, w)->content, "performKeyEquivalent:", e) & 0xFF;
        if (getenv("QRX_DARWIN_TRACE_KEYS")) fprintf(stderr, "qrx-darwin: key equivalent: window %d, main menu %08x\n", done, main_menu);
        if (!done && main_menu) done = menu_key(q, main_menu, e);
        if (!done) {                                    /* toolbox menus (a Carbon menu bar in a Cocoa program) */
            uint32_t nm = qd_r32(q, e + EV_MODS), mref, cmd;
            uint32_t cm = 0x100 | (nm & (1u << 17) ? 0x200 : 0) | (nm & (1u << 19) ? 0x800 : 0) | (nm & (1u << 18) ? 0x1000 : 0);
            const char *c = S(q, send0(q, e, "charactersIgnoringModifiers"));
            int idx;
            if (*c && qd_menu_match_key(q, (uint8_t)*c, cm, &mref, &idx, &cmd)) {
                qd_menu_update_status(q, cmd, mref, idx);
                if (qd_menu_item_enabled(q, mref, idx)) qd_send_menu_command(q, cmd, mref, idx, 0);
                done = 1;
            }
        }
        if (!done && w) send1(q, w, "sendEvent:", e);
    } else if (type == 10 || type == 11 || type == 12) {
        if (key_win) send1(q, key_win, "sendEvent:", e);
    } else {
        uint32_t w = qd_r32(q, e + EV_WIN);
        if (w) send1(q, w, "sendEvent:", e);
    }
    release(q, current_event);
    current_event = old;
}
static void app_finishLaunching(qd_t *q)
{
    if (app_launched) return;
    app_launched = 1;
    notify(q, "NSApplicationWillFinishLaunchingNotification", nsapp, app_delegate, "applicationWillFinishLaunching:");
    menus_dirty = 1;
    sync_menus(q);
    /* the 'oapp' Apple event: a new untitled document unless the delegate says no */
    int open = 1;
    if (app_delegate && responds(q, app_delegate, "applicationShouldOpenUntitledFile:"))
        open = send1(q, app_delegate, "applicationShouldOpenUntitledFile:", nsapp) & 0xFF;
    if (open) {
        if (app_delegate && responds(q, app_delegate, "applicationOpenUntitledFile:"))
            send1(q, app_delegate, "applicationOpenUntitledFile:", nsapp);
        else if (qd_objc_class(q, "NSDocumentController")) {
            uint32_t dc = send0(q, C(q, "NSDocumentController"), "sharedDocumentController");
            uint32_t err = 0;
            if (dc && arr_n(q, send0(q, dc, "documentClassNames")))
                send2(q, dc, "openUntitledDocumentAndDisplay:error:", 1, err);
        }
    }
    notify(q, "NSApplicationDidFinishLaunchingNotification", nsapp, app_delegate, "applicationDidFinishLaunching:");
    notify(q, "NSApplicationDidBecomeActiveNotification", nsapp, app_delegate, "applicationDidBecomeActive:");
}
static void app_terminate(qd_t *q)
{
    int reply = 1;
    if (app_delegate && responds(q, app_delegate, "applicationShouldTerminate:"))
        reply = (int)send1(q, app_delegate, "applicationShouldTerminate:", nsapp);
    if (getenv("QRX_DARWIN_TRACE_ACTIONS")) fprintf(stderr, "qrx-darwin: terminate: delegate answers %d\n", reply);
    if (reply == 0) return;
    if (reply == 2) return;   /* NSTerminateLater: the delegate finishes its work and sends replyToApplicationShouldTerminate: */
    notify(q, "NSApplicationWillTerminateNotification", nsapp, app_delegate, "applicationWillTerminate:");
    send0(q, send0(q, C(q, "NSUserDefaults"), "standardUserDefaults"), "synchronize");
    app_running = 0;
    qd_exit(q, 0);
}
static void app_replyToTerminate(qd_t *q)
{
    if (getenv("QRX_DARWIN_TRACE_ACTIONS")) fprintf(stderr, "qrx-darwin: replyToApplicationShouldTerminate: %d\n", ARG(0) & 0xFF);
    if (ARG(0) & 0xFF) {
        notify(q, "NSApplicationWillTerminateNotification", nsapp, app_delegate, "applicationWillTerminate:");
        send0(q, send0(q, C(q, "NSUserDefaults"), "standardUserDefaults"), "synchronize");
        app_running = 0;
        qd_exit(q, 0);
    }
}
static void app_run(qd_t *q)
{
    uint32_t self = SELF;
    send0(q, self, "finishLaunching");
    app_running = 1;
    uint32_t future = send0(q, C(q, "NSDate"), "distantFuture");
    uint32_t mode = str(q, "kCFRunLoopDefaultMode");
    retain(q, mode);
    while (app_running && !q->exited) {
        uint32_t pool = send0(q, send0(q, C(q, "NSAutoreleasePool"), "alloc"), "init");
        uint32_t a[4] = { 0xFFFFFFFFu, future, mode, 1 };
        uint32_t e = qd_objc_send(q, self, "nextEventMatchingMask:untilDate:inMode:dequeue:", 4, a);
        if (e) send1(q, self, "sendEvent:", e);
        if (quit_requested) { quit_requested = 0; send1(q, self, "terminate:", 0); }
        if (responds(q, self, "updateWindows")) send0(q, self, "updateWindows");
        release(q, pool);
    }
}
static void app_stop(qd_t *q) { app_running = 0; }
static void app_isRunning(qd_t *q) { RET(app_running); }
static void app_isActive(qd_t *q) { RET(app_active); }
static void app_activate(qd_t *q) { app_active = 1; }
static void app_updateWindows(qd_t *q) { display_all(q); }
/* modal sessions nest: -stopModal ends the innermost; while one runs, mouse events for other windows are dropped */
static struct { uint32_t win; int running; uint32_t code; } modal_stack[16];
static int modal_depth;
static int modal_push(uint32_t w)
{
    if (modal_depth >= 16) return -1;
    modal_stack[modal_depth].win = w;
    modal_stack[modal_depth].running = 1;
    modal_stack[modal_depth].code = 0;
    return modal_depth++;
}
static int modal_find(uint32_t w) { for (int i = modal_depth - 1; i >= 0; i--) if (modal_stack[i].win == w) return i; return -1; }
static void modal_pop(int lvl) { if (lvl >= 0 && lvl < modal_depth) modal_depth = lvl; }
static void modal_dispatch(qd_t *q, uint32_t e, uint32_t w)
{
    uint32_t t = qd_r32(q, e + EV_TYPE), ew = qd_r32(q, e + EV_WIN);
    int mouse = (t >= 1 && t <= 9) && t != 5;          /* down/up/dragged of any button, not mouse moved */
    if (mouse && ew && ew != w && !(send0(q, ew, "worksWhenModal") & 0xFF)) return;
    send1(q, nsapp, "sendEvent:", e);
}
static void app_runModalForWindow(qd_t *q)
{
    uint32_t w = ARG(0);
    send1(q, w, "makeKeyAndOrderFront:", 0);
    int lvl = modal_push(w);
    if (getenv("QRX_DARWIN_TRACE_ACTIONS")) {
        ak_t *wa = ak(q, w);
        fprintf(stderr, "qrx-darwin: runModalForWindow %08x (%s \"%s\" %.0f,%.0f %.0fx%.0f visible %d wref %08x front %08x) level %d thread %08x\n", w,
                qd_objc_class_name(q, w), S(q, wa->title), wa->wfr[0], wa->wfr[1], wa->wfr[2], wa->wfr[3], wa->visible, wa->wref, qd_tb_front_window(), lvl, qd_thread_self(q));
    }
    if (lvl < 0) { RET((uint32_t)-1001); return; }
    while (modal_depth > lvl && modal_stack[lvl].running && !q->exited) {
        uint32_t e = next_event(q, 0xFFFFFFFFu, now_ref() + 0.05, 1);
        if (e) modal_dispatch(q, e, w);
    }
    uint32_t code = modal_stack[lvl].code;
    if (getenv("QRX_DARWIN_TRACE_ACTIONS")) fprintf(stderr, "qrx-darwin: runModalForWindow %08x ends with %d\n", w, (int)code);
    modal_pop(lvl);
    RET(code);
}
static void modal_stop(uint32_t code)
{
    if (getenv("QRX_DARWIN_TRACE_ACTIONS")) fprintf(stderr, "qrx-darwin: stopModal %d at depth %d\n", (int)code, modal_depth);
    for (int i = modal_depth - 1; i >= 0; i--)
        if (modal_stack[i].running) { modal_stack[i].running = 0; modal_stack[i].code = code; return; }
}
static void app_stopModal(qd_t *q) { modal_stop((uint32_t)-1000); }
static void app_stopModalWithCode(qd_t *q) { modal_stop(ARG(0)); }
static void app_abortModal(qd_t *q) { modal_stop((uint32_t)-1001); }
static void app_beginModalSession(qd_t *q) { send1(q, ARG(0), "makeKeyAndOrderFront:", 0); modal_push(ARG(0)); RET(ARG(0)); }
static void app_runModalSession(qd_t *q)
{
    int lvl = modal_find(ARG(0));
    uint32_t e = next_event(q, 0xFFFFFFFFu, now_ref(), 1);
    if (e) modal_dispatch(q, e, ARG(0));
    if (lvl < 0) { RET((uint32_t)-1000); return; }
    RET(modal_stack[lvl].running ? (uint32_t)-1002 : modal_stack[lvl].code);
}
static void app_endModalSession(qd_t *q) { modal_pop(modal_find(ARG(0))); }
static void app_modalWindow(qd_t *q) { RET(modal_depth ? modal_stack[modal_depth - 1].win : 0); }
static void app_beginSheet(qd_t *q)       /* beginSheet:modalForWindow:modalDelegate:didEndSelector:contextInfo: */
{
    uint32_t sheet = ARG(0);
    ak(q, sheet)->extra[0] = ARG(2);
    ak(q, sheet)->extra[1] = ARG(3);
    ak(q, sheet)->extra[2] = ARG(4);
    send1(q, sheet, "makeKeyAndOrderFront:", 0);
}
static void app_endSheet(qd_t *q)
{
    uint32_t sheet = ARG(0), code = SEL_ENDSHEET_CODE(q);
    ak_t *a = ak(q, sheet);
    if (a->extra[0] && a->extra[1]) {
        uint32_t args[3] = { sheet, code, a->extra[2] };
        qd_objc_send(q, a->extra[0], sel_name(q, a->extra[1]), 3, args);
    }
    a->extra[0] = a->extra[1] = 0;
}
static uint32_t SEL_ENDSHEET_CODE(qd_t *q) { return !strcmp(sel_name(q, A(1)), "endSheet:returnCode:") ? ARG(1) : 0; }
static void app_iconImage(qd_t *q) { RET(send1(q, C(q, "NSImage"), "imageNamed:", str(q, "NSApplicationIcon"))); }
static void app_requestAttention(qd_t *q) { RET(0); }
static void app_hide(qd_t *q) { (void)q; }
static void app_context(qd_t *q) { RET(0); }
static void app_reportException(qd_t *q)
{
    fprintf(stderr, "qrx-darwin: AppKit: exception %s: %s\n", S(q, send0(q, ARG(0), "name")), S(q, send0(q, ARG(0), "reason")));
}
static void app_about(qd_t *q) { (void)q; }
static void app_currentPresentation(qd_t *q) { RET(0); }

static const qd_objc_method_t m_NSApplication[] = {
    { "+sharedApplication", app_shared }, { "-init", app_init },
    { "-delegate", app_delegate_ }, { "-setDelegate:", app_setDelegate },
    { "-mainMenu", app_mainMenu }, { "-setMainMenu:", app_setMainMenu }, { "-windowsMenu", app_windowsMenu },
    { "-setWindowsMenu:", app_setWindowsMenu }, { "-servicesMenu", app_servicesMenu }, { "-setServicesMenu:", app_setServicesMenu },
    { "-setAppleMenu:", noop }, { "-helpMenu", nil_ret }, { "-setHelpMenu:", noop },
    { "-addWindowsItem:title:filename:", noop }, { "-changeWindowsItem:title:filename:", noop },
    { "-removeWindowsItem:", noop }, { "-updateWindowsItem:", noop }, { "-arrangeInFront:", noop },
    { "-windows", app_windows }, { "-orderedWindows", app_windows }, { "-keyWindow", app_keyWindow },
    { "-mainWindow", app_mainWindow }, { "-windowWithWindowNumber:", app_windowWithNumber },
    { "-makeWindowsPerform:inOrder:", app_makeWindowsPerform },
    { "-sendAction:to:from:", app_sendAction }, { "-targetForAction:", app_targetForAction },
    { "-targetForAction:to:from:", app_targetForActionToFrom }, { "-tryToPerform:with:", app_tryToPerform },
    { "-nextEventMatchingMask:untilDate:inMode:dequeue:", app_nextEvent }, { "-postEvent:atStart:", app_postEvent },
    { "-discardEventsMatchingMask:beforeEvent:", app_discardEvents }, { "-currentEvent", app_currentEvent },
    { "-sendEvent:", app_sendEvent }, { "-finishLaunching", app_finishLaunching }, { "-run", app_run },
    { "-stop:", app_stop }, { "-terminate:", app_terminate }, { "-replyToApplicationShouldTerminate:", app_replyToTerminate },
    { "-replyToOpenOrPrint:", noop }, { "-isRunning", app_isRunning }, { "-isActive", app_isActive },
    { "-activateIgnoringOtherApps:", app_activate }, { "-deactivate", noop }, { "-hide:", app_hide }, { "-unhide:", noop },
    { "-unhideWithoutActivation", noop }, { "-isHidden", nil_ret }, { "-hideOtherApplications:", noop },
    { "-unhideAllApplications:", noop }, { "-updateWindows", app_updateWindows }, { "-setWindowsNeedUpdate:", noop },
    { "-preventWindowOrdering", noop }, { "-runModalForWindow:", app_runModalForWindow }, { "-stopModal", app_stopModal },
    { "-stopModalWithCode:", app_stopModalWithCode }, { "-abortModal", app_abortModal },
    { "-beginModalSessionForWindow:", app_beginModalSession }, { "-runModalSession:", app_runModalSession },
    { "-endModalSession:", app_endModalSession }, { "-modalWindow", app_modalWindow },
    { "-beginSheet:modalForWindow:modalDelegate:didEndSelector:contextInfo:", app_beginSheet },
    { "-endSheet:", app_endSheet }, { "-endSheet:returnCode:", app_endSheet },
    { "-applicationIconImage", app_iconImage }, { "-setApplicationIconImage:", noop },
    { "-requestUserAttention:", app_requestAttention }, { "-cancelUserAttentionRequest:", noop },
    { "-registerServicesMenuSendTypes:returnTypes:", noop }, { "-setServicesProvider:", noop }, { "-servicesProvider", nil_ret },
    { "-context", app_context }, { "-reportException:", app_reportException },
    { "-orderFrontStandardAboutPanel:", app_about }, { "-orderFrontStandardAboutPanelWithOptions:", app_about },
    { "-orderFrontCharacterPalette:", noop }, { "-orderFrontColorPanel:", noop }, { "-runPageLayout:", noop },
    { "-showHelp:", noop }, { "-activateContextHelpMode:", noop }, { "-setPresentationOptions:", noop },
    { "-presentationOptions", app_currentPresentation }, { "-currentSystemPresentationOptions", app_currentPresentation },
    { "-dockTile", nil_ret }, { "-isFullKeyboardAccessEnabled", nil_ret }, { "-userInterfaceLayoutDirection", nil_ret },
    { "-enabledRemoteNotificationTypes", nil_ret }, { "-_setWaitingForTerminationReply:", noop },
    { "-setDockMenu:", noop }, { "-windowsNeedUpdate", nil_ret },
    { NULL }
};

/* ---- nibs ---- */
static uint32_t first_responder_marker;
static uint32_t nib_owner;

/* NSCustomObject: an object of the named class, File's Owner, the application or the first responder */
static void co_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    const char *cn = S(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSClassName")));
    if (!strcmp(cn, "FirstResponder")) { RET(first_responder_marker); return; }
    if (!strcmp(cn, "NSApplication") && nsapp) { RET(retain(q, nsapp)); return; }
    uint32_t cls = C(q, cn);
    if (!cls) { fprintf(stderr, "qrx-darwin: nib: no class %s\n", cn); RET(0); return; }
    if (!strcmp(cn, "NSFontManager")) { RET(send0(q, cls, "sharedFontManager")); return; }
    RET(send0(q, send0(q, cls, "alloc"), "init"));
}
/* NSCustomView: a view of the named class made with -initWithFrame: */
static void cv_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    const char *cn = S(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSClassName")));
    uint32_t cls = C(q, cn);
    if (!cls) {
        const char *ext = S(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSExtension")));
        fprintf(stderr, "qrx-darwin: nib: no view class %s\n", cn);
        cls = C(q, *ext ? ext : "NSView");
    }
    float r[4] = { 0, 0, 0, 0 };
    uint32_t fr = send1(q, coder, "decodeObjectForKey:", str(q, "NSFrame"));
    if (fr) scan_rect(S(q, fr), r, 4);
    else { uint32_t fs = send1(q, coder, "decodeObjectForKey:", str(q, "NSFrameSize")); if (fs) scan_rect(S(q, fs), r + 2, 2); }
    uint32_t w[4] = { fw(r[0]), fw(r[1]), fw(r[2]), fw(r[3]) };
    uint32_t v = qd_objc_send(q, send0(q, cls, "alloc"), "initWithFrame:", 4, w);
    if (v) {
        ak_t *a = ak(q, v);
        uint32_t flags = send1(q, coder, "decodeIntForKey:", str(q, "NSvFlags"));
        a->autoresize = (int)(flags & 0x3F);
        a->no_autoresize_subviews = !(flags & 0x100);
        a->hidden = (flags & 0x80000000u) != 0;
        uint32_t subs = send1(q, coder, "decodeObjectForKey:", str(q, "NSSubviews"));
        for (uint32_t i = 0, n = arr_n(q, subs); i < n; i++) {
            uint32_t s = arr_at(q, subs, i);
            if (s && qd_objc_is_kind(q, s, C(q, "NSView"))) view_add(q, v, s, 1, 0);
        }
    }
    RET(v);
}
/* NSClassSwapper: the custom class decoded from the same entry */
static void cs_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    const char *cn = S(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSClassName")));
    uint32_t cls = C(q, cn);
    if (!cls) {
        fprintf(stderr, "qrx-darwin: nib: no class %s, using the original class\n", cn);
        cls = C(q, S(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSOriginalClassName"))));
    }
    RET(cls ? send1(q, send0(q, cls, "alloc"), "initWithCoder:", coder) : 0);
}
/* NSWindowTemplate: the window itself */
static void wt_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    float r[4];
    scan_rect(S(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSWindowRect"))), r, 4);
    int style = (int)send1(q, coder, "decodeIntForKey:", str(q, "NSWindowStyleMask"));
    int backing = (int)send1(q, coder, "decodeIntForKey:", str(q, "NSWindowBacking"));
    uint32_t wtflags = send1(q, coder, "decodeIntForKey:", str(q, "NSWTFlags"));
    const char *cn = S(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSWindowClass")));
    uint32_t cls = C(q, *cn ? cn : "NSWindow");
    if (!cls) cls = C(q, "NSWindow");
    /* the rectangle's y counts from the top of the screen when it is negative (Interface Builder 3) */
    double y = r[1];
    float sr[4];
    uint32_t srs = send1(q, coder, "decodeObjectForKey:", str(q, "NSScreenRect"));
    if (srs) scan_rect(S(q, srs), sr, 4); else sr[3] = (float)screen_h();
    if (y < 0) y = screen_h() + y - (sr[3] - screen_h()) * 0;
    if (y + r[3] > screen_h() - MENU_BAR_H) y = screen_h() - MENU_BAR_H - r[3] - title_h(style);
    if (y < 0) y = 0;
    uint32_t a[7] = { fw(r[0]), fw((float)y), fw(r[2]), fw(r[3]), (uint32_t)style, (uint32_t)backing, (wtflags >> 29) & 1 };
    uint32_t w = qd_objc_send(q, send0(q, cls, "alloc"), "initWithContentRect:styleMask:backing:defer:", 7, a);
    if (!w) { RET(0); return; }
    uint32_t title = send1(q, coder, "decodeObjectForKey:", str(q, "NSWindowTitle"));
    if (title) send1(q, w, "setTitle:", title);
    uint32_t view = send1(q, coder, "decodeObjectForKey:", str(q, "NSWindowView"));
    if (view) send1(q, w, "setContentView:", view);
    uint32_t tb = send1(q, coder, "decodeObjectForKey:", str(q, "NSViewClass"));   /* Interface Builder keeps the toolbar here */
    if (tb && qd_objc_is_kind(q, tb, C(q, "NSToolbar"))) send1(q, w, "setToolbar:", tb);
    float mn[2];
    uint32_t ms = send1(q, coder, "decodeObjectForKey:", str(q, "NSMinSize"));
    if (ms) { scan_rect(S(q, ms), mn, 2); ak(q, w)->minsz[0] = mn[0]; ak(q, w)->minsz[1] = mn[1]; }
    uint32_t as = send1(q, coder, "decodeObjectForKey:", str(q, "NSFrameAutosaveName"));
    if (as) send1(q, w, "setFrameAutosaveName:", as);
    if (!(wtflags & (1u << 26)) == 0) {}
    ak(q, w)->release_closed = !(wtflags & (1u << 13));
    RET(w);
}
/* connections */
static void set_outlet(qd_t *q, uint32_t src, const char *label, uint32_t dst)
{
    if (!src || !*label) return;
    char sel[256];
    snprintf(sel, sizeof sel, "set%c%s:", toupper((unsigned char)label[0]), label + 1);
    if (responds(q, src, sel)) { send1(q, src, sel, dst); return; }
    char t = 0, iv[256];
    uint32_t off = qd_objc_ivar_offset(q, qd_r32(q, src), label, &t);
    if (!off) { snprintf(iv, sizeof iv, "_%s", label); off = qd_objc_ivar_offset(q, qd_r32(q, src), iv, &t); }
    if (off) { qd_w32(q, src + off, dst); return; }
    if (getenv("QRX_DARWIN_TRACE_NIB")) fprintf(stderr, "qrx-darwin: nib: no outlet %s on %s\n", label, qd_objc_class_name(q, src));
}
static void oc_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    ak_t *a = ak(q, SELF);
    a->extra[0] = send1(q, coder, "decodeObjectForKey:", str(q, "NSSource"));
    a->extra[1] = send1(q, coder, "decodeObjectForKey:", str(q, "NSDestination"));
    a->extra[2] = retain(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSLabel")));
    RET(SELF);
}
static void oc_establish(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t dst = a->extra[1] == first_responder_marker ? 0 : a->extra[1];
    set_outlet(q, a->extra[0], S(q, a->extra[2]), dst);
}
static void cc_establish(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t src = a->extra[0], dst = a->extra[1] == first_responder_marker ? 0 : a->extra[1];
    if (!src) return;
    send1(q, src, "setTarget:", dst);
    send1(q, src, "setAction:", qd_objc_sel(q, S(q, a->extra[2])));
}
static void oc_source(qd_t *q) { RET(ak(q, SELF)->extra[0]); }
static void oc_destination(qd_t *q) { RET(ak(q, SELF)->extra[1]); }
static void oc_label(qd_t *q) { RET(ak(q, SELF)->extra[2]); }
static void oc_dealloc(qd_t *q) { ak_t *a = akx(SELF); if (a) { release(q, a->extra[2]); ak_drop(SELF); } }

/* NSIBObjectData: the nib's objects, connections and visible windows; the root is the owner */
static void od_initWithCoder(qd_t *q)
{
    uint32_t coder = ARG(0);
    ak_t *a = ak(q, SELF);
    qd_coder_seed(q, coder, "NSRoot", nib_owner);
    a->extra[0] = send1(q, coder, "decodeObjectForKey:", str(q, "NSRoot"));
    a->extra[1] = retain(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSObjectsKeys")));
    a->extra[2] = retain(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSObjectsValues")));
    a->extra[3] = retain(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSConnections")));
    a->items = retain(q, send1(q, coder, "decodeObjectForKey:", str(q, "NSVisibleWindows")));
    ak(q, SELF)->cell = send1(q, coder, "decodeObjectForKey:", str(q, "NSNamesKeys"));
    ak(q, SELF)->label = send1(q, coder, "decodeObjectForKey:", str(q, "NSNamesValues"));
    RET(SELF);
}
static const qd_objc_method_t m_NSCustomObject[] = { { "-initWithCoder:", co_initWithCoder }, { NULL } };
static const qd_objc_method_t m_NSCustomView[] = { { "-initWithCoder:", cv_initWithCoder }, { NULL } };
static const qd_objc_method_t m_NSClassSwapper[] = { { "-initWithCoder:", cs_initWithCoder }, { NULL } };
static const qd_objc_method_t m_NSWindowTemplate[] = { { "-initWithCoder:", wt_initWithCoder }, { NULL } };
static const qd_objc_method_t m_NSNibOutletConnector[] = {
    { "-initWithCoder:", oc_initWithCoder }, { "-establishConnection", oc_establish }, { "-source", oc_source },
    { "-destination", oc_destination }, { "-label", oc_label }, { "-dealloc", oc_dealloc }, { NULL } };
static const qd_objc_method_t m_NSNibControlConnector[] = { { "-establishConnection", cc_establish }, { NULL } };
static const qd_objc_method_t m_NSIBObjectData[] = { { "-initWithCoder:", od_initWithCoder }, { NULL } };

/* load a nib: the objects, the connections, -awakeFromNib, the visible windows; top-level objects (whose
 * parent is the owner) are added to tops when given */
static int load_nib(qd_t *q, const char *path, uint32_t owner, uint32_t tops)
{
    char p[4096];
    snprintf(p, sizeof p, "%s", path);
    if (getenv("QRX_DARWIN_TRACE_NIB")) fprintf(stderr, "qrx-darwin: nib: loading %s\n", path);
    size_t l = strlen(p);
    if (l > 4 && !strcmp(p + l - 4, ".nib")) {
        char k[4096];
        snprintf(k, sizeof k, "%s/keyedobjects.nib", p);
        uint32_t d = send1(q, C(q, "NSData"), "dataWithContentsOfFile:", str(q, k));
        if (!d) d = send1(q, C(q, "NSData"), "dataWithContentsOfFile:", str(q, p));
        if (!d) { fprintf(stderr, "qrx-darwin: nib %s not found\n", path); return 0; }
        if (!first_responder_marker) first_responder_marker = qd_objc_alloc(q, C(q, "NSObject"), 0);
        uint32_t old_owner = nib_owner;
        nib_owner = owner;
        uint32_t u = send1(q, send0(q, C(q, "NSKeyedUnarchiver"), "alloc"), "initForReadingWithData:", d);
        if (!u) { nib_owner = old_owner; fprintf(stderr, "qrx-darwin: nib %s unreadable\n", path); return 0; }
        uint32_t od = send1(q, u, "decodeObjectForKey:", str(q, "IB.objectdata"));
        nib_owner = old_owner;
        if (!od) { release(q, u); return 0; }
        retain(q, od);
        ak_t *a = ak(q, od);
        uint32_t conns = a->extra[3], keys = a->extra[1], vals = a->extra[2];
        for (uint32_t i = 0, n = arr_n(q, conns); i < n; i++) send0(q, arr_at(q, conns, i), "establishConnection");
        for (uint32_t i = 0, n = arr_n(q, keys); i < n; i++) {
            uint32_t o = arr_at(q, keys, i);
            if (o && o != owner && o != first_responder_marker && o != nsapp && responds(q, o, "awakeFromNib")) send0(q, o, "awakeFromNib");
            if (tops && i < arr_n(q, vals) && arr_at(q, vals, i) == owner && o != owner && o != first_responder_marker) send1(q, tops, "addObject:", o);
        }
        if (owner && responds(q, owner, "awakeFromNib")) send0(q, owner, "awakeFromNib");
        uint32_t vis = send0(q, a->items, "allObjects");
        for (uint32_t i = 0, n = arr_n(q, vis); i < n; i++) send1(q, arr_at(q, vis, i), "orderFront:", 0);
        /* the object named "MainMenu" (or "Main Menu") in the names table becomes the application's main menu */
        a = ak(q, od);
        for (uint32_t i = 0, nk = arr_n(q, a->cell), nv = arr_n(q, a->label); i < nk && i < nv; i++) {
            uint32_t m = arr_at(q, ak(q, od)->cell, i), nm = arr_at(q, ak(q, od)->label, i);
            if ((!strcmp(S(q, nm), "MainMenu") || !strcmp(S(q, nm), "Main Menu")) && m && qd_objc_is_kind(q, m, C(q, "NSMenu")) && owner == nsapp && !main_menu) {
                if (getenv("QRX_DARWIN_TRACE_NIB")) fprintf(stderr, "qrx-darwin: nib: main menu %08x\n", m);
                send1(q, nsapp, "setMainMenu:", m);
            }
        }
        /* the object data stays (our arrays keep their elements for good), but a nib does not own its owner: take
           the owner out of the decoded lists, or a controller that releases itself would never be deallocated */
        if (owner && owner != nsapp) {
            a = ak(q, od);
            uint32_t lists[3] = { a->extra[1], a->extra[2], a->cell };
            for (int i = 0; i < 3; i++)
                if (lists[i] && responds(q, lists[i], "removeObjectIdenticalTo:")) send1(q, lists[i], "removeObjectIdenticalTo:", owner);
        }
        release(q, u);
        return 1;
    }
    return 0;
}
static uint32_t nib_path(qd_t *q, uint32_t bundle, uint32_t name)
{
    if (!bundle) bundle = qd_ns_main_bundle(q);
    const char *n = S(q, name);
    if (n[0] == '/') return name;
    uint32_t p = send2(q, bundle, "pathForResource:ofType:", name, str(q, "nib"));
    if (!p && bundle != qd_ns_main_bundle(q)) p = send2(q, qd_ns_main_bundle(q), "pathForResource:ofType:", name, str(q, "nib"));
    return p;
}
static void b_loadNibNamed(qd_t *q)       /* +[NSBundle loadNibNamed:owner:] */
{
    uint32_t owner = ARG(1);
    uint32_t bundle = owner ? send1(q, C(q, "NSBundle"), "bundleForClass:", qd_r32(q, owner)) : 0;
    uint32_t p = nib_path(q, bundle, ARG(0));
    RET(p ? load_nib(q, S(q, p), owner, 0) : 0);
}
static void b_loadNibFile(qd_t *q)        /* +loadNibFile:externalNameTable:withZone: */
{
    uint32_t table = ARG(1);
    uint32_t owner = table ? send1(q, table, "objectForKey:", str(q, "NSOwner")) : 0;
    uint32_t tops = table ? send1(q, table, "objectForKey:", str(q, "NSTopLevelObjects")) : 0;
    RET(load_nib(q, S(q, ARG(0)), owner, tops));
}
static void b_m_loadNibFile(qd_t *q)      /* -loadNibFile:externalNameTable:withZone: */
{
    uint32_t table = ARG(1);
    uint32_t owner = table ? send1(q, table, "objectForKey:", str(q, "NSOwner")) : 0;
    uint32_t tops = table ? send1(q, table, "objectForKey:", str(q, "NSTopLevelObjects")) : 0;
    uint32_t p = nib_path(q, SELF, ARG(0));
    RET(p ? load_nib(q, S(q, p), owner, tops) : 0);
}
static const qd_objc_method_t m_NSBundle_appkit[] = {
    { "+loadNibNamed:owner:", b_loadNibNamed }, { "+loadNibFile:externalNameTable:withZone:", b_loadNibFile },
    { "-loadNibFile:externalNameTable:withZone:", b_m_loadNibFile },
    { "-pathForImageResource:", nil_ret }, { "-pathForSoundResource:", nil_ret }, { "-contextHelpForKey:", nil_ret },
    { NULL }
};
/* NSNib: name and bundle */
static void nib_initWithName(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    a->nib_name = retain(q, nib_path(q, ARG(1), ARG(0)));
    RET(a->nib_name ? SELF : 0);
}
static void nib_instantiate(qd_t *q)      /* -instantiateNibWithOwner:topLevelObjects: */
{
    ak_t *a = ak(q, SELF);
    uint32_t tops = ARG(1) ? ar(q, arr_new(q)) : 0;
    int ok = a->nib_name && load_nib(q, S(q, a->nib_name), ARG(0), tops);
    if (ARG(1)) qd_w32(q, ARG(1), tops);
    if (tops) for (uint32_t i = 0, n = arr_n(q, tops); i < n; i++) retain(q, arr_at(q, tops, i));
    RET(ok);
}
static void nib_instantiateTable(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t table = ARG(0);
    uint32_t owner = table ? send1(q, table, "objectForKey:", str(q, "NSOwner")) : 0;
    uint32_t tops = table ? send1(q, table, "objectForKey:", str(q, "NSTopLevelObjects")) : 0;
    RET(a->nib_name && load_nib(q, S(q, a->nib_name), owner, tops));
}
static const qd_objc_method_t m_NSNib[] = {
    { "-initWithNibNamed:bundle:", nib_initWithName }, { "-instantiateNibWithOwner:topLevelObjects:", nib_instantiate },
    { "-instantiateNibWithExternalNameTable:", nib_instantiateTable },
    { NULL }
};

/* ---- NSWindowController ---- */
static void wcn_initWithWindow(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (ARG(0)) { a->window = retain(q, ARG(0)); a->nib_loaded = 1; ak(q, ARG(0))->ctrl = SELF; }
    a->cascade = 1;
    RET(SELF);
}
static void wcn_initWithNib(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    a->nib_name = retain(q, ARG(0));
    a->owner = SEL_HAS_OWNER(q) ? ARG(1) : SELF;
    a->cascade = 1;
    RET(SELF);
}
static int SEL_HAS_OWNER(qd_t *q) { return strstr(sel_name(q, A(1)), "owner:") != NULL; }
static void wcn_init(qd_t *q) { RET(send1(q, SELF, "initWithWindow:", 0)); }
static uint32_t wcn_load(qd_t *q, uint32_t self)
{
    ak_t *a = ak(q, self);
    if (!a->window && !a->nib_loaded && !a->nib_name) {    /* subclasses name their nib by overriding -windowNibName */
        uint32_t n = send0(q, self, "windowNibName");
        if (!n) n = send0(q, self, "windowNibPath");
        a = ak(q, self);
        if (n) a->nib_name = retain(q, n);
    }
    if (!a->window && !a->nib_loaded && a->nib_name) {
        a->nib_loaded = 1;
        if (responds(q, self, "windowWillLoad")) send0(q, self, "windowWillLoad");
        if (a->document && responds(q, a->document, "windowControllerWillLoadNib:")) send1(q, a->document, "windowControllerWillLoadNib:", self);
        send0(q, self, "loadWindow");
        if (a->window) {
            ak(q, a->window)->ctrl = self;
            if (a->cascade) {
                static double cx, cy;
                put_pt(q, qd_data_alloc(q, 8, 4), 0, 0);
                uint32_t p[2] = { fw((float)cx), fw((float)cy) };
                uint32_t ret = qd_data_alloc(q, 8, 4);
                (void)ret;
                uint32_t r = qd_data_alloc(q, 8, 4);
                (void)r;
                ak_t *wa = ak(q, a->window);
                if (cx == 0 && cy == 0) { cx = wa->wfr[0]; cy = wa->wfr[1] + wa->wfr[3]; }
                else { cx += 20; cy -= 20; if (cy - wa->wfr[3] < 0 || cx + wa->wfr[2] > screen_w()) { cx = 20; cy = screen_h() - MENU_BAR_H; } }
                w_set_frame(q, a->window, cx, cy - wa->wfr[3], wa->wfr[2], wa->wfr[3]);
                (void)p;
            }
            if (a->document) send0(q, self, "synchronizeWindowTitleWithDocumentName");
        }
        if (responds(q, self, "windowDidLoad")) send0(q, self, "windowDidLoad");
        if (a->document && responds(q, a->document, "windowControllerDidLoadNib:")) send1(q, a->document, "windowControllerDidLoadNib:", self);
    }
    return a->window;
}
static void wcn_loadWindow(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t owner = a->owner ? a->owner : SELF;
    uint32_t bundle = send1(q, C(q, "NSBundle"), "bundleForClass:", qd_r32(q, owner));
    uint32_t p = S(q, a->nib_name)[0] == '/' ? a->nib_name : nib_path(q, bundle, a->nib_name);
    if (p) load_nib(q, S(q, p), owner, 0);
    else fprintf(stderr, "qrx-darwin: window nib %s not found\n", S(q, a->nib_name));
}
static void wcn_window(qd_t *q) { RET(wcn_load(q, SELF)); }
static void wcn_setWindow(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t o = a->window;
    a->window = retain(q, ARG(0));
    if (ARG(0)) ak(q, ARG(0))->ctrl = SELF;
    release(q, o);
}
static void wcn_isWindowLoaded(qd_t *q) { RET(ak(q, SELF)->window != 0); }
static void wcn_showWindow(qd_t *q)
{
    uint32_t w = wcn_load(q, SELF);
    if (w) send1(q, w, "makeKeyAndOrderFront:", SELF);
}
static void wcn_document(qd_t *q) { RET(ak(q, SELF)->document); }
static void wcn_setDocument(qd_t *q) { ak(q, SELF)->document = ARG(0); }
static void wcn_owner(qd_t *q) { RET(ak(q, SELF)->owner); }
static void wcn_windowNibName(qd_t *q) { RET(ak(q, SELF)->nib_name); }
static void wcn_windowNibPath(qd_t *q) { ak_t *a = ak(q, SELF); RET(a->nib_name ? nib_path(q, 0, a->nib_name) : 0); }
static void wcn_close(qd_t *q) { uint32_t w = ak(q, SELF)->window; if (w) send0(q, w, "close"); }
static void wcn_setCascade(qd_t *q) { ak(q, SELF)->cascade = ARG(0) & 0xFF; }
static void wcn_cascade(qd_t *q) { RET(ak(q, SELF)->cascade); }
static void wcn_sync(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (!a->document || !a->window) return;
    uint32_t name = send0(q, a->document, "displayName");
    uint32_t t = send1(q, SELF, "windowTitleForDocumentDisplayName:", name);
    send1(q, a->window, "setTitle:", t ? t : name);
}
static void wcn_titleFor(qd_t *q) { RET(ARG(0)); }
static void wcn_setShouldCloseDocument(qd_t *q) { ak(q, SELF)->close_doc = ARG(0) & 0xFF; }
static void wcn_shouldCloseDocument(qd_t *q) { RET(ak(q, SELF)->close_doc); }
static void wcn_dealloc(qd_t *q) { ak_t *a = akx(SELF); if (a) { release(q, a->window); release(q, a->nib_name); ak_drop(SELF); } }

static const qd_objc_method_t m_NSWindowController[] = {
    { "-initWithWindow:", wcn_initWithWindow }, { "-initWithWindowNibName:", wcn_initWithNib },
    { "-initWithWindowNibName:owner:", wcn_initWithNib }, { "-initWithWindowNibPath:owner:", wcn_initWithNib },
    { "-init", wcn_init }, { "-loadWindow", wcn_loadWindow }, { "-window", wcn_window }, { "-setWindow:", wcn_setWindow },
    { "-isWindowLoaded", wcn_isWindowLoaded }, { "-showWindow:", wcn_showWindow }, { "-document", wcn_document },
    { "-setDocument:", wcn_setDocument }, { "-owner", wcn_owner }, { "-windowNibName", wcn_windowNibName },
    { "-windowNibPath", wcn_windowNibPath }, { "-close", wcn_close }, { "-setShouldCascadeWindows:", wcn_setCascade },
    { "-shouldCascadeWindows", wcn_cascade }, { "-setWindowFrameAutosaveName:", noop }, { "-windowFrameAutosaveName", nil_ret },
    { "-synchronizeWindowTitleWithDocumentName", wcn_sync }, { "-windowTitleForDocumentDisplayName:", wcn_titleFor },
    { "-setShouldCloseDocument:", wcn_setShouldCloseDocument }, { "-shouldCloseDocument", wcn_shouldCloseDocument },
    { "-windowWillLoad", noop }, { "-windowDidLoad", noop }, { "-setDocumentEdited:", noop }, { "-dealloc", wcn_dealloc },
    { NULL }
};

/* ---- NSDocument and NSDocumentController ---- */
static uint32_t shared_dc, documents;
static void doc_init(qd_t *q) { ak_t *a = ak(q, SELF); a->controllers = arr_new(q); RET(SELF); }
static void doc_initWithType(qd_t *q)
{
    uint32_t s = send0(q, SELF, "init");
    if (s) send1(q, s, "setFileType:", ARG(0));
    RET(s);
}
static void doc_initWithContents(qd_t *q) /* -initWithContentsOfURL:ofType:error: */
{
    uint32_t s = send0(q, SELF, "init");
    if (!s) { RET(0); return; }
    send1(q, s, "setFileType:", ARG(1));
    send1(q, s, "setFileURL:", ARG(0));
    uint32_t a[3] = { ARG(0), ARG(1), ARG(2) };
    if (responds(q, s, "readFromURL:ofType:error:") && !(qd_objc_send(q, s, "readFromURL:ofType:error:", 3, a) & 0xFF)) { RET(0); return; }
    RET(s);
}
static void doc_makeWindowControllers(qd_t *q)
{
    uint32_t nib = send0(q, SELF, "windowNibName");
    if (!nib) return;
    uint32_t wc = send2(q, send0(q, C(q, "NSWindowController"), "alloc"), "initWithWindowNibName:owner:", nib, SELF);
    send1(q, SELF, "addWindowController:", wc);
    release(q, wc);
}
static void doc_addWC(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (!a->controllers) a->controllers = arr_new(q);
    if (arr_index(q, a->controllers, ARG(0)) < 0) send1(q, a->controllers, "addObject:", ARG(0));
    send1(q, ARG(0), "setDocument:", SELF);
}
static void doc_removeWC(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    int i = arr_index(q, a->controllers, ARG(0));
    if (i >= 0) { send1(q, ARG(0), "setDocument:", 0); send1(q, a->controllers, "removeObjectAtIndex:", (uint32_t)i); }
}
static void doc_windowControllers(qd_t *q) { ak_t *a = ak(q, SELF); if (!a->controllers) a->controllers = arr_new(q); RET(a->controllers); }
static void doc_showWindows(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    for (uint32_t i = 0, n = arr_n(q, a->controllers); i < n; i++) send1(q, arr_at(q, a->controllers, i), "showWindow:", SELF);
}
static void doc_fileType(qd_t *q) { RET(ak(q, SELF)->file_type); }
static void doc_setFileType(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->file_type; a->file_type = retain(q, ARG(0)); release(q, o); }
static void doc_fileURL(qd_t *q) { RET(ak(q, SELF)->file_url); }
static void doc_setFileURL(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->file_url; a->file_url = retain(q, ARG(0)); release(q, o); }
static void doc_fileName(qd_t *q) { uint32_t u = ak(q, SELF)->file_url; RET(u ? send0(q, u, "path") : 0); }
static void doc_displayName(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    if (a->display_name) { RET(a->display_name); return; }
    if (a->file_url) { RET(send0(q, send0(q, a->file_url, "path"), "lastPathComponent")); return; }
    RET(str(q, "Untitled"));
}
static void doc_setDisplayName(qd_t *q) { ak_t *a = ak(q, SELF); uint32_t o = a->display_name; a->display_name = retain(q, ARG(0)); release(q, o); }
static void doc_close(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    uint32_t self = SELF;
    retain(q, self);
    uint32_t cs = a->controllers;
    while (arr_n(q, cs)) {
        uint32_t wc = arr_at(q, cs, 0);
        retain(q, wc);
        send1(q, cs, "removeObjectAtIndex:", 0);
        send0(q, wc, "close");
        send1(q, wc, "setDocument:", 0);
        release(q, wc);
    }
    if (shared_dc) send1(q, shared_dc, "removeDocument:", self);
    release(q, self);
}
static void doc_windowForSheet(qd_t *q)
{
    ak_t *a = ak(q, SELF);
    RET(arr_n(q, a->controllers) ? send0(q, arr_at(q, a->controllers, 0), "window") : main_win);
}
static void doc_dealloc(qd_t *q) { ak_t *a = akx(SELF); if (a) { release(q, a->controllers); release(q, a->file_type); release(q, a->file_url); ak_drop(SELF); } }

static const qd_objc_method_t m_NSDocument[] = {
    { "-init", doc_init }, { "-initWithType:error:", doc_initWithType },
    { "-initWithContentsOfURL:ofType:error:", doc_initWithContents },
    { "-makeWindowControllers", doc_makeWindowControllers }, { "-addWindowController:", doc_addWC },
    { "-removeWindowController:", doc_removeWC }, { "-windowControllers", doc_windowControllers },
    { "-showWindows", doc_showWindows }, { "-fileType", doc_fileType }, { "-setFileType:", doc_setFileType },
    { "-fileURL", doc_fileURL }, { "-setFileURL:", doc_setFileURL }, { "-fileName", doc_fileName },
    { "-displayName", doc_displayName }, { "-setDisplayName:", doc_setDisplayName }, { "-close", doc_close },
    { "-isDocumentEdited", nil_ret }, { "-updateChangeCount:", noop }, { "-windowNibName", nil_ret },
    { "-windowForSheet", doc_windowForSheet }, { "-undoManager", nil_ret }, { "-hasUndoManager", nil_ret },
    { "-setHasUndoManager:", noop }, { "-setUndoManager:", noop }, { "-readFromURL:ofType:error:", yes_ret },
    { "-canCloseDocumentWithDelegate:shouldCloseSelector:contextInfo:", noop }, { "-fileModificationDate", nil_ret },
    { "-setFileModificationDate:", noop }, { "-hasUnautosavedChanges", nil_ret }, { "-autosavedContentsFileURL", nil_ret },
    { "-windowControllerDidLoadNib:", noop }, { "-windowControllerWillLoadNib:", noop },
    { "-validateUserInterfaceItem:", yes_ret }, { "-validateMenuItem:", yes_ret }, { "-dealloc", doc_dealloc },
    { "-shouldCloseWindowController:delegate:shouldCloseSelector:contextInfo:", noop },
    { "+isNativeType:", yes_ret }, { "+readableTypes", nil_ret }, { "+writableTypes", nil_ret },
    { NULL }
};

static uint32_t doc_types(qd_t *q)
{
    uint32_t info = send0(q, qd_ns_main_bundle(q), "infoDictionary");
    return info ? send1(q, info, "objectForKey:", str(q, "CFBundleDocumentTypes")) : 0;
}
static void dc_init(qd_t *q)
{
    if (!shared_dc) shared_dc = SELF;
    if (!documents) documents = arr_new(q);
    RET(SELF);
}
static void dc_shared(qd_t *q)
{
    if (!shared_dc) send0(q, send0(q, C(q, "NSDocumentController"), "alloc"), "init");
    RET(shared_dc);
}
static void dc_documents(qd_t *q) { if (!documents) documents = arr_new(q); RET(documents); }
static void dc_addDocument(qd_t *q) { if (!documents) documents = arr_new(q); if (arr_index(q, documents, ARG(0)) < 0) send1(q, documents, "addObject:", ARG(0)); }
static void dc_removeDocument(qd_t *q) { int i = arr_index(q, documents, ARG(0)); if (i >= 0) send1(q, documents, "removeObjectAtIndex:", (uint32_t)i); }
static void dc_currentDocument(qd_t *q)
{
    uint32_t w = main_win ? main_win : key_win;
    uint32_t c = w ? ak(q, w)->ctrl : 0;
    RET(c && responds(q, c, "document") ? send0(q, c, "document") : 0);
}
static void dc_documentForWindow(qd_t *q)
{
    uint32_t c = ARG(0) ? ak(q, ARG(0))->ctrl : 0;
    RET(c && responds(q, c, "document") ? send0(q, c, "document") : 0);
}
static void dc_defaultType(qd_t *q)
{
    uint32_t types = doc_types(q);
    for (uint32_t i = 0, n = arr_n(q, types); i < n; i++) {
        uint32_t t = arr_at(q, types, i);
        uint32_t name = send1(q, t, "objectForKey:", str(q, "CFBundleTypeName"));
        uint32_t role = send1(q, t, "objectForKey:", str(q, "CFBundleTypeRole"));
        if (name && (!role || !strcmp(S(q, role), "Editor") || !strcmp(S(q, role), "Viewer"))) { RET(name); return; }
    }
    RET(0);
}
static void dc_classForType(qd_t *q)
{
    uint32_t types = doc_types(q);
    const char *want = S(q, ARG(0));
    uint32_t first = 0;
    for (uint32_t i = 0, n = arr_n(q, types); i < n; i++) {
        uint32_t t = arr_at(q, types, i);
        uint32_t name = send1(q, t, "objectForKey:", str(q, "CFBundleTypeName"));
        uint32_t cls = send1(q, t, "objectForKey:", str(q, "NSDocumentClass"));
        if (cls && !first) first = cls;
        if (name && cls && !strcmp(S(q, name), want)) { RET(C(q, S(q, cls))); return; }
    }
    RET(first ? C(q, S(q, first)) : 0);
}
static void dc_classNames(qd_t *q)
{
    uint32_t types = doc_types(q), a = ar(q, arr_new(q));
    for (uint32_t i = 0, n = arr_n(q, types); i < n; i++) {
        uint32_t cls = send1(q, arr_at(q, types, i), "objectForKey:", str(q, "NSDocumentClass"));
        if (cls && arr_index(q, a, cls) < 0) send1(q, a, "addObject:", cls);
    }
    RET(a);
}
static void dc_makeUntitled(qd_t *q)      /* -makeUntitledDocumentOfType:error: */
{
    uint32_t cls = send1(q, SELF, "documentClassForType:", ARG(0));
    if (!cls) { RET(0); return; }
    uint32_t d = send2(q, send0(q, cls, "alloc"), "initWithType:error:", ARG(0), ARG(1));
    RET(ar(q, d));
}
static void dc_openUntitled(qd_t *q)      /* -openUntitledDocumentAndDisplay:error: */
{
    uint32_t type = send0(q, SELF, "defaultType");
    uint32_t d = send2(q, SELF, "makeUntitledDocumentOfType:error:", type, ARG(1));
    if (!d) { RET(0); return; }
    send1(q, SELF, "addDocument:", d);
    if (ARG(0) & 0xFF) {
        send0(q, d, "makeWindowControllers");
        send0(q, d, "showWindows");
    }
    RET(d);
}
static void dc_newDocument(qd_t *q) { send2(q, SELF, "openUntitledDocumentAndDisplay:error:", 1, 0); }
static void dc_openWithURL(qd_t *q)       /* -openDocumentWithContentsOfURL:display:error: */
{
    uint32_t type = send0(q, SELF, "defaultType");
    uint32_t a[4] = { ARG(0), type, ARG(2) };
    uint32_t d = qd_objc_send(q, SELF, "makeDocumentWithContentsOfURL:ofType:error:", 3, a);
    if (!d) { RET(0); return; }
    send1(q, SELF, "addDocument:", d);
    if (ARG(1) & 0xFF) { send0(q, d, "makeWindowControllers"); send0(q, d, "showWindows"); }
    RET(d);
}
static void dc_makeWithURL(qd_t *q)
{
    uint32_t cls = send1(q, SELF, "documentClassForType:", ARG(1));
    if (!cls) { RET(0); return; }
    uint32_t a[3] = { ARG(0), ARG(1), ARG(2) };
    RET(ar(q, qd_objc_send(q, send0(q, cls, "alloc"), "initWithContentsOfURL:ofType:error:", 3, a)));
}
static void dc_recent(qd_t *q) { RET(ar(q, arr_new(q))); }
static void dc_autosavingDelay(qd_t *q) { qd_fret(q, 0); }
static void dc_hasEdited(qd_t *q) { RET(0); }
static void dc_closeAll(qd_t *q)          /* -closeAllDocumentsWithDelegate:didCloseAllSelector:contextInfo: */
{
    while (arr_n(q, documents)) send0(q, arr_at(q, documents, 0), "close");
    if (ARG(0) && ARG(1)) {
        uint32_t a[3] = { SELF, 1, ARG(2) };
        qd_objc_send(q, ARG(0), sel_name(q, ARG(1)), 3, a);
    }
}
static void dc_review(qd_t *q)            /* -reviewUnsavedDocumentsWithAlertTitle:cancellable:delegate:didReviewAllSelector:contextInfo: */
{
    if (ARG(2) && ARG(3)) {
        uint32_t a[3] = { SELF, 1, ARG(4) };
        qd_objc_send(q, ARG(2), sel_name(q, ARG(3)), 3, a);
    }
}

static const qd_objc_method_t m_NSDocumentController[] = {
    { "+sharedDocumentController", dc_shared }, { "-init", dc_init }, { "-documents", dc_documents },
    { "-addDocument:", dc_addDocument }, { "-removeDocument:", dc_removeDocument }, { "-currentDocument", dc_currentDocument },
    { "-documentForWindow:", dc_documentForWindow }, { "-defaultType", dc_defaultType },
    { "-documentClassForType:", dc_classForType }, { "-documentClassNames", dc_classNames },
    { "-makeUntitledDocumentOfType:error:", dc_makeUntitled }, { "-openUntitledDocumentAndDisplay:error:", dc_openUntitled },
    { "-newDocument:", dc_newDocument }, { "-openDocument:", noop },
    { "-openDocumentWithContentsOfURL:display:error:", dc_openWithURL },
    { "-makeDocumentWithContentsOfURL:ofType:error:", dc_makeWithURL },
    { "-typeForContentsOfURL:error:", dc_defaultType }, { "-documentForURL:", nil_ret },
    { "-recentDocumentURLs", dc_recent }, { "-noteNewRecentDocument:", noop }, { "-noteNewRecentDocumentURL:", noop },
    { "-maximumRecentDocumentCount", nil_ret }, { "-clearRecentDocuments:", noop },
    { "-autosavingDelay", dc_autosavingDelay }, { "-setAutosavingDelay:", noop }, { "-hasEditedDocuments", dc_hasEdited },
    { "-closeAllDocumentsWithDelegate:didCloseAllSelector:contextInfo:", dc_closeAll },
    { "-reviewUnsavedDocumentsWithAlertTitle:cancellable:delegate:didReviewAllSelector:contextInfo:", dc_review },
    { "-displayNameForType:", self_ret }, { "-fileExtensionsFromType:", nil_ret }, { "-validateUserInterfaceItem:", yes_ret },
    { "-validateMenuItem:", yes_ret }, { "-presentError:", nil_ret },
    { NULL }
};

/* ---- NSCursor ---- */
static void cur_named(qd_t *q)
{
    static uint32_t c;
    if (!c) c = qd_objc_alloc(q, C(q, "NSCursor"), 4);
    RET(c);
}
static const qd_objc_method_t m_NSCursor[] = {
    { "+arrowCursor", cur_named }, { "+IBeamCursor", cur_named }, { "+pointingHandCursor", cur_named },
    { "+closedHandCursor", cur_named }, { "+openHandCursor", cur_named }, { "+resizeLeftCursor", cur_named },
    { "+resizeRightCursor", cur_named }, { "+resizeLeftRightCursor", cur_named }, { "+resizeUpCursor", cur_named },
    { "+resizeDownCursor", cur_named }, { "+resizeUpDownCursor", cur_named }, { "+crosshairCursor", cur_named },
    { "+disappearingItemCursor", cur_named }, { "+operationNotAllowedCursor", cur_named }, { "+dragLinkCursor", cur_named },
    { "+dragCopyCursor", cur_named }, { "+contextualMenuCursor", cur_named }, { "+currentCursor", cur_named },
    { "+currentSystemCursor", cur_named }, { "+hide", noop }, { "+unhide", noop }, { "+setHiddenUntilMouseMoves:", noop },
    { "+pop", noop }, { "-initWithImage:hotSpot:", self_ret }, { "-initWithImage:foregroundColorHint:backgroundColorHint:hotSpot:", self_ret },
    { "-set", noop }, { "-push", noop }, { "-pop", noop }, { "-image", nil_ret }, { "-hotSpot", zero_rect_ret },
    { "-setOnMouseEntered:", noop }, { "-setOnMouseExited:", noop }, { "-mouseEntered:", noop }, { "-mouseExited:", noop },
    { NULL }
};

/* ---- C functions ---- */
static void f_NSApplicationMain(qd_t *q)
{
    uint32_t bundle = qd_ns_main_bundle(q);
    uint32_t info = send0(q, bundle, "infoDictionary");
    uint32_t pn = info ? send1(q, info, "objectForKey:", str(q, "NSPrincipalClass")) : 0;
    uint32_t cls = pn ? C(q, S(q, pn)) : 0;
    if (!cls) cls = C(q, "NSApplication");
    send0(q, cls, "sharedApplication");
    uint32_t nib = info ? send1(q, info, "objectForKey:", str(q, "NSMainNibFile")) : 0;
    if (nib) {
        uint32_t p = nib_path(q, bundle, nib);
        if (!p || !load_nib(q, S(q, p), nsapp, 0)) fprintf(stderr, "qrx-darwin: main nib %s did not load\n", S(q, nib));
    }
    send0(q, nsapp, "run");
    RET(0);
}
static void f_NSApp_init(qd_t *q, uint32_t a) { qd_w32(q, a, nsapp); }
static void f_NSShowsServicesMenuItem(qd_t *q) { RET(0); }
static void f_NSUpdateDynamicServices(qd_t *q) { (void)q; }
static void f_NSRegisterServicesProvider(qd_t *q) { (void)q; }
static void f_NSPerformService(qd_t *q) { RET(0); }
static void f_NSAccessibilityUnignoredAncestor(qd_t *q) { RET(A(0)); }
static void f_NSAccessibilityUnignoredChildren(qd_t *q) { RET(A(0)); }
static void f_NSAccessibilityUnignoredDescendant(qd_t *q) { RET(A(0)); }
static void f_NSAccessibilityRoleDescription(qd_t *q) { RET(A(0)); }
static void f_NSAccessibilityActionDescription(qd_t *q) { RET(A(0)); }
static void f_NSAccessibilityPostNotification(qd_t *q) { (void)q; }
static void f_NSAccessibilityRaiseBadArgumentException(qd_t *q) { (void)q; }
static void f_NSAccessibilityRoleDescriptionForUIElement(qd_t *q) { RET(0); }
static void f_NSRunAlertPanel(qd_t *q)
{
    char *s = qd_format_objc(q, S(q, A(1)), 5, 0);
    fprintf(stderr, "qrx-darwin: alert: %s: %s\n", S(q, A(0)), s);
    free(s);
    RET(1);
}
static void f_NSReleaseAlertPanel(qd_t *q) { (void)q; }
static void f_NSDrawThreePartImage(qd_t *q);
static void f_NSDrawNinePartImage(qd_t *q);
static void f_NSDrawThreeSectionImage(qd_t *q);
static void f_NSSetFocusRingStyle(qd_t *q) { (void)q; }
static void f_NSDrawButton(qd_t *q) { f_NSFrameRect(q); }
static void f_NSDrawGrayBezel(qd_t *q) { f_NSFrameRect(q); }
static void f_NSNumberOfColorComponents(qd_t *q) { RET(3); }
static void f_NSBestDepth(qd_t *q) { RET(0x208); }
static void f_NSBitsPerPixelFromDepth(qd_t *q) { RET(32); }
static void f_NSAvailableWindowDepths(qd_t *q) { static uint32_t d; if (!d) { d = qd_data_alloc(q, 8, 4); qd_w32(q, d, 0x208); } RET(d); }
static void f_NSCountWindows(qd_t *q) { if (A(0)) qd_w32(q, A(0), (uint32_t)nwins); }
static void f_NSWindowList(qd_t *q) { for (int i = 0; i < nwins && i < (int)A(0); i++) qd_w32(q, A(1) + 4 * (uint32_t)i, (uint32_t)i + 1); }
static void f_NSConvertGlyphsToPackedGlyphs(qd_t *q) { RET(0); }
static void f_NSRectFillListWithColors(qd_t *q) { f_NSRectFillList(q); }
static void f_NSHighlightRect(qd_t *q) { (void)q; }
static void f_NSCopyBits(qd_t *q) { (void)q; }
static void f_NSDottedFrameRect(qd_t *q) { f_NSFrameRect(q); }
static void f_NSRectFillListUsingOperation(qd_t *q) { f_NSRectFillList(q); }
static void f_NSEnableScreenUpdates(qd_t *q) { (void)q; }
static void f_NSDisableScreenUpdates(qd_t *q) { (void)q; }
static void f_NSInterfaceStyleForKey(qd_t *q) { RET(3); }

#define X(n) { "_" #n, f_##n }
const qd_export_t qd_appkit[] = {
    X(NSApplicationMain), { "_NSApp", NULL, 4, f_NSApp_init },
    { "__NSDrawThreeSectionImage", f_NSDrawThreeSectionImage },
    { "__NSDrawThreeSectionImageWithOperation", f_NSDrawThreeSectionImage }, { "_NSDrawThreePartImageWithOperation", f_NSDrawThreePartImage },
    X(NSRectFill), X(NSRectFillUsingOperation), X(NSRectFillList), X(NSRectFillListWithColors),
    X(NSRectFillListUsingOperation), X(NSFrameRect), X(NSFrameRectWithWidth), X(NSRectClip), X(NSEraseRect),
    { "_NSFrameRectWithWidthUsingOperation", f_NSFrameRectWithWidth }, { "_NSRectClipList", f_NSRectClip },
    X(NSBeep), X(NSDrawWindowBackground), X(NSShowsServicesMenuItem), X(NSUpdateDynamicServices),
    X(NSRegisterServicesProvider), X(NSPerformService), X(NSAccessibilityUnignoredAncestor),
    X(NSAccessibilityUnignoredChildren), X(NSAccessibilityUnignoredDescendant), X(NSAccessibilityRoleDescription),
    X(NSAccessibilityActionDescription), X(NSAccessibilityPostNotification), X(NSAccessibilityRaiseBadArgumentException),
    X(NSAccessibilityRoleDescriptionForUIElement), { "_NSAccessibilityUnignoredChildrenForOnlyChild", f_NSAccessibilityUnignoredChildren },
    X(NSRunAlertPanel), { "_NSRunInformationalAlertPanel", f_NSRunAlertPanel }, { "_NSRunCriticalAlertPanel", f_NSRunAlertPanel },
    { "_NSGetAlertPanel", f_NSRunAlertPanel }, { "_NSGetInformationalAlertPanel", f_NSRunAlertPanel },
    { "_NSGetCriticalAlertPanel", f_NSRunAlertPanel }, X(NSReleaseAlertPanel),
    { "_NSBeginAlertSheet", f_NSRunAlertPanel }, { "_NSBeginInformationalAlertSheet", f_NSRunAlertPanel },
    { "_NSBeginCriticalAlertSheet", f_NSRunAlertPanel },
    X(NSDrawThreePartImage), X(NSDrawNinePartImage), X(NSSetFocusRingStyle), X(NSDrawButton), X(NSDrawGrayBezel),
    { "_NSDrawWhiteBezel", f_NSDrawGrayBezel }, { "_NSDrawGroove", f_NSDrawGrayBezel }, { "_NSDrawLightBezel", f_NSDrawGrayBezel },
    { "_NSDrawDarkBezel", f_NSDrawGrayBezel }, { "_NSDrawTiledRects", f_NSDrawGrayBezel },
    X(NSNumberOfColorComponents), X(NSBestDepth), X(NSBitsPerPixelFromDepth), X(NSAvailableWindowDepths),
    X(NSCountWindows), X(NSWindowList), X(NSConvertGlyphsToPackedGlyphs), X(NSHighlightRect), X(NSCopyBits),
    X(NSDottedFrameRect), X(NSEnableScreenUpdates), X(NSDisableScreenUpdates), X(NSInterfaceStyleForKey),
    { "_NSCountWindowsForContext", f_NSCountWindows }, { "_NSWindowListForContext", f_NSWindowList },
    { "_NSAppKitVersionNumber", NULL, 8, NULL },
    { NULL, NULL }
};

/* ---- the classes ---- */
static const qd_objc_method_t m_none[] = { { NULL } };
#include "qd_controls.inc"
const qd_objc_ncls_t qd_appkit_classes[] = {
    { "NSResponder", "NSObject", 8, m_NSResponder },
    { "NSView", "NSResponder", 80, m_NSView },
    { "NSWindow", "NSResponder", 128, m_NSWindow },
    { "NSPanel", "NSWindow", 128, m_NSPanel },
    { "NSApplication", "NSResponder", 128, m_NSApplication },
    { "NSEvent", "NSObject", EV_SIZE, m_NSEvent },
    { "NSGraphicsContext", "NSObject", 12, m_NSGraphicsContext },
    { "NSColor", "NSObject", 24, m_NSColor },
    { "NSFont", "NSObject", 16, m_NSFont },
    { "NSFontManager", "NSObject", 8, m_NSFontManager },
    { "NSScreen", "NSObject", 8, m_NSScreen },
    { "NSMenu", "NSObject", 40, m_NSMenu },
    { "NSMenuItem", "NSObject", 64, m_NSMenuItem },
    { "NSCursor", "NSObject", 16, m_NSCursor },
    { "NSCustomObject", "NSObject", 8, m_NSCustomObject },
    { "NSCustomView", "NSView", 80, m_NSCustomView },
    { "NSClassSwapper", "NSObject", 8, m_NSClassSwapper },
    { "NSWindowTemplate", "NSObject", 8, m_NSWindowTemplate },
    { "NSNibConnector", "NSObject", 16, m_NSNibOutletConnector },
    { "NSNibOutletConnector", "NSNibConnector", 16, m_NSNibOutletConnector },
    { "NSNibControlConnector", "NSNibConnector", 16, m_NSNibControlConnector },
    { "NSIBObjectData", "NSObject", 8, m_NSIBObjectData },
    { "NSNib", "NSObject", 8, m_NSNib },
    { "NSWindowController", "NSResponder", 64, m_NSWindowController },
    { "NSDocument", "NSObject", 64, m_NSDocument },
    { "NSDocumentController", "NSObject", 32, m_NSDocumentController },
    QD_CONTROL_CLASSES
    { NULL }
};

/* categories on Foundation classes */
void qd_appkit_init(qd_t *q)
{
    qd_objc_add_methods(q, C(q, "NSBundle"), m_NSBundle_appkit);
    qd_objc_add_methods(q, C(q, "NSString"), m_NSString_drawing);
    qd_objc_add_methods(q, C(q, "NSView"), m_NSView_tracking);
    qd_objc_add_methods(q, C(q, "NSApplication"), m_NSApplication_more);
    (void)m_none;
    (void)sel_of;
}
