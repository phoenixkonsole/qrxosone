/* qrx_shell.c: the desktop's shell, included into QRXDesktop by build-desktop.py.
 *
 *  - The taskbar: a borderless bar along the bottom, in the manner of polybar. On the left the QRX
 *    home button and the overview button, then one button per window, on the right modules for
 *    the load of each core, memory, network, the sound and the clock. Pointing at a window button shows a
 *    preview of the window above it. The bar comes to the front when the pointer touches the
 *    bottom edge of the screen.
 *  - The mixer: the sound module opens a panel with the volume, mute and the output (automatic,
 *    HDMI, the 3.5 mm jack), set on the host (door service 11, netctl audio-...; on the Pi qrx-audio).
 *    Without a host that answers (QRX OS One on the Mac) the module is not shown.
 *  - The home menu: pinned apps in a grid, typing filters them, power at the bottom; flat, centred
 *    over the bar as in Windows 11.
 *  - The overview: every window scaled into a grid (like Exposé); a click brings one to the
 *    front. From the bar's button, or with the pointer in the top left corner of the screen.
 *  - Wallpapers from pictures: PNG, BMP and PPM decoded here, other formats through datatypes
 *    where there are any; the picture is fitted to the screen and stored as a .qrxwp file.
 *
 * Needs from QRXDesktop: g_screen, g_desktop, g_terminal, g_files, g_screen_width/height,
 * g_wallpaper, g_files_path, launch_native(), open_filemanager(), redraw_desktop(),
 * save_preferences(), qrx_wallpaper_forget(). The windows of the shell have their own ports; the
 * desktop's loop waits on qrx_shell_sigmask() and calls qrx_shell_handle(). */
#include <devices/timer.h>
#include <datatypes/datatypes.h>
#include <datatypes/pictureclass.h>
#include <proto/datatypes.h>
#include <graphics/scale.h>
#include <graphics/layers.h>
#include <graphics/clip.h>

#define SH_BAR_H 40
#define SH_MENU_W 576
#define SH_MENU_H 470
#define SH_PEEK_W 248
#define SH_PEEK_H 176
#define SH_MAXWIN 24

/* flat colours */
#define SH_BG       0xFF0F172Au
#define SH_BAR      0xF0111827u
#define SH_PANEL    0xFF1E293Bu
#define SH_PANEL2   0xFF273449u
#define SH_HOVER    0xFF334155u
#define SH_TEXT     0xFFE2E8F0u
#define SH_DIM      0xFF94A3B8u
#define SH_ACCENT   0xFF3B82F6u
#define SH_ACCENT2  0xFF60A5FAu
#define SH_GOOD     0xFF22C55Eu
#define SH_WARN     0xFFF59E0Bu
#define SH_BAD      0xFFEF4444u
#define SH_TRACK    0xFF334155u

static struct Window *sh_bar, *sh_menu, *sh_peek, *sh_expo, *sh_mix;
static struct Window *tb_overlay;      /* qrx_topbar.c: an open menu */
static void qrx_topbar_tick(void);
static void qrx_topbar_close(void);
static void qrx_wb_register(void);
static void qrx_wb_unregister(void);
static ULONG qrx_wb_sigmask(void);
static void qrx_wb_handle(void);
static struct MsgPort *sh_tport;
static struct timerequest *sh_treq;
static int sh_timer_open, sh_timer_busy;
struct Library *DataTypesBase;
static int sh_rescreen_note;      /* other windows keep the screen from following the host window */

/* ---------------------------------------------------------------- pens */
static struct { ULONG argb; LONG pen; } sh_pens[48];
static int sh_npens;
static LONG sh_pen(ULONG argb)
{
    int i;
    ULONG r, g, b;
    LONG pen;
    for (i = 0; i < sh_npens; i++) if (sh_pens[i].argb == argb) return sh_pens[i].pen;
    r = (argb >> 16) & 0xFF; g = (argb >> 8) & 0xFF; b = argb & 0xFF;
    pen = ObtainBestPen(g_screen->ViewPort.ColorMap, r * 0x01010101UL, g * 0x01010101UL, b * 0x01010101UL,
                        OBP_Precision, PRECISION_EXACT, TAG_DONE);
    if (pen < 0) pen = 1;
    if (sh_npens < 48) { sh_pens[sh_npens].argb = argb; sh_pens[sh_npens].pen = pen; sh_npens++; }
    return pen;
}
static void sh_release_pens(void)
{
    int i;
    for (i = 0; i < sh_npens; i++) ReleasePen(g_screen->ViewPort.ColorMap, sh_pens[i].pen);
    sh_npens = 0;
}
static void sh_fill(struct RastPort *rp, int x, int y, int w, int h, ULONG c)
{
    if (w <= 0 || h <= 0) return;
    SetAPen(rp, sh_pen(c));
    RectFill(rp, x, y, x + w - 1, y + h - 1);
}
/* a rectangle with its corners cut, the flat look's "rounded" box */
static void sh_round(struct RastPort *rp, int x, int y, int w, int h, ULONG c)
{
    if (w < 6 || h < 6) { sh_fill(rp, x, y, w, h, c); return; }
    sh_fill(rp, x + 2, y, w - 4, h, c);
    sh_fill(rp, x, y + 2, 2, h - 4, c);
    sh_fill(rp, x + w - 2, y + 2, 2, h - 4, c);
    sh_fill(rp, x + 1, y + 1, 1, h - 2, c);
    sh_fill(rp, x + w - 2, y + 1, 1, h - 2, c);
}
static void sh_text(struct RastPort *rp, int x, int y, ULONG c, const char *s, int max)
{
    int n = (int)strlen(s);
    if (max > 0) {
        while (n > 0 && TextLength(rp, (STRPTR)s, n) > max) n--;
    }
    SetAPen(rp, sh_pen(c));
    SetDrMd(rp, JAM1);
    Move(rp, x, y + rp->TxBaseline);
    Text(rp, (STRPTR)s, n);
}
static int sh_textw(struct RastPort *rp, const char *s) { return TextLength(rp, (STRPTR)s, strlen(s)); }
static void sh_text_c(struct RastPort *rp, int cx, int y, ULONG c, const char *s, int max)
{
    int w = sh_textw(rp, s);
    if (max > 0 && w > max) w = max;
    sh_text(rp, cx - w / 2, y, c, s, max);
}

/* Off-screen drawing: the panels draw a whole frame (background first) into a bitmap of their own,
 * then one blit puts it into the window, so a redraw (a click, the RAM figure of the bar every
 * quarter second) never shows the cleared background in between: no flicker. A few bitmaps are
 * kept, keyed by window and size; the oldest is freed when another window needs one. */
#define SH_NDB 6
static struct sh_db { struct Window *w; struct BitMap *bm; WORD bw, bh; ULONG used; struct RastPort rp; } sh_db[SH_NDB];
static ULONG sh_db_clock;
static struct RastPort *sh_db_begin(struct Window *w)
{
    int i, slot = -1;
    WORD bw = w->Width, bh = w->Height;
    for (i = 0; i < SH_NDB; i++) if (sh_db[i].w == w && sh_db[i].bm) { slot = i; break; }
    if (slot >= 0 && (sh_db[slot].bw != bw || sh_db[slot].bh != bh)) {
        WaitBlit(); FreeBitMap(sh_db[slot].bm); sh_db[slot].bm = NULL;
    }
    if (slot < 0) {
        for (i = 0; i < SH_NDB; i++) if (!sh_db[i].bm) { slot = i; break; }
        if (slot < 0) {
            slot = 0;
            for (i = 1; i < SH_NDB; i++) if (sh_db[i].used < sh_db[slot].used) slot = i;
            WaitBlit(); FreeBitMap(sh_db[slot].bm); sh_db[slot].bm = NULL;
        }
    }
    if (!sh_db[slot].bm) {
        sh_db[slot].bm = AllocBitMap(bw, bh, GetBitMapAttr(w->RPort->BitMap, BMA_DEPTH), 0, w->RPort->BitMap);
        if (!sh_db[slot].bm) { sh_db[slot].w = NULL; return w->RPort; }
        sh_db[slot].w = w; sh_db[slot].bw = bw; sh_db[slot].bh = bh;
        InitRastPort(&sh_db[slot].rp);
        sh_db[slot].rp.BitMap = sh_db[slot].bm;
    }
    sh_db[slot].used = ++sh_db_clock;
    SetFont(&sh_db[slot].rp, w->RPort->Font);
    return &sh_db[slot].rp;
}
static void sh_db_end(struct Window *w, struct RastPort *rp)
{
    if (rp != w->RPort) BltBitMapRastPort(rp->BitMap, 0, 0, w->RPort, 0, 0, w->Width, w->Height, 0xC0);
}
/* a closed window's bitmap goes at once (a new window may get the same address) */
static void sh_db_forget(struct Window *w)
{
    int i;
    for (i = 0; i < SH_NDB; i++)
        if (sh_db[i].w == w && sh_db[i].bm) { WaitBlit(); FreeBitMap(sh_db[i].bm); sh_db[i].bm = NULL; sh_db[i].w = NULL; }
}

/* ---------------------------------------------------------------- the machine */
#define SH_BOARD_Q(off) (*(volatile UQUAD *)(0xFFFFFFFF00000000UL + (off)))
#define SH_BOARD_L(off) (*(volatile ULONG *)(0xFFFFFFFF00000000UL + (off)))
static int sh_board = -1;
static unsigned sh_cores = 1;
static UQUAD sh_idle_prev[8], sh_t_prev;
static int sh_load[8];
static void sh_sample(void)
{
#if defined(__m68k64__)
    unsigned i;
    UQUAD t;
    if (sh_board < 0) {
        sh_board = SH_BOARD_Q(0) == 0x5152584543363442UL;
        if (sh_board) { sh_cores = SH_BOARD_L(0x31C); if (!sh_cores || sh_cores > 8) sh_cores = 1; }
    }
    if (!sh_board) return;
    t = SH_BOARD_Q(0x368);
    for (i = 0; i < sh_cores; i++) {
        UQUAD idle = SH_BOARD_Q(0x320 + i * 8);
        if (sh_t_prev && t > sh_t_prev) {
            int l = 100 - (int)((idle - sh_idle_prev[i]) * 100 / (t - sh_t_prev));
            sh_load[i] = l < 0 ? 0 : l > 100 ? 100 : l;
        }
        sh_idle_prev[i] = idle;
    }
    sh_t_prev = t;
#else
    sh_board = 0;
#endif
}
static int sh_mem_pct(void)
{
    IPTR freem = AvailMem(MEMF_ANY), tot = AvailMem(MEMF_ANY | MEMF_TOTAL);
    if (!tot) return 0;
    return (int)(100 - (ULONG)((UQUAD)freem * 100 / tot));
}
/* The engine's network: 0 direct, 1 Tor, 2 WireGuard, 3 offline, -1 unknown; *up while traffic flows */
static int sh_net_state(int *up)
{
    static ULONG q[32] __attribute__((aligned(16)));
    memset(q, 0, sizeof q);
    q[0] = 4; q[3] = 22;                       /* network service, QRX_NET_STATUS */
#if defined(__m68k64__)
    if (sh_board < 0) sh_sample();
    if (!sh_board) return -1;
    *(volatile UQUAD *)0xFFFFFFFF00000400UL = (UQUAD)(IPTR)q;
#else
    if (*(volatile ULONG *)0xFF000880UL != 0x51383644UL) return -1;
    *(volatile ULONG *)0xFF00088CUL = (ULONG)(IPTR)q;
#endif
    __asm__ volatile("" ::: "memory");            /* the host wrote q */
    if (q[12] == 0xFFFFFFFFUL) return -1;
    *up = (int)q[15];
    return (int)q[14];
}

/* ---------------------------------------------------------------- users and the encrypted HOME:
 * The engine's vault (host call service 9, qrx_vault.c) keeps the users and their home images on
 * the Mac, AES-256-XTS encrypted; the first user is the admin. Before the desktop starts the shell
 * asks for a login (or, on the first start, for the admin account), then mounts the user's volume
 * (qrxdisk.device unit 1) as HOME: and formats it the first time. Only QRX OS One 64 has unit 1. */
#include <libraries/expansion.h>
#include <dos/filehandler.h>
#include <resources/filesysres.h>
#include <proto/expansion.h>
#define SH_V_STATUS 1
#define SH_V_LIST 2
#define SH_V_CREATE_START 11
#define SH_V_CREATE_POLL 12
#define SH_V_LOGIN 4
#define SH_V_LOGOUT 5
#define SH_V_READ 6
#define SH_V_PASSWD 8
#define SH_V_RESET 9
#define SH_V_DELETE 10
static ULONG sh_vq[32] __attribute__((aligned(16)));
static char sh_vtext[512];
static char sh_user[32];
static int sh_user_admin;
/* a[8] of the call; a[9] in *err; -1 without the service */
static LONG sh_vault(ULONG op, const char *text, ULONG a0, ULONG buf, ULONG len, ULONG *err)
{
#if defined(__m68k64__)
    if (sh_board < 0) sh_sample();
    if (!sh_board) return -1;
    memset(sh_vq, 0, sizeof sh_vq);
    sh_vq[0] = 9; sh_vq[3] = op; sh_vq[4] = a0;
    if (text) {
        strncpy(sh_vtext, text, sizeof sh_vtext - 1);
        sh_vtext[sizeof sh_vtext - 1] = 0;
        sh_vq[5] = (ULONG)(IPTR)sh_vtext; sh_vq[6] = strlen(sh_vtext);
    } else { sh_vq[5] = buf; sh_vq[6] = len; }
    *(volatile UQUAD *)0xFFFFFFFF00000400UL = (UQUAD)(IPTR)sh_vq;
    __asm__ volatile("" ::: "memory");            /* the host wrote sh_vq */
    if (err) *err = sh_vq[13];
    {
        LONG r = (LONG)sh_vq[12];
        memset(sh_vtext, 0, sizeof sh_vtext);      /* passwords do not stay in guest memory */
        return r;
    }
#else
    (void)op; (void)text; (void)a0; (void)buf; (void)len; (void)err;
    return -1;
#endif
}

/* ---- a small modal form: fields (secret ones show dots), an optional list, buttons */
struct sh_field { const char *label; char v[64]; int secret; };
struct sh_formdef {
    const char *title, *note;
    struct sh_field *f; int nf;
    char (*rows)[48]; int nrows, *sel;
    const char **buttons; int nb;
    char msg[96]; ULONG msg_color;
    int autosubmit;               /* tests: press the first button at once */
    const char *tips[5]; int ntips;   /* short hints under the fields */
};
#define SH_FORM_W 520
static int sh_form_h(struct sh_formdef *d) { return 92 + d->nf * 54 + (d->rows ? 22 * (d->nrows ? d->nrows : 1) + 16 : 0) + (d->ntips ? d->ntips * 18 + 6 : 0) + 74; }
static void sh_form_field(struct RastPort *rp, struct sh_formdef *d, int i, int focus)
{
    int y = 80 + i * 54;
    char shown[72];
    int n = (int)strlen(d->f[i].v), k;
    sh_round(rp, 28, y + 16, SH_FORM_W - 56, 28, SH_BG);
    if (i == focus) sh_fill(rp, 28, y + 42, SH_FORM_W - 56, 2, SH_ACCENT);
    if (d->f[i].secret) { for (k = 0; k < n && k < 64; k++) shown[k] = '*'; shown[k] = 0; }
    else snprintf(shown, sizeof shown, "%s", d->f[i].v);
    if (i == focus) strcat(shown, "_");
    sh_text(rp, 40, y + 23, SH_TEXT, shown, SH_FORM_W - 80);
}

