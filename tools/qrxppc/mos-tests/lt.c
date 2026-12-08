/* Listtree.mcc: Zune keeps its tree nodes in host memory; the program gets mirrors in the
 * 32-bit layout (tn_Name at 8, tn_Flags at 12, tn_User at 14) and passes them back to the
 * methods.  Insert, GetEntry, FindName, GetNr, Rename, Remove, MUIA_Listtree_Active, and a
 * sub class whose dispatcher passes the methods on with DoSuperMethod (as RapaGUI's does). */
#include "mos.h"

#define MUIA_Listtree_Active 0x80020020UL
#define MUIM_Listtree_FindName 0x8002003CUL
#define MUIM_Listtree_GetEntry 0x8002002BUL
#define MUIM_Listtree_GetNr 0x8002000EUL
#define MUIM_Listtree_Remove 0x80020012UL
#define MUIM_Listtree_Insert 0x80020011UL
#define MUIM_Listtree_Rename 0x8002000CUL
#define POS_NEXT ((ULONG)-3)
#define POS_PARENT ((ULONG)-5)
#define PREV_TAIL ((ULONG)-1)
#define TNF_LIST 2

static int failures;
static ULONG supers;

static void check(const char *what, int ok)
{
    if (!ok)
        failures++;
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
}

static const char *tn_name(APTR n) { return *(const char **)((UBYTE *)n + 8); }
static UWORD tn_flags(APTR n) { return *(UWORD *)((UBYTE *)n + 12); }
static APTR tn_user(APTR n) { return *(APTR *)((UBYTE *)n + 14); }

