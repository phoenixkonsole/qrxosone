/* QRX Settings: one place for the essential settings, laid out like the System Settings of
 * current macOS: a sidebar with a search field and grouped, coloured entries on the left, the
 * chosen page with rounded cards on the right. The colours follow the desktop's look (QRX, WIN,
 * MAC, AMI). The gear in QRXDesktop's top bar opens it.
 *
 *  - Appearance: the look, the window theme (SYS:Themes), the import of AROS themes, fonts,
 *    colours and window behaviour (the AROS editors Font, Palette, IControl).
 *  - Desktop & Wallpaper, Mouse & Pointer: wallpaper and pointer of QRXDesktop.
 *  - Everything else opens the program that owns it: the AROS preferences editors in SYS:Prefs
 *    (ScreenMode, Input, Pointer, Printer, Time, Locale, AHI, Network) and the QRX panels
 *    (QRXWireless, QRXNetwork, QRXIPFSPrefs, QRXInfo, QRXHardware, QRXAppStore). An entry whose
 *    program is not installed says so.
 *
 * The desktop is told through its port QRXDESKTOP and applies and saves the choice at once.
 *
 * Theme import: AROS window themes (images/Themes of AROS, Aminet) have the same format as the
 * themes QRX OS One's decorator reads (C:Decoration). The importer copies the theme's System
 * and Menu drawers into SYS:Themes/<name>, leaves out what only Wanderer and Zune read
 * (Env-Archive, images), fills in the images and the menu configuration a theme lacks from the
 * QRX theme so that every gadget can be drawn, and notes what it did in SYS:Themes/<name>/QRX-Import.
 * A drawer that holds several themes (a Themes drawer, an unpacked archive) imports all of them. */
#include <exec/types.h>
#include <exec/ports.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <intuition/intuition.h>
#include <libraries/asl.h>
#include <libraries/gadtools.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/datetime.h>
#include <dos/dostags.h>
#include <graphics/rpattr.h>
#include <graphics/gfxbase.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <proto/asl.h>
#include <proto/gadtools.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "../../qrxlocale/qrx_syslocale.h"   /* the system's language for every layer */
#include <stdio.h>
#include <stdlib.h>

struct Library *CyberGfxBase, *AslBase, *GadToolsBase;
/* look: 0 QRX, 1 WIN, 2 MAC, 3 AMI, -1 unchanged; theme: a drawer of SYS:Themes, "" follows the look */
struct QRXDesktopLook { struct Message msg; char wallpaper[64]; LONG pointer; LONG look; char theme[32]; };

#define WW 800            /* inner size */
#define WH 560
#define SIDE_W 220
#define PANE_X 240
#define TH_W 320
#define TH_H 180
#define MAX_WALL 32
#define MAX_THEME 16

/* ------------------------------------------------------------------ state */
static struct Window *g_win;
static char g_names[MAX_WALL][64];
static int g_count, g_cur, g_ptr, g_look;
static char g_theme[32];
static char g_themes[MAX_THEME][32];
static int g_nthemes;
static char g_search[24];
static int g_page = 3;    /* Appearance */
static char g_status[120];
static const char *const g_looks[] = { "QRX", "WIN", "MAC", "AMI" };
static const char *const g_pointers[] = { "macOS arrow", "QRX neon", "Amiga style", "Crosshair", "Large white" };
#define NPTR 5
static uint8_t g_thumb[TH_W * TH_H * 3];
static int g_thumb_for = -1;

/* ------------------------------------------------------------------ colours per look */
struct pal { ULONG bg, side, card, line, text, dim, accent, acc_text, sel, sel_text, field; };
static const struct pal g_pals[4] = {
    /* QRX */ { 0x0F172A, 0x111827, 0x1E293B, 0x334155, 0xE2E8F0, 0x94A3B8, 0x37E6C8, 0x0F172A, 0x2B3A58, 0xFFFFFF, 0x0B1220 },
    /* WIN */ { 0xF3F3F3, 0xEBEBEB, 0xFFFFFF, 0xE0E0E0, 0x1B1B1B, 0x616161, 0x0067C0, 0xFFFFFF, 0xDDE7F3, 0x1B1B1B, 0xFFFFFF },
    /* MAC */ { 0xF2F2F7, 0xE6E6EB, 0xFFFFFF, 0xDCDCE0, 0x1D1D1F, 0x6E6E73, 0x007AFF, 0xFFFFFF, 0x007AFF, 0xFFFFFF, 0xFFFFFF },
    /* AMI */ { 0xAAAAAA, 0x999999, 0xBBBBBB, 0x666666, 0x000000, 0x333333, 0x6688BB, 0xFFFFFF, 0x6688BB, 0xFFFFFF, 0xCCCCCC },
};
#define P (g_pals[g_look & 3])

/* ------------------------------------------------------------------ files */
static int exists(const char *p)
{
    BPTR l = Lock((STRPTR)p, ACCESS_READ);
    if (l) { UnLock(l); return 1; }
    return 0;
}
static const char *first_of(const char *a, const char *b, const char *c)
{
    if (a && exists(a)) return a;
    if (b && exists(b)) return b;
    if (c && exists(c)) return c;
    return NULL;
}
static int run_quiet(const char *cmd)
{
    BPTR in = Open((STRPTR)"NIL:", MODE_OLDFILE), out = Open((STRPTR)"NIL:", MODE_NEWFILE);
    LONG rc = SystemTags((STRPTR)cmd, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out, TAG_DONE);
    if (in) Close(in);
    if (out) Close(out);
    return rc == 0;
}
static void launch(const char *cmd)
{
    char line[160];
    snprintf(line, sizeof(line), "\"%s\"", cmd);
    if (SystemTags((STRPTR)line, SYS_Asynch, TRUE, SYS_Input, 0, SYS_Output, 0, TAG_DONE) == -1)
        snprintf(g_status, sizeof(g_status), "Could not start %s", cmd);
    else
        snprintf(g_status, sizeof(g_status), "Opened %s", cmd);
}

