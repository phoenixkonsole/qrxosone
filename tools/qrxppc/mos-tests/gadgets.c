/* GadTools gadgets in a MorphOS window: button, checkbox, cycle, string,
 * slider and listview created through gadtools.library, their attributes set
 * and read back, then IDCMP_GADGETUP for clicks and typing (the events come
 * from test_mos_gadgets.sh). */
#include "mos.h"

static int failures;

static void check(const char *what, int ok)
{
    if (!ok)
        failures++;
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
}

static STRPTR cycle_labels[] = { "Eins", "Zwei", "Drei", 0 };
static struct Node nodes[3];
static struct List labels;

int main(char *args, ULONG len)
{
    APTR scr, win, rp, port, vi, glist = 0, g, button, check_g, cycle, string, slider, listview;
    struct NewGadget ng;
    struct TextAttr topaz = { "topaz.font", 8, 0, 0 };
    struct TagItem wt[] = {
        { WA_Left, 60 }, { WA_Top, 60 }, { WA_InnerWidth, 300 }, { WA_InnerHeight, 260 },
        { WA_Title, (ULONG)"MorphOS GadTools (QRXMorphOS)" },
        { WA_DragBar, 1 }, { WA_DepthGadget, 1 }, { WA_CloseGadget, 1 }, { WA_Activate, 1 },
        { WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_REFRESHWINDOW },
        { WA_PubScreen, 0 }, { TAG_DONE, 0 }
    };
    ULONG bl, bt, done = 0, buttons = 0, checks = 0, cycles = 0, strings = 0, value = 0, i;
    ULONG last_check = 0, last_cycle = 0;
    char *str = 0;

    IntuitionBase = OpenLibrary("intuition.library", 39);
    GfxBase = OpenLibrary("graphics.library", 39);
    GadToolsBase = OpenLibrary("gadtools.library", 39);
    check("libraries", IntuitionBase && GfxBase && GadToolsBase);
    scr = LockPubScreen(0);
    if (!scr) {
        Printf("gadgets: no public screen (no display on this host)\n");
        return 5;
    }
    wt[10].ti_Data = (ULONG)scr;
    vi = GetVisualInfoA(scr, 0);
    win = OpenWindowTagList(0, wt);
    UnlockPubScreen(0, scr);
    check("window", win && vi);
    if (!win)
        return 10;
    rp = WIN_RPORT(win);
    port = WIN_USERPORT(win);
    bl = WIN_BORDERLEFT(win);
    bt = WIN_BORDERTOP(win);

    for (i = 0; i < 3; i++)
        nodes[i].ln_Name = (char *)(i == 0 ? "Apfel" : i == 1 ? "Birne" : "Kirsche");
    labels.lh_Head = (struct Node *)&labels.lh_Tail;
    labels.lh_Tail = 0;
    labels.lh_TailPred = (struct Node *)&labels.lh_Head;
    for (i = 0; i < 3; i++)
        AddTail(&labels, &nodes[i]);

    g = CreateContext(&glist);
    check("CreateContext", g != 0 && glist == g);
    memset(&ng, 0, sizeof(ng));
    ng.ng_VisualInfo = vi;
    ng.ng_TextAttr = &topaz;
    /* button */
    ng.ng_LeftEdge = bl + 10; ng.ng_TopEdge = bt + 10; ng.ng_Width = 200; ng.ng_Height = 30;
    ng.ng_GadgetText = "Knopf"; ng.ng_GadgetID = 1; ng.ng_Flags = PLACETEXT_IN; ng.ng_UserData = (APTR)0x1111;
    g = button = CreateGadgetA(BUTTON_KIND, g, &ng, 0);
    /* checkbox */
    ng.ng_TopEdge = bt + 50; ng.ng_Width = 40; ng.ng_Height = 30;
    ng.ng_GadgetText = 0; ng.ng_GadgetID = 2; ng.ng_Flags = 0; ng.ng_UserData = (APTR)0x2222;
    {
        struct TagItem t[] = { { GTCB_Scaled, 1 }, { TAG_DONE, 0 } };
        g = check_g = CreateGadgetA(CHECKBOX_KIND, g, &ng, t);
    }
    /* cycle */
    ng.ng_TopEdge = bt + 90; ng.ng_Width = 200; ng.ng_Height = 30; ng.ng_GadgetID = 3;
    {
        struct TagItem t[] = { { GTCY_Labels, (ULONG)cycle_labels }, { TAG_DONE, 0 } };
        g = cycle = CreateGadgetA(CYCLE_KIND, g, &ng, t);
    }
    /* string */
    ng.ng_TopEdge = bt + 130; ng.ng_Height = 20; ng.ng_GadgetID = 4;
    {
        struct TagItem t[] = { { GTST_String, (ULONG)"abc" }, { GTST_MaxChars, 40 }, { TAG_DONE, 0 } };
        g = string = CreateGadgetA(STRING_KIND, g, &ng, t);
    }
    /* slider */
    ng.ng_TopEdge = bt + 160; ng.ng_Height = 14; ng.ng_GadgetID = 5;
    {
        struct TagItem t[] = { { GTSL_Min, 0 }, { GTSL_Max, 100 }, { GTSL_Level, 25 }, { TAG_DONE, 0 } };
        g = slider = CreateGadgetA(SLIDER_KIND, g, &ng, t);
    }
    /* listview */
    ng.ng_TopEdge = bt + 180; ng.ng_Height = 60; ng.ng_GadgetID = 6;
    {
        struct TagItem t[] = { { GTLV_Labels, (ULONG)&labels }, { TAG_DONE, 0 } };
        g = listview = CreateGadgetA(LISTVIEW_KIND, g, &ng, t);
    }
    check("CreateGadgetA (6 kinds)", button && check_g && cycle && string && slider && listview);
    if (!g) {
        FreeGadgets(glist);
        CloseWindow(win);
        return 10;
    }
    check("gadget mirrors", GAD_ID(button) == 1 && GAD_USERDATA(button) == 0x1111 &&
                            GAD_ID(check_g) == 2 && GAD_WIDTH(button) == 200 && GAD_NEXT(glist) != 0);
    AddGList(win, glist, (ULONG)-1, -1, 0);
    RefreshGList(glist, win, 0, -1);
    GT_RefreshWindow(win, 0);
    {
        struct TagItem t[] = { { GT_VisualInfo, (ULONG)vi }, { GTBB_Recessed, 1 }, { TAG_DONE, 0 } };
        DrawBevelBoxA(rp, bl + 220, bt + 10, 70, 70, t);
    }
    Printf("gadgets at: button %ld,%ld checkbox %ld,%ld cycle %ld,%ld string %ld,%ld (window 60,60)\n",
           (LONG)GAD_LEFT(button), (LONG)GAD_TOP(button), (LONG)GAD_LEFT(check_g), (LONG)GAD_TOP(check_g),
           (LONG)GAD_LEFT(cycle), (LONG)GAD_TOP(cycle), (LONG)GAD_LEFT(string), (LONG)GAD_TOP(string));

    {
        struct TagItem t[] = { { GTST_String, (ULONG)&str }, { TAG_DONE, 0 } };
        GT_GetGadgetAttrsA(string, win, 0, t);
        check("GT_GetGadgetAttrs GTST_String", str && strcmp(str, "abc") == 0);
        check("StringInfo mirror", GAD_SPECIALINFO(string) && strcmp(SINFO_BUFFER(GAD_SPECIALINFO(string)), "abc") == 0);
    }
    {
        struct TagItem s1[] = { { GTSL_Level, 60 }, { TAG_DONE, 0 } };
        struct TagItem g1[] = { { GTSL_Level, (ULONG)&value }, { TAG_DONE, 0 } };
        GT_SetGadgetAttrsA(slider, win, 0, s1);
        GT_GetGadgetAttrsA(slider, win, 0, g1);
        check("GT_SetGadgetAttrs/GT_GetGadgetAttrs GTSL_Level", value == 60);
    }
    {
        APTR l = 0;
        struct TagItem g1[] = { { GTLV_Labels, (ULONG)&l }, { TAG_DONE, 0 } };
        GT_GetGadgetAttrsA(listview, win, 0, g1);
        check("GTLV_Labels reads back the guest list", l == &labels);
    }
    Printf("gadgets: waiting for events\n");

    while (!done) {
        struct IntuiMessage *im;
        WaitPort(port);
        while ((im = GT_GetIMsg(port)) != 0) {
            ULONG cls = im->Class, code = im->Code;
            APTR gad = im->IAddress;
            GT_ReplyIMsg(im);
            if (cls == IDCMP_GADGETUP && gad) {
                Printf("GADGETUP id %ld code %ld\n", (ULONG)GAD_ID(gad), code);
                switch (GAD_ID(gad)) {
                case 1: buttons += GAD_USERDATA(gad) == 0x1111; break;
                case 2: checks++; last_check = code; break;
                case 3: cycles++; last_cycle = code; break;
                case 4: strings++; break;
                }
            } else if (cls == IDCMP_REFRESHWINDOW) {
                GT_BeginRefresh(win);
                GT_EndRefresh(win, 1);
            } else if (cls == IDCMP_CLOSEWINDOW) {
                done = 1;
            }
        }
    }
    check("button: IDCMP_GADGETUP with the mirror in IAddress", buttons >= 1);
    {
        ULONG checked = 0;
        struct TagItem t[] = { { GTCB_Checked, (ULONG)&checked }, { TAG_DONE, 0 } };
        GT_GetGadgetAttrsA(check_g, win, 0, t);
        Printf("checkbox: %ld message(s), checked %ld (code %ld)\n", checks, checked, last_check);
        check("checkbox toggled", checks >= 1 && checked == (checks & 1));
    }
    check("cycle: next label", cycles >= 1 && last_cycle == cycles % 3);
    {
        struct TagItem t[] = { { GTST_String, (ULONG)&str }, { TAG_DONE, 0 } };
        GT_GetGadgetAttrsA(string, win, 0, t);
        Printf("string: \"%s\", mirror \"%s\"\n", (ULONG)(str ? str : "-"),
               (ULONG)SINFO_BUFFER(GAD_SPECIALINFO(string)));
        check("string: typed text", strings >= 1 && str && strcmp(str, "abcqrx") == 0 &&
                                    strcmp(SINFO_BUFFER(GAD_SPECIALINFO(string)), "abcqrx") == 0);
    }
    RemoveGList(win, glist, -1);
    CloseWindow(win);
    FreeGadgets(glist);
    FreeVisualInfo(vi);
    CloseLibrary(GadToolsBase);
    CloseLibrary(GfxBase);
    CloseLibrary(IntuitionBase);
    Printf("gadgets: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