static void sh_form_draw(struct Window *w, struct sh_formdef *d, int focus)
{
    struct RastPort *rp = sh_db_begin(w);
    int H = sh_form_h(d), y, i;
    sh_fill(rp, 0, 0, SH_FORM_W, H, SH_PANEL);
    sh_fill(rp, 0, 0, SH_FORM_W, 4, SH_ACCENT);
    sh_text(rp, 28, 24, SH_TEXT, d->title, SH_FORM_W - 56);
    if (d->note) sh_text(rp, 28, 48, SH_DIM, d->note, SH_FORM_W - 56);
    y = 80;
    for (i = 0; i < d->nf; i++, y += 54) {
        sh_text(rp, 28, y, SH_DIM, d->f[i].label, 0);
        sh_form_field(rp, d, i, focus);
    }
    if (d->rows) {
        if (!d->nrows) sh_text(rp, 28, y, SH_DIM, "No users", 0);
        for (i = 0; i < d->nrows; i++) {
            if (d->sel && *d->sel == i) sh_round(rp, 24, y + i * 22 - 3, SH_FORM_W - 48, 21, SH_HOVER);
            sh_text(rp, 36, y + i * 22, SH_TEXT, d->rows[i], SH_FORM_W - 72);
        }
        y += 22 * (d->nrows ? d->nrows : 1) + 16;
    }
    for (i = 0; i < d->ntips; i++) {
        sh_fill(rp, 30, y + i * 18 + 6, 3, 3, SH_ACCENT2);
        sh_text(rp, 40, y + i * 18, i == 0 ? SH_TEXT : SH_DIM, d->tips[i], SH_FORM_W - 68);
    }
    if (d->msg[0]) sh_text(rp, 28, H - 64, d->msg_color ? d->msg_color : SH_BAD, d->msg, SH_FORM_W - 56);
    {
        int x = SH_FORM_W - 28;
        for (i = d->nb - 1; i >= 0; i--) {
            int bw = sh_textw(rp, d->buttons[i]) + 28;
            x -= bw;
            sh_round(rp, x, H - 42, bw, 30, i == 0 ? SH_ACCENT : SH_HOVER);
            sh_text_c(rp, x + bw / 2, H - 34, 0xFFFFFFFFu, d->buttons[i], 0);
            x -= 10;
        }
    }
    sh_db_end(w, rp);
}
static int sh_form_button_at(struct Window *w, struct sh_formdef *d, int mx, int my)
{
    int H = sh_form_h(d), x = SH_FORM_W - 28, i;
    if (my < H - 42 || my >= H - 12) return -1;
    for (i = d->nb - 1; i >= 0; i--) {
        int bw = sh_textw(w->RPort, d->buttons[i]) + 28;
        x -= bw;
        if (mx >= x && mx < x + bw) return i;
        x -= 10;
    }
    return -1;
}
/* Opens, runs until a button, closes. Returns the button; Escape is the last one. 'busy' is drawn
 * as the message after a button and before the caller's work (Argon2id takes a moment). */
static int sh_form_run(struct sh_formdef *d, const char *busy)
{
    int H = sh_form_h(d), focus = 0, result = -1;
    struct Window *w = OpenWindowTags(NULL, g_screen_borrowed ? WA_PubScreen : WA_CustomScreen, (IPTR)g_screen,
                                      WA_Left, (g_screen_width - SH_FORM_W) / 2, WA_Top, (g_screen_height - H) / 2,
                                      WA_Width, SH_FORM_W, WA_Height, H, WA_Borderless, TRUE, WA_SmartRefresh, TRUE,
                                      WA_Activate, TRUE, WA_RMBTrap, TRUE,
                                      WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_VANILLAKEY | IDCMP_REFRESHWINDOW, TAG_DONE);
    if (!w) return -1;
    sh_form_draw(w, d, focus);
    if (d->autosubmit) result = 0;
    while (result < 0) {
        struct IntuiMessage *m;
        WaitPort(w->UserPort);
        while (result < 0 && (m = (struct IntuiMessage *)GetMsg(w->UserPort))) {
            int previous = focus;
            ULONG cls = m->Class;
            UWORD code = m->Code;
            int mx = m->MouseX, my = m->MouseY;
            ReplyMsg((struct Message *)m);
            if (cls == IDCMP_REFRESHWINDOW) { BeginRefresh(w); EndRefresh(w, TRUE); }
            else if (cls == IDCMP_VANILLAKEY) {
                if (code == 27 && d->nb > 1) result = d->nb - 1;
                else if (code == 13) { if (focus < d->nf - 1) focus++; else result = 0; }
                else if (code == 9 && d->nf) focus = (focus + 1) % d->nf;
                else if (d->nf) {
                    char *v = d->f[focus].v;
                    int n = (int)strlen(v);
                    if (code == 8) { if (n) v[n - 1] = 0; }
                    else if (code >= 32 && code < 127 && n < 62) { v[n] = (char)code; v[n + 1] = 0; }
                }
            } else if (cls == IDCMP_MOUSEBUTTONS && code == SELECTDOWN) {
                int i, b = sh_form_button_at(w, d, mx, my);
                if (b >= 0) result = b;
                for (i = 0; i < d->nf; i++) if (my >= 80 + i * 54 + 16 && my < 80 + i * 54 + 44) focus = i;
                if (d->rows && d->sel) {
                    int y0 = 80 + d->nf * 54, r = (my - y0 + 3) / 22;
                    if (my >= y0 - 3 && r >= 0 && r < d->nrows) *d->sel = r;
                }
            }
            if (result < 0 && cls == IDCMP_VANILLAKEY && d->nf) {
                if (previous != focus) sh_form_field(w->RPort, d, previous, focus);
                sh_form_field(w->RPort, d, focus, focus);
            } else if (result < 0 && (cls == IDCMP_REFRESHWINDOW || code == SELECTDOWN))
                sh_form_draw(w, d, focus);
        }
    }
    if (busy) {
        snprintf(d->msg, sizeof d->msg, "%s", busy);
        d->msg_color = SH_DIM;
        sh_form_draw(w, d, -1);
        d->msg[0] = 0;
    }
    sh_db_forget(w);
    CloseWindow(w);
    return result;
}
/* Keep Intuition and the host event loop running during full-volume encryption. */
static LONG sh_create_home(const char *text, ULONG *err)
{
    struct Window *w = OpenWindowTags(NULL, g_screen_borrowed ? WA_PubScreen : WA_CustomScreen, (IPTR)g_screen,
        WA_Left, (g_screen_width - SH_FORM_W) / 2, WA_Top, (g_screen_height - 240) / 2,
        WA_Width, SH_FORM_W, WA_Height, 240, WA_Borderless, TRUE, WA_SmartRefresh, TRUE,
        WA_Activate, TRUE, WA_RMBTrap, TRUE, TAG_DONE);
    if (!w) { *err = 7; return -1; }
    struct RastPort *rp = w->RPort;
    sh_fill(rp, 0, 0, SH_FORM_W, 240, SH_PANEL);
    sh_fill(rp, 0, 0, SH_FORM_W, 4, SH_ACCENT);
    sh_text(rp, 28, 22, SH_TEXT, "Creating your encrypted home", 0);
    sh_text(rp, 28, 50, SH_DIM, "QRX encrypts and writes all reserved space,", SH_FORM_W - 56);
    sh_text(rp, 28, 70, SH_DIM, "even empty blocks. This can take several minutes.", SH_FORM_W - 56);
    sh_text(rp, 28, 172, SH_TEXT, "Only files in HOME: are encrypted by QRX.", SH_FORM_W - 56);
    sh_text(rp, 28, 200, SH_DIM, "Please keep the computer powered on.", SH_FORM_W - 56);
    sh_fill(rp, 28, 108, SH_FORM_W - 56, 12, SH_BG);
    LONG r = sh_vault(SH_V_CREATE_START, text, 0, 0, 0, err);
    LONG last = -1;
    ULONG last_mb = ~0u;
    while (r > 0) {
        ULONG written = sh_vq[14], total = sh_vq[15];
        if (r != last || written != last_mb) {
            char info[96];
            last = r; last_mb = written;
            if (!total) snprintf(info, sizeof info, "Preparing encryption keys...");
            else if (written == total) snprintf(info, sizeof info, "Saving %lu MB and securing your account...", (unsigned long)total);
            else snprintf(info, sizeof info, "%ld%%    %lu of %lu MB written", (long)(r - 1), (unsigned long)written, (unsigned long)total);
            if (r > 1) sh_fill(rp, 28, 108, (SH_FORM_W - 56) * (r - 1) / 100, 12, SH_ACCENT);
            sh_fill(rp, 28, 132, SH_FORM_W - 56, 22, SH_PANEL);
            sh_text(rp, 28, 132, SH_TEXT, info, SH_FORM_W - 56);
        }
        Delay(5);
        r = sh_vault(SH_V_CREATE_POLL, NULL, 0, 0, 0, err);
    }
    if (!r) {
        sh_fill(rp, 28, 108, SH_FORM_W - 56, 12, SH_ACCENT);
        sh_fill(rp, 28, 132, SH_FORM_W - 56, 22, SH_PANEL);
        sh_text(rp, 28, 132, SH_TEXT, "100%    Your encrypted home is ready.", 0);
        Delay(25);
    }
    sh_db_forget(w);
    CloseWindow(w);
    return r;
}

static void sh_forget(struct sh_field *f, int n)
{
    int i;
    for (i = 0; i < n; i++) memset(f[i].v, 0, sizeof f[i].v);
}

/* ---- HOME: on qrxdisk.device unit 1, formatted the first time */
static void sh_mount_home(ULONG sectors)
{
#if defined(__m68k64__)
    struct DosList *dl = LockDosList(LDF_DEVICES | LDF_READ);
    struct Library *ExpansionBase;
    IPTR *pp;
    struct DosEnvec *de;
    struct DeviceNode *dn;
    static UBYTE first[512] __attribute__((aligned(16)));
    int found = FindDosEntry(dl, (STRPTR)"HOME", LDF_DEVICES) != NULL;
    UnLockDosList(LDF_DEVICES | LDF_READ);
    if (found || !sectors) return;
    if (!(ExpansionBase = OpenLibrary((STRPTR)"expansion.library", 0))) return;
    pp = AllocMem(sizeof(IPTR) * 4 + sizeof(struct DosEnvec), MEMF_PUBLIC | MEMF_CLEAR);
    if (pp) {
        pp[0] = (IPTR)"HOME";
        pp[1] = (IPTR)"qrxdisk.device";
        pp[2] = 1;
        pp[3] = 0;
        de = (struct DosEnvec *)&pp[4];
        de->de_TableSize = DE_BOOTBLOCKS;
        de->de_SizeBlock = 512 / 4;
        de->de_Surfaces = 1;
        de->de_SectorPerBlock = 1;
        de->de_BlocksPerTrack = 32;
        de->de_Reserved = 2;
        de->de_LowCyl = 0;
        de->de_HighCyl = sectors / 32 - 1;
        de->de_NumBuffers = 64;
        de->de_BufMemType = MEMF_PUBLIC;
        de->de_MaxTransfer = 0x00100000;
        de->de_Mask = (IPTR)~0;
        de->de_DosType = 0x444F5301;
        dn = MakeDosNode(pp);
        if (dn) {
            /* the Fast File System from FileSystem.resource, as AddBootNode() would find it */
            struct FileSysResource *fsr = OpenResource((STRPTR)FSRNAME);
            struct FileSysEntry *fse;
            if (fsr)
                ForeachNode(&fsr->fsr_FileSysEntries, fse)
                    if (fse->fse_DosType == 0x444F5301) {
                        dn->dn_SegList = fse->fse_SegList;
                        dn->dn_GlobalVec = fse->fse_GlobalVec;
                        if (fse->fse_StackSize) dn->dn_StackSize = fse->fse_StackSize;
                        break;
                    }
            AddDosNode(0, ADNF_STARTPROC, dn);
        }
    }
    CloseLibrary(ExpansionBase);
    /* Only format a blank header, never a nonblank unrecognised format. */
    static const UBYTE blank[512] = {0};
    if (sh_vault(SH_V_READ, NULL, 0, (ULONG)(IPTR)first, 1, NULL) == 1 && !memcmp(first, blank, sizeof first)) {
        Inhibit((STRPTR)"HOME:", DOSTRUE);
        Format((STRPTR)"HOME:", (STRPTR)"Home", 0x444F5301);
        Inhibit((STRPTR)"HOME:", DOSFALSE);
    }
    {
        BPTR l = Lock((STRPTR)"HOME:", ACCESS_READ);
        if (l) {
            BPTR d;
            UnLock(l);
            if ((d = CreateDir((STRPTR)"HOME:Documents"))) UnLock(d);
            if ((d = CreateDir((STRPTR)"HOME:Pictures"))) UnLock(d);
        }
    }
#else
    (void)sectors;
#endif
}

/* SYS:QRX/logintest (tests): "name\npassword", filled in and submitted once */
static int sh_login_test(struct sh_field *f)
{
    char t[140];
    BPTR fh = Open((STRPTR)"SYS:QRX/logintest", MODE_OLDFILE);
    LONG n;
    char *e;
    if (!fh) return 0;
    n = Read(fh, t, sizeof t - 1);
    Close(fh);
    t[n > 0 ? n : 0] = 0;
    if (!(e = strchr(t, '\n'))) return 0;
    *e++ = 0;
    snprintf(f[0].v, sizeof f[0].v, "%s", t);
    if (strchr(e, '\n')) *strchr(e, '\n') = 0;
    snprintf(f[1].v, sizeof f[1].v, "%s", e);
    return 1;
}
/* The size suggested for a new home: a quarter of the free space where the homes are (the vault
 * reports it with the status), up to 1 GB; the image is written whole when it is made, so a larger
 * one takes longer to create (about a minute per 2 GB on an SD card). It cannot grow later. */
