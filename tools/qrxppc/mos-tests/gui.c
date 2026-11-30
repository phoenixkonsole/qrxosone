/* A MorphOS window: drawing through graphics and cybergraphics, pixels read
 * back, a GadTools menu, and IDCMP events (keys, mouse buttons, menus). */
#include "mos.h"

static int failures;

static void check(const char *what, int ok)
{
    if (!ok)
        failures++;
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
}

static UBYTE gradient[96 * 64 * 3];

static const struct NewMenu newmenu[] = {
    { NM_TITLE, 0, "Project", 0, 0, 0, 0 },
    { NM_ITEM, 0, "About", "A", 0, 0, (APTR)1 },
    { NM_ITEM, 0, "Toggle", "T", CHECKIT | MENUTOGGLE, 0, (APTR)3 },
    { NM_ITEM, 0, "Quit", "Q", 0, 0, (APTR)2 },
    { NM_END, 0, 0, 0, 0, 0, 0 }
};

int main(char *args, ULONG len)
{
    APTR scr, win, rp, port, vi, menu;
    struct TagItem tags[] = {
        { WA_Left, 60 }, { WA_Top, 60 }, { WA_InnerWidth, 360 }, { WA_InnerHeight, 220 },
        { WA_Title, (ULONG)"MorphOS window (QRXMorphOS)" },
        { WA_DragBar, 1 }, { WA_DepthGadget, 1 }, { WA_CloseGadget, 1 }, { WA_Activate, 1 },
        { WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_VANILLAKEY | IDCMP_MOUSEBUTTONS | IDCMP_MENUPICK },
        { WA_PubScreen, 0 }, { TAG_DONE, 0 }
    };
    static const WORD tri[] = { 300, 120, 340, 200, 260, 200, 300, 120 };
    ULONG x, y, bl, bt, done = 0, keys = 0, clicks = 0, about = 0, toggled = 0, quit = 0;
    char typed[32];

    IntuitionBase = OpenLibrary("intuition.library", 39);
    GfxBase = OpenLibrary("graphics.library", 39);
    CyberGfxBase = OpenLibrary("cybergraphics.library", 40);
    GadToolsBase = OpenLibrary("gadtools.library", 39);
    check("libraries", IntuitionBase && GfxBase && CyberGfxBase && GadToolsBase);
    scr = LockPubScreen(0);
    if (!scr) {
        Printf("gui: no public screen (no display on this host)\n");
        return 5;
    }
    Printf("screen %ld x %ld\n", (LONG)SCR_WIDTH(scr), (LONG)SCR_HEIGHT(scr));
    tags[10].ti_Data = (ULONG)scr;
    win = OpenWindowTagList(0, tags);
    vi = GetVisualInfoA(scr, 0);
    UnlockPubScreen(0, scr);
    check("OpenWindowTagList", win != 0);
    if (!win)
        return 10;
    rp = WIN_RPORT(win);
    port = WIN_USERPORT(win);
    bl = WIN_BORDERLEFT(win);
    bt = WIN_BORDERTOP(win);
    check("window has a RastPort and a UserPort", rp && port && bt > 0);
    menu = CreateMenusA(newmenu, 0);
    check("GadTools menus", vi && menu && LayoutMenusA(menu, vi, 0) && SetMenuStrip(win, menu));

    SetAPen(rp, 1);
    RectFill(rp, bl + 10, bt + 10, bl + 110, bt + 60);
    FillPixelArray(rp, bl + 120, bt + 10, 100, 50, 0x00FF0000);
    for (y = 0; y < 64; y++)
        for (x = 0; x < 96; x++) {
            UBYTE *p = &gradient[(y * 96 + x) * 3];
            p[0] = (UBYTE)(x * 255 / 95);
            p[1] = (UBYTE)(y * 255 / 63);
            p[2] = 0xC0;
        }
    WritePixelArray(gradient, 0, 0, 96 * 3, rp, bl + 230, bt + 10, 96, 64, RECTFMT_RGB);
    SetAPen(rp, 2);
    DrawEllipse(rp, bl + 70, bt + 140, 50, 30);
    SetAPen(rp, 1);
    Move(rp, tri[0], tri[1]);      /* PolyDraw starts at the pen position */
    PolyDraw(rp, 4, tri);
    Move(rp, bl + 10, bt + 200);
    Text(rp, "Hallo von MorphOS auf QRX OS One 64", 35);

    check("ReadRGBPixel after FillPixelArray",
          (ReadRGBPixel(rp, bl + 150, bt + 30) & 0xFFFFFF) == 0xFF0000);
    check("ReadRGBPixel after WritePixelArray",
          (ReadRGBPixel(rp, bl + 230 + 95, bt + 10 + 63) & 0xFFFFFF) == 0xFFFFC0 &&
          (ReadRGBPixel(rp, bl + 230, bt + 10) & 0xFFFFFF) == 0x0000C0);
    /* pen 1 is black on the Workbench screen; a true-colour screen has no
     * pen to read back, so compare the colour */
    check("RectFill with pen 1", (ReadRGBPixel(rp, bl + 50, bt + 30) & 0xFFFFFF) == 0);
    check("TextLength", TextLength(rp, "Hallo", 5) > 10);
    Printf("gui: drawn, waiting for events\n");

    while (!done) {
        struct IntuiMessage *im;
        WaitPort(port);
        while ((im = GetMsg(port)) != 0) {
            switch (im->Class) {
            case IDCMP_VANILLAKEY:
                if (keys < sizeof(typed) - 1)
                    typed[keys++] = (char)im->Code;
                break;
            case IDCMP_MOUSEBUTTONS:
                if (im->Code == 0x68) { /* SELECTDOWN */
                    clicks++;
                    Printf("click at %ld,%ld\n", (LONG)im->MouseX, (LONG)im->MouseY);
                }
                break;
            case IDCMP_MENUPICK: {
                UWORD code = im->Code;
                while (code != MENUNULL) {
                    APTR item = ItemAddress(menu, code);
                    if (!item)
                        break;
                    Printf("menu item %ld%s\n", ITEM_USERDATA(item),
                           (ULONG)((ITEM_FLAGS(item) & CHECKED) ? " (checked)" : ""));
                    if (ITEM_USERDATA(item) == 1)
                        about++;
                    else if (ITEM_USERDATA(item) == 3)
                        toggled = (ITEM_FLAGS(item) & CHECKED) != 0;
                    else if (ITEM_USERDATA(item) == 2)
                        quit = done = 1;
                    code = ITEM_NEXTSELECT(item);
                }
                break;
            }
            case IDCMP_CLOSEWINDOW:
                done = 1;
                break;
            }
            ReplyMsg(im);
        }
    }
    typed[keys] = 0;
    Printf("typed \"%s\", %ld click(s)\n", (ULONG)typed, clicks);
    check("IDCMP_VANILLAKEY", keys >= 3 && typed[0] == 'q' && typed[1] == 'r' && typed[2] == 'x');
    check("IDCMP_MOUSEBUTTONS", clicks >= 1);
    check("IDCMP_MENUPICK (About, Toggle checked, Quit)", about == 1 && toggled && quit);
    ClearMenuStrip(win);
    FreeMenus(menu);
    FreeVisualInfo(vi);
    CloseWindow(win);
    CloseLibrary(GadToolsBase);
    CloseLibrary(CyberGfxBase);
    CloseLibrary(GfxBase);
    CloseLibrary(IntuitionBase);
    Printf("gui: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