static void add_name(const char *n)
{
    int i;
    for (i = 0; i < g_count; i++) if (!strcmp(g_names[i], n)) return;
    if (g_count < MAX_WALL) { strncpy(g_names[g_count], n, 63); g_count++; }
}
static void scan_wallpapers(void)
{
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
    BPTR l = Lock((STRPTR)"SYS:QRX/Wallpapers", ACCESS_READ);
    if (l && fib && Examine(l, fib)) {
        while (ExNext(l, fib)) {
            char n[108], *dash;
            size_t len = strlen(fib->fib_FileName);
            if (len < 6 || strcmp(fib->fib_FileName + len - 6, ".qrxwp")) continue;
            strncpy(n, fib->fib_FileName, sizeof(n) - 1);
            n[sizeof(n) - 1] = 0;
            dash = strrchr(n, '-');
            if (dash) { *dash = 0; add_name(n); }
        }
    }
    if (l) UnLock(l);
    if (fib) FreeDosObject(DOS_FIB, fib);
    add_name("Classic");
}
static void scan_themes(void)
{
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
    BPTR l = Lock((STRPTR)"SYS:Themes", ACCESS_READ);
    g_nthemes = 0;
    if (l && fib && Examine(l, fib)) {
        while (ExNext(l, fib) && g_nthemes < MAX_THEME) {
            char cfg[96];
            if (fib->fib_DirEntryType <= 0) continue;
            snprintf(cfg, sizeof(cfg), "SYS:Themes/%s/System/Config", fib->fib_FileName);
            if (!exists(cfg)) continue;
            strncpy(g_themes[g_nthemes], fib->fib_FileName, 31);
            g_themes[g_nthemes][31] = 0;
            g_nthemes++;
        }
    }
    if (l) UnLock(l);
    if (fib) FreeDosObject(DOS_FIB, fib);
}
static void load_config(void)
{
    char buf[160], cur[64] = "Convergence";
    int i;
    BPTR fh = Open((STRPTR)"SYS:QRX/Prefs/desktop.cfg", MODE_OLDFILE);
    g_ptr = 1;
    g_look = 0;
    g_theme[0] = 0;
    if (fh) {
        while (FGets(fh, buf, sizeof(buf))) {
            size_t n = strlen(buf);
            while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
            if (!strncmp(buf, "wallpaper=", 10)) strncpy(cur, buf + 10, sizeof(cur) - 1);
            else if (!strncmp(buf, "pointer=", 8)) g_ptr = atoi(buf + 8);
            else if (!strncmp(buf, "theme=", 6)) { strncpy(g_theme, buf + 6, sizeof(g_theme) - 1); g_theme[sizeof(g_theme) - 1] = 0; }
            else if (!strncmp(buf, "look=", 5)) {
                const char *l = buf + 5;
                g_look = !strcmp(l, "windows") ? 1 : !strcmp(l, "macos") ? 2 : !strcmp(l, "amigaos") ? 3 : 0;
            }
        }
        Close(fh);
    }
    if (g_ptr < 0 || g_ptr >= NPTR) g_ptr = 1;
    for (i = 0; i < g_count; i++) if (!strcmp(g_names[i], cur)) g_cur = i;
}

/* the desktop applies and saves every choice at once */
static int apply(void)
{
    struct MsgPort *reply = CreateMsgPort(), *port;
    struct QRXDesktopLook m;
    int ok = 0;
    if (!reply) return 0;
    memset(&m, 0, sizeof(m));
    m.msg.mn_ReplyPort = reply;
    m.msg.mn_Length = sizeof(m);
    strncpy(m.wallpaper, g_names[g_cur], sizeof(m.wallpaper) - 1);
    m.pointer = g_ptr;
    m.look = g_look;
    strncpy(m.theme, g_theme, sizeof(m.theme) - 1);
    Forbid();
    port = FindPort((STRPTR)"QRXDESKTOP");
    if (port) { PutMsg(port, &m.msg); ok = 1; }
    Permit();
    if (ok) { WaitPort(reply); GetMsg(reply); }
    DeleteMsgPort(reply);
    if (!ok) snprintf(g_status, sizeof(g_status), "QRXDesktop is not running: nothing applied");
    return ok;
}

/* ------------------------------------------------------------------ theme import */
static const char *const g_need[] = {
    "Close", "Depth", "Zoom", "Size", "Titlebar", "STitlebar", "SDepth",
    "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight", "Container", "Knob", NULL
};

static void path_join(char *d, int n, const char *a, const char *b)
{
    int l;
    strncpy(d, a, n - 1);
    d[n - 1] = 0;
    l = strlen(d);
    if (l && d[l - 1] != ':' && d[l - 1] != '/' && l < n - 1) { d[l++] = '/'; d[l] = 0; }
    strncat(d, b, n - 1 - strlen(d));
}

static int is_theme(const char *dir)
{
    char p[300];
    path_join(p, sizeof(p), dir, "System/Config");
    return exists(p);
}

/* one theme drawer into SYS:Themes; returns 1 when imported */
static int import_one(const char *src, char *report, int rn)
{
    char name[32], dst[96], a[300], b[300], cmd[700], filled[200];
    const char *leaf = FilePart((STRPTR)src);
    int i, k;
    BPTR fh;

    /* the theme's name: its drawer (a volume root has none) */
    k = 0;
    for (i = 0; leaf[i] && k < 30; i++) {
        char c = leaf[i];
        if (c == '/' || c == ':' || c == '"') continue;
        name[k++] = c;
    }
    name[k] = 0;
    if (!name[0]) strcpy(name, "Imported");
    snprintf(dst, sizeof(dst), "SYS:Themes/%s", name);
    if (!exists("SYS:Themes")) {
        BPTR l = CreateDir((STRPTR)"SYS:Themes");
        if (l) UnLock(l);
    }
    if (!exists(dst)) {
        BPTR l = CreateDir((STRPTR)dst);
        if (l) UnLock(l);
    }
    /* System and Menu only: Env-Archive (Wanderer, Zune prefs) and images (Zune) stay behind */
    path_join(a, sizeof(a), src, "System");
    path_join(b, sizeof(b), dst, "System");
    snprintf(cmd, sizeof(cmd), "C:Copy \"%s\" TO \"%s\" ALL QUIET", a, b);
    if (!run_quiet(cmd) || !exists(b)) {
        snprintf(report, rn, "Import of %s failed: could not copy its System drawer", name);
        return 0;
    }
    path_join(a, sizeof(a), src, "Menu");
    if (exists(a)) {
        path_join(b, sizeof(b), dst, "Menu");
        snprintf(cmd, sizeof(cmd), "C:Copy \"%s\" TO \"%s\" ALL QUIET", a, b);
        run_quiet(cmd);
    }
    /* what the decorator needs and the theme lacks comes from the QRX theme */
    filled[0] = 0;
    for (i = 0; g_need[i]; i++) {
        snprintf(a, sizeof(a), "%s/System/%s", dst, g_need[i]);
        if (exists(a)) continue;
        snprintf(b, sizeof(b), "SYS:Themes/QRX/System/%s", g_need[i]);
        if (!exists(b)) continue;
        snprintf(cmd, sizeof(cmd), "C:Copy \"%s\" TO \"%s\" ALL QUIET", b, a);
        if (run_quiet(cmd)) {
            if (filled[0]) strncat(filled, ", ", sizeof(filled) - strlen(filled) - 1);
            strncat(filled, g_need[i], sizeof(filled) - strlen(filled) - 1);
        }
    }
    snprintf(a, sizeof(a), "%s/Menu/Config", dst);
    if (!exists(a) && exists("SYS:Themes/QRX/Menu")) {
        snprintf(b, sizeof(b), "%s/Menu", dst);
        snprintf(cmd, sizeof(cmd), "C:Copy \"SYS:Themes/QRX/Menu\" TO \"%s\" ALL QUIET", b);
        if (run_quiet(cmd)) {
            if (filled[0]) strncat(filled, ", ", sizeof(filled) - strlen(filled) - 1);
            strncat(filled, "Menu", sizeof(filled) - strlen(filled) - 1);
        }
    }
    snprintf(a, sizeof(a), "%s/QRX-Import", dst);
    fh = Open((STRPTR)a, MODE_NEWFILE);
    if (fh) {
        snprintf(cmd, sizeof(cmd), "Imported by QRX Settings from %s\nFilled in from SYS:Themes/QRX: %s\n",
                 src, filled[0] ? filled : "nothing");
        FPuts(fh, (STRPTR)cmd);
        Close(fh);
    }
    if (filled[0]) snprintf(report, rn, "Imported %s (added from QRX: %s)", name, filled);
    else snprintf(report, rn, "Imported %s", name);
    strncpy(g_theme, name, sizeof(g_theme) - 1);
    g_theme[sizeof(g_theme) - 1] = 0;
    return 1;
}

