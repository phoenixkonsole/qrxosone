/* qrxtest.library: a MorphOS PPC shared library built like the real ones
 * (struct Resident with RTF_PPC | RTF_AUTOINIT, an init table, a function
 * array with a 32-bit native block and a SystemV block), for the native
 * library loader of QRXMorphOS.  libtest.c uses it. */
#include "mos.h"

APTR SysBase, DOSBase, UtilityBase;
APTR IntuitionBase, GfxBase, CyberGfxBase, GadToolsBase, MUIMasterBase, DiskfontBase;

struct Library {
    struct Node lib_Node;
    UBYTE lib_Flags, lib_pad;
    UWORD lib_NegSize, lib_PosSize, lib_Version, lib_Revision;
    APTR lib_IdString;
    ULONG lib_Sum;
    UWORD lib_OpenCnt;
} __attribute__((packed, aligned(2)));

struct __attribute__((packed, aligned(2))) QBase {
    struct Library lib;
    ULONG calls;
    ULONG inits;
};

#define RTF_AUTOINIT 0x80
#define RTF_EXTENDED 0x40
#define RTF_PPC 0x08
#define NT_LIBRARY 9
#define FUNCARRAY_BEGIN 0xFFFDFFFDUL
#define FUNCARRAY_END 0xFFFCFFFCUL
#define FUNCARRAY_32BIT_NATIVE 0xFFFEFFFEUL
#define FUNCARRAY_32BIT_SYSTEMV 0xFFF4FFF4UL

static const char name[] = "qrxtest.library";
static const char idstring[] = "qrxtest.library 1.2 (29.11.2026)\r\n";

static struct QBase *LibInit(struct QBase *base, BPTR seglist, APTR sysbase)
{
    SysBase = sysbase;
    DOSBase = OpenLibrary("dos.library", 36);
    base->inits++;
    return DOSBase ? base : 0;
}

static struct QBase *LibOpen(void)
{
    struct QBase *base = (struct QBase *)REG_A6;
    base->lib.lib_OpenCnt++;
    return base;
}

static ULONG LibClose(void)
{
    struct QBase *base = (struct QBase *)REG_A6;
    base->lib.lib_OpenCnt--;
    return 0;
}

static ULONG LibNull(void)
{
    return 0;
}

/* Add(a D0, b D1) */
static ULONG LibAdd(void)
{
    struct QBase *base = (struct QBase *)REG_A6;
    base->calls++;
    return REG_D0 + REG_D1;
}

/* Greet(name A0): writes a line through dos.library, returns its length */
static ULONG LibGreet(void)
{
    struct QBase *base = (struct QBase *)REG_A6;
    STRPTR who = (STRPTR)REG_A0;
    base->calls++;
    PutStr("qrxtest.library says hello to ");
    PutStr(who);
    PutStr("\n");
    return strlen(who);
}

/* Mul(base, a, b): a SystemV entry, called directly by PPC code */
static ULONG LibMul(struct QBase *base, ULONG a, ULONG b)
{
    base->calls++;
    return a * b;
}

static const APTR functable[] = {
    (APTR)FUNCARRAY_BEGIN,
    (APTR)FUNCARRAY_32BIT_NATIVE,
    (APTR)LibOpen, (APTR)LibClose, (APTR)LibNull, (APTR)LibNull,
    (APTR)LibAdd, (APTR)LibGreet,
    (APTR)-1,
    (APTR)FUNCARRAY_32BIT_SYSTEMV,
    (APTR)LibMul,
    (APTR)-1,
    (APTR)FUNCARRAY_END
};

static const ULONG inittable[4] = {
    sizeof(struct QBase), (ULONG)functable, 0, (ULONG)LibInit
};

struct Resident {
    UWORD rt_MatchWord;
    const struct Resident *rt_MatchTag;
    APTR rt_EndSkip;
    UBYTE rt_Flags, rt_Version, rt_Type;
    signed char rt_Pri;
    const char *rt_Name, *rt_IdString;
    const void *rt_Init;
    UWORD rt_Revision;
    APTR rt_Tags;
} __attribute__((packed, aligned(2)));

const struct Resident romtag = {
    0x4AFC, &romtag, (APTR)(&romtag + 1), RTF_PPC | RTF_EXTENDED | RTF_AUTOINIT, 1, NT_LIBRARY, 0,
    name, idstring, inittable, 2, 0
};

/* freestanding helpers */
unsigned long strlen(const char *s)
{
    unsigned long n = 0;
    while (s[n])
        n++;
    return n;
}
