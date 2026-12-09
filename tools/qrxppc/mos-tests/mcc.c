/* MUI custom classes: a subclass of Area.mui with its own attribute, method,
 * AskMinMax, Draw (through _rp/_pens/_mleft...), Setup/Cleanup and an event
 * handler; and a subclass of that subclass.  Zune calls the PPC dispatchers,
 * which pass the rest on with DoSuperMethod. */
#include "mos.h"

static int failures;

static void check(const char *what, int ok)
{
    if (!ok)
        failures++;
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
}

#define MY_Value (TAG_USER | 0x51520001)
#define MY_Bonus (TAG_USER | 0x51520002)
#define MY_Inc   (TAG_USER | 0x51520101)

struct AData {
    ULONG value, draws, mw, mh, clicks, setups, cleanups;
    struct MUI_EventHandlerNode ehn;
};

struct BData {
    ULONG bonus;
};

static ULONG a_dispatch(void)
{
    APTR cl = (APTR)REG_A0, obj = (APTR)REG_A2;
    ULONG *msg = (ULONG *)REG_A1;
    struct AData *d;

    switch (msg[0]) {
    case OM_NEW:
        obj = (APTR)DoSuperMethodA(cl, obj, msg);
        if (obj) {
            d = INST_DATA(cl, obj);
            d->value = GetTagData(MY_Value, 0, (struct TagItem *)msg[1]);
        }
        return (ULONG)obj;
    case OM_SET: {
        struct TagItem *t = FindTagItem(MY_Value, (struct TagItem *)msg[1]);
        d = INST_DATA(cl, obj);
        if (t)
            d->value = t->ti_Data;
        return DoSuperMethodA(cl, obj, msg);
    }
    case OM_GET:
        d = INST_DATA(cl, obj);
        if (msg[1] == MY_Value) {
            *(ULONG *)msg[2] = d->value;
            return 1;
        }
        return DoSuperMethodA(cl, obj, msg);
    case 0x80420F1CUL:                                   /* MUIM_Export(dataspace) */
        d = INST_DATA(cl, obj);
        DoMethod((APTR)msg[1], 0x80423366UL, (ULONG)&d->value, 4, MY_Value);   /* MUIM_Dataspace_Add */
        return DoSuperMethodA(cl, obj, msg);
    case 0x8042D012UL: {                                 /* MUIM_Import(dataspace) */
        ULONG *p = (ULONG *)DoMethod((APTR)msg[1], 0x8042832CUL, MY_Value);   /* MUIM_Dataspace_Find */
        d = INST_DATA(cl, obj);
        if (p)
            d->value = *p;
        return DoSuperMethodA(cl, obj, msg);
    }
    case MUIM_AskMinMax: {
        struct MUI_MinMax *mm = (struct MUI_MinMax *)msg[1];
        DoSuperMethodA(cl, obj, msg);
        mm->MinWidth += 100;
        mm->MinHeight += 40;
        mm->DefWidth += 160;
        mm->DefHeight += 60;
        mm->MaxWidth += 1000;
        mm->MaxHeight += 1000;
        return 0;
    }
    case MUIM_Setup:
        if (!DoSuperMethodA(cl, obj, msg))
            return 0;
        d = INST_DATA(cl, obj);
        d->setups++;
        d->ehn.ehn_Object = obj;
        d->ehn.ehn_Class = cl;
        d->ehn.ehn_Events = IDCMP_MOUSEBUTTONS;
        DoMethod(_win(obj), MUIM_Window_AddEventHandler, (ULONG)&d->ehn);
        return 1;
    case MUIM_Cleanup:
        d = INST_DATA(cl, obj);
        d->cleanups++;
        DoMethod(_win(obj), MUIM_Window_RemEventHandler, (ULONG)&d->ehn);
        return DoSuperMethodA(cl, obj, msg);
    case MUIM_Draw:
        DoSuperMethodA(cl, obj, msg);
        if (msg[1] & MADF_DRAWOBJECT) {
            APTR rp = _rp(obj);
            d = INST_DATA(cl, obj);
            SetAPen(rp, _pens(obj)[MPEN_FILL]);
            RectFill(rp, _mleft(obj), _mtop(obj), _mright(obj), _mbottom(obj));
            SetAPen(rp, _pens(obj)[MPEN_SHINE]);
            Move(rp, _mleft(obj) + 8, _mtop(obj) + 16);
            Text(rp, "PPC Draw", 8);
            d->draws++;
            d->mw = _mwidth(obj);
            d->mh = _mheight(obj);
        }
        return 0;
    case MUIM_HandleEvent: {
        struct IntuiMessage *im = (struct IntuiMessage *)msg[1];
        d = INST_DATA(cl, obj);
        if (im && im->Class == IDCMP_MOUSEBUTTONS && im->Code == SELECTDOWN &&
            im->MouseX >= _mleft(obj) && im->MouseX <= _mright(obj) &&
            im->MouseY >= _mtop(obj) && im->MouseY <= _mbottom(obj)) {
            d->clicks++;
            return MUI_EventHandlerRC_Eat;
        }
        return 0;
    }
    case MY_Inc:
        d = INST_DATA(cl, obj);
        return ++d->value;
    }
    return DoSuperMethodA(cl, obj, msg);
}

