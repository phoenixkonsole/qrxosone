/* icon.library on real .info files: an icon with a default tool and tool types is written
 * with PutDiskObject, read back with GetDiskObject and searched with FindToolType. */
#include "mos.h"

static APTR IconBase;
static APTR GetDiskObject(STRPTR n) { REG_A0 = (ULONG)n; return (APTR)call_os(IconBase, -78); }
static LONG PutDiskObject(STRPTR n, APTR d) { REG_A0 = (ULONG)n; REG_A1 = (ULONG)d; return (LONG)call_os(IconBase, -84); }
static void FreeDiskObject(APTR d) { REG_A0 = (ULONG)d; call_os(IconBase, -90); }
static STRPTR FindToolType(APTR a, STRPTR n) { REG_A0 = (ULONG)a; REG_A1 = (ULONG)n; return (STRPTR)call_os(IconBase, -96); }
static LONG MatchToolValue(STRPTR s, STRPTR v) { REG_A0 = (ULONG)s; REG_A1 = (ULONG)v; return (LONG)call_os(IconBase, -102); }
static APTR GetDiskObjectNew(STRPTR n) { REG_A0 = (ULONG)n; return (APTR)call_os(IconBase, -132); }

static int fails;
static void check(const char *what, int ok)
{
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
    if (!ok)
        fails++;
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

int main(char *args, ULONG len)
{
    static char *types[] = { "PUBSCREEN=QRX", "DONOTWAIT", "MODE=fast|small", 0 };
    UBYTE *d, *r;
    STRPTR v;
    (void)args; (void)len;
    IconBase = OpenLibrary("icon.library", 36);
    check("icon.library opens", IconBase != 0);
    if (!IconBase)
        return 20;
    check("no icon: GetDiskObject gives NULL", GetDiskObject("T:nothing-here") == 0);
    d = GetDiskObjectNew("T:nothing-here");
    check("GetDiskObjectNew gives a default icon", d && *(UWORD *)d == 0xE310);
    *(STRPTR *)(d + 50) = "SYS:Utilities/More";
    *(char ***)(d + 54) = types;
    *(ULONG *)(d + 74) = 16384;
    check("PutDiskObject", PutDiskObject("T:icontest", d) != 0);
    r = GetDiskObject("T:icontest");
    check("GetDiskObject reads it back", r && *(UWORD *)r == 0xE310);
    if (!r)
        return 10;
    check("default tool", same(*(STRPTR *)(r + 50), "SYS:Utilities/More"));
    check("stack size", *(ULONG *)(r + 74) == 16384);
    v = FindToolType(*(APTR *)(r + 54), "pubscreen");
    check("FindToolType NAME=value (any case)", v && same(v, "QRX"));
    v = FindToolType(*(APTR *)(r + 54), "DONOTWAIT");
    check("FindToolType bare NAME", v && *v == 0);
    check("FindToolType missing", FindToolType(*(APTR *)(r + 54), "NOPE") == 0);
    v = FindToolType(*(APTR *)(r + 54), "MODE");
    check("MatchToolValue", v && MatchToolValue(v, "SMALL") && !MatchToolValue(v, "big"));
    FreeDiskObject(r);
    Printf("icontest: %ld failure(s)\n", fails);
    return fails ? 10 : 0;
}