/* a theme drawer, or a drawer of themes (one or two levels down) */
static int import_tree(const char *dir, int depth, char *report, int rn, int *count)
{
    struct FileInfoBlock *fib;
    BPTR l;
    if (is_theme(dir)) {
        if (import_one(dir, report, rn)) (*count)++;
        return *count;
    }
    if (depth >= 2) return *count;
    fib = AllocDosObject(DOS_FIB, NULL);
    l = Lock((STRPTR)dir, ACCESS_READ);
    if (l && fib && Examine(l, fib)) {
        /* collect first: importing writes while the drawer is examined otherwise */
        char subs[24][108];
        int n = 0, i;
        while (ExNext(l, fib) && n < 24)
            if (fib->fib_DirEntryType > 0) { strncpy(subs[n], fib->fib_FileName, 107); subs[n][107] = 0; n++; }
        UnLock(l);
        l = 0;
        for (i = 0; i < n; i++) {
            char p[300];
            path_join(p, sizeof(p), dir, subs[i]);
            import_tree(p, depth + 1, report, rn, count);
        }
    }
    if (l) UnLock(l);
    if (fib) FreeDosObject(DOS_FIB, fib);
    return *count;
}

/* the import without a requester (IMPORT argument): status in g_status */
static void import_from(const char *dir)
{
    char report[160];
    int count = 0;
    report[0] = 0;
    import_tree(dir, 0, report, sizeof(report), &count);
    if (!count) snprintf(g_status, sizeof(g_status), "No AROS theme in %s (it needs System/Config)", dir);
    else if (count == 1) snprintf(g_status, sizeof(g_status), "%s", report);
    else snprintf(g_status, sizeof(g_status), "Imported %d themes; %s is in use", count, g_theme);
    if (count) { scan_themes(); apply(); }
}

static void import_themes(void)
{
    struct FileRequester *fr;
    char dir[300], report[160];
    int count = 0;
    if (!AslBase) { snprintf(g_status, sizeof(g_status), "The importer needs asl.library"); return; }
    fr = (struct FileRequester *)AllocAslRequestTags(ASL_FileRequest,
            ASLFR_Window, (IPTR)g_win, ASLFR_TitleText, (IPTR)"Import AROS theme: choose its drawer",
            ASLFR_DrawersOnly, TRUE, ASLFR_InitialDrawer, (IPTR)"RAM:", TAG_DONE);
    if (!fr) return;
    if (AslRequestTags(fr, TAG_DONE)) {
        strncpy(dir, (const char *)fr->fr_Drawer, sizeof(dir) - 1);
        dir[sizeof(dir) - 1] = 0;
        report[0] = 0;
        import_tree(dir, 0, report, sizeof(report), &count);
        if (!count) snprintf(g_status, sizeof(g_status), "No AROS theme in %s (it needs System/Config)", dir);
        else if (count == 1) snprintf(g_status, sizeof(g_status), "%s", report);
        else snprintf(g_status, sizeof(g_status), "Imported %d themes; %s is in use", count, g_theme);
        if (count) { scan_themes(); apply(); }
    }
    FreeAslRequest(fr);
}

/* ------------------------------------------------------------------ drawing helpers */
static struct RastPort *R;
static int OX, OY;          /* inner origin */
static int g_draw = 1, g_hx, g_hy;
enum { A_NONE, A_DISPLAY_PAGE, A_DISPLAY, A_PAGE, A_RUN, A_LOOK, A_THEME, A_IMPORT, A_WALL, A_PTR, A_SEARCH };
static struct { int kind, val; const char *cmd; } g_act;

static void colour(ULONG rgb) { SetRPAttrs(R, RPTAG_PenMode, FALSE, RPTAG_FgColor, 0xFF000000UL | rgb, TAG_DONE); }
static void box(ULONG rgb, int x0, int y0, int x1, int y1) { if (x1 < x0 || y1 < y0) return; colour(rgb); RectFill(R, OX + x0, OY + y0, OX + x1, OY + y1); }
static int isq(int v) { int r = 0; while ((r + 1) * (r + 1) <= v) r++; return r; }
static void rbox(ULONG rgb, int x0, int y0, int x1, int y1, int r)
{
    int k;
    if (r * 2 > y1 - y0) r = (y1 - y0) / 2;
    colour(rgb);
    for (k = 0; k < r; k++) {
        int in = r - isq(r * r - (r - k) * (r - k));
        RectFill(R, OX + x0 + in, OY + y0 + k, OX + x1 - in, OY + y0 + k);
        RectFill(R, OX + x0 + in, OY + y1 - k, OX + x1 - in, OY + y1 - k);
    }
    if (y1 - r >= y0 + r) RectFill(R, OX + x0, OY + y0 + r, OX + x1, OY + y1 - r);
}
static int tw(const char *s) { return TextLength(R, (STRPTR)s, strlen(s)); }
static void text(ULONG rgb, int x, int y, const char *s)
{
    colour(rgb);
    SetDrMd(R, JAM1);
    Move(R, OX + x, OY + y);
    Text(R, (STRPTR)s, strlen(s));
}
static void bold(ULONG rgb, int x, int y, const char *s) { text(rgb, x, y, s); text(rgb, x + 1, y, s); }
static int hit(int x0, int y0, int x1, int y1) { return !g_draw && g_hx >= x0 && g_hx <= x1 && g_hy >= y0 && g_hy <= y1; }
static void act(int kind, int val, const char *cmd) { g_act.kind = kind; g_act.val = val; g_act.cmd = cmd; }

/* ------------------------------------------------------------------ the sidebar */
struct item { const char *label, *keys, *badge; ULONG colour; int group; };
static const struct item g_items[] = {
    { "Wi-Fi & Bluetooth", "wireless wlan bluetooth bt", "WB", 0x0A84FF, 0 },
    { "Network", "ethernet ip tcp dns proxy internet", "NW", 0x0A84FF, 0 },
    { "IPFS", "p2p peer pins network", "IP", 0x30B0C7, 0 },
    { "Sound", "audio volume ahi output speaker", "SN", 0xFF375F, 1 },
    { "General", "about system version memory software update hardware", "GE", 0x8E8E93, 2 },
    { "Appearance", "look theme dark light windows mac amiga import aros fonts colours colors", "AP", 0x1C1C1E, 2 },
    { "Desktop & Wallpaper", "background wallpaper desktop picture", "DW", 0x32ADE6, 2 },
    { "Displays", "screen resolution screenmode monitor", "DI", 0x0A84FF, 2 },
    { "Keyboard", "keymap layout repeat input", "KB", 0x8E8E93, 3 },
    { "Mouse & Pointer", "mouse pointer cursor speed double click", "MP", 0x8E8E93, 3 },
    { "Printers", "printer print", "PR", 0x8E8E93, 3 },
    { "Date & Time", "clock time date timezone", "DT", 0x0A84FF, 4 },
    { "Language & Region", "locale country language region", "LR", 0x0A84FF, 4 },
    { "Storage", "disk volumes space free drive", "ST", 0x8E8E93, 5 },
};
#define NITEMS (int)(sizeof(g_items) / sizeof(g_items[0]))

