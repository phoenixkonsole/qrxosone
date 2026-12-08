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
    lt = MUI_NewObjectA("Listtree.mcc", 0);
    check("MUI_NewObject(Listtree.mcc)", lt != 0);
    if (!lt)
        return 10;
    run(lt, "Listtree.mcc");
    MUI_DisposeObject(lt);

    mcc = MUI_CreateCustomClass(0, "Listtree.mcc", 0, 4, (APTR)&s_gate);
    sub = mcc ? NewObjectA(MCC_CLASS(mcc), 0, 0) : 0;
    check("a sub class of Listtree.mcc", sub != 0);
    if (sub) {
        run(sub, "the sub class (DoSuperMethod)");
        check("... the methods went through its dispatcher", supers >= 10);
        DisposeObject(sub);
    }
    if (mcc)
        MUI_DeleteCustomClass(mcc);
    Printf("lt: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