static ULONG sh_home_suggest(ULONG free_mb, int share)
{
    ULONG s;
    if (!free_mb) return 1024;
    s = free_mb / share / 512 * 512;
    if (s > 1024) s = 1024;
    if (s < 1024) s = free_mb > 2048 ? 1024 : free_mb / 2 / 16 * 16;
    return s < 16 ? 16 : s;
}
static char sh_tip_size[80], sh_tip_time[80];
static void sh_home_tips(struct sh_formdef *d, ULONG free_mb, ULONG suggest, int first)
{
    if (free_mb >= 10240) snprintf(sh_tip_size, sizeof sh_tip_size, "Size is fixed. Suggested: %lu MB (%lu GB free).", (unsigned long)suggest, (unsigned long)(free_mb / 1024));
    else snprintf(sh_tip_size, sizeof sh_tip_size, "Size is fixed. Suggested: %lu MB (%lu MB free).", (unsigned long)suggest, (unsigned long)free_mb);
    snprintf(sh_tip_time, sizeof sh_tip_time, "Larger homes take longer to encrypt.");
    d->tips[0] = "Only HOME: is encrypted by QRX.";
    d->tips[1] = "SYS:, APPS: and USB files are not encrypted by QRX.";
    d->tips[2] = sh_tip_size;
    d->tips[3] = sh_tip_time;
    d->tips[4] = first ? "Add a 2nd admin later: only admins reset passwords."
                       : "Add ' admin' after the size for an administrator.";
    d->ntips = 5;
}
static void sh_login(void)
{
    ULONG err = 0;
    LONG users = sh_vault(SH_V_STATUS, NULL, 0, 0, 0, &err);
    int test_used = 0;
    if (users < 0 || err == 9) return;                 /* no vault: one user as before */
    if (sh_vq[14]) {                                   /* already logged in: the desktop came back */
        sh_mount_home(sh_vq[16]);
        return;
    }
    for (;;) {
        static const char *create_b[] = { "Create" }, *login_b[] = { "Log in", "Shut down" };
        struct sh_field f[4];
        struct sh_formdef d;
        char text[200];
        LONG r;
        memset(f, 0, sizeof f);
        memset(&d, 0, sizeof d);
        users = sh_vault(SH_V_STATUS, NULL, 0, 0, 0, NULL);
        f[0].label = "Name";
        f[1].label = "Password"; f[1].secret = 1;
        d.f = f;
        if (!test_used && sh_login_test(f)) { d.autosubmit = 1; test_used = 1; }
        if (users == 0) {
            d.title = "Welcome to QRX OS One";
            d.note = "Create the main account. It is the administrator.";
            f[2].label = "Password again"; f[2].secret = 1;
            f[3].label = "Encrypted home size (MB)";
            {
                ULONG fr = sh_vq[17], sg = sh_home_suggest(fr, 4);
                snprintf(f[3].v, sizeof f[3].v, "%lu", (unsigned long)sg);
                sh_home_tips(&d, fr, sg, 1);
            }
            if (d.autosubmit) { snprintf(f[2].v, sizeof f[2].v, "%s", f[1].v); snprintf(f[3].v, sizeof f[3].v, "64"); }
            d.nf = 4; d.buttons = create_b; d.nb = 1;
            for (;;) {
                sh_form_run(&d, NULL);
                if (strcmp(f[1].v, f[2].v)) { snprintf(d.msg, sizeof d.msg, "The passwords differ."); d.autosubmit = 0; continue; }
                if (strlen(f[1].v) < 4) { snprintf(d.msg, sizeof d.msg, "At least 4 characters, please."); d.autosubmit = 0; continue; }
                snprintf(text, sizeof text, "%s\n%s\nadmin\n%s", f[0].v, f[1].v, f[3].v);
                r = sh_create_home(text, &err);
                memset(text, 0, sizeof text);
                if (r == 0) break;
                if (err == 10) snprintf(d.msg, sizeof d.msg, "Not enough space: at most %lu MB.", (unsigned long)sh_vq[14]);
                else if (err == 7) snprintf(d.msg, sizeof d.msg, "Storage error (7). Check card and existing home.");
                else snprintf(d.msg, sizeof d.msg, err == 1 ? "Names: letters, digits, - and _; 16 MB or more." : "The account could not be created (%lu).", (unsigned long)err);
                d.autosubmit = 0;
            }
        } else {
            d.title = "QRX OS One";
            d.note = "Log in to your encrypted home.";
            d.nf = 2; d.buttons = login_b; d.nb = 2;
        }
        for (;;) {
            if (users != 0) {
                int b = sh_form_run(&d, "Unlocking...");
                if (b == 1) { launch_native("C:Shutdown"); continue; }
            }
            snprintf(text, sizeof text, "%s\n%s", f[0].v, f[1].v);
            r = sh_vault(SH_V_LOGIN, text, 0, 0, 0, &err);
            memset(text, 0, sizeof text);
            if (r != -1) {
                snprintf(sh_user, sizeof sh_user, "%s", f[0].v);
                sh_user_admin = (int)sh_vq[15];
                sh_forget(f, 4);
                SetVar((STRPTR)"USER", (STRPTR)sh_user, -1, GVF_GLOBAL_ONLY);
                sh_mount_home((ULONG)r);
                return;
            }
            memset(f[1].v, 0, sizeof f[1].v);
            snprintf(d.msg, sizeof d.msg, "Wrong name or password.");
            d.autosubmit = 0;
            users = 1;
        }
    }
}
/* the file system writes its buffers and lets go of the volume */
static void sh_flush_home(void)
{
    if (sh_user[0]) Inhibit((STRPTR)"HOME:", DOSTRUE);
}
static void sh_logout(void)
{
    sh_flush_home();
    sh_vault(SH_V_LOGOUT, NULL, 0, 0, 0, NULL);
    ColdReboot();           /* nothing of the old session stays in memory or in a cache */
}

/* ---- the Users panel: everyone changes their password; admins add, reset and delete users */
static const char *sh_verr(ULONG e)
{
    switch (e) {
    case 1: return "Check the entries (names: letters, digits, - _).";
    case 2: return "That name is taken.";
    case 3: return "No such user.";
    case 4: return "Wrong password.";
    case 5: return "Only an administrator can do that.";
    case 7: return "Storage error. Check card and existing home.";
    case 10: return "Not enough space for a home that large.";
    default: return "That did not work.";
    }
}
static void sh_users_panel(void)
{
    static char rows[32][48];
    static char list[32 * 48];
    int sel = -1;
    char msg[96] = "";
    ULONG msgc = 0;
    for (;;) {
        static const char *admin_b[] = { "New user", "Reset", "Delete", "My password", "Close" };
        static const char *user_b[] = { "My password", "Close" };
        struct sh_formdef d;
        LONG n = sh_vault(SH_V_LIST, NULL, 0, (ULONG)(IPTR)list, sizeof list - 1, NULL);
        int nrows = 0, b;
        char *p = list;
        if (n < 0) return;
        list[n] = 0;
        while (*p && nrows < 32) {
            char *e = strchr(p, '\n'), *sp;
            if (e) *e = 0;
            sp = strchr(p, ' ');
            if (sp) *sp = 0;
            snprintf(rows[nrows], sizeof rows[0], "%s%s%s", p, sp && !strcmp(sp + 1, "admin") ? "  (admin)" : "",
                     !strcmp(p, sh_user) ? "  - you" : "");
            nrows++;
            if (!e) break;
            p = e + 1;
        }
        memset(&d, 0, sizeof d);
        d.title = "Users";
        d.note = sh_user_admin ? "The first user is always the administrator." : "Your account";
        d.rows = rows; d.nrows = nrows; d.sel = &sel;
        if (sh_user_admin) { d.buttons = admin_b; d.nb = 5; } else { d.buttons = user_b; d.nb = 2; }
        snprintf(d.msg, sizeof d.msg, "%s", msg);
        d.msg_color = msgc;
        msg[0] = 0; msgc = 0;
        b = sh_form_run(&d, NULL);
        if (!sh_user_admin) b += 3;
        if (b == 4 || b < 0) return;
        {
            struct sh_field f[3];
            struct sh_formdef e;
            static const char *ok_b[] = { "OK", "Cancel" };
            char name[48] = "", text[200];
            ULONG err = 0;
            LONG r = -1;
            memset(f, 0, sizeof f);
            memset(&e, 0, sizeof e);
            e.f = f; e.buttons = ok_b; e.nb = 2;
            if ((b == 1 || b == 2) && sel < 0) { snprintf(msg, sizeof msg, "Pick a user first."); continue; }
            if (sel >= 0) { snprintf(name, sizeof name, "%s", rows[sel]); if (strchr(name, ' ')) *strchr(name, ' ') = 0; }
            if (b == 0) {
                e.title = "New user"; e.nf = 3;
                f[0].label = "Name"; f[1].label = "Password"; f[1].secret = 1;
                f[2].label = "Home size (MB), add ' admin' for an administrator";
                {
                    ULONG fr, sg;
                    sh_vault(SH_V_STATUS, NULL, 0, 0, 0, NULL);
                    fr = sh_vq[17]; sg = sh_home_suggest(fr, 8);
                    snprintf(f[2].v, sizeof f[2].v, "%lu", (unsigned long)sg);
                    sh_home_tips(&e, fr, sg, 0);
                }
                if (sh_form_run(&e, NULL) != 0) continue;
                {
                    char size[64];
                    int adm = strstr(f[2].v, "admin") != NULL;
                    snprintf(size, sizeof size, "%lu", strtoul(f[2].v, NULL, 10));
                    snprintf(text, sizeof text, "%s\n%s\n%s\n%s", f[0].v, f[1].v, adm ? "admin" : "user", size);
                }
                r = sh_create_home(text, &err);
            } else if (b == 1) {
                e.title = "Reset password"; e.note = name; e.nf = 1;
                f[0].label = "New password"; f[0].secret = 1;
                if (sh_form_run(&e, "Working...") != 0) continue;
                snprintf(text, sizeof text, "%s\n%s", name, f[0].v);
                r = sh_vault(SH_V_RESET, text, 0, 0, 0, &err);
            } else if (b == 2) {
                static const char *del_b[] = { "Delete", "Cancel" };
                e.title = "Delete this user and their home?"; e.note = name; e.nf = 0; e.buttons = del_b;
                if (sh_form_run(&e, NULL) != 0) continue;
                r = sh_vault(SH_V_DELETE, name, 0, 0, 0, &err);
                sel = -1;
            } else if (b == 3) {
                e.title = "Change my password"; e.nf = 2;
                f[0].label = "Current password"; f[0].secret = 1;
                f[1].label = "New password"; f[1].secret = 1;
                if (sh_form_run(&e, "Working...") != 0) continue;
                snprintf(text, sizeof text, "%s\n%s", f[0].v, f[1].v);
                r = sh_vault(SH_V_PASSWD, text, 0, 0, 0, &err);
            }
            memset(text, 0, sizeof text);
            sh_forget(f, 3);
            if (r == -1) snprintf(msg, sizeof msg, "%s", sh_verr(err));
            else { snprintf(msg, sizeof msg, "Done."); msgc = SH_GOOD; }
        }
    }
}

/* ---------------------------------------------------------------- windows of the screen */
struct sh_win { struct Window *w; char title[48]; };
static struct sh_win sh_wins[SH_MAXWIN];
static int sh_nwins;
static int sh_is_ours(struct Window *w)
{
    return w == g_desktop || w == sh_bar || w == sh_menu || w == sh_peek || w == sh_expo || w == sh_mix ||
           (w && w == tb_overlay);
}
static int sh_window_alive(struct Window *w);
static void sh_collect(void)
{
    struct Window *w, *all[SH_MAXWIN * 2];
    ULONG lock;
    int n = 0, i;
    sh_nwins = 0;
    if (!g_screen) return;
    /* Only the pointers under the lock: no Intuition call may happen while it is held. */
    lock = LockIBase(0);
    for (w = g_screen->FirstWindow; w && n < SH_MAXWIN * 2; w = w->NextWindow)
        if (!sh_is_ours(w)) all[n++] = w;
    UnlockIBase(lock);
    for (i = 0; i < n && sh_nwins < SH_MAXWIN; i++) {
        const char *t;
        w = all[i];
        if (!sh_window_alive(w)) continue;
        if (w != g_terminal && !IsWindowVisible(w)) continue;
        if (w->Width < 40 || w->Height < 20) continue;
        t = w == g_terminal ? "Terminal" : w == g_files ? "QRX Drive" : w->Title ? (const char *)w->Title : "Window";
        sh_wins[sh_nwins].w = w;
        strncpy(sh_wins[sh_nwins].title, t, sizeof(sh_wins[0].title) - 1);
        sh_wins[sh_nwins].title[sizeof(sh_wins[0].title) - 1] = 0;
        sh_nwins++;
    }
}
static int sh_window_alive(struct Window *w)
{
    struct Window *x;
    ULONG lock;
    int ok = 0;
    if (!g_screen || !w) return 0;
    lock = LockIBase(0);
    for (x = g_screen->FirstWindow; x; x = x->NextWindow) if (x == w) { ok = 1; break; }
    UnlockIBase(lock);
    return ok;
}
static void sh_focus(struct Window *w)
{
    if (!sh_window_alive(w)) return;
    if (!IsWindowVisible(w)) ShowWindow(w, WINDOW_FRONTMOST);
    WindowToFront(w);
    ActivateWindow(w);
    if (sh_bar) WindowToFront(sh_bar);
}

/* A window's picture as it is on the screen, scaled to dw x dh as RGB; NULL when it cannot be made.
 * Read with cybergraphics and scaled here: graphics' BitMapScale left stripes at the edge. */
static UBYTE *sh_snapshot(struct Window *w, int dw, int dh)
{
    UBYTE *src, *dst;
    int sx = w->LeftEdge, sy = w->TopEdge, sw = w->Width, sh = w->Height, x, y;
    if (!CyberGfxBase) return NULL;
    if (sx < 0) { sw += sx; sx = 0; }
    if (sy < 0) { sh += sy; sy = 0; }
    if (sx + sw > g_screen->Width) sw = g_screen->Width - sx;
    if (sy + sh > g_screen->Height) sh = g_screen->Height - sy;
    if (sw < 2 || sh < 2 || dw < 2 || dh < 2) return NULL;
    src = (UBYTE *)malloc((ULONG)sw * sh * 3);
    dst = (UBYTE *)malloc((ULONG)dw * dh * 3);
    if (!src || !dst) { free(src); free(dst); return NULL; }
    ReadPixelArray(src, 0, 0, (UWORD)(sw * 3), &g_screen->RastPort, (UWORD)sx, (UWORD)sy, (UWORD)sw, (UWORD)sh, RECTFMT_RGB);
    for (y = 0; y < dh; y++) {
        const UBYTE *row = src + (ULONG)(y * sh / dh) * sw * 3;
        UBYTE *o = dst + (ULONG)y * dw * 3;
        for (x = 0; x < dw; x++) {
            const UBYTE *p = row + (x * sw / dw) * 3;
            o[x * 3] = p[0]; o[x * 3 + 1] = p[1]; o[x * 3 + 2] = p[2];
        }
    }
    free(src);
    return dst;
}
static void sh_blit(UBYTE *rgb, struct RastPort *rp, int x, int y, int w, int h)
{
    WritePixelArray(rgb, 0, 0, (UWORD)(w * 3), rp, (UWORD)x, (UWORD)y, (UWORD)w, (UWORD)h, RECTFMT_RGB);
}
static void sh_fit(int sw, int sh, int bw, int bh, int *dw, int *dh)
{
    if (sw < 1) sw = 1;
    if (sh < 1) sh = 1;
    if ((long)sw * bh > (long)sh * bw) { *dw = bw; *dh = (int)((long)sh * bw / sw); }
    else { *dh = bh; *dw = (int)((long)sw * bh / sh); }
    if (*dw < 2) *dw = 2;
    if (*dh < 2) *dh = 2;
}

/* ---------------------------------------------------------------- apps for the home menu */
struct sh_app { const char *name, *cmd; ULONG color; const char *glyph; };
static const struct sh_app sh_apps[] = {
    { "Terminal",   "*terminal",            0xFF0EA5E9u, ">_" },
    { "QRX Drive",  "*files",               0xFFF59E0Bu, "QD" },
    { "Overview",   "*overview",            0xFF8B5CF6u, "OV" },
    { "About",      "C:QRXInfo",            0xFF3B82F6u, "i"  },
    { "Network",    "C:QRXNetwork",         0xFF059669u, "NW" },
    { "Wi-Fi & BT", "C:QRXWireless",        0xFF0284C7u, "WB" },
    { "Users",      "*users",               0xFF0F766Eu, "US" },
    { "Writer",     "QRX:C/QRXWriter",      0xFF2563EBu, "W"  },
    { "Sheet",      "QRX:C/QRXSpreadsheet", 0xFF16A34Au, "S"  },
    { "Presenter",  "QRX:C/QRXPresenter",   0xFFEA580Cu, "P"  },
    { "Web",        "QRX:C/QRXWeb",         0xFF0891B2u, "WB" },
    { "Aura",       "SYS:Aura/Aura",        0xFF7C3AEDu, "AU" },  /* llama.cpp, QRX OS One 64 (tools/llama) */
    { "QRXAI",      "QRX:C/QRXAI",          0xFFDC2626u, "AI" },
    { "OpenGL",     "C:EC64GLDemo",         0xFF7C3AEDu, "3D" },
    { "Settings",   "QRX:C/QRXSettings",    0xFF64748Bu, "SE" },
    { "Hardware",   "QRX:C/QRXHardware",    0xFF475569u, "HW" },
    { "Welcome",    "QRX:C/QRXWelcome",     0xFF0D9488u, "HI" },
    { "ARES AV",    "QRX:C/ARESAntivirus",  0xFF1D4ED8u, "AV" },  /* QRX OS One 64: hands on to SYS:ARES/ARESAV (tools/aresav) */
    { "Apps",       "*apps",                0xFFCA8A04u, "AP" },
    { "App Store",  "C:QRXAppStore",        0xFF007AFFu, "AS" },
    { "Desktop",    "QRX:C/QRXDesktopPrefs", 0xFF9333EAu, "DP" },
};
#define SH_NAPPS (int)(sizeof sh_apps / sizeof sh_apps[0])
static int sh_app_ok[SH_NAPPS];
static char sh_filter[24];
static int sh_menu_hover = -1, sh_power_open;
static int sh_shown[SH_NAPPS], sh_nshown;

