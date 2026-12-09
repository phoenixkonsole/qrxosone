/* A MUI program: application, window, text, button and string objects,
 * notifications (ReturnID, MUIM_Set with a guest string, MUIM_CallHook into
 * PPC code), attributes set and read back, the NewInput/Wait loop. */
#include "mos.h"

static int failures;
static ULONG hook_calls, hook_arg;

static void check(const char *what, int ok)
{
    if (!ok)
        failures++;
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
}

static ULONG hook_func(void)
{
    /* MUIM_CallHook: A1 points at the hook's arguments */
    ULONG *args = (ULONG *)REG_A1;
    hook_calls++;
    hook_arg = args ? args[0] : 0;
    return 0;
}

static const struct EmulLibEntry hook_gate = { TRAP_LIB, 0, (void (*)(void))hook_func };
static struct Hook hook = { { 0, 0 }, (APTR)&hook_gate, 0, 0 };

/* List hooks given as attributes: construct copies the string into the pool, destruct frees it,
 * compare orders by the first character (Zune calls them with (hook A0, A2, A1)) */
static ULONG constructs, destructs, compares;
static ULONG construct_func(void)
{
    APTR pool = (APTR)REG_A2;
    const char *src = (const char *)REG_A1;
    char *e;
    ULONG n = 0;
    constructs++;
    while (src[n]) n++;
    e = AllocPooled(pool, n + 2);
    if (e) { e[0] = '*'; memcpy(e + 1, src, n + 1); }
    return (ULONG)e;
}
static ULONG destruct_func(void)
{
    destructs++;
    FreePooled((APTR)REG_A2, (APTR)REG_A1, 8);
    return 0;
}
static ULONG compare_func(void)
{
    const char *e2 = (const char *)REG_A2, *e1 = (const char *)REG_A1;
    compares++;
    return (ULONG)(LONG)(e1[1] - e2[1]);
}
static const struct EmulLibEntry construct_gate = { TRAP_LIB, 0, (void (*)(void))construct_func };
static const struct EmulLibEntry destruct_gate = { TRAP_LIB, 0, (void (*)(void))destruct_func };
static const struct EmulLibEntry compare_gate = { TRAP_LIB, 0, (void (*)(void))compare_func };
static struct Hook construct_hook = { { 0, 0 }, (APTR)&construct_gate, 0, 0 };
static struct Hook destruct_hook = { { 0, 0 }, (APTR)&destruct_gate, 0, 0 };
static struct Hook compare_hook = { { 0, 0 }, (APTR)&compare_gate, 0, 0 };

static void test_list_hooks(void)
{
    APTR list;
    char *e0 = 0, *e1 = 0;
    struct TagItem t[] = { { 0x8042894FUL, (ULONG)&construct_hook },     /* MUIA_List_ConstructHook */
                           { 0x804297CEUL, (ULONG)&destruct_hook },      /* MUIA_List_DestructHook */
                           { 0x80425C14UL, (ULONG)&compare_hook },       /* MUIA_List_CompareHook */
                           { TAG_DONE, 0 } };
    list = MUI_NewObjectA("List.mui", t);
    check("List object with hooks", list != 0);
    if (!list)
        return;
    DoMethod(list, 0x804254D5UL, (ULONG)"beta", (ULONG)-3);       /* MUIM_List_InsertSingle, bottom */
    DoMethod(list, 0x804254D5UL, (ULONG)"alpha", (ULONG)-3);
    DoMethod(list, 0x80422275UL);                                   /* MUIM_List_Sort */
    DoMethod(list, 0x804280ECUL, 0, (ULONG)&e0);                    /* MUIM_List_GetEntry */
    DoMethod(list, 0x804280ECUL, 1, (ULONG)&e1);
    check("List ConstructHook: entries from the program's pool", constructs == 2 && e0 && e0[0] == '*');
    check("List CompareHook: sorted", compares >= 1 && e0 && e1 && e0[1] == 'a' && e1[1] == 'b');
    DoMethod(list, 0x8042AD89UL);                                   /* MUIM_List_Clear */
    check("List DestructHook", destructs == 2);
    MUI_DisposeObject(list);
}

/* a list with MUI 4's format keywords: "H,SORTABLE BAR,E=RIGHT" hides column 0 (the display hook's
 * "uuid-hidden"), so the window shows "Nm" and "Ds" only (with the column shown the window would
 * grow and the clicks at fixed places would miss).  A click on the title "Nm" (SORTABLE, with the
 * sort direction drawn beside it) sorts the entries c, a, b by that column: a, b, c.  E=RIGHT
 * (ELIDE) only has to parse: "Ds" fits. */