static int same(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

static ULONG s_dispatch(void)
{
    APTR cl = (APTR)REG_A0, obj = (APTR)REG_A2;
    ULONG *msg = (ULONG *)REG_A1;
    if ((msg[0] & 0xFFFF0000UL) == 0x80020000UL)
        supers++;
    return DoSuperMethodA(cl, obj, msg);
}
static const struct EmulLibEntry s_gate = { TRAP_LIB, 0, (void (*)(void))s_dispatch };

static ULONG ua, ub, uc;

/* as RapaGUI does: Insert passes a struct on the stack, the construct hook makes the node's own
 * data from it (an ID); the node's tn_User has to be what the hook returned */
#define MUIA_Listtree_ConstructHook 0x80020016UL
#define MUIA_Listtree_DestructHook 0x80020017UL
struct item { ULONG magic; char id[16]; };
static ULONG constructs, destructs;
static ULONG c_func(void)
{
    APTR pool = (APTR)REG_A2;
    const struct item *src = (const struct item *)REG_A1;
    struct item *e = AllocPooled(pool, sizeof(*e));
    constructs++;
    if (e && src)
        memcpy(e, src, sizeof(*e));
    return (ULONG)e;
}
static ULONG d_func(void)
{
    destructs++;
    return 0;
}
static const struct EmulLibEntry c_gate = { TRAP_LIB, 0, (void (*)(void))c_func };
static const struct EmulLibEntry d_gate = { TRAP_LIB, 0, (void (*)(void))d_func };
static struct Hook c_hook = { { 0, 0 }, (APTR)&c_gate, 0, 0 };
static struct Hook d_hook = { { 0, 0 }, (APTR)&d_gate, 0, 0 };

static void run_constructed(APTR lt, const char *how)
{
    APTR n[2];
    int i, ok = 1;
    ULONG before = constructs;
    Printf("-- %s\n", (ULONG)how);
    for (i = 0; i < 2; i++) {
        struct item it;                        /* the same stack slot both times */
        it.magic = 0x4D4F4149;
        memcpy(it.id, i ? "categoriesNode" : "firstNode\0\0\0\0\0", 15);
        n[i] = (APTR)DoMethod(lt, MUIM_Listtree_Insert, (ULONG)"x", (ULONG)&it, 0, PREV_TAIL, 0);
    }
    for (i = 0; i < 2; i++) {
        struct item *u = n[i] ? (struct item *)tn_user(n[i]) : 0;
        if (!u || u->magic != 0x4D4F4149 || !same(u->id, i ? "categoriesNode" : "firstNode"))
            ok = 0;
    }
    check("construct hook: tn_User is the hook's data", ok && constructs == before + 2);
    ok = (APTR)DoMethod(lt, MUIM_Listtree_GetEntry, (ULONG)n[0], POS_NEXT, 0) == n[1] &&
         same(((struct item *)tn_user(n[1]))->id, "categoriesNode");
    check("construct hook: found again with GetEntry", ok);
}

static void run(APTR lt, const char *how)
{
    APTR a, b, c, n;
    ULONG v = 0;
    Printf("-- %s\n", (ULONG)how);
    a = (APTR)DoMethod(lt, MUIM_Listtree_Insert, (ULONG)"alpha", (ULONG)&ua, 0, PREV_TAIL, TNF_LIST);
    b = (APTR)DoMethod(lt, MUIM_Listtree_Insert, (ULONG)"beta", (ULONG)&ub, (ULONG)a, PREV_TAIL, 0);
    c = (APTR)DoMethod(lt, MUIM_Listtree_Insert, (ULONG)"gamma", (ULONG)&uc, 0, PREV_TAIL, 0);
    check("Insert: nodes", a && b && c && a != b && b != c);
    if (!a || !b || !c)
        return;
    check("node: tn_Name, tn_Flags, tn_User", same(tn_name(a), "alpha") && (tn_flags(a) & TNF_LIST) &&
          tn_user(a) == &ua && same(tn_name(b), "beta") && tn_user(b) == &ub && tn_user(c) == &uc);
    check("GetEntry: the root's head", (APTR)DoMethod(lt, MUIM_Listtree_GetEntry, 0, 0, 0) == a);
    check("GetEntry: a list's head", (APTR)DoMethod(lt, MUIM_Listtree_GetEntry, (ULONG)a, 0, 0) == b);
    check("GetEntry: next", (APTR)DoMethod(lt, MUIM_Listtree_GetEntry, (ULONG)a, POS_NEXT, 0) == c);
    check("GetEntry: parent", (APTR)DoMethod(lt, MUIM_Listtree_GetEntry, (ULONG)b, POS_PARENT, 0) == a);
    check("FindName", (APTR)DoMethod(lt, MUIM_Listtree_FindName, 0, (ULONG)"gamma", 0) == c);
    check("GetNr", (LONG)DoMethod(lt, MUIM_Listtree_GetNr, (ULONG)c, 0) >= 1);
    {
        struct TagItem t[] = { { MUIA_Listtree_Active, (ULONG)c }, { TAG_DONE, 0 } };
        SetAttrsA(lt, t);
    }
    GetAttr(MUIA_Listtree_Active, lt, &v);
    check("MUIA_Listtree_Active: set and got back", (APTR)v == c);
    n = (APTR)DoMethod(lt, MUIM_Listtree_Rename, (ULONG)c, (ULONG)"delta", 0);
    check("Rename", n == c && same(tn_name(c), "delta"));
    DoMethod(lt, MUIM_Listtree_Remove, 0, (ULONG)c, 0);
    check("Remove", DoMethod(lt, MUIM_Listtree_FindName, 0, (ULONG)"delta", 0) == 0 &&
          (APTR)DoMethod(lt, MUIM_Listtree_FindName, 0, (ULONG)"alpha", 0) == a);
}

/* RapaGUI (Vault): a sub class of Scrollgroup.mui made with Contents (a Virtgroup), UseWinBorder
 * and AutoBars; the program asks for MUIA_Scrollgroup_Contents with DoSuperMethod */
#define MUIA_Scrollgroup_Contents 0x80421261UL
#define MUIA_Scrollgroup_UseWinBorder 0x804284c1UL
#define MUIA_Scrollgroup_AutoBars 0x8042f50eUL
static ULONG sg_dispatch(void)
{
    return DoSuperMethodA((APTR)REG_A0, (APTR)REG_A2, (ULONG *)REG_A1);
}
static const struct EmulLibEntry sg_gate = { TRAP_LIB, 0, (void (*)(void))sg_dispatch };

static void run_scrollgroup(void)
{
    APTR mcc = MUI_CreateCustomClass(0, "Scrollgroup.mui", 0, 4, (APTR)&sg_gate);
    APTR vg = MUI_NewObjectA("Virtgroup.mui", 0), sg;
    ULONG v = 0, r, msg[3];
    if (!mcc || !vg) {   /* external classes in some Zune builds (Classes/Zune) */
        Printf("SKIP Scrollgroup.mui/Virtgroup.mui not installed\n");
        if (vg)
            MUI_DisposeObject(vg);
        if (mcc)
            MUI_DeleteCustomClass(mcc);
        return;
    }
    {
        struct TagItem t[] = { { MUIA_Scrollgroup_UseWinBorder, 1 }, { MUIA_Scrollgroup_Contents, (ULONG)vg },
                               { MUIA_Scrollgroup_AutoBars, 1 }, { TAG_DONE, 0 } };
        sg = NewObjectA(MCC_CLASS(mcc), 0, t);
    }
    check("a sub class of Scrollgroup.mui with Contents", sg != 0);
    {   /* the plain class, for comparison */
        APTR vg2 = MUI_NewObjectA("Virtgroup.mui", 0), p;
        struct TagItem t[] = { { MUIA_Scrollgroup_Contents, (ULONG)vg2 }, { TAG_DONE, 0 } };
        p = vg2 ? MUI_NewObjectA("Scrollgroup.mui", t) : 0;
        v = 0;
        r = p ? GetAttr(MUIA_Scrollgroup_Contents, p, &v) : 0;
        if (!r || (APTR)v != vg2)
            Printf("   plain GetAttr: %ld, %lx (Virtgroup %lx)\n", r, v, (ULONG)vg2);
        check("Scrollgroup.mui: GetAttr(MUIA_Scrollgroup_Contents)", p && r && (APTR)v == vg2);
        if (p)
            MUI_DisposeObject(p);
    }
    if (sg) {
        r = GetAttr(MUIA_Scrollgroup_Contents, sg, &v);
        if (!r || (APTR)v != vg)
            Printf("   GetAttr: %ld, %lx (Virtgroup %lx)\n", r, v, (ULONG)vg);
        check("GetAttr(MUIA_Scrollgroup_Contents) is the Virtgroup", r && (APTR)v == vg);
        v = 0;
        msg[0] = OM_GET; msg[1] = MUIA_Scrollgroup_Contents; msg[2] = (ULONG)&v;
        r = DoSuperMethodA(MCC_CLASS(mcc), sg, msg);
        if (!r || (APTR)v != vg)
            Printf("   DoSuperMethod: %ld, %lx\n", r, v);
        check("DoSuperMethod(OM_GET MUIA_Scrollgroup_Contents) is the Virtgroup", r && (APTR)v == vg);
        DisposeObject(sg);
    } else
        MUI_DisposeObject(vg);
    MUI_DeleteCustomClass(mcc);
}

/* MUIM_List_Display with arrays of 32-bit string pointers: on a List with a display hook, on a
 * sub class passing Zune's message on, and on one that copies the message first (RapaGUI) */
#define MUIA_List_DisplayHook 0x8042b4d5UL
#define MUIA_List_Format 0x80423c0aUL
#define MUIM_List_Display 0x80425377UL
static ULONG ld_calls, ld_pos;
static ULONG ld_func(void)
{
    STRPTR *array = (STRPTR *)REG_A2;
    ld_calls++;
    ld_pos = (ULONG)array[-1];   /* MUI: the entry's position */
    array[0] = (STRPTR)"left";
    array[1] = (STRPTR)"right";
    return 0;
}
static const struct EmulLibEntry ld_gate = { TRAP_LIB, 0, (void (*)(void))ld_func };
static struct Hook ld_hook = { { 0, 0 }, (APTR)&ld_gate, 0, 0 };
static int ld_copy;
static ULONG ld_dispatch(void)
{
    APTR cl = (APTR)REG_A0, obj = (APTR)REG_A2;
    ULONG *msg = (ULONG *)REG_A1;
    if (msg[0] == MUIM_List_Display && ld_copy) {
        ULONG m2[5];
        ULONG r;
        m2[0] = msg[0]; m2[1] = msg[1]; m2[2] = msg[2]; m2[3] = msg[3]; m2[4] = msg[4];
        r = DoSuperMethodA(cl, obj, m2);
        return r;
    }
    return DoSuperMethodA(cl, obj, msg);
}
static const struct EmulLibEntry ldd_gate = { TRAP_LIB, 0, (void (*)(void))ld_dispatch };

static void ld_check(APTR list, const char *what)
{
    STRPTR store[12];
    STRPTR pre[12];
    char buf[96];
    int i;
    for (i = 0; i < 12; i++)
        store[i] = 0, pre[i] = 0;
    store[0] = (STRPTR)34;
    ld_pos = 0;
    DoMethod(list, MUIM_List_Display, (ULONG)"entry", (ULONG)&store[1], 34, (ULONG)&pre[1]);
    i = same(store[1], "left") && same(store[2], "right") && ld_pos == 34;
    if (!i)
        Printf("   %s: %lx %lx, position %ld\n", (ULONG)what, (ULONG)store[1], (ULONG)store[2], ld_pos);
    {
        const char *a = "MUIM_List_Display fills the program's array: ";
        int k = 0;
        while (*a && k < 60) buf[k++] = *a++;
        while (*what && k < 94) buf[k++] = *what++;
        buf[k] = 0;
    }
    check(buf, i);
}

/* "\33A[address]" (a MUI_AlphaData): Zune gets the string with a host address */
static ULONG alpha[4 + 4] = { 2, 2, 0, 0, 0xFFFF0000UL, 0xFF00FF00UL, 0xFF0000FFUL, 0xFFFFFFFFUL };
static char alpha_str[24];
static ULONG la_func(void)
{
    STRPTR *array = (STRPTR *)REG_A2;
    array[0] = (STRPTR)alpha_str;
    array[1] = (STRPTR)"name";
    return 0;
}
static const struct EmulLibEntry la_gate = { TRAP_LIB, 0, (void (*)(void))la_func };
static struct Hook la_hook = { { 0, 0 }, (APTR)&la_gate, 0, 0 };

static void run_alpha(void)
{
    struct TagItem t[] = { { MUIA_List_DisplayHook, (ULONG)&la_hook }, { MUIA_List_Format, (ULONG)"," },
                           { TAG_DONE, 0 } };
    static const char hx[] = "0123456789abcdef";
    APTR l = MUI_NewObjectA("List.mui", t);
    STRPTR store[12], pre[12];
    ULONG a = (ULONG)alpha, i, ok;
    const char *r;
    char *o = alpha_str;
    *o++ = 27; *o++ = 'A'; *o++ = '[';
    for (i = 0; i < 8; i++)
        *o++ = hx[(a >> (28 - 4 * i)) & 15];
    *o++ = ']'; *o = 0;
    if (!l)
        return;
    for (i = 0; i < 12; i++)
        store[i] = 0, pre[i] = 0;
    DoMethod(l, MUIM_List_Display, (ULONG)"entry", (ULONG)&store[1], 0, (ULONG)&pre[1]);
    r = store[1];
    /* the guest sees Zune's string back: "\33A[" and another address, not 0 */
    ok = r && r != alpha_str && r[0] == 27 && r[1] == 'A' && r[2] == '[' && !same(r, alpha_str) &&
         !(r[3] == '0' && r[4] == ']') && same(store[2], "name");
    if (!ok)
        Printf("   \\33A: %s\n", (ULONG)(r ? r + 1 : "(null)"));
    check("\\33A[address] in a list entry: Zune gets a host address", ok);
    MUI_DisposeObject(l);
}

static void run_list_display(void)
{
    struct TagItem t[] = { { MUIA_List_DisplayHook, (ULONG)&ld_hook }, { MUIA_List_Format, (ULONG)"," },
                           { TAG_DONE, 0 } };
    APTR l = MUI_NewObjectA("List.mui", t), mcc, sub;
    if (l) {
        ld_check(l, "List.mui");
        MUI_DisposeObject(l);
    }
    mcc = MUI_CreateCustomClass(0, "List.mui", 0, 4, (APTR)&ldd_gate);
    if (!mcc)
        return;
    sub = NewObjectA(MCC_CLASS(mcc), 0, t);
    if (sub) {
        ld_copy = 0;
        ld_check(sub, "sub class");
        ld_copy = 1;
        ld_check(sub, "sub class, message copied");
        DisposeObject(sub);
    }
    MUI_DeleteCustomClass(mcc);
}

int main(char *args, ULONG len)
{
    APTR lt, mcc, sub;
    (void)args; (void)len;

    IntuitionBase = OpenLibrary("intuition.library", 39);
    MUIMasterBase = OpenLibrary("muimaster.library", 19);
    if (!MUIMasterBase) {
        Printf("lt: no muimaster.library\n");
        return 5;
    }
    run_scrollgroup();
    run_list_display();
    run_alpha();
    lt = MUI_NewObjectA("Listtree.mcc", 0);
    check("MUI_NewObject(Listtree.mcc)", lt != 0);
    if (!lt)
        return 10;
    run(lt, "Listtree.mcc");
    MUI_DisposeObject(lt);
    {
        struct TagItem t[] = { { MUIA_Listtree_ConstructHook, (ULONG)&c_hook },
                               { MUIA_Listtree_DestructHook, (ULONG)&d_hook }, { TAG_DONE, 0 } };
        lt = MUI_NewObjectA("Listtree.mcc", t);
        if (lt) {
            run_constructed(lt, "Listtree.mcc with a construct hook");
            MUI_DisposeObject(lt);
            check("destruct hook on DisposeObject", destructs >= 2);
        }
    }

    mcc = MUI_CreateCustomClass(0, "Listtree.mcc", 0, 4, (APTR)&s_gate);
    sub = mcc ? NewObjectA(MCC_CLASS(mcc), 0, 0) : 0;
    check("a sub class of Listtree.mcc", sub != 0);
    if (sub) {
        run(sub, "the sub class (DoSuperMethod)");
        check("... the methods went through its dispatcher", supers >= 10);
        DisposeObject(sub);
    }
    {
        struct TagItem t[] = { { MUIA_Listtree_ConstructHook, (ULONG)&c_hook }, { TAG_DONE, 0 } };
        sub = mcc ? NewObjectA(MCC_CLASS(mcc), 0, t) : 0;
        if (sub) {
            run_constructed(sub, "the sub class with a construct hook");
            DisposeObject(sub);
        }
    }
    {
        /* the hooks set after OM_NEW, with SetAttrs (as RapaGUI does): [IS.] */
        struct TagItem t[] = { { MUIA_Listtree_ConstructHook, (ULONG)&c_hook },
                               { MUIA_Listtree_DestructHook, (ULONG)&d_hook }, { TAG_DONE, 0 } };
        ULONG before;
        lt = MUI_NewObjectA("Listtree.mcc", 0);
        if (lt) {
            SetAttrsA(lt, t);
            run_constructed(lt, "Listtree.mcc, hooks set with SetAttrs");
            before = destructs;
            MUI_DisposeObject(lt);
            check("destruct hook set with SetAttrs, on DisposeObject", destructs >= before + 2);
        }
        sub = mcc ? NewObjectA(MCC_CLASS(mcc), 0, 0) : 0;
        if (sub) {
            SetAttrsA(sub, t);
            run_constructed(sub, "the sub class, hooks set with SetAttrs");
            DisposeObject(sub);
        }
    }
    if (mcc)
        MUI_DeleteCustomClass(mcc);
    Printf("lt: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