static int ci_has(const char *s, const char *f)
{
    int n = strlen(f), i, k;
    if (!n) return 1;
    for (i = 0; s[i]; i++) {
        for (k = 0; k < n; k++) {
            int a = s[i + k], b = f[k];
            if (!a) break;
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
        }
        if (k == n) return 1;
    }
    return 0;
}
static int item_shown(int i) { return ci_has(g_items[i].label, g_search) || ci_has(g_items[i].keys, g_search); }

static void sidebar(void)
{
    int i, y, last = -1;
    char s[40];
    if (g_draw) {
        box(P.side, 0, 0, SIDE_W - 1, WH - 1);
        box(P.line, SIDE_W - 1, 0, SIDE_W - 1, WH - 1);
    }
    /* search field */
    if (g_draw) {
        rbox(P.field, 12, 10, SIDE_W - 13, 32, 7);
        snprintf(s, sizeof(s), "%s%s", g_search, g_search[0] ? "_" : "");
        text(g_search[0] ? P.text : P.dim, 32, 25, g_search[0] ? s : "Search");
        colour(P.dim);
        DrawEllipse(R, OX + 22, OY + 19, 4, 4);
        Move(R, OX + 25, OY + 22); Draw(R, OX + 28, OY + 25);
    }
    if (hit(12, 10, SIDE_W - 13, 32)) act(A_SEARCH, 0, NULL);
    /* the account card */
    if (g_draw) {
        rbox(P.accent, 14, 44, 49, 79, 17);
        bold(P.acc_text, 27, 66, "Q");
        bold(P.text, 60, 58, sizeof(void *) == 8 ? "QRX OS One 64" : "QRX OS One");
        text(P.dim, 60, 72, "System Settings");
    }
    y = 96;
    for (i = 0; i < NITEMS; i++) {
        int sel = (i == g_page);
        if (!item_shown(i)) continue;
        if (last >= 0 && g_items[i].group != last) y += 9;
        last = g_items[i].group;
        if (y > WH - 26) break;
        if (g_draw) {
            if (sel) rbox(P.sel, 8, y, SIDE_W - 9, y + 21, 6);
            rbox(g_items[i].colour, 14, y + 2, 31, y + 19, 4);
            text(0xFFFFFF, 15 + (17 - tw(g_items[i].badge)) / 2, y + 15, g_items[i].badge);
            text(sel ? P.sel_text : P.text, 40, y + 15, g_items[i].label);
        }
        if (hit(8, y, SIDE_W - 9, y + 21)) act(A_PAGE, i, NULL);
        y += 24;
    }
}

/* ------------------------------------------------------------------ page widgets */
static int g_y;           /* the page's current line */
static int g_card_y0, g_card_rows;
#define PX0 PANE_X
#define PX1 (WW - 20)

static void title(const char *t)
{
    if (g_draw) bold(P.text, PX0, 30, t);
    g_y = 48;
}
static void caption(const char *t)
{
    if (g_draw) text(P.dim, PX0 + 4, g_y + 12, t);
    g_y += 18;
}
/* a card of n rows of 34 pixels */
static void card(int rows)
{
    if (g_draw) rbox(P.card, PX0, g_y, PX1, g_y + rows * 34 - 1, 8);
    g_card_y0 = g_y;
    g_card_rows = 0;
}
static void card_end(void) { g_y = g_card_y0 + g_card_rows * 34 + 14; }
static int row_y(void) { return g_card_y0 + g_card_rows * 34; }
static void row_sep(int y) { if (g_draw && g_card_rows) box(P.line, PX0 + 14, y, PX1 - 14, y); }

static void row_info(const char *label, const char *value)
{
    int y = row_y();
    row_sep(y);
    if (g_draw) {
        text(P.text, PX0 + 14, y + 21, label);
        text(P.dim, PX1 - 14 - tw(value), y + 21, value);
    }
    g_card_rows++;
}
/* a row that opens the program cmd (the first of up to three paths that exists) */
static void row_open(const char *label, const char *detail, const char *a, const char *b, const char *c)
{
    int y = row_y();
    const char *cmd = first_of(a, b, c);
    row_sep(y);
    if (g_draw) {
        text(cmd ? P.text : P.dim, PX0 + 14, y + 21, label);
        if (cmd) {
            int w = tw(detail);
            text(P.dim, PX1 - 30 - w, y + 21, detail);
            text(P.dim, PX1 - 20, y + 21, ">");
        } else {
            text(P.dim, PX1 - 14 - tw("not installed"), y + 21, "not installed");
        }
    }
    if (cmd && hit(PX0, y, PX1, y + 33)) act(A_RUN, 0, cmd);
    g_card_rows++;
}

/* ------------------------------------------------------------------ pages */
static void look_tile(int i, int x, int y)
{
    static const ULONG bars[4] = { 0x111827, 0xF3F3F3, 0xECECEC, 0x6688BB };
    static const ULONG wins[4] = { 0x1E293B, 0xFFFFFF, 0xFFFFFF, 0xAAAAAA };
    static const ULONG tits[4] = { 0x2B3A58, 0x0067C0, 0xDCDCE0, 0xFFFFFF };
    static const ULONG desk[4] = { 0x0F172A, 0x3A6EA5, 0x5E8CC9, 0x555577 };
    int sel = (i == g_look);
    if (g_draw) {
        if (sel) rbox(P.accent, x - 3, y - 3, x + 101, y + 63, 8);
        rbox(desk[i], x, y, x + 98, y + 60, 6);
        box(bars[i], x + 2, y + 2, x + 96, y + 8);
        box(wins[i], x + 14, y + 16, x + 84, y + 54);
        box(tits[i], x + 14, y + 16, x + 84, y + 23);
        if (i == 2) { box(0xFF5F57, x + 17, y + 18, x + 19, y + 20); box(0xFEBC2E, x + 22, y + 18, x + 24, y + 20); box(0x28C840, x + 27, y + 18, x + 29, y + 20); }
        else if (i == 3) { box(0x000000, x + 16, y + 17, x + 20, y + 22); box(0x000000, x + 78, y + 17, x + 82, y + 22); }
        else box(0xE81123, x + 77, y + 17, x + 82, y + 22);
        text(sel ? P.text : P.dim, x + (98 - tw(g_looks[i])) / 2, y + 78, g_looks[i]);
    }
    if (hit(x - 3, y - 3, x + 101, y + 82)) act(A_LOOK, i, NULL);
}