static int sh_ci_has(const char *s, const char *f)
{
    int n = (int)strlen(f), i, k;
    if (!n) return 1;
    for (i = 0; s[i]; i++) {
        for (k = 0; k < n; k++) {
            int a = s[i + k], b = f[k];
            if (!a) return 0;
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
        }
        if (k == n) return 1;
    }
    return 0;
}
static void sh_check_apps(void)
{
    int i;
    for (i = 0; i < SH_NAPPS; i++) {
        const char *c = sh_apps[i].cmd;
        if (!strcmp(c, "*users")) sh_app_ok[i] = sh_vault(SH_V_STATUS, NULL, 0, 0, 0, NULL) >= 0;   /* QRX OS One 64 only */
        else if (c[0] == '*') sh_app_ok[i] = 1;
        else {
            BPTR l = Lock((STRPTR)c, ACCESS_READ);
            sh_app_ok[i] = l != 0;
            if (l) UnLock(l);
        }
    }
}
static void sh_overview_open(void);
static void sh_run_app(int i)
{
    const char *c = sh_apps[i].cmd;
    if (!strcmp(c, "*terminal")) { if (g_terminal) sh_focus(g_terminal); }
    else if (!strcmp(c, "*files")) open_filemanager(g_files_path);
    else if (!strcmp(c, "*overview")) sh_overview_open();
    else if (!strcmp(c, "*users")) sh_users_panel();
    else if (!strcmp(c, "*apps")) {
        BPTR l = Lock((STRPTR)"APPS:", ACCESS_READ);
        if (l) { UnLock(l); open_filemanager("APPS:"); } else open_filemanager("SYS:");
    } else launch_native(c);
}

/* ---------------------------------------------------------------- taskbar */
static int sh_hover = -1, sh_hover_ticks, sh_peek_index = -1;
static int sh_home_down, sh_overview_down;
static int sh_btn_x0, sh_btn_w, sh_mod_x;
static int sh_vol = -1, sh_mute, sh_vol_x;         /* -1: no mixer on this host */
static char sh_out[16] = "auto", sh_active[16];
static void sh_mix_open(void);
static void sh_audio(const char *op, const char *arg);

static int sh_bar_layout(void)
{
    int avail;
    sh_btn_x0 = 100;
    sh_mod_x = g_screen_width - 12 - ((int)sh_cores * 30 + 60) - 6 - 70 - 6 - 50 - 6 - (sh_vol >= 0 ? 72 : 0) - 118;
    avail = sh_mod_x - 12 - sh_btn_x0;
    sh_btn_w = sh_nwins ? avail / sh_nwins : 0;
    if (sh_btn_w > 180) sh_btn_w = 180;
    return sh_nwins;
}
static void sh_bar_module(struct RastPort *rp, int x, int w, const char *label, ULONG underline)
{
    sh_fill(rp, x, 8, w, SH_BAR_H - 16, SH_PANEL);
    sh_fill(rp, x, SH_BAR_H - 10, w, 2, underline);
    sh_text_c(rp, x + w / 2, 14, SH_TEXT, label, w - 6);
}
static void sh_draw_bar(void)
{
    struct RastPort *rp;
    int i, x;
    char s[32];
    struct DateStamp ds;
    struct Window *active = IntuitionBase->ActiveWindow;
    if (!sh_bar) return;
    rp = sh_db_begin(sh_bar);
    sh_collect();
    sh_bar_layout();
    sh_fill(rp, 0, 0, sh_bar->Width, SH_BAR_H, SH_BAR);
    sh_fill(rp, 0, 0, sh_bar->Width, 1, SH_HOVER);

    /* home */
    sh_round(rp, 6, 4, 40, 32, sh_menu ? SH_ACCENT2 : SH_ACCENT);
    sh_text_c(rp, 26, 16, 0xFFFFFFFFu, "QRX", 36);
    /* overview: four small panes */
    sh_round(rp, 52, 4, 40, 32, sh_expo ? SH_HOVER : SH_PANEL);
    sh_fill(rp, 62, 11, 9, 7, SH_DIM); sh_fill(rp, 73, 11, 9, 7, SH_DIM);
    sh_fill(rp, 62, 20, 9, 7, SH_DIM); sh_fill(rp, 73, 20, 9, 7, SH_DIM);

    /* windows */
    for (i = 0, x = sh_btn_x0; i < sh_nwins; i++, x += sh_btn_w) {
        int is_active = sh_wins[i].w == active, w = sh_btn_w - 4;
        ULONG bg = is_active ? SH_HOVER : (i == sh_hover ? SH_PANEL2 : SH_PANEL);
        sh_round(rp, x, 4, w, 32, bg);
        if (is_active) sh_fill(rp, x + w / 4, 33, w / 2, 3, SH_ACCENT);
        else sh_fill(rp, x + w / 2 - 3, 33, 6, 2, SH_DIM);
        sh_fill(rp, x + 8, 12, 14, 14, SH_ACCENT2);
        sh_text(rp, x + 28, 15, is_active ? 0xFFFFFFFFu : SH_TEXT, sh_wins[i].title, w - 34);
    }

    /* modules, right */
    x = sh_mod_x;
    sh_fill(rp, x, 8, (int)sh_cores * 30 + 60, SH_BAR_H - 16, SH_PANEL);
    sh_text(rp, x + 6, 14, SH_DIM, "CPU", 0);
    for (i = 0; i < (int)sh_cores; i++) {
        int bx = x + 36 + i * 30, h = 20 * sh_load[i] / 100;
        ULONG c = sh_load[i] < 60 ? SH_GOOD : sh_load[i] < 85 ? SH_WARN : SH_BAD;
        sh_fill(rp, bx, 10, 22, 20, SH_TRACK);
        if (h) sh_fill(rp, bx, 30 - h, 22, h, c);
    }
    sh_fill(rp, x, SH_BAR_H - 10, (int)sh_cores * 30 + 60, 2, SH_GOOD);
    x += (int)sh_cores * 30 + 66;
    snprintf(s, sizeof s, "RAM %d%%", sh_mem_pct());
    sh_bar_module(rp, x, 70, s, SH_WARN);
    x += 76;
    {
        int up = 0, st = sh_net_state(&up);
        const char *label = st == 1 ? "TOR" : st == 2 ? "VPN" : st == 3 ? "OFF" : "NET";
        ULONG c = st == 3 ? SH_BAD : (st == 1 || st == 2) ? (up ? SH_GOOD : SH_WARN) : SH_ACCENT;
        sh_bar_module(rp, x, 50, label, c);
    }
    x += 56;
    sh_vol_x = -1;
    if (sh_vol >= 0) {
        /* a small speaker, then the volume */
        sh_vol_x = x;
        sh_bar_module(rp, x, 66, "", sh_mix ? SH_ACCENT : SH_ACCENT2);
        sh_fill(rp, x + 8, 16, 4, 8, SH_TEXT);
        sh_fill(rp, x + 12, 13, 2, 14, SH_TEXT); sh_fill(rp, x + 14, 11, 2, 18, SH_TEXT);
        if (sh_mute || !sh_vol) { sh_fill(rp, x + 19, 19, 7, 2, SH_BAD); }
        else { sh_fill(rp, x + 19, 17, 2, 6, SH_TEXT); if (sh_vol > 50) sh_fill(rp, x + 23, 14, 2, 12, SH_TEXT); }
        if (sh_mute) strcpy(s, "off"); else snprintf(s, sizeof s, "%d%%", sh_vol);
        sh_text_c(rp, x + 46, 14, SH_TEXT, s, 36);
        x += 72;
    }
    DateStamp(&ds);
    {
        long days = ds.ds_Days, y = 1978, m = 1;
        static const int md[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        for (;;) {
            int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0, yd = 365 + leap;
            if (days < yd) break;
            days -= yd; y++;
        }
        for (m = 0; m < 12; m++) {
            int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0, d = md[m] + (m == 1 && leap);
            if (days < d) break;
            days -= d;
        }
        snprintf(s, sizeof s, "%02ld:%02ld  %02ld.%02ld.", (long)ds.ds_Minute / 60, (long)ds.ds_Minute % 60, days + 1, m + 1);
    }
    sh_bar_module(rp, x, 118, s, SH_ACCENT2);
    if (sh_rescreen_note)
        sh_text(rp, sh_mod_x - 230, 15, SH_WARN, "close windows to fit the screen", 220);
    sh_db_end(sh_bar, rp);
}
static int sh_bar_hit(int mx)
{
    if (mx >= 6 && mx < 46) return -2;               /* home */
    if (mx >= 52 && mx < 92) return -3;              /* overview */
    if (sh_vol_x >= 0 && mx >= sh_vol_x && mx < sh_vol_x + 66) return -4;   /* the mixer */
    if (sh_btn_w > 0 && mx >= sh_btn_x0 && mx < sh_btn_x0 + sh_btn_w * sh_nwins) return (mx - sh_btn_x0) / sh_btn_w;
    return -1;
}

/* ---------------------------------------------------------------- preview */
static void sh_peek_close(void)
{
    if (sh_peek) { sh_db_forget(sh_peek); CloseWindow(sh_peek); sh_peek = NULL; }
    sh_peek_index = -1;
}
static void sh_peek_open(int index)
{
    struct Window *w;
    UBYTE *bm;
    int dw, dh, x;
    sh_peek_close();
    if (index < 0 || index >= sh_nwins) return;
    w = sh_wins[index].w;
    if (!sh_window_alive(w)) return;
    sh_fit(w->Width, w->Height, SH_PEEK_W - 16, SH_PEEK_H - 34, &dw, &dh);
    bm = sh_snapshot(w, dw, dh);            /* before the preview covers anything */
    x = sh_btn_x0 + index * sh_btn_w + sh_btn_w / 2 - SH_PEEK_W / 2;
    if (x < 4) x = 4;
    if (x + SH_PEEK_W > g_screen_width - 4) x = g_screen_width - 4 - SH_PEEK_W;
    sh_peek = OpenWindowTags(NULL, g_screen_borrowed ? WA_PubScreen : WA_CustomScreen, (IPTR)g_screen, WA_Left, x, WA_Top, g_screen_height - SH_BAR_H - SH_PEEK_H - 6,
                             WA_Width, SH_PEEK_W, WA_Height, SH_PEEK_H, WA_Borderless, TRUE, WA_SmartRefresh, TRUE,
                             WA_IDCMP, 0, TAG_DONE);
    if (sh_peek) {
        struct RastPort *rp = sh_peek->RPort;
        sh_fill(rp, 0, 0, SH_PEEK_W, SH_PEEK_H, SH_PANEL);
        sh_fill(rp, 0, 0, SH_PEEK_W, 2, SH_ACCENT);
        sh_text(rp, 10, 9, SH_TEXT, sh_wins[index].title, SH_PEEK_W - 20);
        if (bm) sh_blit(bm, rp, (SH_PEEK_W - dw) / 2, 26 + (SH_PEEK_H - 34 - dh) / 2, dw, dh);
        else sh_text_c(rp, SH_PEEK_W / 2, SH_PEEK_H / 2, SH_DIM, "no preview", 0);
        sh_peek_index = index;
    }
    free(bm);
}

/* ---------------------------------------------------------------- All Apps
 * The home menu's second tab lists every program that is not built into QRX, sorted by the
 * platform it was made for, a heading row per platform:
 *  - the programs shipped with the system (distfiles/, docs/compat/DISTFILES.md): the build
 *    installs them to APPS:<platform>/<program> and lists them in SYS:S/QRXApps.tsv
 *    ("platform TAB name TAB command TAB drawer"; no command: a click opens the drawer);
 *  - Windows setups run by qrx-win32: they install to drive C: = SYS:Home/Windows (kept across
 *    system updates) and put Start menu links (.lnk) where Windows has them; a click hands the
 *    link to qrx-win32 (--lnk). An uninstaller removes its links, so the entry goes with it. */
#define SH_WIN_C "SYS:Home/Windows"
#define SH_WMAX 640
#define SH_WROW 28
#define SH_WTOP 100
#define SH_WROWS ((SH_MENU_H - 60 - SH_WTOP) / SH_WROW)
struct sh_wapp { char name[56]; char plat[24]; char group[48]; char cmd[300]; char dir[160]; UBYTE lnk, hdr; };
static struct sh_wapp sh_wapps[SH_WMAX];
static int sh_nwapps, sh_nwprog, sh_tab, sh_wscroll;
static int sh_wshown[SH_WMAX], sh_nwshown;
static const char *const sh_wroots[] = {
    SH_WIN_C "/ProgramData/Microsoft/Windows/Start Menu/Programs",
    SH_WIN_C "/users/qrx/AppData/Roaming/Microsoft/Windows/Start Menu/Programs",
};
static const char *const sh_plats[] = {
    "QRX OS One", "AmigaOS 3", "AmigaOS 4", "MorphOS", "AROS", "Windows", "Linux", "Mac OS Classic", "Mac OS X",
};
static int sh_plat_rank(const char *p)
{
    int i;
    for (i = 0; i < (int)(sizeof sh_plats / sizeof sh_plats[0]); i++) if (!strcmp(p, sh_plats[i])) return i;
    return 99;
}
static int sh_ci_ends(const char *s, const char *e)
{
    size_t n = strlen(s), m = strlen(e), i;
    if (n < m) return 0;
    for (i = 0; i < m; i++) {
        int a = s[n - m + i], b = e[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}
static int sh_ci_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y || !x) return x - y;
    }
}
static void sh_wscan_dir(const char *dir, const char *group, int depth)
{
    BPTR l = Lock((STRPTR)dir, ACCESS_READ);
    struct FileInfoBlock *fib;
    if (!l) return;
    if ((fib = AllocDosObject(DOS_FIB, NULL))) {
        if (Examine(l, fib)) {
            while (ExNext(l, fib) && sh_nwapps < SH_WMAX) {
                char path[256];
                const char *n = (const char *)fib->fib_FileName;
                snprintf(path, sizeof path, "%s/%s", dir, n);
                if (fib->fib_DirEntryType > 0) {
                    /* Startup holds programs Windows starts at login, not menu entries */
                    if (depth < 3 && sh_ci_cmp(n, "Startup"))
                        sh_wscan_dir(path, depth ? group : n, depth + 1);
                } else if (sh_ci_ends(n, ".lnk") && strlen(path) < sizeof sh_wapps[0].cmd) {
                    struct sh_wapp *a = &sh_wapps[sh_nwapps++];
                    size_t k = strlen(n) - 4;
                    memset(a, 0, sizeof *a);
                    if (k >= sizeof a->name) k = sizeof a->name - 1;
                    memcpy(a->name, n, k); a->name[k] = 0;
                    strcpy(a->plat, "Windows");
                    snprintf(a->group, sizeof a->group, "%s", depth ? group : "");
                    snprintf(a->cmd, sizeof a->cmd, "%s", path);
                    a->lnk = 1;
                }
            }
        }
        FreeDosObject(DOS_FIB, fib);
    }
    UnLock(l);
}
/* SYS:S/QRXApps.tsv, written by the build (tools/compat/install-distfiles.sh) */
static void sh_wscan_shipped(void)
{
    BPTR f = Open((STRPTR)"SYS:S/QRXApps.tsv", MODE_OLDFILE);
    char line[600];
    if (!f) return;
    while (sh_nwapps < SH_WMAX && FGets(f, (STRPTR)line, sizeof line)) {
        char *c[4], *p = line;
        int n = 0;
        struct sh_wapp *a;
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        c[n++] = p;
        while (*p && n < 4) { if (*p == '\t') { *p = 0; c[n++] = p + 1; } p++; }
        if (n < 4 || !c[0][0] || !c[1][0]) continue;
        a = &sh_wapps[sh_nwapps++];
        memset(a, 0, sizeof *a);
        snprintf(a->plat, sizeof a->plat, "%s", c[0]);
        snprintf(a->name, sizeof a->name, "%s", c[1]);
        snprintf(a->cmd, sizeof a->cmd, "%s", c[2]);
        snprintf(a->dir, sizeof a->dir, "%s", c[3]);
    }
    Close(f);
}
static int sh_wcmp(const void *x, const void *y)
{
    const struct sh_wapp *a = x, *b = y;
    int r = sh_plat_rank(a->plat) - sh_plat_rank(b->plat);
    if (r) return r;
    if ((r = sh_ci_cmp(a->plat, b->plat))) return r;
    if (a->hdr != b->hdr) return a->hdr ? -1 : 1;           /* the heading first */
    return sh_ci_cmp(a->name, b->name);
}
static void sh_wscan(void)
{
    BPTR l;
    unsigned i;
    int n, k;
    sh_nwapps = 0;
    sh_wscan_shipped();
    if ((l = Lock((STRPTR)"C:qrx-win32", ACCESS_READ))) {     /* something to start .lnk with */
        UnLock(l);
        for (i = 0; i < sizeof sh_wroots / sizeof sh_wroots[0]; i++) sh_wscan_dir(sh_wroots[i], "", 0);
    }
    sh_nwprog = n = sh_nwapps;
    /* a heading row per platform */
    for (k = 0; k < n && sh_nwapps < SH_WMAX; k++) {
        int j, seen = 0;
        for (j = 0; j < k; j++) if (!strcmp(sh_wapps[j].plat, sh_wapps[k].plat)) { seen = 1; break; }
        if (!seen) {
            struct sh_wapp *h = &sh_wapps[sh_nwapps++];
            memset(h, 0, sizeof *h);
            snprintf(h->plat, sizeof h->plat, "%s", sh_wapps[k].plat);
            snprintf(h->name, sizeof h->name, "%s", sh_wapps[k].plat);
            h->hdr = 1;
        }
    }
    qsort(sh_wapps, (size_t)sh_nwapps, sizeof sh_wapps[0], sh_wcmp);
}
static void sh_wrun(int i)
{
    const struct sh_wapp *a = &sh_wapps[i];
    char cmd[360];
    BPTR out;
    if (a->hdr) return;
    if (a->lnk) snprintf(cmd, sizeof cmd, "C:qrx-win32 --lnk \"%s\"", a->cmd);
    else if (a->cmd[0]) snprintf(cmd, sizeof cmd, "%s", a->cmd);
    else { if (a->dir[0]) open_filemanager(a->dir); return; }
    /* its own process with a big stack (the runners' CPU cores and system layers need it; the
       default of a SystemTags() process is a few KB), messages into T:qrx-apps.log */
    out = Open((STRPTR)"T:qrx-apps.log", MODE_NEWFILE);
    if (!out) out = Open((STRPTR)"NIL:", MODE_NEWFILE);
    /* in its own drawer, as the App Store starts its ports (their Start scripts expect it) */
    BPTR cd = a->dir[0] ? Lock((STRPTR)a->dir, ACCESS_READ) : 0;
    if (SystemTags((STRPTR)cmd, SYS_Asynch, TRUE, SYS_Input, 0, SYS_Output, out,
                   NP_StackSize, 1024 * 1024, cd ? NP_CurrentDir : TAG_IGNORE, cd, TAG_DONE) == -1) {
        if (out) Close(out);
        if (cd) UnLock(cd);
    }
}