static ULONG b_dispatch(void)
{
    APTR cl = (APTR)REG_A0, obj = (APTR)REG_A2;
    ULONG *msg = (ULONG *)REG_A1, r;
    struct BData *d;

    switch (msg[0]) {
    case MY_Inc:
        r = DoSuperMethodA(cl, obj, msg);   /* the class below: value + 1 */
        d = INST_DATA(cl, obj);
        d->bonus += 10;
        return r;
    case OM_GET:
        if (msg[1] == MY_Bonus) {
            d = INST_DATA(cl, obj);
            *(ULONG *)msg[2] = d->bonus;
            return 1;
        }
        break;
    }
    return DoSuperMethodA(cl, obj, msg);
}

static const struct EmulLibEntry a_gate = { TRAP_LIB, 0, (void (*)(void))a_dispatch };
static const struct EmulLibEntry b_gate = { TRAP_LIB, 0, (void (*)(void))b_dispatch };

int main(char *args, ULONG len)
{
    APTR mcc_a, mcc_b, app, win, group, a, b, button;
    ULONG sigs = 0, id, v = 0, open = 0, x = 0, y = 0, w = 0, h = 0;
    struct AData *ad;

    IntuitionBase = OpenLibrary("intuition.library", 39);
    GfxBase = OpenLibrary("graphics.library", 39);
    MUIMasterBase = OpenLibrary("muimaster.library", 19);
    if (!MUIMasterBase) {
        Printf("mcc: no muimaster.library\n");
        return 5;
    }
    mcc_a = MUI_CreateCustomClass(0, "Area.mui", 0, sizeof(struct AData), (APTR)&a_gate);
    mcc_b = mcc_a ? MUI_CreateCustomClass(0, 0, mcc_a, sizeof(struct BData), (APTR)&b_gate) : 0;
    check("MUI_CreateCustomClass (Area.mui and a subclass of it)", mcc_a && mcc_b && MCC_CLASS(mcc_a) &&
          CL_SUPER(MCC_CLASS(mcc_b)) == MCC_CLASS(mcc_a));
    if (!mcc_b)
        return 10;
    {
        struct TagItem t[] = { { MY_Value, 5 }, { MUIA_Frame, MUIV_Frame_String }, { TAG_DONE, 0 } };
        a = NewObjectA(MCC_CLASS(mcc_a), 0, t);
    }
    {
        struct TagItem t[] = { { MY_Value, 0 }, { TAG_DONE, 0 } };
        b = NewObjectA(MCC_CLASS(mcc_b), 0, t);
    }
    check("NewObject of the custom classes (OM_NEW in PPC code)", a && b && ((APTR *)a)[-1] == MCC_CLASS(mcc_a));
    if (!a || !b)
        return 10;
    ad = INST_DATA(MCC_CLASS(mcc_a), a);
    check("instance data", ad->value == 5);
    GetAttr(MY_Value, a, &v);
    check("GetAttr of an own attribute (OM_GET through Zune)", v == 5);
    {
        struct TagItem t[] = { { MY_Value, 7 }, { TAG_DONE, 0 } };
        SetAttrsA(a, t);
    }
    GetAttr(MY_Value, a, &v);
    check("SetAttrs of an own attribute", v == 7 && ad->value == 7);
    v = DoMethod(a, MY_Inc);
    check("own method from PPC code", v == 8);
    v = DoMethod(b, MY_Inc);
    {
        ULONG bonus = 0, bv = 0;
        GetAttr(MY_Bonus, b, &bonus);
        GetAttr(MY_Value, b, &bv);
        check("subclass of a custom class (DoSuperMethod in PPC code)", v == 1 && bonus == 10 && bv == 1);
    }
    {   /* MUIM_Export/MUIM_Import (MUI's settings): the dataspace reaches the PPC dispatcher as an
         * object it can call (Odyssey read its settings back that way) */
        APTR ds = MUI_NewObjectA("Dataspace.mui", 0);
        ULONG before = ad->value;
        if (ds) {
            DoMethod(a, 0x80420F1CUL, (ULONG)ds);
            ad->value = 0;
            DoMethod(a, 0x8042D012UL, (ULONG)ds);
            MUI_DisposeObject(ds);
        }
        check("MUIM_Export/MUIM_Import with a Dataspace (Add/Find from PPC code)", ds && ad->value == before);
        ad->value = before;
    }
    {
        ULONG p[] = { (ULONG)"Inc" };
        button = MUI_MakeObjectA(MUIO_Button, p);
    }
    {
        struct TagItem t[] = { { MUIA_Group_Child, (ULONG)a }, { MUIA_Group_Child, (ULONG)button },
                               { MUIA_Group_Child, (ULONG)b }, { TAG_DONE, 0 } };
        group = MUI_NewObjectA("Group.mui", t);
    }
    {
        struct TagItem t[] = { { MUIA_Window_Title, (ULONG)"MorphOS MUI custom class" },
                               { MUIA_Window_ID, 0x4D434331 },
                               { MUIA_Window_LeftEdge, 100 }, { MUIA_Window_TopEdge, 100 },
                               { MUIA_Window_RootObject, (ULONG)group }, { TAG_DONE, 0 } };
        win = MUI_NewObjectA("Window.mui", t);
    }
    {
        struct TagItem t[] = { { MUIA_Application_Title, (ULONG)"MCCTest" },
                               { MUIA_Application_Base, (ULONG)"MCCTEST" },
                               { MUIA_Application_Window, (ULONG)win }, { TAG_DONE, 0 } };
        app = MUI_NewObjectA("Application.mui", t);
    }
    check("application", button && group && win && app);
    if (!app)
        return 10;
    DoMethod(win, MUIM_Notify, MUIA_Window_CloseRequest, 1, (ULONG)app, 2,
             MUIM_Application_ReturnID, MUIV_Application_ReturnID_Quit);
    DoMethod(button, MUIM_Notify, MUIA_Pressed, 0, (ULONG)a, 1, MY_Inc);
    {
        struct TagItem t[] = { { MUIA_Window_Open, 1 }, { TAG_DONE, 0 } };
        SetAttrsA(win, t);
    }
    GetAttr(MUIA_Window_Open, win, &open);
    check("window open", open == 1);
    Printf("custom area at %ld,%ld size %ld x %ld, %ld draw(s)\n", (LONG)_mleft(a), (LONG)_mtop(a),
           ad->mw, ad->mh, ad->draws);
    GetAttr(MUIA_LeftEdge, button, &x);
    GetAttr(MUIA_TopEdge, button, &y);
    GetAttr(MUIA_Width, button, &w);
    GetAttr(MUIA_Height, button, &h);
    Printf("button at %ld,%ld size %ld x %ld (window 100,100)\n", x, y, w, h);
    check("Setup and Draw in PPC code (_rp, _pens, _mleft...)", ad->setups == 1 && ad->draws >= 1);
    check("AskMinMax in PPC code", ad->mw >= 100 && ad->mh >= 40);
    Printf("mcc: waiting for events\n");

    while ((id = DoMethod(app, MUIM_Application_NewInput, (ULONG)&sigs)) != MUIV_Application_ReturnID_Quit) {
        if (sigs) {
            sigs = Wait(sigs | 0x1000);
            if (sigs & 0x1000)
                break;
        }
    }
    GetAttr(MY_Value, a, &v);
    Printf("value %ld, clicks %ld, draws %ld\n", v, ad->clicks, ad->draws);
    check("own method through MUIM_Notify (Zune -> PPC dispatcher)", v >= 9);
    check("MUIM_HandleEvent in PPC code", ad->clicks >= 1);
    {
        struct TagItem t[] = { { MUIA_Window_Open, 0 }, { TAG_DONE, 0 } };
        SetAttrsA(win, t);
    }
    check("Cleanup in PPC code", ad->cleanups == 1);
    MUI_DisposeObject(app);
    check("MUI_DeleteCustomClass", MUI_DeleteCustomClass(mcc_b) && MUI_DeleteCustomClass(mcc_a));
    CloseLibrary(MUIMasterBase);
    CloseLibrary(GfxBase);
    CloseLibrary(IntuitionBase);
    Printf("mcc: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