static void page_appearance(void)
{
    int i, y, n;
    title("Appearance");
    caption("Look - windows, menus, top bar and desktop");
    if (g_draw) rbox(P.card, PX0, g_y, PX1, g_y + 112, 8);
    for (i = 0; i < 4; i++) look_tile(i, PX0 + 22 + i * 128, g_y + 14);
    g_y += 126;
    caption("Window theme");
    /* two columns so that a dozen themes fit without scrolling */
    n = g_nthemes + 1;
    if (n > 12) n = 12;
    card((n + 1) / 2 + 1);
    for (i = 0; i < n; i += 2) {
        int c;
        y = row_y();
        row_sep(y);
        for (c = 0; c < 2 && i + c < n; c++) {
            int k = i + c, x = PX0 + c * ((PX1 - PX0) / 2);
            const char *name = k ? g_themes[k - 1] : "Automatic (follows the look)";
            int on = k ? !strcmp(g_theme, g_themes[k - 1]) : !g_theme[0];
            if (g_draw) {
                colour(on ? P.accent : P.dim);
                DrawEllipse(R, OX + x + 22, OY + y + 17, 6, 6);
                if (on) { DrawEllipse(R, OX + x + 22, OY + y + 17, 3, 3); DrawEllipse(R, OX + x + 22, OY + y + 17, 2, 2); }
                text(P.text, x + 36, y + 21, name);
            }
            if (hit(x, y, x + (PX1 - PX0) / 2, y + 33)) act(A_THEME, k, NULL);
        }
        g_card_rows++;
    }
    y = row_y();
    row_sep(y);
    if (g_draw) {
        rbox(P.accent, PX0 + 14, y + 6, PX0 + 214, y + 27, 6);
        text(P.acc_text, PX0 + 24, y + 21, "Import AROS theme...");
        text(P.dim, PX0 + 228, y + 21, "converts it for QRX OS One");
    }
    if (hit(PX0 + 14, y + 6, PX0 + 214, y + 27)) act(A_IMPORT, 0, NULL);
    g_card_rows++;
    card_end();
    card(3);
    row_open("Fonts", "Font", "SYS:Prefs/Font", NULL, NULL);
    row_open("Colours", "Palette", "SYS:Prefs/Palette", NULL, NULL);
    row_open("Window behaviour", "IControl", "SYS:Prefs/IControl", NULL, NULL);
    card_end();
}

static void thumb(int x, int y)
{
    char path[128];
    BPTR fh;
    uint8_t head[12];
    int ix, iy;
    if (g_thumb_for != g_cur) {
        memset(g_thumb, 0x18, sizeof(g_thumb));
        snprintf(path, sizeof(path), "SYS:QRX/Wallpapers/%s-1280x720.qrxwp", g_names[g_cur]);
        fh = Open((STRPTR)path, MODE_OLDFILE);
        if (fh && Read(fh, head, 12) == 12) {
            int w = (head[6] << 8) | head[7], h = (head[10] << 8) | head[11];
            uint8_t *row = (uint8_t *)malloc((size_t)w * 3);
            if (row && w > 0 && h > 0) {
                for (iy = 0; iy < TH_H; iy++) {
                    int sy = iy * h / TH_H;
                    Seek(fh, 12 + (LONG)sy * w * 3, OFFSET_BEGINNING);
                    if (Read(fh, row, (LONG)w * 3) != (LONG)w * 3) break;
                    for (ix = 0; ix < TH_W; ix++) memcpy(g_thumb + (iy * TH_W + ix) * 3, row + (ix * w / TH_W) * 3, 3);
                }
            }
            free(row);
        }
        if (fh) Close(fh);
        g_thumb_for = g_cur;
    }
    WritePixelArray(g_thumb, 0, 0, TH_W * 3, R, OX + x, OY + y, TH_W, TH_H, RECTFMT_RGB);
}

static void stepper(int x, int y, int kind)
{
    if (g_draw) {
        rbox(P.sel, x, y, x + 28, y + 22, 6);
        text(P.sel == P.accent ? P.acc_text : P.text, x + 10, y + 16, "<");
        rbox(P.sel, x + 34, y, x + 62, y + 22, 6);
        text(P.sel == P.accent ? P.acc_text : P.text, x + 44, y + 16, ">");
    }
    if (hit(x, y, x + 28, y + 22)) act(kind, -1, NULL);
    if (hit(x + 34, y, x + 62, y + 22)) act(kind, 1, NULL);
}

static void page_wallpaper(void)
{
    int y;
    title("Desktop & Wallpaper");
    caption("Wallpaper");
    if (g_draw) rbox(P.card, PX0, g_y, PX1, g_y + TH_H + 56, 8);
    if (g_draw) thumb(PX0 + 16, g_y + 16);
    y = g_y + TH_H + 26;
    if (g_draw) text(P.text, PX0 + 16, y + 15, g_names[g_cur]);
    stepper(PX0 + 16 + TH_W - 62, y, A_WALL);
    g_y += TH_H + 70;
    card(1);
    row_info("Wallpapers in SYS:QRX/Wallpapers", "pictures: open one in QRX Drive");
    card_end();
}

static void page_pointer(void)
{
    int y;
    title("Mouse & Pointer");
    card(1);
    y = row_y();
    if (g_draw) {
        text(P.text, PX0 + 14, y + 21, "Pointer");
        text(P.dim, PX1 - 90 - tw(g_pointers[g_ptr]), y + 21, g_pointers[g_ptr]);
    }
    g_card_rows++;
    stepper(PX1 - 76, y + 6, A_PTR);
    card_end();
    card(2);
    row_open("Pointer image and colours", "Pointer", "SYS:Prefs/Pointer", NULL, NULL);
    row_open("Speed and double-click", "Input", "SYS:Prefs/Input", NULL, NULL);
    card_end();
}

static void page_general(void)
{
    char a[64], b[64];
    struct Screen *s;
    IPTR fr = AvailMem(MEMF_ANY), tot = AvailMem(MEMF_ANY | MEMF_TOTAL);
    title("General");
    card(4);
    row_info("System", sizeof(void *) == 8 ? "QRX OS One 64 (AROS, 64-bit)" : "QRX OS One (AROS)");
    snprintf(a, sizeof(a), "exec %d.%d", SysBase->LibNode.lib_Version, SysBase->LibNode.lib_Revision);
    row_info("Kickstart", a);
    snprintf(a, sizeof(a), "%lu MiB free of %lu MiB", (unsigned long)(fr >> 20), (unsigned long)(tot >> 20));
    row_info("Memory", a);
    s = LockPubScreen(NULL);
    if (s) {
        snprintf(b, sizeof(b), "%d x %d, %ld bits", s->Width, s->Height, (long)GetBitMapAttr(s->RastPort.BitMap, BMA_DEPTH));
        UnlockPubScreen(NULL, s);
    } else strcpy(b, "-");
    row_info("Screen", b);
    card_end();
    card(3);
    row_open("About QRX OS One", "QRXInfo", "C:QRXInfo", "QRX:C/QRXWelcome", NULL);
    row_open("Hardware", "QRXHardware", "QRX:C/QRXHardware", "C:QRXHardware", NULL);
    row_open("Software and updates", "App Store", "C:QRXAppStore", NULL, NULL);
    card_end();
}