/* ---------------------------------------------------------------- home menu */
static void sh_menu_layout(void)
{
    int i;
    sh_nshown = 0;
    for (i = 0; i < SH_NAPPS; i++)
        if (sh_app_ok[i] && sh_ci_has(sh_apps[i].name, sh_filter)) sh_shown[sh_nshown++] = i;
    sh_nwshown = 0;
    for (i = 0; i < sh_nwapps; i++) {
        const struct sh_wapp *a = &sh_wapps[i];
        if (a->hdr) {   /* a platform's heading: when the filter leaves one of its programs */
            int j;
            for (j = i + 1; j < sh_nwapps && !sh_wapps[j].hdr; j++)
                if (sh_ci_has(sh_wapps[j].name, sh_filter) || sh_ci_has(sh_wapps[j].group, sh_filter) || sh_ci_has(a->plat, sh_filter)) break;
            if (j < sh_nwapps && !sh_wapps[j].hdr) sh_wshown[sh_nwshown++] = i;
        } else if (sh_ci_has(a->name, sh_filter) || sh_ci_has(a->group, sh_filter) || sh_ci_has(a->plat, sh_filter))
            sh_wshown[sh_nwshown++] = i;
    }
    if (sh_wscroll > sh_nwshown - SH_WROWS) sh_wscroll = sh_nwshown - SH_WROWS;
    if (sh_wscroll < 0) sh_wscroll = 0;
}
/* tile i of the shown apps: 6 columns */
static void sh_tile_rect(int k, int *x, int *y)
{
    *x = 24 + (k % 6) * 88;
    *y = 112 + (k / 6) * 92;
}
static void sh_draw_menu(void)
{
    struct RastPort *rp;
    int k;
    if (!sh_menu) return;
    rp = sh_db_begin(sh_menu);
    sh_menu_layout();
    sh_fill(rp, 0, 0, SH_MENU_W, SH_MENU_H, SH_PANEL);
    sh_fill(rp, 0, 0, SH_MENU_W, 1, SH_HOVER);
    /* search */
    sh_round(rp, 24, 20, SH_MENU_W - 48, 32, SH_BG);
    sh_fill(rp, 24, 50, SH_MENU_W - 48, 2, SH_ACCENT);
    if (sh_filter[0]) { char s[40]; snprintf(s, sizeof s, "%s_", sh_filter); sh_text(rp, 40, 31, SH_TEXT, s, 0); }
    else sh_text(rp, 40, 31, SH_DIM, "Type to search apps", 0);
    /* tabs: Pinned, and All Apps when programs are shipped or setups have made Start menu links */
    sh_text(rp, 24, 78, sh_tab ? SH_DIM : SH_TEXT, "Pinned", 0);
    if (!sh_tab) sh_fill(rp, 24, 94, sh_textw(rp, "Pinned"), 2, SH_ACCENT);
    if (sh_nwapps) {
        char t[40];
        snprintf(t, sizeof t, "All Apps (%d)", sh_nwprog);
        sh_text(rp, 112, 78, sh_tab ? SH_TEXT : SH_DIM, t, 0);
        if (sh_tab) sh_fill(rp, 112, 94, sh_textw(rp, t), 2, SH_ACCENT);
    }
    sh_text(rp, SH_MENU_W - 24 - sh_textw(rp, "QRX OS One"), 78, SH_DIM, "QRX OS One", 0);
    if (sh_tab) {
        for (k = 0; k < SH_WROWS && sh_wscroll + k < sh_nwshown; k++) {
            const struct sh_wapp *a = &sh_wapps[sh_wshown[sh_wscroll + k]];
            int y = SH_WTOP + k * SH_WROW;
            ULONG c = 0xFF0078D4u;
            const char *p;
            char g[3];
            for (p = a->name; *p; p++) c = c * 33u + (unsigned char)*p;
            c = 0xFF000000u | (c & 0x007F7F7Fu) | 0x00303030u;
            if (a->hdr) {   /* platform heading */
                sh_text(rp, 26, y + 8, SH_ACCENT, a->name, SH_MENU_W - 60);
                sh_fill(rp, 26 + sh_textw(rp, a->name) + 10, y + 14, SH_MENU_W - 70 - sh_textw(rp, a->name), 1, SH_HOVER);
                continue;
            }
            if (k == sh_menu_hover) sh_round(rp, 18, y - 2, SH_MENU_W - 36, SH_WROW - 2, SH_HOVER);
            sh_round(rp, 26, y + 2, 20, 20, c);
            g[0] = a->name[0]; g[1] = 0;
            sh_text_c(rp, 36, y + 6, 0xFFFFFFFFu, g, 18);
            sh_text(rp, 56, y + 6, SH_TEXT, a->name, SH_MENU_W - 56 - 200);
            if (a->group[0]) sh_text(rp, SH_MENU_W - 32 - (sh_textw(rp, a->group) < 180 ? sh_textw(rp, a->group) : 180), y + 6, SH_DIM, a->group, 180);
        }
        if (!sh_nwshown) sh_text_c(rp, SH_MENU_W / 2, 200, SH_DIM, "No program matches", 0);
        if (sh_nwshown > SH_WROWS) {   /* scroll bar */
            int h = (SH_WROWS * SH_WROWS * SH_WROW) / sh_nwshown, y = SH_WTOP + (sh_wscroll * SH_WROWS * SH_WROW) / sh_nwshown;
            sh_fill(rp, SH_MENU_W - 12, y, 4, h, SH_HOVER);
        }
    } else
    for (k = 0; k < sh_nshown && k < 18; k++) {
        int x, y, i = sh_shown[k];
        sh_tile_rect(k, &x, &y);
        if (k == sh_menu_hover) sh_round(rp, x - 6, y - 6, 80, 84, SH_HOVER);
        sh_round(rp, x + 14, y, 40, 40, sh_apps[i].color);
        sh_text_c(rp, x + 34, y + 16, 0xFFFFFFFFu, sh_apps[i].glyph, 38);
        sh_text_c(rp, x + 34, y + 52, SH_TEXT, sh_apps[i].name, 78);
    }
    if (!sh_nshown) sh_text_c(rp, SH_MENU_W / 2, 200, SH_DIM, "No app matches", 0);
    /* bottom: user and power */
    sh_fill(rp, 0, SH_MENU_H - 60, SH_MENU_W, 60, SH_PANEL2);
    sh_round(rp, 24, SH_MENU_H - 46, 32, 32, SH_ACCENT);
    sh_text_c(rp, 40, SH_MENU_H - 34, 0xFFFFFFFFu, "Q", 0);
    sh_text(rp, 66, SH_MENU_H - 34, SH_TEXT, sh_user[0] ? sh_user : "QRX User", 0);
    if (sh_power_open) {
        if (sh_user[0]) {
            sh_round(rp, SH_MENU_W - 356, SH_MENU_H - 48, 80, 36, SH_ACCENT);
            sh_text_c(rp, SH_MENU_W - 316, SH_MENU_H - 34, 0xFFFFFFFFu, "Log out", 76);
        }
        sh_round(rp, SH_MENU_W - 268, SH_MENU_H - 48, 80, 36, SH_BAD);
        sh_text_c(rp, SH_MENU_W - 228, SH_MENU_H - 34, 0xFFFFFFFFu, "Shut down", 76);
        sh_round(rp, SH_MENU_W - 180, SH_MENU_H - 48, 80, 36, SH_WARN);
        sh_text_c(rp, SH_MENU_W - 140, SH_MENU_H - 34, 0xFF111827u, "Restart", 76);
        sh_round(rp, SH_MENU_W - 92, SH_MENU_H - 48, 68, 36, SH_HOVER);
        sh_text_c(rp, SH_MENU_W - 58, SH_MENU_H - 34, SH_TEXT, "Cancel", 64);
    } else {
        sh_round(rp, SH_MENU_W - 60, SH_MENU_H - 48, 36, 36, SH_HOVER);
        SetAPen(rp, sh_pen(SH_TEXT));
        DrawEllipse(rp, SH_MENU_W - 42, SH_MENU_H - 29, 9, 9);
        sh_fill(rp, SH_MENU_W - 43, SH_MENU_H - 42, 3, 12, SH_HOVER);
        sh_fill(rp, SH_MENU_W - 43, SH_MENU_H - 41, 2, 10, SH_TEXT);
    }
    sh_db_end(sh_menu, rp);
}
static void sh_menu_close(void)
{
    if (sh_menu) { sh_db_forget(sh_menu); CloseWindow(sh_menu); sh_menu = NULL; }
    sh_filter[0] = 0; sh_menu_hover = -1; sh_power_open = 0;
    sh_draw_bar();
}
static void sh_menu_open(void)
{
    sh_peek_close();
    if (sh_menu) { sh_menu_close(); return; }
    sh_check_apps();
    sh_wscan();
    sh_filter[0] = 0; sh_menu_hover = -1; sh_power_open = 0; sh_tab = 0; sh_wscroll = 0;
    sh_menu = OpenWindowTags(NULL, g_screen_borrowed ? WA_PubScreen : WA_CustomScreen, (IPTR)g_screen, WA_Left, (g_screen_width - SH_MENU_W) / 2,
                             WA_Top, g_screen_height - SH_BAR_H - SH_MENU_H - 8, WA_Width, SH_MENU_W, WA_Height, SH_MENU_H,
                             WA_Borderless, TRUE, WA_SmartRefresh, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                             WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_VANILLAKEY | IDCMP_RAWKEY | IDCMP_INACTIVEWINDOW | IDCMP_REFRESHWINDOW,
                             TAG_DONE);
    sh_draw_menu();
    sh_draw_bar();
}
static int sh_menu_tile_at(int mx, int my)
{
    int k;
    if (sh_tab) {
        if (mx < 18 || mx >= SH_MENU_W - 18 || my < SH_WTOP - 2) return -1;
        k = (my - SH_WTOP + 2) / SH_WROW;
        if (k >= SH_WROWS || sh_wscroll + k >= sh_nwshown || sh_wapps[sh_wshown[sh_wscroll + k]].hdr) return -1;
        return k;
    }
    for (k = 0; k < sh_nshown && k < 18; k++) {
        int x, y;
        sh_tile_rect(k, &x, &y);
        if (mx >= x - 6 && mx < x + 74 && my >= y - 6 && my < y + 78) return k;
    }
    return -1;
}
static void sh_menu_message(struct IntuiMessage *m)
{
    ULONG cls = m->Class;
    UWORD code = m->Code;
    int mx = m->MouseX, my = m->MouseY;
    ReplyMsg((struct Message *)m);
    if (cls == IDCMP_REFRESHWINDOW) { BeginRefresh(sh_menu); EndRefresh(sh_menu, TRUE); sh_draw_menu(); return; }
    if (cls == IDCMP_INACTIVEWINDOW) {
        /* clicked elsewhere; the home button closes it itself */
        struct Window *a = IntuitionBase->ActiveWindow;
        if (a != sh_bar) sh_menu_close();
        return;
    }
    if (cls == IDCMP_MOUSEMOVE) {
        int h = sh_menu_tile_at(mx, my);
        if (h != sh_menu_hover) { sh_menu_hover = h; sh_draw_menu(); }
        return;
    }
    if (cls == IDCMP_VANILLAKEY) {
        int n = (int)strlen(sh_filter);
        if (code == 27) { sh_menu_close(); return; }
        if (code == 13) {
            sh_menu_layout();
            if (sh_tab) {
                int j;
                for (j = 0; j < sh_nwshown && sh_wapps[sh_wshown[j]].hdr; j++) ;
                if (j < sh_nwshown) { int i = sh_wshown[j]; sh_menu_close(); sh_wrun(i); }
            }
            else if (sh_nshown) { int i = sh_shown[0]; sh_menu_close(); sh_run_app(i); }
            return;
        }
        if (code == 9) { if (sh_nwapps) sh_tab = !sh_tab; sh_wscroll = 0; }
        else if (code == 8) { if (n) sh_filter[n - 1] = 0; }
        else if (code >= 32 && code < 127 && n < (int)sizeof(sh_filter) - 1) { sh_filter[n] = (char)code; sh_filter[n + 1] = 0; }
        sh_menu_hover = -1;
        sh_draw_menu();
        return;
    }
    if (cls == IDCMP_RAWKEY) {      /* the wheel scrolls the Windows list */
        if (sh_tab && (code == 0x7A || code == 0x7B || code == 0x4C || code == 0x4D)) {
            sh_wscroll += (code == 0x7A || code == 0x4C) ? -3 : 3;
            sh_menu_hover = -1;
            sh_draw_menu();
        }
        return;
    }
    if (cls == IDCMP_MOUSEBUTTONS && code == SELECTDOWN) {
        int k = sh_menu_tile_at(mx, my);
        if (my >= 68 && my < 98 && sh_nwapps) {   /* the tabs */
            int t = mx >= 112 ? 1 : mx < 100 ? 0 : sh_tab;
            if (t != sh_tab) { sh_tab = t; sh_wscroll = 0; sh_menu_hover = -1; sh_draw_menu(); }
            return;
        }
        if (k >= 0 && sh_tab) {
            int i = sh_wshown[sh_wscroll + k];
            if (sh_wapps[i].hdr) return;
            sh_menu_close(); sh_wrun(i); return;
        }
        if (k >= 0) { int i = sh_shown[k]; sh_menu_close(); sh_run_app(i); return; }
        if (my >= SH_MENU_H - 48 && my < SH_MENU_H - 12) {
            if (!sh_power_open && mx >= SH_MENU_W - 60 && mx < SH_MENU_W - 24) { sh_power_open = 1; sh_draw_menu(); return; }
            if (sh_power_open) {
                if (sh_user[0] && mx >= SH_MENU_W - 356 && mx < SH_MENU_W - 276) { sh_menu_close(); sh_logout(); return; }
                if (mx >= SH_MENU_W - 268 && mx < SH_MENU_W - 188) { sh_menu_close(); sh_flush_home(); launch_native("C:Shutdown"); return; }
                if (mx >= SH_MENU_W - 180 && mx < SH_MENU_W - 100) { sh_menu_close(); sh_flush_home(); ColdReboot(); return; }
                if (mx >= SH_MENU_W - 92 && mx < SH_MENU_W - 24) { sh_power_open = 0; sh_draw_menu(); return; }
            }
        }
    }
}

