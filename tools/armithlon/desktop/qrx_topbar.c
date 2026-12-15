/* qrx_topbar.c: the desktop's top bar, included into QRXDesktop at the end of qrx_shell.c.
 *
 * One bar for every look (QRX, WIN, MAC, AMI), drawn in the look's colours:
 *  - on the left the QRX brand; a click on it opens the system menu (about, settings, overview);
 *  - then the menus of the program window that was active last (its Intuition menu strip, as on
 *    the Mac), or the desktop's own File / Window / Help menus when it was one of ours;
 *  - on the right a gear that opens the settings (QRXDesktopPrefs: look, wallpaper, pointer).
 * A menu opens over a still image of the screen (a borderless window the size of the screen),
 * so it lies over every window like Intuition's own menus; a choice reaches the program as an
 * ordinary IDCMP_MENUPICK with the FULLMENUNUM code, checkmarks and mutual exclusion done here
 * the way Intuition does them. Programs keep their right mouse button menus and Amiga-key
 * shortcuts as before.
 *
 * Needs from QRXDesktop: g_screen, g_screen_borrowed, g_desktop, g_terminal, g_files,
 * g_files_path, g_screen_width, g_look, fill(), text_at(), outline(), launch_native(),
 * open_filemanager(), qrx_cycle_window(); from qrx_shell.c sh_overview_open(), sh_is_ours(). */

#define TB_MAXM 16
#define TB_MAXI 192
#define TB_ITEM_H 18
#define TB_BAR_H 9
#define TB_GEAR 17

struct tb_item {
    char text[44];
    char key[2];
    UBYTE enabled, checkit, checked, bar;
    WORD sub0, nsub;          /* sub items: tb_i[sub0 .. sub0 + nsub - 1] */
    UWORD code;               /* FULLMENUNUM, or the desktop's own action */
    struct MenuItem *ref, *first;
};
struct tb_menu {
    char title[32];
    UBYTE enabled;
    WORD x0, x1;              /* title in the bar */
    WORD i0, ni;
};
static struct tb_menu tb_m[TB_MAXM];
static struct tb_item tb_i[TB_MAXI];
static int tb_nm, tb_ni;
static struct Window *tb_target;        /* program window whose menus the bar shows */
static struct Menu *tb_strip;           /* its strip when the model was made */
static char tb_shown[TB_MAXM * 32];     /* the titles on screen, to redraw only on change */
static struct MsgPort *tb_reply;
static int tb_pending;                  /* MENUPICK messages not yet replied */

static const char *const tb_gear_mask[TB_GEAR] = {
    ".......###.......",
    ".......###.......",
    "...#...###...#...",
    "..#############..",
    "...###########...",
    "...###########...",
    "...####...####...",
    "######.....######",
    "######.....######",
    "######.....######",
    "...####...####...",
    "...###########...",
    "...###########...",
    "..#############..",
    "...#...###...#...",
    ".......###.......",
    ".......###.......",
};

/* own menus: the system menu under the brand, then File / Window / Help */
enum { TB_ABOUT = 1, TB_SETTINGS, TB_OVERVIEW, TB_DRIVE, TB_TERMINAL, TB_CYCLE, TB_WELCOME, TB_RUN_PREFS };
static const struct { const char *title; struct { const char *text; char key; UWORD act; } it[6]; } tb_own[] = {
    { "QRX",    { { "About QRX OS One", 0, TB_ABOUT }, { "Settings...", ',', TB_SETTINGS }, { "-", 0, 0 },
                  { "Overview", 0, TB_OVERVIEW }, { NULL, 0, 0 } } },
    { "File",   { { "Open QRX Drive", 'D', TB_DRIVE }, { "QRX Terminal", 'T', TB_TERMINAL }, { NULL, 0, 0 } } },
    { "Window", { { "QRX Terminal", 0, TB_TERMINAL }, { "QRX Drive", 0, TB_DRIVE }, { "-", 0, 0 },
                  { "Cycle Windows", 0, TB_CYCLE }, { "Overview", 0, TB_OVERVIEW }, { NULL, 0, 0 } } },
    { "Help",   { { "Welcome", 0, TB_WELCOME }, { "About QRX OS One", 0, TB_ABOUT }, { NULL, 0, 0 } } },
};