static void page_storage(void)
{
    struct DosList *dl;
    char names[8][40];
    int n = 0, i;
    title("Storage");
    dl = LockDosList(LDF_VOLUMES | LDF_READ);
    while ((dl = NextDosEntry(dl, LDF_VOLUMES)) && n < 8) {
#ifdef AROS_BSTR_ADDR
        const char *nm = (const char *)AROS_BSTR_ADDR(dl->dol_Name);
        int len = AROS_BSTR_strlen(dl->dol_Name);
#else
        const char *nm = (const char *)BADDR(dl->dol_Name) + 1;
        int len = *(const UBYTE *)BADDR(dl->dol_Name);
#endif
        if (len > 36) len = 36;
        memcpy(names[n], nm, len);
        names[n][len] = ':';
        names[n][len + 1] = 0;
        n++;
    }
    UnLockDosList(LDF_VOLUMES | LDF_READ);
    if (!n) { card(1); row_info("No volumes", ""); card_end(); return; }
    card(n);
    for (i = 0; i < n; i++) {
        struct InfoData *id = AllocVec(sizeof(struct InfoData), MEMF_PUBLIC | MEMF_CLEAR);
        BPTR l = Lock((STRPTR)names[i], ACCESS_READ);
        int y = row_y();
        row_sep(y);
        if (g_draw) text(P.text, PX0 + 14, y + 21, names[i]);
        if (l && id && Info(l, id)) {
            UQUAD total = (UQUAD)id->id_NumBlocks * id->id_BytesPerBlock;
            UQUAD used = (UQUAD)id->id_NumBlocksUsed * id->id_BytesPerBlock;
            char v[48];
            int bx0 = PX0 + 150, bx1, fill;
            if (total >= ((UQUAD)10 << 30))
                snprintf(v, sizeof(v), "%lu of %lu GB used", (unsigned long)(used >> 30), (unsigned long)(total >> 30));
            else
                snprintf(v, sizeof(v), "%lu of %lu MB used", (unsigned long)(used >> 20), (unsigned long)(total >> 20));
            bx1 = PX1 - 28 - tw(v);
            fill = total ? (int)((bx1 - bx0) * used / total) : 0;
            if (g_draw) {
                rbox(P.line, bx0, y + 12, bx1, y + 21, 4);
                if (fill > 6) rbox(P.accent, bx0, y + 12, bx0 + fill, y + 21, 4);
                text(P.dim, PX1 - 14 - tw(v), y + 21, v);
            }
        }
        if (l) UnLock(l);
        if (id) FreeVec(id);
        g_card_rows++;
    }
    card_end();
}

/* Door 11 is synchronous, but the KMS thread processes the request on its
 * next poll. Never wait for a mode change inside the door call. */
static char hdmi_state[6144], hdmi_before[6144];
static int hdmi_offset, hdmi_open;
static int hdmi_refresh;
static void hdmi_call(const char *arg)
{
    static ULONG q[32] __attribute__((aligned(16)));
    static char args[512] __attribute__((aligned(16)));
    static char reply[sizeof hdmi_state] __attribute__((aligned(16)));
    memset(args, 0, sizeof args);
    strcpy(args, arg ? "display-set" : "display-get");
    if (arg) snprintf(args + strlen(args) + 1, 32, "%s", arg);
    memset(q, 0, sizeof q);
    memset(reply, 0, sizeof reply);
    q[0] = 11; q[4] = (ULONG)(IPTR)args; q[5] = (ULONG)(IPTR)reply; q[6] = sizeof reply - 1;
#if defined(__m68k64__)
    if (*(volatile UQUAD *)0xFFFFFFFF00000000UL != 0x5152584543363442UL) return;
    *(volatile UQUAD *)0xFFFFFFFF00000400UL = (UQUAD)(IPTR)q;
#else
    if (*(volatile ULONG *)0xFF000880UL != 0x51383644UL) return;
    *(volatile ULONG *)0xFF00088CUL = (ULONG)(IPTR)q;
#endif
    __asm__ volatile("" ::: "memory");
    if (arg) { hdmi_refresh = 5; return; }
    strcpy(hdmi_state, !q[13] && reply[0] >= '0' && reply[0] <= '9' ? reply : "");
}

static void hdmi_row(const char *label, const char *cmd, int enabled)
{
    int y = row_y();
    row_sep(y);
    if (g_draw) {
        text(enabled ? P.accent : P.dim, PX0 + 14, y + 21, label);
        if (enabled) text(P.dim, PX1 - 20, y + 21, ">");
    }
    if (enabled && hit(PX0, y, PX1, y + 33)) act(A_DISPLAY, 0, cmd);
    g_card_rows++;
}

static void hdmi_panel(void)
{
    static char keys[128][32];
    char current[32], label[64];
    if (g_draw && !hdmi_open) {
        hdmi_open = 1; hdmi_offset = 0;
        hdmi_call(NULL);
        if (hdmi_state[0]) hdmi_call("scan");
    }
    if (!hdmi_state[0]) return;
    int count = 0, preferred = -1;
    const char *line = strchr(hdmi_state, '\n');
    if (!line || sscanf(hdmi_state, "%31s", current) != 1) return;
    while (*++line && count < 128) {
        const char *end = strchr(line, '\n');
        if (!end || sscanf(line, "%31s", keys[count]) != 1) break;
        const char *space = strchr(line, ' ');
        if (space && space < end) preferred = count;
        count++;
        line = end;
    }
    snprintf(label, sizeof label, "%s Hz", current);
    if (strstr(hdmi_state, " preview")) {
        card(4);
        row_info("HDMI output", label);
        hdmi_row("Save for this monitor", "save", strstr(hdmi_state, " EDID ") != NULL);
        hdmi_row("Keep for this session", "keep", 1);
        hdmi_row("Revert now", "revert", 1);
        card_end();
        caption("Reverts automatically after 15 seconds unless confirmed.");
    } else {
        int busy = strstr(hdmi_state, " retrying") != NULL;
        if (hdmi_offset >= count) hdmi_offset = 0;
        int n = count - hdmi_offset;
        if (n > 5) n = 5;
        int identified = strstr(hdmi_state, " EDID ") != NULL;
        char profile[32] = "none";
        sscanf(hdmi_state, "%*s %*s %*s %31s", profile);
        card(5 + n + (count > 5));
        row_info(strstr(hdmi_state, " EDID") ? "HDMI output" : "HDMI (no EDID)", label);
        row_info("Saved profile", identified ? profile : "No valid EDID");
        hdmi_row("Save current mode for this monitor", "save-current", identified && !busy);
        hdmi_row("Automatic (preferred mode)", "auto", !busy && strstr(hdmi_state, " native") != NULL);
        hdmi_row("Detect monitor modes again", "scan", !busy);
        for (int j = hdmi_offset; j < hdmi_offset + n; j++) {
            snprintf(label, sizeof label, "%.31s Hz%s", keys[j], j == preferred ? "  (preferred)" : "");
            hdmi_row(label, keys[j], !busy && strcmp(current, keys[j]));
        }
        if (count > 5) {
            int y = row_y();
            snprintf(label, sizeof label, "More modes   %d-%d / %d", hdmi_offset + 1, hdmi_offset + n, count);
            hdmi_row(label, "scan", 1);
            if (hit(PX0, y, PX1, y + 33)) act(A_DISPLAY_PAGE, 0, NULL);
        }
        card_end();
        caption(busy ? "Restoring the previous HDMI mode..." :
                strstr(hdmi_state, " failed") ? "Switch failed. The previous mode is still active." :
                strstr(hdmi_state, " unsaved") ? "Profile not saved. Check monitor and storage." :
                !identified ? "No valid EDID. Changes apply to this session only." :
                !count ? "No progressive modes available." :
                "Preview an available HDMI mode for 15 seconds.");
    }
}