/* ---------------------------------------------------------------- the mixer */
#define SH_MIX_W 364
#define SH_MIX_H 172
static ULONG sh_aq[32] __attribute__((aligned(16)));
static char sh_aargs[64] __attribute__((aligned(16)));
static char sh_aout[128] __attribute__((aligned(16)));
static int sh_mix_drag;
/* netctl audio-OP [ARG] on the host (door service 11); reads back audio-get's line */
static void sh_audio(const char *op, const char *arg)
{
    char cmd[24];
    int n = 0, i;
    const char *a[2];
    snprintf(cmd, sizeof cmd, "audio-%s", op);
    a[0] = cmd; a[1] = arg;
    memset(sh_aargs, 0, sizeof sh_aargs);
    for (i = 0; i < 2 && a[i]; i++) {
        int l = (int)strlen(a[i]);
        if (n + l + 2 > (int)sizeof sh_aargs) return;
        memcpy(sh_aargs + n, a[i], l);
        n += l + 1;
    }
    sh_aout[0] = 0;
    memset(sh_aq, 0, sizeof sh_aq);
    sh_aq[0] = 11; sh_aq[4] = (ULONG)(IPTR)sh_aargs; sh_aq[5] = (ULONG)(IPTR)sh_aout; sh_aq[6] = sizeof sh_aout - 1;
#if defined(__m68k64__)
    if (*(volatile UQUAD *)0xFFFFFFFF00000000UL != 0x5152584543363442UL) { sh_vol = -1; return; }
    *(volatile UQUAD *)0xFFFFFFFF00000400UL = (UQUAD)(IPTR)sh_aq;
#else
    if (*(volatile ULONG *)0xFF000880UL != 0x51383644UL) { sh_vol = -1; return; }
    *(volatile ULONG *)0xFF00088CUL = (ULONG)(IPTR)sh_aq;
#endif
    __asm__ volatile("" ::: "memory");
    if (sh_aq[12] == 0xFFFFFFFFUL) { sh_vol = -1; return; }
    if (strcmp(op, "get")) { sh_audio("get", NULL); return; }
    {
        /* volume<TAB>mute<TAB>out<TAB>active */
        char *f[4] = { sh_aout, 0, 0, 0 }, *p = sh_aout;
        int k = 1;
        sh_aout[sizeof sh_aout - 1] = 0;
        while (*p && k < 4) { if (*p == '\t') { *p = 0; f[k++] = p + 1; } p++; }
        if (k < 4 || sh_aout[0] < '0' || sh_aout[0] > '9') { sh_vol = -1; return; }
        { char *e = strchr(f[3], '\n'); if (e) *e = 0; }
        sh_vol = atoi(f[0]); sh_mute = atoi(f[1]);
        snprintf(sh_out, sizeof sh_out, "%s", f[2]); snprintf(sh_active, sizeof sh_active, "%s", f[3]);
    }
}
static const char *const sh_outputs[] = { "auto", "hdmi", "jack", "bluetooth" };
static void sh_draw_mix(void)
{
    struct RastPort *rp;
    static const char *names[] = { "Automatic", "HDMI", "Jack", "Bluetooth" };
    char s[48];
    int i, v = sh_vol < 0 ? 0 : sh_vol;
    if (!sh_mix) return;
    rp = sh_db_begin(sh_mix);
    sh_fill(rp, 0, 0, SH_MIX_W, SH_MIX_H, SH_PANEL);
    sh_fill(rp, 0, 0, SH_MIX_W, 1, SH_HOVER);
    sh_text(rp, 16, 14, SH_TEXT, "Sound", 0);
    snprintf(s, sizeof s, "%s  %s", sh_mute ? "muted" : "", !strcmp(sh_active, "bluetooth") ? "on Bluetooth" : !strcmp(sh_active, "hdmi") ? "on HDMI" : "on the jack");
    sh_text(rp, SH_MIX_W - 16 - sh_textw(rp, s), 14, SH_DIM, s, 0);
    /* the slider */
    sh_fill(rp, 16, 50, SH_MIX_W - 32, 6, SH_TRACK);
    sh_fill(rp, 16, 50, (SH_MIX_W - 32) * v / 100, 6, sh_mute ? SH_DIM : SH_ACCENT);
    sh_round(rp, 16 + (SH_MIX_W - 32) * v / 100 - 7, 45, 14, 16, SH_TEXT);
    snprintf(s, sizeof s, "%d%%", v);
    sh_text(rp, 16, 70, SH_DIM, s, 0);
    /* mute */
    sh_round(rp, 16, 92, 92, 28, sh_mute ? SH_BAD : SH_PANEL2);
    sh_text_c(rp, 62, 99, SH_TEXT, sh_mute ? "Sound on" : "Mute", 88);
    /* the output */
    for (i = 0; i < (int)(sizeof sh_outputs / sizeof sh_outputs[0]); i++) {
        int bx = 16 + i * 84;
        sh_round(rp, bx, 132, 80, 28, !strcmp(sh_out, sh_outputs[i]) ? SH_ACCENT : SH_PANEL2);
        sh_text_c(rp, bx + 40, 139, SH_TEXT, names[i], 76);
    }
    sh_db_end(sh_mix, rp);
}
static void sh_mix_close(void)
{
    if (sh_mix) { sh_db_forget(sh_mix); CloseWindow(sh_mix); sh_mix = NULL; }
    sh_mix_drag = 0;
    sh_draw_bar();
}
static void sh_mix_open(void)
{
    int x;
    sh_peek_close();
    if (sh_mix) { sh_mix_close(); return; }
    sh_audio("get", NULL);
    if (sh_vol < 0) { sh_draw_bar(); return; }
    x = sh_vol_x + 33 - SH_MIX_W / 2;
    if (x + SH_MIX_W > g_screen_width - 4) x = g_screen_width - 4 - SH_MIX_W;
    if (x < 4) x = 4;
    sh_mix = OpenWindowTags(NULL, g_screen_borrowed ? WA_PubScreen : WA_CustomScreen, (IPTR)g_screen, WA_Left, x,
                            WA_Top, g_screen_height - SH_BAR_H - SH_MIX_H - 8, WA_Width, SH_MIX_W, WA_Height, SH_MIX_H,
                            WA_Borderless, TRUE, WA_SmartRefresh, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                            WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_VANILLAKEY | IDCMP_INACTIVEWINDOW | IDCMP_REFRESHWINDOW,
                            TAG_DONE);
    sh_draw_mix();
    sh_draw_bar();
}
static int sh_mix_value(int mx)
{
    int v = (mx - 16) * 100 / (SH_MIX_W - 32);
    return v < 0 ? 0 : v > 100 ? 100 : v;
}
static void sh_mix_set(int v)
{
    char a[8];
    snprintf(a, sizeof a, "%d", v);
    sh_audio("set", a);
    sh_draw_mix(); sh_draw_bar();
}
static void sh_mix_message(struct IntuiMessage *m)
{
    ULONG cls = m->Class;
    UWORD code = m->Code;
    int mx = m->MouseX, my = m->MouseY;
    ReplyMsg((struct Message *)m);
    if (cls == IDCMP_REFRESHWINDOW) { BeginRefresh(sh_mix); EndRefresh(sh_mix, TRUE); sh_draw_mix(); return; }
    if (cls == IDCMP_INACTIVEWINDOW) {
        if (IntuitionBase->ActiveWindow != sh_bar) sh_mix_close();      /* the module closes it itself */
        return;
    }
    if (cls == IDCMP_VANILLAKEY) {
        if (code == 27 || code == 13) sh_mix_close();
        else if (code == '+' || code == '=') sh_mix_set(sh_vol + 5 > 100 ? 100 : sh_vol + 5);
        else if (code == '-') sh_mix_set(sh_vol - 5 < 0 ? 0 : sh_vol - 5);
        else if (code == 'm' || code == 'M') { sh_audio("mute", "toggle"); sh_draw_mix(); sh_draw_bar(); }
        return;
    }
    if (cls == IDCMP_MOUSEMOVE) {
        /* dragging the slider: the value on screen at once, to the host every few pixels */
        if (sh_mix_drag) { int v = sh_mix_value(mx); if (v != sh_vol) { sh_vol = v; sh_draw_mix(); } }
        return;
    }
    if (cls == IDCMP_MOUSEBUTTONS && code == SELECTUP && sh_mix_drag) { sh_mix_drag = 0; sh_mix_set(sh_vol); return; }
    if (cls == IDCMP_MOUSEBUTTONS && code == SELECTDOWN) {
        if (my >= 38 && my < 68) { sh_mix_drag = 1; sh_vol = sh_mix_value(mx); sh_draw_mix(); return; }
        if (my >= 92 && my < 120 && mx >= 16 && mx < 108) { sh_audio("mute", sh_mute ? "0" : "1"); sh_draw_mix(); sh_draw_bar(); return; }
        if (my >= 132 && my < 160 && mx >= 16 && mx < 16 + (int)(sizeof sh_outputs / sizeof sh_outputs[0]) * 84) {
            sh_audio("out", sh_outputs[(mx - 16) / 84]);
            sh_draw_mix(); sh_draw_bar();
        }
    }
}

/* ---------------------------------------------------------------- overview */
static struct { struct Window *w; UBYTE *bm; int x, y, dw, dh; char title[48]; } sh_tiles[SH_MAXWIN];
static int sh_ntiles, sh_expo_hover = -1;
static struct Window *sh_order[SH_MAXWIN];
static int sh_order_n;
static void sh_overview_free(void)
{
    int i;
    for (i = 0; i < sh_ntiles; i++) { free(sh_tiles[i].bm); sh_tiles[i].bm = NULL; }
    sh_ntiles = 0;
}
static void sh_draw_overview(void)
{
    struct RastPort *rp;
    int i;
    if (!sh_expo) return;
    rp = sh_db_begin(sh_expo);
    sh_fill(rp, 0, 0, sh_expo->Width, sh_expo->Height, SH_BG);
    sh_text_c(rp, sh_expo->Width / 2, 18, SH_DIM, sh_ntiles ? "Overview - click a window, Esc to leave" : "No windows open", 0);
    for (i = 0; i < sh_ntiles; i++) {
        int x = sh_tiles[i].x, y = sh_tiles[i].y;
        ULONG frame = i == sh_expo_hover ? SH_ACCENT : SH_HOVER;
        sh_fill(rp, x - 3, y - 3, sh_tiles[i].dw + 6, sh_tiles[i].dh + 6, frame);
        if (sh_tiles[i].bm) sh_blit(sh_tiles[i].bm, rp, x, y, sh_tiles[i].dw, sh_tiles[i].dh);
        else sh_fill(rp, x, y, sh_tiles[i].dw, sh_tiles[i].dh, SH_PANEL);
        sh_text_c(rp, x + sh_tiles[i].dw / 2, y + sh_tiles[i].dh + 8, i == sh_expo_hover ? 0xFFFFFFFFu : SH_TEXT,
                  sh_tiles[i].title, sh_tiles[i].dw + 20);
    }
    sh_db_end(sh_expo, rp);
}
static void sh_overview_close(void)
{
    if (sh_expo) { sh_db_forget(sh_expo); CloseWindow(sh_expo); sh_expo = NULL; }
    sh_overview_free();
    sh_expo_hover = -1;
    sh_draw_bar();
}
static void sh_overview_open(void)
{
    int i, cols, rows, cw, ch, top = 44, W = g_screen_width, H = g_screen_height;
    if (sh_expo) { sh_overview_close(); return; }
    if (sh_menu) sh_menu_close();
    sh_peek_close();
    sh_collect();
    sh_overview_free();
    cols = 1;
    while (cols * cols < sh_nwins) cols++;
    rows = sh_nwins ? (sh_nwins + cols - 1) / cols : 1;
    cw = (W - 40) / cols; ch = (H - top - 20) / rows;
    /* Pictures first, the overview will cover the windows. Each window comes to the front for its
     * picture, so none shows another's parts; afterwards the old order comes back. */
    {
        struct Layer *l;
        ULONG lock = LockIBase(0);
        sh_order_n = 0;
        for (l = g_screen->LayerInfo.top_layer; l && l->back; l = l->back) ;
        for (; l && sh_order_n < SH_MAXWIN; l = l->front)        /* from the back to the front */
            if (l->Window && !sh_is_ours((struct Window *)l->Window)) sh_order[sh_order_n++] = (struct Window *)l->Window;
        UnlockIBase(lock);
    }
    for (i = 0; i < sh_nwins; i++) {
        struct Window *w = sh_wins[i].w;
        WindowToFront(w);
        Delay(3);                       /* the window's own task draws what was covered */
        int dw, dh, cx = 20 + (i % cols) * cw, cy = top + (i / cols) * ch;
        sh_fit(w->Width, w->Height, cw - 40, ch - 44, &dw, &dh);
        sh_tiles[i].w = w;
        sh_tiles[i].bm = sh_snapshot(w, dw, dh);
        sh_tiles[i].dw = dw; sh_tiles[i].dh = dh;
        sh_tiles[i].x = cx + (cw - dw) / 2; sh_tiles[i].y = cy + (ch - 24 - dh) / 2;
        strcpy(sh_tiles[i].title, sh_wins[i].title);
    }
    sh_ntiles = sh_nwins;
    for (i = 0; i < sh_order_n; i++) if (sh_window_alive(sh_order[i])) WindowToFront(sh_order[i]);
    sh_expo = OpenWindowTags(NULL, g_screen_borrowed ? WA_PubScreen : WA_CustomScreen, (IPTR)g_screen, WA_Left, 0, WA_Top, 0, WA_Width, W, WA_Height, H,
                             WA_Borderless, TRUE, WA_SmartRefresh, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                             WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_VANILLAKEY | IDCMP_REFRESHWINDOW, TAG_DONE);
    if (!sh_expo) { sh_overview_free(); return; }
    sh_draw_overview();
}
static int sh_overview_at(int mx, int my)
{
    int i;
    for (i = 0; i < sh_ntiles; i++)
        if (mx >= sh_tiles[i].x - 3 && mx < sh_tiles[i].x + sh_tiles[i].dw + 3 && my >= sh_tiles[i].y - 3 &&
            my < sh_tiles[i].y + sh_tiles[i].dh + 20) return i;
    return -1;
}
static void sh_overview_message(struct IntuiMessage *m)
{
    ULONG cls = m->Class;
    UWORD code = m->Code;
    int mx = m->MouseX, my = m->MouseY;
    ReplyMsg((struct Message *)m);
    if (cls == IDCMP_REFRESHWINDOW) { BeginRefresh(sh_expo); EndRefresh(sh_expo, TRUE); sh_draw_overview(); return; }
    if (cls == IDCMP_VANILLAKEY) { if (code == 27 || code == 13) sh_overview_close(); return; }
    if (cls == IDCMP_MOUSEMOVE) {
        int h = sh_overview_at(mx, my);
        if (h != sh_expo_hover) { sh_expo_hover = h; sh_draw_overview(); }
        return;
    }
    if (cls == IDCMP_MOUSEBUTTONS && (code == SELECTDOWN || code == MENUDOWN)) {
        int h = code == SELECTDOWN ? sh_overview_at(mx, my) : -1;
        struct Window *w = h >= 0 ? sh_tiles[h].w : NULL;
        sh_overview_close();
        if (w) sh_focus(w);
    }
}