static WORD tb_height(void) { return g_look == LOOK_QRX ? 26 : 22; }
static WORD tb_base(void) { return g_look == LOOK_QRX ? 17 : 15; }
static WORD tb_gear_x(void) { return g_screen_width - TB_GEAR - 10; }
static UBYTE tb_bg(void) { return g_look == LOOK_AMIGAOS ? PEN_AMIGA : g_look == LOOK_WINDOWS ? PEN_PANEL : PEN_BAR; }
static UBYTE tb_fg(void) { return g_look == LOOK_AMIGAOS ? PEN_WHITE : g_look == LOOK_WINDOWS ? PEN_TEXT : PEN_BAR_TEXT; }
static UBYTE tb_hi_fg(void) { return g_look == LOOK_QRX ? PEN_BLACK : PEN_WHITE; }
/* the dropdowns: light like the bar on the Mac, the look's panel elsewhere */
static UBYTE tb_menu_bg(void) { return g_look == LOOK_MACOS ? PEN_BAR : PEN_PANEL; }
static UBYTE tb_menu_fg(void) { return g_look == LOOK_MACOS ? PEN_BAR_TEXT : PEN_TEXT; }

static int tb_alive(struct Window *w)
{
    struct Window *x;
    if (!w || !g_screen) return 0;
    for (x = g_screen->FirstWindow; x; x = x->NextWindow) if (x == w) return 1;
    return 0;
}