static ULONG fmt_func(void)
{
    STRPTR *array = (STRPTR *)REG_A2;
    STRPTR entry = (STRPTR)REG_A1;
    array[0] = (STRPTR)"uuid-hidden";
    array[1] = entry ? entry : (STRPTR)"Nm";   /* NULL: the title */
    array[2] = (STRPTR)"Ds";
    return 0;
}
static const struct EmulLibEntry fmt_gate = { TRAP_LIB, 0, (void (*)(void))fmt_func };
static struct Hook fmt_hook = { { 0, 0 }, (APTR)&fmt_gate, 0, 0 };

/* a Dataspace with the program's own memory pool (Odyssey's MUI config): Zune must not
 * allocate from that (no AROS pool) but from one of its own */
static void test_dataspace(void)
{
    APTR pool = CreatePool(MEMF_CLEAR, 4096, 1024), ds;
    struct TagItem t[] = { { 0x80424CF9UL, (ULONG)pool },               /* MUIA_Dataspace_Pool */
                           { TAG_DONE, 0 } };
    ULONG added, found;
    ds = MUI_NewObjectA("Dataspace.mui", t);
    check("Dataspace with the program's pool", ds != 0);
    if (!ds)
        return;
    added = DoMethod(ds, 0x80423366UL, (ULONG)"config", 7, 0x12345678UL);  /* MUIM_Dataspace_Add */
    found = DoMethod(ds, 0x8042832CUL, 0x12345678UL);                       /* MUIM_Dataspace_Find */
    check("Dataspace Add/Find (Zune's own pool)", added != 0 && found != 0);
    MUI_DisposeObject(ds);
    DeletePool(pool);
}