/* ---------------------------------------------------------------- bar events */
static void sh_bar_message(struct IntuiMessage *m)
{
    ULONG cls = m->Class;
    UWORD code = m->Code;
    int mx = m->MouseX;
    ReplyMsg((struct Message *)m);
    if (cls == IDCMP_REFRESHWINDOW) { BeginRefresh(sh_bar); EndRefresh(sh_bar, TRUE); sh_draw_bar(); return; }
    if (cls == IDCMP_MOUSEMOVE) {
        int h = sh_bar_hit(mx);
        if (h < 0) h = -1;
        if (h != sh_hover) {
            sh_hover = h; sh_hover_ticks = 0;
            if (sh_peek && h != sh_peek_index) sh_peek_close();
            sh_draw_bar();
        }
        return;
    }
    if (cls == IDCMP_MOUSEBUTTONS && code == SELECTDOWN) {
        int h = sh_bar_hit(mx);
        sh_peek_close();
        if (h == -2) { sh_menu_open(); return; }
        if (h == -3) { sh_overview_open(); return; }
        if (h == -4) { sh_mix_open(); return; }
        if (h >= 0 && h < sh_nwins) {
            struct Window *w = sh_wins[h].w;
            if (w == IntuitionBase->ActiveWindow) WindowToBack(w);   /* a second click puts it away */
            else sh_focus(w);
            sh_draw_bar();
        }
    }
}

/* ---------------------------------------------------------------- guest tools: the display follows the host window
 * The host tells the size of its window's inside (EC64 board $130, ARMithlon door +$14). Once it
 * has stayed the same for a second, the largest mode that fits becomes the Workbench screen's mode:
 * the desktop lets go of the screen and SetIPrefs() changes it. QRX OS One 64's Intuition does that in
 * place with all windows open (SMC_INPLACE); the 32-bit one closes and opens the screen, which
 * windows of other programs prevent, so there this waits until they are closed. */
#include <intuition/iprefs.h>
#include <graphics/displayinfo.h>
#define SESSION_RESCREEN 9
static ULONG sh_view_last, sh_view_done;
static struct IScreenModePrefs sh_newmode;
static ULONG sh_host_view(void)
{
#if defined(__m68k64__)
    if (sh_board < 0) sh_sample();
    return sh_board ? SH_BOARD_L(0x130) : 0;
#else
    static int door = -1;
    if (door < 0) {
        ULONG magic = *(volatile ULONG *)0xFF000880UL, f = 0;
        door = 0;
        if (magic == 0x51383644UL) { f = *(volatile ULONG *)0xFF000890UL; door = (f & 4) != 0; }
    }
    return door ? *(volatile ULONG *)0xFF000894UL : 0;
#endif
}
/* The largest mode with at least 15 bits that fits into w x h; INVALID_ID when none */
static ULONG sh_best_mode(int w, int h, int *mw, int *mh)
{
    ULONG id = INVALID_ID, best = INVALID_ID;
    long best_area = 0;
    while ((id = NextDisplayInfo(id)) != INVALID_ID) {
        struct DimensionInfo di;
        int dw, dh;
        if (!GetDisplayInfoData(NULL, (UBYTE *)&di, sizeof di, DTAG_DIMS, id)) continue;
        if (di.MaxDepth < 15) continue;
        dw = di.Nominal.MaxX - di.Nominal.MinX + 1;
        dh = di.Nominal.MaxY - di.Nominal.MinY + 1;
        if (dw > w || dh > h || dw < 640 || dh < 400) continue;
        if ((long)dw * dh > best_area) { best_area = (long)dw * dh; best = id; *mw = dw; *mh = dh; }
    }
    return best;
}
static int sh_foreign_windows(void)
{
    int n = 0;
    struct Window *w;
    ULONG lock = LockIBase(0);
    for (w = g_screen->FirstWindow; w; w = w->NextWindow)
        if (!sh_is_ours(w) && w != g_terminal && w != g_files) n++;
    UnlockIBase(lock);
    return n;
}
static void sh_follow_host(void)
{
    ULONG v = sh_host_view();
    int vw = (int)(v >> 16), vh = (int)(v & 0xFFFF), mw = 0, mh = 0;
    ULONG mode;
    if (!v || !g_screen_borrowed) { sh_view_last = v; return; }
    if (v != sh_view_last) { sh_view_last = v; return; }     /* not stable yet */
    if (v == sh_view_done) return;
    mode = sh_best_mode(vw, vh, &mw, &mh);
    if (mode == INVALID_ID || (mw == g_screen->Width && mh == g_screen->Height)) { sh_view_done = v; sh_rescreen_note = 0; return; }
#if !defined(__m68k64__)
    /* QRX OS One 64's Intuition changes the screen in place (SMC_INPLACE); elsewhere it must close it */
    if (sh_foreign_windows()) { sh_rescreen_note = 1; return; }   /* again once they are closed */
#endif
    sh_rescreen_note = 0;
    sh_view_done = v;
    sh_newmode.smp_DisplayID = mode;
    sh_newmode.smp_Width = (UWORD)mw;
    sh_newmode.smp_Height = (UWORD)mh;
    sh_newmode.smp_Depth = g_screen_depth > 8 ? g_screen_depth : 24;
#if defined(__m68k64__)
    sh_newmode.smp_Control = 0x8000;         /* SMC_INPLACE: the windows of other programs stay */
#else
    sh_newmode.smp_Control = 0;
#endif
    g_session_action = SESSION_RESCREEN;
}
/* From the desktop's main loop once its windows are closed and the screen let go */
static void qrx_shell_rescreen(void)
{
    SetIPrefs(&sh_newmode, sizeof sh_newmode, IPREFS_TYPE_SCREENMODE);
}

/* ---------------------------------------------------------------- the timer: clock, load, hover, hot corner */
static void sh_timer_send(ULONG micro)
{
    if (!sh_timer_open || sh_timer_busy) return;
    sh_treq->tr_node.io_Command = TR_ADDREQUEST;
    sh_treq->tr_time.tv_secs = 0;
    sh_treq->tr_time.tv_micro = micro;
    SendIO((struct IORequest *)sh_treq);
    sh_timer_busy = 1;
}
static char sh_test[64];
static int sh_ticks, sh_corner = 1;     /* the pointer starts in the corner: armed once it leaves */
static void sh_tick(void)
{
    WORD px = g_screen->MouseX, py = g_screen->MouseY;
    sh_ticks++;
    /* the bar comes up when the pointer reaches the bottom edge */
    if (sh_bar && py >= g_screen_height - 2 && !sh_expo) WindowToFront(sh_bar);
    /* hot corner: top left opens the overview */
    if (px <= 1 && py <= 1) { if (!sh_corner) { sh_corner = 1; sh_overview_open(); } }
    else sh_corner = 0;
    /* a preview after half a second on a window button */
    if (sh_hover >= 0 && !sh_menu && !sh_expo) {
        if (++sh_hover_ticks == 2 && sh_peek_index != sh_hover) sh_peek_open(sh_hover);
    }
    if (sh_peek && strcmp(sh_test, "peek") && (py < g_screen_height - SH_BAR_H - SH_PEEK_H - 10 || sh_hover < 0)) sh_peek_close();
    if (sh_ticks % 60 == 1 && !sh_mix) sh_audio("get", NULL);      /* the volume, every 15 s */
    if (sh_ticks % 4 == 0) { sh_sample(); sh_draw_bar(); sh_follow_host(); }
    if (sh_test[0] && sh_ticks == 40) {
        if (!strcmp(sh_test, "menu")) sh_menu_open();
        else if (!strcmp(sh_test, "overview")) sh_overview_open();
        else if (!strcmp(sh_test, "users")) { sh_test[0] = 0; sh_users_panel(); }
        else if (!strncmp(sh_test, "wallpaper ", 10)) qrx_shell_set_wallpaper(sh_test + 10);
        else if (!strcmp(sh_test, "peek")) { sh_collect(); sh_bar_layout(); sh_hover = 0; sh_hover_ticks = 2; sh_peek_open(0); }
    }
    if (!strcmp(sh_test, "peek") && sh_ticks > 40) sh_hover = 0;     /* keep the test's preview open */
}

/* ---------------------------------------------------------------- open, close, the loop's part */
static void qrx_shell_open(void)
{
    if (!g_screen || sh_bar) return;
    qrx_wb_register();
    sh_sample();
    sh_login();
    sh_bar = OpenWindowTags(NULL, g_screen_borrowed ? WA_PubScreen : WA_CustomScreen, (IPTR)g_screen, WA_Left, 0, WA_Top, g_screen_height - SH_BAR_H,
                            WA_Width, g_screen_width, WA_Height, SH_BAR_H, WA_Borderless, TRUE, WA_SmartRefresh, TRUE,
                            WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                            WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_REFRESHWINDOW, TAG_DONE);
    sh_tport = CreateMsgPort();
    sh_treq = sh_tport ? (struct timerequest *)CreateIORequest(sh_tport, sizeof(*sh_treq)) : NULL;
    sh_timer_open = sh_treq && !OpenDevice((STRPTR)TIMERNAME, UNIT_VBLANK, (struct IORequest *)sh_treq, 0);
    sh_draw_bar();
    sh_timer_send(250000);
    {
        /* tests without a mouse: SYS:QRX/shelltest names what to open, 10 seconds after the start */
        BPTR fh = Open((STRPTR)"SYS:QRX/shelltest", MODE_OLDFILE);
        if (fh) {
            LONG n = Read(fh, sh_test, sizeof sh_test - 1);
            Close(fh);
            sh_test[n > 0 ? n : 0] = 0;
            { char *e = strchr(sh_test, '\n'); if (e) *e = 0; }
        }
    }
}
static void qrx_shell_close(void)
{
    qrx_topbar_close();
    qrx_wb_unregister();
    sh_peek_close();
    if (sh_menu) { sh_db_forget(sh_menu); CloseWindow(sh_menu); sh_menu = NULL; }
    if (sh_mix) { sh_db_forget(sh_mix); CloseWindow(sh_mix); sh_mix = NULL; }
    if (sh_expo) { sh_db_forget(sh_expo); CloseWindow(sh_expo); sh_expo = NULL; }
    sh_overview_free();
    if (sh_bar) { sh_db_forget(sh_bar); CloseWindow(sh_bar); sh_bar = NULL; }
    if (sh_timer_open) {
        if (sh_timer_busy) { AbortIO((struct IORequest *)sh_treq); WaitIO((struct IORequest *)sh_treq); }
        CloseDevice((struct IORequest *)sh_treq);
    }
    sh_timer_open = sh_timer_busy = 0;
    if (sh_treq) DeleteIORequest((struct IORequest *)sh_treq);
    if (sh_tport) DeleteMsgPort(sh_tport);
    sh_treq = NULL; sh_tport = NULL;
    if (g_screen) sh_release_pens();
}
static ULONG qrx_shell_sigmask(void)
{
    ULONG m = 0;
    if (sh_bar) m |= 1UL << sh_bar->UserPort->mp_SigBit;
    if (sh_menu) m |= 1UL << sh_menu->UserPort->mp_SigBit;
    if (sh_mix) m |= 1UL << sh_mix->UserPort->mp_SigBit;
    if (sh_expo) m |= 1UL << sh_expo->UserPort->mp_SigBit;
    if (sh_tport) m |= 1UL << sh_tport->mp_SigBit;
    return m | qrx_wb_sigmask();
}
static void qrx_shell_handle(ULONG signals)
{
    struct IntuiMessage *m;
    (void)signals;
    qrx_wb_handle();
    while (sh_bar && (m = (struct IntuiMessage *)GetMsg(sh_bar->UserPort))) sh_bar_message(m);
    while (sh_menu && (m = (struct IntuiMessage *)GetMsg(sh_menu->UserPort))) sh_menu_message(m);
    while (sh_mix && (m = (struct IntuiMessage *)GetMsg(sh_mix->UserPort))) sh_mix_message(m);
    while (sh_expo && (m = (struct IntuiMessage *)GetMsg(sh_expo->UserPort))) sh_overview_message(m);
    if (sh_timer_open && sh_timer_busy && CheckIO((struct IORequest *)sh_treq)) {
        WaitIO((struct IORequest *)sh_treq);
        sh_timer_busy = 0;
        sh_tick();
        qrx_topbar_tick();
        sh_timer_send(250000);
    }
}