static void tb_copy(char *d, int n, const char *s)
{
    int i = 0;
    if (s) while (s[i] && i < n - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void tb_take_item(struct tb_item *t, struct MenuItem *it, struct MenuItem *first)
{
    memset(t, 0, sizeof(*t));
    t->ref = it;
    t->first = first;
    t->sub0 = -1;
    t->enabled = (it->Flags & ITEMENABLED) != 0;
    t->checkit = (it->Flags & CHECKIT) != 0;
    t->checked = (it->Flags & CHECKED) != 0;
    if (it->Flags & ITEMTEXT) {
        struct IntuiText *x = (struct IntuiText *)it->ItemFill;
        tb_copy(t->text, sizeof(t->text), x ? (const char *)x->IText : "");
    } else if (it->Height <= 8) {
        t->bar = 1;           /* GadTools' NM_BARLABEL is an image of a line */
    } else {
        tb_copy(t->text, sizeof(t->text), "...");
    }
    if (it->Flags & COMMSEQ) t->key[0] = it->Command;
}

/* the model: from the program's strip (under LockIBase), else the desktop's own menus */
static void tb_build(void)
{
    struct Window *w = tb_target;
    int k;
    tb_nm = tb_ni = 0;
    /* menu 0 is always the system menu under the brand */
    {
        struct tb_menu *m = &tb_m[tb_nm++];
        tb_copy(m->title, sizeof(m->title), tb_own[0].title);
        m->enabled = 1;
        m->i0 = tb_ni;
        m->ni = 0;
        for (k = 0; tb_own[0].it[k].text; k++) {
            struct tb_item *t = &tb_i[tb_ni++];
            memset(t, 0, sizeof(*t));
            t->sub0 = -1;
            tb_copy(t->text, sizeof(t->text), tb_own[0].it[k].text);
            t->bar = t->text[0] == '-';
            t->enabled = 1;
            t->key[0] = tb_own[0].it[k].key;
            t->code = tb_own[0].it[k].act;
            m->ni++;
        }
    }
    if (w) {
        ULONG lock = LockIBase(0);
        if (tb_alive(w) && w->MenuStrip) {
            struct Menu *mu;
            int mi;
            tb_strip = w->MenuStrip;
            for (mu = w->MenuStrip, mi = 0; mu && tb_nm < TB_MAXM && mi < 32; mu = mu->NextMenu, mi++) {
                struct tb_menu *m = &tb_m[tb_nm++];
                struct MenuItem *it;
                int ii;
                tb_copy(m->title, sizeof(m->title), (const char *)mu->MenuName);
                m->enabled = (mu->Flags & MENUENABLED) != 0;
                m->i0 = tb_ni;
                m->ni = 0;
                for (it = mu->FirstItem, ii = 0; it && ii < 64 && tb_ni < TB_MAXI; it = it->NextItem, ii++) {
                    tb_take_item(&tb_i[tb_ni], it, mu->FirstItem);
                    tb_i[tb_ni].code = FULLMENUNUM(mi, ii, NOSUB);
                    tb_ni++;
                    m->ni++;
                }
            }
            /* sub items after all items, so each menu's items stay together */
            for (k = 1; k < tb_nm; k++) {
                int j;
                for (j = 0; j < tb_m[k].ni; j++) {
                    struct tb_item *t = &tb_i[tb_m[k].i0 + j];
                    struct MenuItem *s;
                    int si;
                    if (!t->ref->SubItem) continue;
                    t->sub0 = tb_ni;
                    for (s = t->ref->SubItem, si = 0; s && si < 32 && tb_ni < TB_MAXI; s = s->NextItem, si++) {
                        tb_take_item(&tb_i[tb_ni], s, t->ref->SubItem);
                        tb_i[tb_ni].code = FULLMENUNUM(k - 1, j, si);
                        tb_ni++;
                        t->nsub++;
                    }
                }
            }
        } else {
            tb_target = NULL;
        }
        UnlockIBase(lock);
    }
    if (!tb_target) {
        tb_strip = NULL;
        for (k = 1; k < (int)(sizeof(tb_own) / sizeof(tb_own[0])) && tb_nm < TB_MAXM; k++) {
            struct tb_menu *m = &tb_m[tb_nm++];
            int j;
            tb_copy(m->title, sizeof(m->title), tb_own[k].title);
            m->enabled = 1;
            m->i0 = tb_ni;
            m->ni = 0;
            for (j = 0; tb_own[k].it[j].text; j++) {
                struct tb_item *t = &tb_i[tb_ni++];
                memset(t, 0, sizeof(*t));
                t->sub0 = -1;
                tb_copy(t->text, sizeof(t->text), tb_own[k].it[j].text);
                t->bar = t->text[0] == '-';
                t->enabled = 1;
                t->key[0] = tb_own[k].it[j].key;
                t->code = tb_own[k].it[j].act;
                m->ni++;
            }
        }
    }
}

static WORD tb_brand_end(void)
{
    return g_look == LOOK_QRX ? 108 : g_look == LOOK_AMIGAOS ? 126 : g_look == LOOK_WINDOWS ? 102 : 46;
}

static WORD tb_brand(struct RastPort *rp, WORD y)
{
    if (g_look == LOOK_QRX) {
        text_at(rp, PEN_ACCENT, 10, y, "QRX");
        text_at(rp, tb_fg(), 39, y, "OS ONE");
        return 108;
    }
    if (g_look == LOOK_AMIGAOS) {
        text_at(rp, tb_fg(), 10, y, "QRX Workbench");
        return 126;
    }
    if (g_look == LOOK_WINDOWS) {
        text_at(rp, tb_fg(), 10, y, "QRX OS One");
        return 102;
    }
    text_at(rp, tb_fg(), 10, y, "QRX");
    return 46;
}

static void tb_gear(struct RastPort *rp, WORD x, WORD y, UBYTE pen)
{
    int r, c;
    SetAPen(rp, qrx_pen(pen));
    for (r = 0; r < TB_GEAR; r++)
        for (c = 0; c < TB_GEAR; c++)
            if (tb_gear_mask[r][c] == '#') {
                int e = c;
                while (e + 1 < TB_GEAR && tb_gear_mask[r][e + 1] == '#') e++;
                RectFill(rp, x + c, y + r, x + e, y + r);
                c = e;
            }
}

/* the bar itself; hot: the menu drawn as open (-1: none) */
static void tb_draw_bar(struct RastPort *rp, int hot)
{
    WORD h = tb_height(), y = tb_base(), x;
    int k;
    fill(rp, tb_bg(), 0, 0, g_screen_width - 1, h - 1);
    if (g_look == LOOK_QRX) outline(rp, PEN_DARK, 0, 0, g_screen_width - 1, h - 1);
    else fill(rp, g_look == LOOK_AMIGAOS ? PEN_BLACK : PEN_EDGE, 0, h - 1, g_screen_width - 1, h - 1);
    tb_m[0].x0 = 0;
    tb_m[0].x1 = tb_brand_end() - 10;
    if (hot == 0) fill(rp, PEN_ACCENT, 4, 2, tb_m[0].x1, h - 3);
    x = tb_brand(rp, y);
    for (k = 1; k < tb_nm; k++) {
        WORD w = (WORD)TextLength(rp, (STRPTR)tb_m[k].title, strlen(tb_m[k].title));
        if (x + w + 16 > tb_gear_x() - 8) { tb_m[k].x0 = tb_m[k].x1 = -1; continue; }
        tb_m[k].x0 = x - 6;
        tb_m[k].x1 = x + w + 6;
        if (k == hot) fill(rp, PEN_ACCENT, tb_m[k].x0, 2, tb_m[k].x1, h - 3);
        text_at(rp, k == hot ? tb_hi_fg() : tb_m[k].enabled ? tb_fg() : PEN_MUTED, x, y, tb_m[k].title);
        x += w + 16;
    }
    tb_gear(rp, tb_gear_x(), (h - TB_GEAR) / 2, tb_fg());
}

/* QRXDesktop's draw_*_desktop() call this (it was the look switcher) */
/* the bar is drawn off-screen and blitted in one go: a redraw (another program's menus after a
 * click) does not show the cleared bar in between */
static struct BitMap *tb_bbm;
static struct RastPort tb_brp;
static WORD tb_bw, tb_bh;
static struct RastPort *tb_buf(struct RastPort *dst, WORD w, WORD h)
{
    if (tb_bbm && (tb_bw != w || tb_bh != h)) { WaitBlit(); FreeBitMap(tb_bbm); tb_bbm = NULL; }
    if (!tb_bbm) {
        tb_bbm = AllocBitMap(w, h, GetBitMapAttr(dst->BitMap, BMA_DEPTH), 0, dst->BitMap);
        if (!tb_bbm) return dst;
        tb_bw = w; tb_bh = h;
        InitRastPort(&tb_brp);
        tb_brp.BitMap = tb_bbm;
    }
    SetFont(&tb_brp, dst->Font);
    return &tb_brp;
}

static void qrx_topbar_draw(struct RastPort *rp)
{
    int k, n = 0;
    struct RastPort *b;
    tb_build();
    b = tb_buf(rp, g_screen_width, tb_height());
    tb_draw_bar(b, -1);
    if (b != rp) BltBitMapRastPort(b->BitMap, 0, 0, rp, 0, 0, g_screen_width, tb_height(), 0xC0);
    for (k = 1; k < tb_nm && n < (int)sizeof(tb_shown) - 34; k++) {
        tb_copy(tb_shown + n, 32, tb_m[k].title);
        n += strlen(tb_m[k].title);
        tb_shown[n++] = '|';
    }
    tb_shown[n] = 0;
}

/* the dropdown geometry of menu mi (and of the sub items of item si, when si >= 0) */
static void tb_panel(int i0, int ni, WORD x, WORD y, WORD *w, WORD *h, struct RastPort *rp)
{
    int k;
    WORD mw = 120, mh = 6;
    for (k = 0; k < ni; k++) {
        struct tb_item *t = &tb_i[i0 + k];
        WORD tw = t->bar ? 0 : (WORD)TextLength(rp, (STRPTR)t->text, strlen(t->text)) + 44;
        if (t->key[0]) tw += 40;
        if (t->nsub) tw += 16;
        if (tw > mw) mw = tw;
        mh += t->bar ? TB_BAR_H : TB_ITEM_H;
    }
    (void)x; (void)y;
    *w = mw;
    *h = mh;
}

static void tb_draw_panel(struct RastPort *rp, int i0, int ni, WORD x, WORD y, WORD w, WORD h, int hover)
{
    int k;
    WORD iy = y + 3;
    fill(rp, tb_menu_bg(), x, y, x + w - 1, y + h - 1);
    outline(rp, PEN_EDGE, x, y, x + w - 1, y + h - 1);
    for (k = 0; k < ni; k++) {
        struct tb_item *t = &tb_i[i0 + k];
        if (t->bar) {
            fill(rp, PEN_EDGE, x + 6, iy + TB_BAR_H / 2, x + w - 7, iy + TB_BAR_H / 2);
            iy += TB_BAR_H;
            continue;
        }
        {
            UBYTE fg = !t->enabled ? PEN_MUTED : tb_menu_fg();
            if (k == hover && t->enabled) {
                fill(rp, PEN_ACCENT, x + 2, iy, x + w - 3, iy + TB_ITEM_H - 1);
                fg = tb_hi_fg();
            }
            if (t->checkit && t->checked) {
                SetAPen(rp, qrx_pen(fg));
                Move(rp, x + 7, iy + 9); Draw(rp, x + 10, iy + 12); Draw(rp, x + 16, iy + 5);
                Move(rp, x + 7, iy + 10); Draw(rp, x + 10, iy + 13); Draw(rp, x + 16, iy + 6);
            }
            text_at(rp, fg, x + 22, iy + 13, t->text);
            if (t->key[0]) {
                char k2[4];
                k2[0] = 'A'; k2[1] = '-'; k2[2] = t->key[0]; k2[3] = 0;
                text_at(rp, fg, x + w - (t->nsub ? 56 : 40), iy + 13, k2);
            }
            if (t->nsub) text_at(rp, fg, x + w - 14, iy + 13, ">");
        }
        iy += TB_ITEM_H;
    }
}

/* index (0..ni-1) of the item at py in a panel at y, -1 when none */
static int tb_item_at(int i0, int ni, WORD y, WORD py)
{
    int k;
    WORD iy = y + 3;
    for (k = 0; k < ni; k++) {
        WORD ih = tb_i[i0 + k].bar ? TB_BAR_H : TB_ITEM_H;
        if (py >= iy && py < iy + ih) return tb_i[i0 + k].bar ? -1 : k;
        iy += ih;
    }
    return -1;
}
static WORD tb_item_y(int i0, int k, WORD y)
{
    int j;
    WORD iy = y + 3;
    for (j = 0; j < k; j++) iy += tb_i[i0 + j].bar ? TB_BAR_H : TB_ITEM_H;
    return iy;
}

static int tb_menu_at(WORD x)
{
    int k;
    for (k = 0; k < tb_nm; k++) if (tb_m[k].x1 > 0 && x >= tb_m[k].x0 && x <= tb_m[k].x1) return k;
    return -1;
}

static void tb_open_settings(void)
{
    static const char *const prefs[] = { "C:QRXDesktopPrefs", "QRX:C/QRXDesktopPrefs", "SYS:QRX/C/QRXDesktopPrefs" };
    struct Window *x, *open = NULL;
    ULONG lock;
    int k;
    /* already open: to the front */
    lock = LockIBase(0);
    for (x = g_screen ? g_screen->FirstWindow : NULL; x; x = x->NextWindow)
        if (x->Title && !strcmp((const char *)x->Title, "QRX Settings")) { open = x; break; }
    UnlockIBase(lock);
    if (open) { WindowToFront(open); ActivateWindow(open); return; }
    for (k = 0; k < 3; k++) {
        BPTR l = Lock((STRPTR)prefs[k], ACCESS_READ);
        if (l) { UnLock(l); launch_native(prefs[k]); return; }
    }
    launch_native("QRX:C/QRXSettings");
}

static void tb_own_action(UWORD act)
{
    BPTR l;
    switch (act) {
    case TB_ABOUT:
        l = Lock((STRPTR)"C:QRXInfo", ACCESS_READ);
        if (l) { UnLock(l); launch_native("C:QRXInfo"); }
        else launch_native("QRX:C/QRXWelcome");
        break;
    case TB_SETTINGS: tb_open_settings(); break;
    case TB_OVERVIEW: sh_overview_open(); break;
    case TB_DRIVE: open_filemanager(g_files_path); break;
    case TB_TERMINAL:
        if (g_terminal) { ShowWindow(g_terminal, WINDOW_FRONTMOST); WindowToFront(g_terminal); ActivateWindow(g_terminal); }
        break;
    case TB_CYCLE: qrx_cycle_window(); break;
    case TB_WELCOME: launch_native("QRX:C/QRXWelcome"); break;
    }
}

/* the choice goes to the program as Intuition would send it */
static void tb_pick(struct tb_item *t)
{
    struct ExtIntuiMessage *im;
    struct Window *w = tb_target;
    ULONG lock;
    if (!tb_reply) tb_reply = CreateMsgPort();
    if (!tb_reply) return;
    im = (struct ExtIntuiMessage *)AllocVec(sizeof(*im), MEMF_PUBLIC | MEMF_CLEAR);
    if (!im) return;
    lock = LockIBase(0);
    if (!tb_alive(w) || !w->UserPort || !(w->IDCMPFlags & IDCMP_MENUPICK) || w->MenuStrip != tb_strip) {
        UnlockIBase(lock);
        FreeVec(im);
        return;
    }
    if (t->checkit) {
        struct MenuItem *it = t->ref, *o;
        int k;
        if (it->Flags & MENUTOGGLE) it->Flags ^= CHECKED;
        else it->Flags |= CHECKED;
        if (it->MutualExclude)
            for (o = t->first, k = 0; o && k < 32; o = o->NextItem, k++)
                if (o != it && (it->MutualExclude & (1UL << k))) o->Flags &= ~CHECKED;
    }
    t->ref->NextSelect = MENUNULL;
    im->eim_IntuiMessage.ExecMessage.mn_Node.ln_Type = NT_MESSAGE;
    im->eim_IntuiMessage.ExecMessage.mn_ReplyPort = tb_reply;
    im->eim_IntuiMessage.ExecMessage.mn_Length = sizeof(struct ExtIntuiMessage);
    im->eim_IntuiMessage.Class = IDCMP_MENUPICK;
    im->eim_IntuiMessage.Code = t->code;
    im->eim_IntuiMessage.IDCMPWindow = w;
    im->eim_IntuiMessage.MouseX = w->MouseX;
    im->eim_IntuiMessage.MouseY = w->MouseY;
    CurrentTime(&im->eim_IntuiMessage.Seconds, &im->eim_IntuiMessage.Micros);
    PutMsg(w->UserPort, &im->eim_IntuiMessage.ExecMessage);
    tb_pending++;
    UnlockIBase(lock);
    WindowToFront(w);
    ActivateWindow(w);
}

static void tb_reap(void)
{
    struct Message *m;
    if (!tb_reply) return;
    while ((m = GetMsg(tb_reply)) != NULL) { FreeVec(m); tb_pending--; }
}

/* a menu over a still image of the screen, until a choice or a click elsewhere */
static void tb_run(int cur)
{
    struct Screen *s = g_screen;
    struct BitMap *still, *work;
    struct Window *w;
    struct RastPort *rp, wrp, *dp;
    WORD W, H, bh = tb_height();
    WORD px = 0, py = bh, pw = 0, ph = 0, sx = 0, sy = 0, sw = 0, sh = 0;
    int hover = -1, shover = -1, sub = -1, run = 1, armed = 1, redraw = 1;
    struct tb_item *chosen = NULL;
    WORD dirty[2][4], old[2][4];
    int ndirty = 0, nold, k;

    if (!s || cur < 0 || cur >= tb_nm) return;
    W = s->Width;
    H = s->Height;
    still = AllocBitMap(W, H, GetBitMapAttr(s->RastPort.BitMap, BMA_DEPTH), 0, s->RastPort.BitMap);
    if (!still) return;
    BltBitMap(s->RastPort.BitMap, 0, 0, still, 0, 0, W, H, 0xC0, 0xFF, NULL);
    w = OpenWindowTags(NULL, g_screen_borrowed ? WA_PubScreen : WA_CustomScreen, (IPTR)s,
                       WA_Left, 0, WA_Top, 0, WA_Width, W, WA_Height, H,
                       WA_Flags, WFLG_BORDERLESS | WFLG_ACTIVATE | WFLG_RMBTRAP | WFLG_REPORTMOUSE |
                                 WFLG_SIMPLE_REFRESH | WFLG_NOCAREREFRESH,
                       WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_INACTIVEWINDOW | IDCMP_RAWKEY,
                       TAG_DONE);
    if (!w) { FreeBitMap(still); return; }
    tb_overlay = w;
    rp = w->RPort;
    BltBitMapRastPort(still, 0, 0, rp, 0, 0, W, H, 0xC0);
    /* each change is drawn into "work" (the still image plus bar and panels) and only the changed
     * rectangles go to the screen: hovering through the menus does not flicker */
    work = AllocBitMap(W, H, GetBitMapAttr(s->RastPort.BitMap, BMA_DEPTH), 0, s->RastPort.BitMap);
    dp = rp;
    if (work) {
        BltBitMap(still, 0, 0, work, 0, 0, W, H, 0xC0, 0xFF, NULL);
        InitRastPort(&wrp);
        wrp.BitMap = work;
        SetFont(&wrp, rp->Font);
        dp = &wrp;
    }

    while (run) {
        struct IntuiMessage *m;
        if (redraw) {
            for (k = 0; k < ndirty; k++) {
                if (work) BltBitMap(still, dirty[k][0], dirty[k][1], work, dirty[k][0], dirty[k][1], dirty[k][2], dirty[k][3], 0xC0, 0xFF, NULL);
                else BltBitMapRastPort(still, dirty[k][0], dirty[k][1], rp, dirty[k][0], dirty[k][1], dirty[k][2], dirty[k][3], 0xC0);
                old[k][0] = dirty[k][0]; old[k][1] = dirty[k][1]; old[k][2] = dirty[k][2]; old[k][3] = dirty[k][3];
            }
            nold = ndirty;
            ndirty = 0;
            tb_draw_bar(dp, cur);
            tb_panel(tb_m[cur].i0, tb_m[cur].ni, 0, 0, &pw, &ph, dp);
            px = tb_m[cur].x0;
            if (px + pw > W - 2) px = W - 2 - pw;
            if (px < 0) px = 0;
            py = bh;
            tb_draw_panel(dp, tb_m[cur].i0, tb_m[cur].ni, px, py, pw, ph, hover);
            dirty[ndirty][0] = px; dirty[ndirty][1] = py; dirty[ndirty][2] = pw; dirty[ndirty][3] = ph; ndirty++;
            sw = sh = 0;
            if (hover >= 0 && tb_i[tb_m[cur].i0 + hover].nsub && tb_i[tb_m[cur].i0 + hover].enabled) {
                struct tb_item *t = &tb_i[tb_m[cur].i0 + hover];
                sub = hover;
                tb_panel(t->sub0, t->nsub, 0, 0, &sw, &sh, dp);
                sx = px + pw - 4;
                if (sx + sw > W - 2) sx = px - sw + 4;
                if (sx < 0) sx = 0;
                sy = tb_item_y(tb_m[cur].i0, hover, py) - 3;
                if (sy + sh > H - 2) sy = H - 2 - sh;
                tb_draw_panel(dp, t->sub0, t->nsub, sx, sy, sw, sh, shover);
                dirty[ndirty][0] = sx; dirty[ndirty][1] = sy; dirty[ndirty][2] = sw; dirty[ndirty][3] = sh; ndirty++;
            } else {
                sub = -1;
            }
            if (work) {
                BltBitMapRastPort(work, 0, 0, rp, 0, 0, W, bh, 0xC0);
                for (k = 0; k < nold; k++)
                    BltBitMapRastPort(work, old[k][0], old[k][1], rp, old[k][0], old[k][1], old[k][2], old[k][3], 0xC0);
                for (k = 0; k < ndirty; k++)
                    BltBitMapRastPort(work, dirty[k][0], dirty[k][1], rp, dirty[k][0], dirty[k][1], dirty[k][2], dirty[k][3], 0xC0);
            }
            redraw = 0;
        }
        WaitPort(w->UserPort);
        while ((m = (struct IntuiMessage *)GetMsg(w->UserPort)) != NULL) {
            ULONG c = m->Class;
            UWORD code = m->Code;
            WORD x = m->MouseX, y = m->MouseY;
            ReplyMsg((struct Message *)m);
            if (!run) continue;
            if (c == IDCMP_INACTIVEWINDOW) { run = 0; continue; }
            if (c == IDCMP_RAWKEY && code == 0x45) { run = 0; continue; }
            if (c == IDCMP_MOUSEMOVE || c == IDCMP_MOUSEBUTTONS) {
                int nh = -1, ns = -1, nc = cur;
                if (y < bh) {
                    int k = tb_menu_at(x);
                    if (k >= 0) nc = k;
                } else if (sw && x >= sx && x < sx + sw && y >= sy && y < sy + sh) {
                    nh = sub;
                    ns = tb_item_at(tb_i[tb_m[cur].i0 + sub].sub0, tb_i[tb_m[cur].i0 + sub].nsub, sy, y);
                } else if (x >= px && x < px + pw && y >= py && y < py + ph) {
                    nh = tb_item_at(tb_m[cur].i0, tb_m[cur].ni, py, y);
                } else if (sub >= 0) {
                    nh = hover;   /* between the panels: keep the sub menu */
                }
                /* moving along the bar opens the menu under the pointer (no click needed); the
                 * change must be seen before cur takes the new menu, or nothing is redrawn */
                if (nc != cur) { cur = nc; nh = -1; ns = -1; redraw = 1; }
                if (nh != hover || ns != shover) redraw = 1;
                if (nh != hover) ns = -1;
                hover = nh;
                shover = ns;
                if (c == IDCMP_MOUSEBUTTONS && (code == SELECTDOWN || (code == SELECTUP && armed))) {
                    struct tb_item *t = NULL;
                    if (hover >= 0) {
                        t = &tb_i[tb_m[cur].i0 + hover];
                        if (shover >= 0 && t->nsub) t = &tb_i[t->sub0 + shover];
                        else if (t->nsub) t = NULL;
                    }
                    if (t && t->enabled && !t->bar && tb_m[cur].enabled) { chosen = t; run = 0; }
                    else if (code == SELECTDOWN && y < bh && x >= tb_gear_x() - 4) { run = 0; tb_open_settings(); }
                    else if (code == SELECTDOWN && y < bh && tb_menu_at(x) < 0) run = 0;
                    else if (code == SELECTDOWN && y >= bh && hover < 0) run = 0;
                }
                if (c == IDCMP_MOUSEBUTTONS && code == SELECTUP) armed = 0;
            }
        }
    }
    tb_overlay = NULL;
    CloseWindow(w);
    WaitBlit();
    FreeBitMap(still);
    if (work) FreeBitMap(work);
    if (chosen) {
        int own = (tb_target == NULL) || (chosen >= &tb_i[tb_m[0].i0] && chosen < &tb_i[tb_m[0].i0 + tb_m[0].ni]);
        if (own) tb_own_action(chosen->code);
        else tb_pick(chosen);
    }
}

/* SELECTDOWN on the desktop window: 1 when it was in the bar */
static int qrx_topbar_click(WORD x, WORD y)
{
    int k;
    if (y >= tb_height()) return 0;
    if (x >= tb_gear_x() - 4) { tb_open_settings(); return 1; }
    tb_build();
    k = tb_menu_at(x);
    if (k >= 0) tb_run(k);
    if (g_desktop) qrx_topbar_draw(g_desktop->RPort);
    return 1;
}

/* every quarter second (the shell's timer): which program's menus the bar shows */
static void qrx_topbar_tick(void)
{
    struct Window *a = IntuitionBase->ActiveWindow;
    int k, n = 0;
    char now[sizeof(tb_shown)];
    tb_reap();
    if (!g_desktop) return;
    if (a && a != g_desktop && tb_alive(a)) {
        /* our own windows (terminal, drive, the shell's panels) show the desktop's menus */
        if (a == g_terminal || a == g_files || sh_is_ours(a) || !a->MenuStrip) tb_target = NULL;
        else tb_target = a;
    } else if (tb_target && !tb_alive(tb_target)) {
        tb_target = NULL;
    }
    tb_build();
    for (k = 1; k < tb_nm && n < (int)sizeof(now) - 34; k++) {
        tb_copy(now + n, 32, tb_m[k].title);
        n += strlen(tb_m[k].title);
        now[n++] = '|';
    }
    now[n] = 0;
    if (strcmp(now, tb_shown)) qrx_topbar_draw(g_desktop->RPort);
}

static void qrx_topbar_close(void)
{
    if (!tb_reply) return;
    /* programs that still hold a pick: wait a little for them, then leave the port */
    {
        int tries = 50;
        while (tb_pending > 0 && tries--) { tb_reap(); if (tb_pending > 0) Delay(2); }
    }
    if (tb_pending <= 0) { DeleteMsgPort(tb_reply); tb_reply = NULL; }
}