int main(char *args, ULONG len)
{
    APTR app, win, group, text, button, string, flist;
    ULONG sigs = 0, id, open = 0, presses = 0, got = 0;
    char *contents;
    int stage = (len > 1 && args[0] >= '1' && args[0] <= '9') ? args[0] - '0' : 9;

    IntuitionBase = OpenLibrary("intuition.library", 39);
    MUIMasterBase = OpenLibrary("muimaster.library", 19);
    if (!MUIMasterBase) {
        Printf("mui: no muimaster.library\n");
        return 5;
    }
    {
        struct TagItem t[] = { { MUIA_Text_Contents, (ULONG)"Hallo von MorphOS-MUI" }, { TAG_DONE, 0 } };
        text = MUI_NewObjectA("Text.mui", t);
    }
    {
        ULONG p[] = { (ULONG)"Press me" };
        button = MUI_MakeObjectA(MUIO_Button, p);
    }
    {
        struct TagItem t[] = { { MUIA_Frame, MUIV_Frame_String },
                               { MUIA_String_Contents, (ULONG)"abc" }, { TAG_DONE, 0 } };
        string = MUI_NewObjectA("String.mui", t);
    }
    {
        struct TagItem t[] = { { 0x8042B4D5UL, (ULONG)&fmt_hook },   /* MUIA_List_DisplayHook */
                               { 0x80423C0AUL, (ULONG)"H,SORTABLE BAR,E=RIGHT" }, /* MUIA_List_Format */
                               { 0x80423E66UL, 1 },                   /* MUIA_List_Title: TRUE */
                               { 0x8042CAFBUL, 2 },                   /* MUIA_List_SortColumn (V21) */
                               { TAG_DONE, 0 } };
        ULONG sc = 0;
        flist = MUI_NewObjectA("List.mui", t);
        if (flist) {
            DoMethod(flist, 0x804254D5UL, (ULONG)"c", (ULONG)-3);      /* MUIM_List_InsertSingle */
            DoMethod(flist, 0x804254D5UL, (ULONG)"a", (ULONG)-3);
            DoMethod(flist, 0x804254D5UL, (ULONG)"b", (ULONG)-3);
            GetAttr(0x8042CAFBUL, flist, &sc);
        }
        check("List with MUI 4 format keywords, MUIA_List_SortColumn", flist && sc == 2);
    }
    {
        struct TagItem t[] = { { MUIA_Group_Child, (ULONG)text }, { MUIA_Group_Child, (ULONG)button },
                               { MUIA_Group_Child, (ULONG)string }, { flist ? MUIA_Group_Child : 1UL /* TAG_IGNORE */, (ULONG)flist },
                               { TAG_DONE, 0 } };
        group = MUI_NewObjectA("Group.mui", t);
    }
    {
        struct TagItem t[] = { { MUIA_Window_Title, (ULONG)"MorphOS MUI (QRXMorphOS)" },
                               { MUIA_Window_ID, 0x4D554931 },
                               { MUIA_Window_LeftEdge, 100 }, { MUIA_Window_TopEdge, 100 },
                               { MUIA_Window_RootObject, (ULONG)group }, { TAG_DONE, 0 } };
        win = MUI_NewObjectA("Window.mui", t);
    }
    {
        struct TagItem t[] = { { MUIA_Application_Title, (ULONG)"MUITest" },
                               { MUIA_Application_Base, (ULONG)"MUITEST" },
                               { MUIA_Application_Window, (ULONG)win }, { TAG_DONE, 0 } };
        app = MUI_NewObjectA("Application.mui", t);
    }
    check("MUI objects", text && button && string && group && win && app);
    if (!app)
        return 10;
    check("OCLASS dispatcher", ((APTR *)app)[-1] != 0);
    test_list_hooks();
    test_dataspace();
    if (stage == 1) { MUI_DisposeObject(app); Printf("stage 1 done\n"); return 0; }
    if (stage == 4) {
        GetAttr(MUIA_String_Contents, string, (ULONG *)&contents);
        Printf("stage 4: %s\n", (ULONG)(contents ? contents : "-"));
        MUI_DisposeObject(app);
        return 0;
    }

    DoMethod(win, MUIM_Notify, MUIA_Window_CloseRequest, 1, (ULONG)app, 2,
             MUIM_Application_ReturnID, MUIV_Application_ReturnID_Quit);
    DoMethod(button, MUIM_Notify, MUIA_Pressed, 0, (ULONG)app, 2, MUIM_Application_ReturnID, 42);
    DoMethod(button, MUIM_Notify, MUIA_Pressed, 0, (ULONG)text, 3, MUIM_Set, MUIA_Text_Contents,
             (ULONG)"button pressed");
    DoMethod(button, MUIM_Notify, MUIA_Pressed, 0, MUIV_Notify_Self, 3, MUIM_CallHook,
             (ULONG)&hook, 7);

    if (stage == 2) { MUI_DisposeObject(app); Printf("stage 2 done\n"); return 0; }
    GetAttr(MUIA_String_Contents, string, (ULONG *)&contents);
    check("GetAttr String_Contents", contents && strcmp(contents, "abc") == 0);
    {   /* MUIA_Group_ChildList, walked with NextObject (intuition -666) */
        ULONG *l = 0;
        APTR state, o;
        int n = 0, order = 1;
        GetAttr(0x80424748UL, group, (ULONG *)&l);
        if (l) {
            state = (APTR)l[0];
            for (;;) {
                REG_A0 = (ULONG)&state;
                o = (APTR)call_os(IntuitionBase, -666);
                if (!o || n > 10)
                    break;
                if ((n == 0 && o != text) || (n == 1 && o != button) || (n == 2 && o != string))
                    order = 0;
                n++;
            }
        }
        check("Group_ChildList walked with NextObject", l && n == (flist ? 4 : 3) && order);
    }
    {
        struct TagItem t[] = { { MUIA_Window_Open, 1 }, { TAG_DONE, 0 } };
        SetAttrsA(win, t);
    }
    GetAttr(MUIA_Window_Open, win, &open);
    check("window open", open == 1);
    if (stage == 3) { MUI_DisposeObject(app); Printf("stage 3 done\n"); return 0; }
    Printf("mui: waiting for events\n");

    while ((id = DoMethod(app, MUIM_Application_NewInput, (ULONG)&sigs)) != MUIV_Application_ReturnID_Quit) {
        if (id == 42)
            presses++;
        if (sigs) {
            sigs = Wait(sigs | 0x1000);
            if (sigs & 0x1000)
                break;
        }
    }
    GetAttr(MUIA_Text_Contents, text, (ULONG *)&contents);
    got = contents && strcmp(contents, "button pressed") == 0;
    Printf("presses %ld, hook calls %ld (arg %ld)\n", presses, hook_calls, hook_arg);
    check("button: ReturnID notification", presses >= 1);
    check("button: MUIM_Set with a guest string", got);
    check("button: MUIM_CallHook into PPC code", hook_calls == presses && hook_arg == 7);
    check("close request: ReturnID_Quit", id == MUIV_Application_ReturnID_Quit);
    if (flist) {   /* two clicks on the title "Nm" (SORTABLE): by that column, then reversed */
        STRPTR e0 = 0;
        ULONG sc = 0;
        DoMethod(flist, 0x804280ECUL, 0, (ULONG)&e0);                  /* MUIM_List_GetEntry */
        GetAttr(0x8042CAFBUL, flist, &sc);
        if (!(e0 && e0[0] == 'c' && sc == 1))
            Printf("   first entry %s, sort column %ld\n", (ULONG)(e0 ? e0 : "-"), sc);
        check("List: clicks on a SORTABLE title sort by its column, the second reversed",
              e0 && e0[0] == 'c' && sc == 1);
    }
    MUI_DisposeObject(app);
    CloseLibrary(MUIMasterBase);
    CloseLibrary(IntuitionBase);
    Printf("mui: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