/* ---------------------------------------------------------------- pictures */
static int sh_ends(const char *s, const char *e)
{
    int n = (int)strlen(s), k = (int)strlen(e), i;
    if (n < k) return 0;
    for (i = 0; i < k; i++) {
        int a = s[n - k + i], b = e[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (a != b) return 0;
    }
    return 1;
}
static int qrx_shell_is_picture(const char *name)
{
    return sh_ends(name, ".png") || sh_ends(name, ".bmp") || sh_ends(name, ".ppm") || sh_ends(name, ".pnm") ||
           sh_ends(name, ".jpg") || sh_ends(name, ".jpeg") || sh_ends(name, ".gif") || sh_ends(name, ".iff") ||
           sh_ends(name, ".ilbm") || sh_ends(name, ".qrxwp");
}

/* -- inflate (RFC 1951), enough for PNG */
struct sh_inf { const UBYTE *in; ULONG inlen, pos; ULONG bitbuf; int bitcnt; UBYTE *out; ULONG outlen, outpos; };
static int sh_bits(struct sh_inf *s, int n)
{
    ULONG v;
    while (s->bitcnt < n) {
        if (s->pos >= s->inlen) return -1;
        s->bitbuf |= (ULONG)s->in[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    v = s->bitbuf & ((1UL << n) - 1);
    s->bitbuf >>= n; s->bitcnt -= n;
    return (int)v;
}
struct sh_huff { short count[16]; short sym[320]; };
static void sh_huff_build(struct sh_huff *h, const UBYTE *len, int n)
{
    short offs[16];
    int i;
    memset(h->count, 0, sizeof h->count);
    for (i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = offs[i] + h->count[i];
    for (i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (short)i;
}
static int sh_decode(struct sh_inf *s, const struct sh_huff *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len < 16; len++) {
        int b = sh_bits(s, 1), count;
        if (b < 0) return -1;
        code |= b;
        count = h->count[len];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    return -1;
}
static int sh_put(struct sh_inf *s, int c)
{
    if (s->outpos >= s->outlen) return 0;
    s->out[s->outpos++] = (UBYTE)c;
    return 1;
}
static int sh_codes(struct sh_inf *s, const struct sh_huff *lc, const struct sh_huff *dc)
{
    static const short lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const short lext[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const short dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const short dext[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    for (;;) {
        int sym = sh_decode(s, lc);
        if (sym < 0) return 0;
        if (sym < 256) { if (!sh_put(s, sym)) return 0; }
        else if (sym == 256) return 1;
        else {
            int len, dist, e;
            sym -= 257;
            if (sym >= 29) return 0;
            e = sh_bits(s, lext[sym]); if (e < 0) return 0;
            len = lbase[sym] + e;
            sym = sh_decode(s, dc);
            if (sym < 0 || sym >= 30) return 0;
            e = sh_bits(s, dext[sym]); if (e < 0) return 0;
            dist = dbase[sym] + e;
            if ((ULONG)dist > s->outpos) return 0;
            while (len--) if (!sh_put(s, s->out[s->outpos - dist])) return 0;
        }
    }
}
static int sh_inflate(struct sh_inf *s)
{
    int last;
    do {
        int type;
        last = sh_bits(s, 1);
        type = sh_bits(s, 2);
        if (last < 0 || type < 0) return 0;
        if (type == 0) {
            ULONG n;
            s->bitbuf = 0; s->bitcnt = 0;
            if (s->pos + 4 > s->inlen) return 0;
            n = s->in[s->pos] | (s->in[s->pos + 1] << 8);
            s->pos += 4;
            if (s->pos + n > s->inlen) return 0;
            while (n--) if (!sh_put(s, s->in[s->pos++])) return 0;
        } else if (type == 1) {
            static struct sh_huff lc, dc;
            static int built;
            if (!built) {
                UBYTE l[288];
                int i;
                for (i = 0; i < 144; i++) l[i] = 8;
                for (; i < 256; i++) l[i] = 9;
                for (; i < 280; i++) l[i] = 7;
                for (; i < 288; i++) l[i] = 8;
                sh_huff_build(&lc, l, 288);
                for (i = 0; i < 30; i++) l[i] = 5;
                sh_huff_build(&dc, l, 30);
                built = 1;
            }
            if (!sh_codes(s, &lc, &dc)) return 0;
        } else if (type == 2) {
            static const UBYTE order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            UBYTE lens[320];
            struct sh_huff lc, dc, cc;
            int nlen = sh_bits(s, 5) + 257, ndist = sh_bits(s, 5) + 1, ncode = sh_bits(s, 4) + 4, i;
            if (nlen > 286 || ndist > 30) return 0;
            memset(lens, 0, sizeof lens);
            for (i = 0; i < ncode; i++) lens[order[i]] = (UBYTE)sh_bits(s, 3);
            sh_huff_build(&cc, lens, 19);
            for (i = 0; i < nlen + ndist;) {
                int sym = sh_decode(s, &cc), rep = 0, val = 0;
                if (sym < 0) return 0;
                if (sym < 16) { lens[i++] = (UBYTE)sym; continue; }
                if (sym == 16) { if (!i) return 0; val = lens[i - 1]; rep = 3 + sh_bits(s, 2); }
                else if (sym == 17) rep = 3 + sh_bits(s, 3);
                else rep = 11 + sh_bits(s, 7);
                if (i + rep > nlen + ndist) return 0;
                while (rep--) lens[i++] = (UBYTE)val;
            }
            sh_huff_build(&lc, lens, nlen);
            sh_huff_build(&dc, lens + nlen, ndist);
            if (!sh_codes(s, &lc, &dc)) return 0;
        } else return 0;
    } while (!last);
    return 1;
}
static ULONG sh_be32(const UBYTE *p) { return (ULONG)p[0] << 24 | (ULONG)p[1] << 16 | (ULONG)p[2] << 8 | p[3]; }
static int sh_paeth(int a, int b, int c)
{
    int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    return (pa <= pb && pa <= pc) ? a : pb <= pc ? b : c;
}
/* PNG, 8 bits per sample, not interlaced: gray, RGB, palette, gray+alpha, RGBA */
static UBYTE *sh_png(const UBYTE *d, ULONG n, int *w, int *h)
{
    ULONG pos = 8, idat = 0, iw = 0, ih = 0, x, y;
    int ctype = -1, depth = 0, bpp, interlace = 0;
    UBYTE pal[768], *z, *raw = NULL, *rgb = NULL;
    ULONG zlen = 0, stride;
    struct sh_inf s;
    if (n < 8 || memcmp(d, "\x89PNG", 4)) return NULL;
    z = (UBYTE *)malloc(n);
    if (!z) return NULL;
    memset(pal, 0, sizeof pal);
    while (pos + 8 <= n) {
        ULONG len = sh_be32(d + pos);
        const UBYTE *t = d + pos + 4, *c = d + pos + 8;
        if (pos + 12 + len > n) break;
        if (!memcmp(t, "IHDR", 4)) { iw = sh_be32(c); ih = sh_be32(c + 4); depth = c[8]; ctype = c[9]; interlace = c[12]; }
        else if (!memcmp(t, "PLTE", 4)) memcpy(pal, c, len > 768 ? 768 : len);
        else if (!memcmp(t, "IDAT", 4)) { memcpy(z + zlen, c, len); zlen += len; idat++; }
        else if (!memcmp(t, "IEND", 4)) break;
        pos += 12 + len;
    }
    if (!idat || depth != 8 || interlace || !iw || !ih || iw > 8192 || ih > 8192) { free(z); return NULL; }
    bpp = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (!bpp) { free(z); return NULL; }
    stride = iw * bpp;
    raw = (UBYTE *)malloc((stride + 1) * ih);
    rgb = (UBYTE *)malloc(iw * ih * 3);
    if (!raw || !rgb || zlen < 6) { free(z); free(raw); free(rgb); return NULL; }
    memset(&s, 0, sizeof s);
    s.in = z + 2; s.inlen = zlen - 2; s.out = raw; s.outlen = (stride + 1) * ih;
    if (!sh_inflate(&s) || s.outpos < s.outlen) { free(z); free(raw); free(rgb); return NULL; }
    free(z);
    for (y = 0; y < ih; y++) {
        UBYTE *row = raw + y * (stride + 1), f = row[0], *p = row + 1;
        UBYTE *up = y ? raw + (y - 1) * (stride + 1) + 1 : NULL;
        for (x = 0; x < stride; x++) {
            int a = x >= (ULONG)bpp ? p[x - bpp] : 0, b = up ? up[x] : 0, c = (up && x >= (ULONG)bpp) ? up[x - bpp] : 0;
            if (f == 1) p[x] = (UBYTE)(p[x] + a);
            else if (f == 2) p[x] = (UBYTE)(p[x] + b);
            else if (f == 3) p[x] = (UBYTE)(p[x] + ((a + b) >> 1));
            else if (f == 4) p[x] = (UBYTE)(p[x] + sh_paeth(a, b, c));
        }
        for (x = 0; x < iw; x++) {
            UBYTE *o = rgb + (y * iw + x) * 3, *q = p + x * bpp;
            if (ctype == 2 || ctype == 6) { o[0] = q[0]; o[1] = q[1]; o[2] = q[2]; }
            else if (ctype == 3) { o[0] = pal[q[0] * 3]; o[1] = pal[q[0] * 3 + 1]; o[2] = pal[q[0] * 3 + 2]; }
            else { o[0] = o[1] = o[2] = q[0]; }
        }
    }
    free(raw);
    *w = (int)iw; *h = (int)ih;
    return rgb;
}
/* BMP: uncompressed 24 or 32 bit */
static UBYTE *sh_bmp(const UBYTE *d, ULONG n, int *w, int *h)
{
    ULONG off, iw, x, y, stride;
    LONG ih;
    int bits, flip = 1;
    UBYTE *rgb;
    if (n < 54 || d[0] != 'B' || d[1] != 'M') return NULL;
    off = d[10] | d[11] << 8 | (ULONG)d[12] << 16 | (ULONG)d[13] << 24;
    iw = d[18] | d[19] << 8 | (ULONG)d[20] << 16 | (ULONG)d[21] << 24;
    ih = (LONG)(d[22] | d[23] << 8 | (ULONG)d[24] << 16 | (ULONG)d[25] << 24);
    bits = d[28] | d[29] << 8;
    if (ih < 0) { ih = -ih; flip = 0; }
    if ((bits != 24 && bits != 32) || !iw || !ih || iw > 8192 || ih > 8192 || (d[30] | d[31] << 8)) return NULL;
    stride = (iw * (bits / 8) + 3) & ~3UL;
    if (off + stride * (ULONG)ih > n) return NULL;
    rgb = (UBYTE *)malloc(iw * ih * 3);
    if (!rgb) return NULL;
    for (y = 0; y < (ULONG)ih; y++) {
        const UBYTE *row = d + off + (flip ? (ih - 1 - y) : y) * stride;
        for (x = 0; x < iw; x++) {
            const UBYTE *p = row + x * (bits / 8);
            UBYTE *o = rgb + (y * iw + x) * 3;
            o[0] = p[2]; o[1] = p[1]; o[2] = p[0];
        }
    }
    *w = (int)iw; *h = (int)ih;
    return rgb;
}
/* PPM P6, 8 bit; also .qrxwp */
static UBYTE *sh_ppm(const UBYTE *d, ULONG n, int *w, int *h)
{
    ULONG pos = 2, v[3];
    int k;
    UBYTE *rgb;
    if (n > 12 && !memcmp(d, "QRXW", 4)) {
        ULONG iw = sh_be32(d + 4), ih = sh_be32(d + 8);
        if (!iw || !ih || 12 + iw * ih * 3 > n) return NULL;
        rgb = (UBYTE *)malloc(iw * ih * 3);
        if (rgb) memcpy(rgb, d + 12, iw * ih * 3);
        *w = (int)iw; *h = (int)ih;
        return rgb;
    }
    if (n < 8 || d[0] != 'P' || d[1] != '6') return NULL;
    for (k = 0; k < 3; k++) {
        while (pos < n && (d[pos] == ' ' || d[pos] == '\n' || d[pos] == '\r' || d[pos] == '\t' || d[pos] == '#')) {
            if (d[pos] == '#') while (pos < n && d[pos] != '\n') pos++;
            else pos++;
        }
        v[k] = 0;
        while (pos < n && d[pos] >= '0' && d[pos] <= '9') v[k] = v[k] * 10 + (d[pos++] - '0');
    }
    pos++;
    if (v[2] != 255 || !v[0] || !v[1] || pos + v[0] * v[1] * 3 > n) return NULL;
    rgb = (UBYTE *)malloc(v[0] * v[1] * 3);
    if (rgb) memcpy(rgb, d + pos, v[0] * v[1] * 3);
    *w = (int)v[0]; *h = (int)v[1];
    return rgb;
}
/* Other formats through datatypes, where the system has them */
static UBYTE *sh_datatype(const char *path, int *w, int *h)
{
    Object *o;
    struct BitMapHeader *bmh = NULL;
    UBYTE *rgb = NULL;
    if (!DataTypesBase) DataTypesBase = OpenLibrary((STRPTR)"datatypes.library", 39);
    if (!DataTypesBase) return NULL;
    o = NewDTObject((APTR)path, DTA_GroupID, GID_PICTURE, PDTA_DestMode, PMODE_V43, PDTA_Remap, FALSE, TAG_DONE);
    if (!o) return NULL;
    if (GetDTAttrs(o, PDTA_BitMapHeader, (IPTR)&bmh, TAG_DONE) && bmh && bmh->bmh_Width && bmh->bmh_Height) {
        rgb = (UBYTE *)malloc((ULONG)bmh->bmh_Width * bmh->bmh_Height * 3);
        if (rgb) {
            struct pdtBlitPixelArray m;
            memset(&m, 0, sizeof m);
            m.MethodID = PDTM_READPIXELARRAY;
            m.pbpa_PixelData = rgb; m.pbpa_PixelFormat = PBPAFMT_RGB; m.pbpa_PixelArrayMod = bmh->bmh_Width * 3;
            m.pbpa_Left = 0; m.pbpa_Top = 0; m.pbpa_Width = bmh->bmh_Width; m.pbpa_Height = bmh->bmh_Height;
            if (DoMethodA(o, (Msg)&m)) { *w = bmh->bmh_Width; *h = bmh->bmh_Height; }
            else { free(rgb); rgb = NULL; }
        }
    }
    DisposeDTObject(o);
    return rgb;
}
static UBYTE *sh_load_picture(const char *path, int *w, int *h)
{
    BPTR fh = Open((STRPTR)path, MODE_OLDFILE);
    UBYTE *d, *rgb = NULL;
    LONG n;
    if (!fh) return NULL;
    Seek(fh, 0, OFFSET_END);
    n = Seek(fh, 0, OFFSET_BEGINNING);
    d = n > 0 ? (UBYTE *)malloc((ULONG)n) : NULL;
    if (d && Read(fh, d, n) == n) {
        rgb = sh_png(d, (ULONG)n, w, h);
        if (!rgb) rgb = sh_bmp(d, (ULONG)n, w, h);
        if (!rgb) rgb = sh_ppm(d, (ULONG)n, w, h);
    }
    free(d);
    Close(fh);
    if (!rgb) rgb = sh_datatype(path, w, h);
    return rgb;
}
/* The picture as the wallpaper "Custom": fitted to the screen (filled, the rest cut off) */
static int qrx_shell_set_wallpaper(const char *path)
{
    int iw = 0, ih = 0, sw = g_screen_width, shh = g_screen_height, x, y;
    UBYTE *img = sh_load_picture(path, &iw, &ih), hdr[12];
    char out[96];
    BPTR fh, l;
    long sx, sy, sc, ox, oy;
    UBYTE *line;
    if (!img) return 0;
    l = CreateDir((STRPTR)"SYS:QRX"); if (l) UnLock(l);
    l = CreateDir((STRPTR)"SYS:QRX/Wallpapers"); if (l) UnLock(l);
    snprintf(out, sizeof out, "SYS:QRX/Wallpapers/Custom-%dx%d.qrxwp", sw, shh);
    fh = Open((STRPTR)out, MODE_NEWFILE);
    line = (UBYTE *)malloc((ULONG)sw * 3);
    if (!fh || !line) { if (fh) Close(fh); free(line); free(img); return 0; }
    memcpy(hdr, "QRXW", 4);
    hdr[4] = (UBYTE)(sw >> 24); hdr[5] = (UBYTE)(sw >> 16); hdr[6] = (UBYTE)(sw >> 8); hdr[7] = (UBYTE)sw;
    hdr[8] = (UBYTE)(shh >> 24); hdr[9] = (UBYTE)(shh >> 16); hdr[10] = (UBYTE)(shh >> 8); hdr[11] = (UBYTE)shh;
    Write(fh, hdr, 12);
    sx = (long)iw * 4096 / sw; sy = (long)ih * 4096 / shh; sc = sx < sy ? sx : sy;
    ox = ((long)iw * 4096 - sc * sw) / 2; oy = ((long)ih * 4096 - sc * shh) / 2;
    for (y = 0; y < shh; y++) {
        const UBYTE *row = img + ((oy + sc * y) >> 12) * iw * 3;
        for (x = 0; x < sw; x++) {
            const UBYTE *p = row + ((ox + sc * x) >> 12) * 3;
            line[x * 3] = p[0]; line[x * 3 + 1] = p[1]; line[x * 3 + 2] = p[2];
        }
        Write(fh, line, sw * 3);
    }
    Close(fh);
    free(line);
    free(img);
    strcpy(g_wallpaper, "Custom");
    qrx_wallpaper_forget();
    redraw_desktop();
    save_preferences();
    return 1;
}

/* ---- One look for everything: the Intuition window decorator follows the desktop's look.
 * QRX, WIN and MAC are the themes in SYS:Themes (themes/make-themes.py), AMI is bare Intuition.
 * C:Decoration (patched, see aros-qrx/aros-5b5fd4c-qrx-intuition-decor-switch.patch) redecorates
 * the windows that are already open; without it (QRX OS One 32) nothing happens. */
static char g_decor_applied[80];

static void qrx_decor_apply(void)
{
    static const char *const theme[] = { "QRX", "WIN", "MAC" };
    char cmd[80], dir[64];
    BPTR lock, in, out;

    lock = Lock((STRPTR)"C:Decoration", ACCESS_READ);
    if (!lock)
        return;
    UnLock(lock);
    /* a theme chosen in QRX Settings (an imported AROS theme too) wins over the look's */
    dir[0] = 0;
    if (g_theme[0]) {
        snprintf(dir, sizeof(dir), "SYS:Themes/%s", g_theme);
        lock = Lock((STRPTR)dir, ACCESS_READ);
        if (lock) UnLock(lock);
        else dir[0] = 0;
    }
    if (dir[0]) {
        snprintf(cmd, sizeof(cmd), "C:Decoration \"%s\"", dir);
    } else if (g_look == LOOK_AMIGAOS || (int)g_look < 0 || (int)g_look > 2) {
        strcpy(cmd, "C:Decoration BUILTIN");
    } else {
        snprintf(dir, sizeof(dir), "SYS:Themes/%s", theme[g_look]);
        lock = Lock((STRPTR)dir, ACCESS_READ);
        if (!lock)
            return;
        UnLock(lock);
        snprintf(cmd, sizeof(cmd), "C:Decoration %s", dir);
    }
    if (!strcmp(cmd, g_decor_applied))
        return;
    strcpy(g_decor_applied, cmd);
    in = Open((STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((STRPTR)"NIL:", MODE_NEWFILE);
    /* Decoration detaches itself the first time and only passes the theme on later,
     * so this returns quickly; synchronous keeps two switches from racing (and a
     * synchronous SystemTags() leaves the streams to us) */
    SystemTags((STRPTR)cmd, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out, TAG_DONE);
    if (in) Close(in);
    if (out) Close(out);
}

#include "qrx_topbar.c"
#include "qrx_wbhandler.c"