static void page_simple(int i)
{
    char a[64];
    title(g_items[i].label);
    switch (i) {
    case 0:
        card(1);
        row_open("Wi-Fi and Bluetooth", "QRXWireless", "C:QRXWireless", NULL, NULL);
        card_end();
        caption("On the Raspberry Pi appliance; elsewhere the host has them.");
        break;
    case 1:
        card(2);
        row_open("Network status and addresses", "QRXNetwork", "C:QRXNetwork", NULL, NULL);
        row_open("TCP/IP settings", "Network", "SYS:Prefs/Network", NULL, NULL);
        card_end();
        break;
    case 2:
        card(1);
        row_open("IPFS: network and pins", "QRXIPFSPrefs", "QRX:C/QRXIPFSPrefs", "C:QRXIPFSPrefs", "SYS:QRX/C/QRXIPFSPrefs");
        card_end();
        break;
    case 3:
        card(1);
        row_open("Output, mode and volume", "AHI", "SYS:Prefs/AHI", NULL, NULL);
        card_end();
        caption("The volume and the output are also in the sound module of the taskbar.");
        break;
    case 7:
        hdmi_panel();
        card(1);
        row_open("Resolution and screen mode", "ScreenMode", "SYS:Prefs/ScreenMode", NULL, NULL);
        card_end();
        break;
    case 8:
        card(1);
        row_open("Keymap and key repeat", "Input", "SYS:Prefs/Input", NULL, NULL);
        card_end();
        break;
    case 10:
        card(1);
        row_open("Printer and driver", "Printer", "SYS:Prefs/Printer", NULL, NULL);
        card_end();
        break;
    case 11:
        {
            struct DateStamp ds;
            struct DateTime dt;
            char d[LEN_DATSTRING], t[LEN_DATSTRING];
            DateStamp(&ds);
            memset(&dt, 0, sizeof(dt));
            dt.dat_Stamp = ds;
            dt.dat_Format = FORMAT_DOS;
            dt.dat_StrDate = (STRPTR)d;
            dt.dat_StrTime = (STRPTR)t;
            DateToStr(&dt);
            snprintf(a, sizeof(a), "%s  %s", d, t);
            card(2);
            row_info("Now", a);
            row_open("Date, time and clock", "Time", "SYS:Prefs/Time", NULL, NULL);
            card_end();
        }
        break;
    case 12:
        {   /* what every layer reads (tools/qrxlocale/qrx_syslocale.h): the Locale editor's Sys/locale.prefs */
            qrx_syslocale_t l;
            char num[32];
            qrx_syslocale_get(&l);
            snprintf(a, sizeof(a), "%s (%s)", l.native, l.english);
            snprintf(num, sizeof(num), "1%s234%s56   %s", l.group, l.decimal, l.currency);
            card(4);
            row_info("Language", a);
            snprintf(a, sizeof(a), "%s   %s", l.country, l.posix);
            row_info("Region", a);
            row_info("Numbers and currency", num);
            {   /* today in the region's formats (locale.library codes are strftime's) */
                time_t now = time(NULL);
                struct tm *tm = localtime(&now);
                char d[40] = "", t[40] = "";
                if (tm) { strftime(d, sizeof(d), l.date_short, tm); strftime(t, sizeof(t), l.time_fmt, tm); }
                snprintf(a, sizeof(a), "%s   %s", d, t);
            }
            row_info("Date and time", a);
            card_end();
            caption("For AROS, AmigaOS 3/4, MorphOS, Windows, Linux and Mac OS X.");
            card(1);
            row_open("Language, country and time zone", "Locale", "SYS:Prefs/Locale", NULL, NULL);
            card_end();
            caption(l.from_prefs ? "Programs take a change when they start." : "Not set yet: English, United States.");
        }
        break;
    }
}

static void page(void)
{
    if (g_page != 7) hdmi_open = 0;
    switch (g_page) {
    case 4: page_general(); break;
    case 5: page_appearance(); break;
    case 6: page_wallpaper(); break;
    case 9: page_pointer(); break;
    case 13: page_storage(); break;
    default: page_simple(g_page); break;
    }
    if (g_draw && g_status[0]) {
        box(P.bg, PX0, WH - 26, PX1, WH - 6);
        text(P.dim, PX0 + 4, WH - 11, g_status);
    }
}

static void draw(void)
{
    R = g_win->RPort;
    OX = g_win->BorderLeft;
    OY = g_win->BorderTop;
    g_draw = 1;
    box(P.bg, SIDE_W, 0, WW - 1, WH - 1);
    sidebar();
    page();
}

/* what is at (x, y) inner coordinates */
static void pick(int x, int y)
{
    g_act.kind = A_NONE;
    g_draw = 0;
    g_hx = x;
    g_hy = y;
    sidebar();
    page();
    g_draw = 1;
}

/* ------------------------------------------------------------------ menus */
static struct Menu *g_menu;
static APTR g_vi;
static struct NewMenu g_nm[] = {
    { NM_TITLE, (STRPTR)"Settings", 0, 0, 0, 0 },
    { NM_ITEM, (STRPTR)"Import AROS theme...", (STRPTR)"I", 0, 0, 0 },
    { NM_ITEM, NM_BARLABEL, 0, 0, 0, 0 },
    { NM_ITEM, (STRPTR)"Quit", (STRPTR)"Q", 0, 0, 0 },
    { NM_TITLE, (STRPTR)"View", 0, 0, 0, 0 },
    { NM_ITEM, (STRPTR)"Appearance", (STRPTR)"1", 0, 0, 0 },
    { NM_ITEM, (STRPTR)"Desktop & Wallpaper", (STRPTR)"2", 0, 0, 0 },
    { NM_ITEM, (STRPTR)"General", (STRPTR)"3", 0, 0, 0 },
    { NM_ITEM, (STRPTR)"Storage", (STRPTR)"4", 0, 0, 0 },
    { NM_END, 0, 0, 0, 0, 0 }
};

