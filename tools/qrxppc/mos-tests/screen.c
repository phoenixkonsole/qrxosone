/* An own screen, off-screen bitmaps and fonts: OpenScreenTagList, a window
 * on it, AllocBitMap with a RastPort of the program's own, blits to the
 * window, a planar bitmap of the program's own (InitBitMap/AllocRaster),
 * the palette (SetRGB32/GetRGB32), LockBitMapTagList, and diskfont.library
 * (OpenDiskFont, AvailFonts). */
#include "mos.h"

static int failures;

static void check(const char *what, int ok)
{
    if (!ok)
        failures++;
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
}

static UBYTE rpmem[100];        /* struct RastPort */
static UBYTE planar[40];        /* struct BitMap */
static UBYTE planarrp[100];
static UBYTE fontbuf[4096];

int main(char *args, ULONG len)
{
    APTR scr, win, wrp, bm, font, lock, plane;
    ULONG err = 0, depth, bl, bt, rgb[3] = { 0, 0, 0 }, x, y, ok, n = 0;
    struct TextAttr topaz = { "topaz.font", 8, 0, 0 };
    LONG more;

    IntuitionBase = OpenLibrary("intuition.library", 39);
    GfxBase = OpenLibrary("graphics.library", 39);
    CyberGfxBase = OpenLibrary("cybergraphics.library", 40);
    DiskfontBase = OpenLibrary("diskfont.library", 39);
    check("libraries", IntuitionBase && GfxBase && CyberGfxBase && DiskfontBase);
    {
        struct TagItem t[] = {
            { SA_Width, 640 }, { SA_Height, 480 }, { SA_Depth, 24 },
            { SA_Title, (ULONG)"MorphOS screen (QRXMorphOS)" }, { SA_Type, CUSTOMSCREEN },
            { SA_ShowTitle, 1 }, { SA_ErrorCode, (ULONG)&err }, { TAG_DONE, 0 }
        };
        scr = OpenScreenTagList(0, t);
    }
    Printf("OpenScreenTagList: %lx (error %ld)\n", (ULONG)scr, err);
    check("OpenScreenTagList", scr != 0);
    if (!scr)
        return 10;
    depth = GetBitMapAttr(RP_BITMAP(SCR_RASTPORT(scr)), BMA_DEPTH);
    Printf("screen %ld x %ld, depth %ld\n", (LONG)SCR_WIDTH(scr), (LONG)SCR_HEIGHT(scr), depth);
    check("screen size", SCR_WIDTH(scr) == 640 && SCR_HEIGHT(scr) == 480);
    check("Screen.BitMap", RP_BITMAP(SCR_RASTPORT(scr)) == SCR_BITMAP(scr));
    {
        struct TagItem t[] = {
            { WA_CustomScreen, (ULONG)scr }, { WA_Left, 20 }, { WA_Top, 30 },
            { WA_InnerWidth, 400 }, { WA_InnerHeight, 300 }, { WA_Title, (ULONG)"Window on my screen" },
            { WA_DragBar, 1 }, { WA_Activate, 1 }, { TAG_DONE, 0 }
        };
        win = OpenWindowTagList(0, t);
    }
    check("window on the own screen", win != 0);
    if (!win) {
        CloseScreen(scr);
        return 10;
    }
    wrp = WIN_RPORT(win);
    bl = WIN_BORDERLEFT(win);
    bt = WIN_BORDERTOP(win);

    /* palette */
    SetRGB32(SCR_VIEWPORT(scr), 5, 0x12000000, 0x34000000, 0x56000000);
    GetRGB32(SCR_COLORMAP(scr), 5, 1, rgb);
    Printf("colour 5: %08lx %08lx %08lx\n", rgb[0], rgb[1], rgb[2]);
    check("SetRGB32/GetRGB32", (rgb[0] >> 24) == 0x12 && (rgb[1] >> 24) == 0x34 && (rgb[2] >> 24) == 0x56);

    /* an off-screen bitmap with a RastPort of the program's own */
    bm = AllocBitMap(100, 80, depth, BMF_CLEAR, RP_BITMAP(SCR_RASTPORT(scr)));
    check("AllocBitMap", bm != 0 && GetBitMapAttr(bm, BMA_WIDTH) >= 100);
    InitRastPort(rpmem);
    RP_BITMAP(rpmem) = bm;
    FillPixelArray(rpmem, 0, 0, 100, 80, 0x0000FF00);
    FillPixelArray(rpmem, 10, 10, 30, 30, 0x00FF00FF);
    check("drawing into an own RastPort", (ReadRGBPixel(rpmem, 20, 20) & 0xFFFFFF) == 0xFF00FF &&
                                          (ReadRGBPixel(rpmem, 60, 60) & 0xFFFFFF) == 0x00FF00);
    BltBitMapRastPort(bm, 0, 0, wrp, bl + 10, bt + 10, 100, 80, 0xC0);
    check("BltBitMapRastPort", (ReadRGBPixel(wrp, bl + 30, bt + 30) & 0xFFFFFF) == 0xFF00FF &&
                               (ReadRGBPixel(wrp, bl + 70, bt + 70) & 0xFFFFFF) == 0x00FF00);

    /* the bitmap in the program's memory (a copy, written back on unlock) */
    {
        ULONG base = 0, bpr = 0, fmt = 0, w = 0, h = 0;
        struct TagItem t[] = { { LBMI_BASEADDRESS, (ULONG)&base }, { LBMI_BYTESPERROW, (ULONG)&bpr },
                               { LBMI_PIXFMT, (ULONG)&fmt }, { LBMI_WIDTH, (ULONG)&w },
                               { LBMI_HEIGHT, (ULONG)&h }, { TAG_DONE, 0 } };
        lock = LockBitMapTagList(bm, t);
        Printf("LockBitMap: %lx base %lx bpr %ld fmt %ld %ld x %ld\n", (ULONG)lock, base, bpr, fmt, w, h);
        ok = lock && base && fmt == PIXFMT_ARGB32 && bpr >= 400 &&
             (((ULONG *)base)[20 * (bpr / 4) + 20] & 0xFFFFFF) == 0xFF00FF;
        if (lock) {
            for (y = 50; y < 60; y++)
                for (x = 50; x < 90; x++)
                    ((ULONG *)base)[y * (bpr / 4) + x] = 0xFF0000FF;
            UnLockBitMap(lock);
        }
        check("LockBitMapTagList reads the pixels", ok);
        check("UnLockBitMap writes them back", (ReadRGBPixel(rpmem, 60, 55) & 0xFFFFFF) == 0x0000FF);
    }
    BltBitMapRastPort(bm, 0, 0, wrp, bl + 120, bt + 10, 100, 80, 0xC0);

    /* a planar bitmap of the program's own: one plane, a 32 x 8 stripe */
    InitBitMap(planar, 1, 32, 8);
    plane = AllocRaster(32, 8);
    ((APTR *)(planar + 8))[0] = plane;
    for (x = 0; x < 32; x++)
        ((UBYTE *)plane)[x] = (x / 4) & 1 ? 0xFF : 0x00;    /* 4 bytes a row: odd rows set */
    SetRGB32(SCR_VIEWPORT(scr), 1, 0xFF000000, 0xFF000000, 0);
    BltBitMapRastPort(planar, 0, 0, wrp, bl + 240, bt + 10, 32, 8, 0xC0);
    {
        ULONG on = ReadRGBPixel(wrp, bl + 240 + 8, bt + 10 + 1) & 0xFFFFFF;   /* row 1: 0xFF */
        ULONG off = ReadRGBPixel(wrp, bl + 240 + 8, bt + 10 + 0) & 0xFFFFFF;  /* row 0: 0x00 */
        Printf("planar blit: set %06lx, clear %06lx\n", on, off);
        check("planar bitmap (InitBitMap, AllocRaster)", on != off);
    }
    InitRastPort(planarrp);
    RP_BITMAP(planarrp) = planar;
    SetAPen(planarrp, 1);
    RectFill(planarrp, 0, 0, 31, 7);
    check("drawing into a planar bitmap", ((UBYTE *)plane)[0] == 0xFF && ((UBYTE *)plane)[31] == 0xFF);

    /* fonts */
    font = OpenDiskFont(&topaz);
    check("OpenDiskFont topaz 8", font != 0);
    if (font) {
        SetFont(wrp, font);
        SetAPen(wrp, 1);
        Move(wrp, bl + 10, bt + 120);
        Text(wrp, "topaz from diskfont", 19);
        check("SetFont", RP_FONT(wrp) == font && RP_TXHEIGHT(wrp) == 8);
    }
    more = AvailFonts(fontbuf, 4, AFF_MEMORY);
    check("AvailFonts asks for more room", more > 0);
    more = AvailFonts(fontbuf, sizeof(fontbuf), AFF_MEMORY | AFF_DISK);
    n = *(UWORD *)fontbuf;
    if (n) {
        STRPTR name = *(STRPTR *)(fontbuf + 2 + 2);
        UWORD size = *(UWORD *)(fontbuf + 2 + 6);
        Printf("AvailFonts: %ld font(s), first %s %ld\n", n, (ULONG)name, (ULONG)size);
    }
    check("AvailFonts", more == 0 && n >= 1);
    Printf("screen: waiting\n");
    Delay(400);

    if (font)
        CloseFont(font);
    FreeRaster(plane, 32, 8);
    FreeBitMap(bm);
    CloseWindow(win);
    check("CloseScreen", CloseScreen(scr) != 0);
    CloseLibrary(DiskfontBase);
    CloseLibrary(CyberGfxBase);
    CloseLibrary(GfxBase);
    CloseLibrary(IntuitionBase);
    Printf("screen: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