/* QRXDesktopPrefs [PAGE name] [IMPORT drawer] [QUIT]: opens on a page; imports AROS themes from
 * a drawer (and with QUIT prints the result and ends without a window) */
int main(void)
{
    struct Screen *s;
    int run = 1, left, top;
    IPTR args[3] = { 0, 0, 0 };
    struct RDArgs *rda = ReadArgs((STRPTR)"PAGE/K,IMPORT/K,QUIT/S", (IPTR *)args, NULL);
    CyberGfxBase = OpenLibrary((STRPTR)"cybergraphics.library", 41);
    if (!CyberGfxBase) { puts("QRX Settings needs a true colour screen"); return 20; }
    AslBase = OpenLibrary((STRPTR)"asl.library", 37);
    GadToolsBase = OpenLibrary((STRPTR)"gadtools.library", 39);
    scan_wallpapers();
    scan_themes();
    load_config();
    if (args[0]) {
        int i;
        for (i = 0; i < NITEMS; i++) if (ci_has(g_items[i].label, (const char *)args[0])) { g_page = i; break; }
    }
    if (args[1]) {
        import_from((const char *)args[1]);
        if (args[2]) {
            printf("%s\n", g_status);
            if (rda) FreeArgs(rda);
            if (GadToolsBase) CloseLibrary(GadToolsBase);
            if (AslBase) CloseLibrary(AslBase);
            CloseLibrary(CyberGfxBase);
            return 0;
        }
    }
    if (rda) FreeArgs(rda);
    s = LockPubScreen(NULL);
    if (!s) return 20;
    left = (s->Width - WW - 8) / 2;
    top = (s->Height - WH - 30) / 2;
    if (left < 0) left = 0;
    if (top < 24) top = 24;
    g_win = OpenWindowTags(NULL, WA_PubScreen, (IPTR)s, WA_InnerWidth, WW, WA_InnerHeight, WH,
                           WA_Left, left, WA_Top, top, WA_Title, (IPTR)"QRX Settings",
                           WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE, WA_Activate, TRUE,
                           WA_SmartRefresh, TRUE, WA_NewLookMenus, TRUE,
                           WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_MOUSEBUTTONS | IDCMP_REFRESHWINDOW |
                                     IDCMP_VANILLAKEY | IDCMP_MENUPICK | IDCMP_ACTIVEWINDOW, TAG_DONE);
    if (GadToolsBase && g_win) {
        g_vi = GetVisualInfoA(s, NULL);
        g_menu = CreateMenusA(g_nm, NULL);
        if (g_menu && g_vi && LayoutMenus(g_menu, g_vi, GTMN_NewLookMenus, TRUE, TAG_DONE)) SetMenuStrip(g_win, g_menu);
    }
    UnlockPubScreen(NULL, s);
    if (!g_win) return 20;
    draw();
    while (run) {
        struct IntuiMessage *m;
        if (g_page == 7 && (hdmi_refresh || strstr(hdmi_state, " preview") || strstr(hdmi_state, " retrying"))) {
            Delay(15);
            if (hdmi_refresh) hdmi_refresh--;
            strcpy(hdmi_before, hdmi_state);
            hdmi_call(NULL);
            if (strcmp(hdmi_before, hdmi_state)) draw();
        } else WaitPort(g_win->UserPort);
        while ((m = (struct IntuiMessage *)GetMsg(g_win->UserPort)) != NULL) {
            ULONG c = m->Class;
            UWORD code = m->Code;
            int x = m->MouseX - g_win->BorderLeft, y = m->MouseY - g_win->BorderTop, redraw = 0;
            ReplyMsg((struct Message *)m);
            if (c == IDCMP_CLOSEWINDOW) run = 0;
            else if (c == IDCMP_REFRESHWINDOW) { BeginRefresh(g_win); draw(); EndRefresh(g_win, TRUE); }
            else if (c == IDCMP_ACTIVEWINDOW) {
                /* the look may have changed elsewhere (the terminal's look command) */
                int was = g_look;
                char th[32];
                strcpy(th, g_theme);
                load_config();
                scan_themes();
                if (was != g_look || strcmp(th, g_theme)) redraw = 1;
            } else if (c == IDCMP_VANILLAKEY) {
                int n = strlen(g_search);
                if (code == 8 || code == 127) { if (n) g_search[n - 1] = 0; }
                else if (code == 27) g_search[0] = 0;
                else if (code == 13) {
                    int i;
                    for (i = 0; i < NITEMS; i++) if (item_shown(i)) { g_page = i; break; }
                } else if (code >= 32 && code < 127 && n < (int)sizeof(g_search) - 1) {
                    g_search[n] = (char)code;
                    g_search[n + 1] = 0;
                    if (!item_shown(g_page)) {
                        int i;
                        for (i = 0; i < NITEMS; i++) if (item_shown(i)) { g_page = i; break; }
                    }
                }
                redraw = 1;
            } else if (c == IDCMP_MENUPICK) {
                while (code != MENUNULL && g_menu) {
                    struct MenuItem *it = ItemAddress(g_menu, code);
                    int mn = MENUNUM(code), in = ITEMNUM(code);
                    if (mn == 0 && in == 0) import_themes();
                    else if (mn == 0 && in == 2) run = 0;
                    else if (mn == 1) g_page = in == 0 ? 5 : in == 1 ? 6 : in == 2 ? 4 : 13;
                    code = it ? it->NextSelect : MENUNULL;
                }
                redraw = 1;
            } else if (c == IDCMP_MOUSEBUTTONS && code == SELECTDOWN) {
                pick(x, y);
                switch (g_act.kind) {
                case A_DISPLAY_PAGE: hdmi_offset += 5; redraw = 1; break;
                case A_DISPLAY: hdmi_call(g_act.cmd); break;
                case A_PAGE: g_page = g_act.val; g_status[0] = 0; redraw = 1; break;
                case A_RUN: launch(g_act.cmd); redraw = 1; break;
                case A_LOOK:
                    if (g_act.val != g_look) { g_look = g_act.val; redraw = 1; apply(); }
                    break;
                case A_THEME:
                    if (g_act.val == 0) g_theme[0] = 0;
                    else { strncpy(g_theme, g_themes[g_act.val - 1], sizeof(g_theme) - 1); g_theme[sizeof(g_theme) - 1] = 0; }
                    redraw = 1;
                    apply();
                    break;
                case A_IMPORT: import_themes(); redraw = 1; break;
                case A_WALL: g_cur = (g_cur + g_count + g_act.val) % g_count; redraw = 1; apply(); break;
                case A_PTR: g_ptr = (g_ptr + NPTR + g_act.val) % NPTR; redraw = 1; apply(); break;
                default: break;
                }
            }
            if (redraw && run) draw();
        }
    }
    if (g_menu) { ClearMenuStrip(g_win); FreeMenus(g_menu); }
    if (g_vi) FreeVisualInfo(g_vi);
    CloseWindow(g_win);
    if (GadToolsBase) CloseLibrary(GadToolsBase);
    if (AslBase) CloseLibrary(AslBase);
    CloseLibrary(CyberGfxBase);
    return 0;
}
