/*
 * Minimal MorphOS ABI for the QRXMorphOS test programs.
 *
 * This is not the MorphOS SDK: it declares only what the tests call and
 * follows the published ABI (EmulHandle in r2, 68k register file at its
 * start, EmulCallDirectOS at offset 100, AbsExecBase at address 4).  The
 * test programs are built with clang --target=powerpc-unknown-elf and
 * ld.lld -r, which gives the same relocatable ELF32 format as MorphOS'
 * gcc.  See build.sh in this directory.
 */
#ifndef QRX_MOS_TEST_H
#define QRX_MOS_TEST_H

typedef unsigned long ULONG;
typedef long LONG;
typedef unsigned short UWORD;
typedef short WORD;
typedef unsigned char UBYTE;
typedef void *APTR;
typedef const char *STRPTR;
typedef long BPTR;

struct EmulHandle {
    ULONG Dn[8];
    ULONG An[8];
    ULONG *PC;
    ULONG SR;
    struct EmulHandle *Super;
    ULONG Type;
    ULONG Flags;
    void (*EmulFunc)(void);
    ULONG (*EmulCallOS)(void *);
    ULONG (*EmulCall68k)(void *);
    ULONG (*EmulCallQuick68k)(void *);
    ULONG (*EmulCallDirectOS)(LONG);
    ULONG (*EmulCallDirect68k)(APTR);
};

static inline struct EmulHandle *emul(void)
{
    struct EmulHandle *h;
    __asm__ volatile("mr %0,2" : "=r"(h));
    return h;
}

#define REG_D0 (emul()->Dn[0])
#define REG_D1 (emul()->Dn[1])
#define REG_D2 (emul()->Dn[2])
#define REG_D3 (emul()->Dn[3])
#define REG_D4 (emul()->Dn[4])
#define REG_D5 (emul()->Dn[5])
#define REG_D6 (emul()->Dn[6])
#define REG_D7 (emul()->Dn[7])
#define REG_A0 (emul()->An[0])
#define REG_A1 (emul()->An[1])
#define REG_A2 (emul()->An[2])
#define REG_A3 (emul()->An[3])
#define REG_A6 (emul()->An[6])

static inline ULONG call_os(APTR base, LONG lvo)
{
    struct EmulHandle *h = emul();
    h->An[6] = (ULONG)base;
    return h->EmulCallDirectOS(lvo);
}

/* struct EmulLibEntry: a 68k trap word followed by the PPC function. */
struct EmulLibEntry {
    UWORD Trap;
    UWORD Extension;
    void (*Func)(void);
};
#define TRAP_LIB 0xFF00
#define TRAP_LIBNR 0xFF05

struct Node {
    struct Node *ln_Succ, *ln_Pred;
    UBYTE ln_Type;
    signed char ln_Pri;
    char *ln_Name;
} __attribute__((packed, aligned(2)));

struct List {
    struct Node *lh_Head, *lh_Tail, *lh_TailPred;
    UBYTE lh_Type, l_pad;
} __attribute__((packed, aligned(2)));

struct Hook {
    struct Node *h_MinNode[2];
    APTR h_Entry;
    APTR h_SubEntry;
    APTR h_Data;
};

struct TagItem {
    ULONG ti_Tag, ti_Data;
};

struct DateStamp {
    LONG ds_Days, ds_Minute, ds_Tick;
};

struct timeval_amiga {
    ULONG tv_secs, tv_micro;
};

struct FileInfoBlock {
    LONG fib_DiskKey;
    LONG fib_DirEntryType;
    char fib_FileName[108];
    LONG fib_Protection;
    LONG fib_EntryType;
    LONG fib_Size;
    LONG fib_NumBlocks;
    struct DateStamp fib_Date;
    char fib_Comment[80];
    UWORD fib_OwnerUID, fib_OwnerGID;
    char fib_Reserved[32];
} __attribute__((packed, aligned(2)));

#define MEMF_ANY 0UL
#define MEMF_CLEAR (1UL << 16)
#define MODE_OLDFILE 1005
#define MODE_NEWFILE 1006
#define SHARED_LOCK (-2)
#define OFFSET_BEGINNING (-1)
#define OFFSET_END 1
#define TAG_DONE 0UL
#define TAG_USER 0x80000000UL

extern APTR SysBase, DOSBase, UtilityBase;
extern APTR IntuitionBase, GfxBase, CyberGfxBase, GadToolsBase, MUIMasterBase, DiskfontBase;

/* exec.library */
static inline APTR FindTask(STRPTR n) { REG_A1 = (ULONG)n; return (APTR)call_os(SysBase, -294); }
static inline APTR AllocMem(ULONG s, ULONG f) { REG_D0 = s; REG_D1 = f; return (APTR)call_os(SysBase, -198); }
static inline void FreeMem(APTR p, ULONG s) { REG_A1 = (ULONG)p; REG_D0 = s; call_os(SysBase, -210); }
static inline APTR AllocVec(ULONG s, ULONG f) { REG_D0 = s; REG_D1 = f; return (APTR)call_os(SysBase, -684); }
static inline void FreeVec(APTR p) { REG_A1 = (ULONG)p; call_os(SysBase, -690); }
static inline APTR CreatePool(ULONG f, ULONG p, ULONG t) { REG_D0 = f; REG_D1 = p; REG_D2 = t; return (APTR)call_os(SysBase, -696); }
static inline void DeletePool(APTR p) { REG_A0 = (ULONG)p; call_os(SysBase, -702); }
static inline APTR AllocPooled(APTR p, ULONG s) { REG_A0 = (ULONG)p; REG_D0 = s; return (APTR)call_os(SysBase, -708); }
static inline void FreePooled(APTR p, APTR m, ULONG s) { REG_A0 = (ULONG)p; REG_A1 = (ULONG)m; REG_D0 = s; call_os(SysBase, -714); }
static inline void AddTail(struct List *l, struct Node *n) { REG_A0 = (ULONG)l; REG_A1 = (ULONG)n; call_os(SysBase, -246); }
static inline void AddHead(struct List *l, struct Node *n) { REG_A0 = (ULONG)l; REG_A1 = (ULONG)n; call_os(SysBase, -240); }
static inline struct Node *RemHead(struct List *l) { REG_A0 = (ULONG)l; return (struct Node *)call_os(SysBase, -258); }
static inline void Enqueue(struct List *l, struct Node *n) { REG_A0 = (ULONG)l; REG_A1 = (ULONG)n; call_os(SysBase, -270); }
static inline struct Node *FindName(struct List *l, STRPTR s) { REG_A0 = (ULONG)l; REG_A1 = (ULONG)s; return (struct Node *)call_os(SysBase, -276); }
static inline LONG AllocSignal(LONG s) { REG_D0 = (ULONG)s; return (LONG)call_os(SysBase, -330); }
static inline void FreeSignal(LONG s) { REG_D0 = (ULONG)s; call_os(SysBase, -336); }
static inline ULONG SetSignal(ULONG n, ULONG m) { REG_D0 = n; REG_D1 = m; return call_os(SysBase, -306); }
static inline void Signal(APTR t, ULONG s) { REG_A1 = (ULONG)t; REG_D0 = s; call_os(SysBase, -324); }
static inline ULONG Wait(ULONG s) { REG_D0 = s; return call_os(SysBase, -318); }
static inline APTR CreateMsgPort(void) { return (APTR)call_os(SysBase, -666); }
static inline void DeleteMsgPort(APTR p) { REG_A0 = (ULONG)p; call_os(SysBase, -672); }
static inline void PutMsg(APTR p, APTR m) { REG_A0 = (ULONG)p; REG_A1 = (ULONG)m; call_os(SysBase, -366); }
static inline APTR GetMsg(APTR p) { REG_A0 = (ULONG)p; return (APTR)call_os(SysBase, -372); }
static inline void ReplyMsg(APTR m) { REG_A1 = (ULONG)m; call_os(SysBase, -378); }
static inline APTR OpenLibrary(STRPTR n, ULONG v) { REG_A1 = (ULONG)n; REG_D0 = v; return (APTR)call_os(SysBase, -552); }
static inline void CloseLibrary(APTR b) { REG_A1 = (ULONG)b; call_os(SysBase, -414); }
static inline void SendIO(APTR r) { REG_A1 = (ULONG)r; call_os(SysBase, -462); }
static inline APTR CheckIO(APTR r) { REG_A1 = (ULONG)r; return (APTR)call_os(SysBase, -468); }
static inline LONG WaitIO(APTR r) { REG_A1 = (ULONG)r; return (LONG)call_os(SysBase, -474); }
static inline void AbortIO(APTR r) { REG_A1 = (ULONG)r; call_os(SysBase, -480); }
static inline APTR CreateIORequest(APTR p, ULONG s) { REG_A0 = (ULONG)p; REG_D0 = s; return (APTR)call_os(SysBase, -654); }
static inline void DeleteIORequest(APTR r) { REG_A0 = (ULONG)r; call_os(SysBase, -660); }
static inline LONG OpenDevice(STRPTR n, ULONG u, APTR r, ULONG f) { REG_A0 = (ULONG)n; REG_D0 = u; REG_A1 = (ULONG)r; REG_D1 = f; return (LONG)call_os(SysBase, -444); }
static inline void CloseDevice(APTR r) { REG_A1 = (ULONG)r; call_os(SysBase, -450); }
static inline LONG DoIO(APTR r) { REG_A1 = (ULONG)r; return (LONG)call_os(SysBase, -456); }
static inline void InitSemaphore(APTR s) { REG_A0 = (ULONG)s; call_os(SysBase, -558); }
static inline void ObtainSemaphore(APTR s) { REG_A0 = (ULONG)s; call_os(SysBase, -564); }
static inline void ReleaseSemaphore(APTR s) { REG_A0 = (ULONG)s; call_os(SysBase, -570); }
static inline APTR WaitPort(APTR p) { REG_A0 = (ULONG)p; return (APTR)call_os(SysBase, -384); }
static inline void Forbid(void) { call_os(SysBase, -132); }
static inline void Permit(void) { call_os(SysBase, -138); }
static inline APTR RawDoFmt(STRPTR f, APTR d, APTR pc, APTR pd) { REG_A0 = (ULONG)f; REG_A1 = (ULONG)d; REG_A2 = (ULONG)pc; REG_A3 = (ULONG)pd; return (APTR)call_os(SysBase, -522); }
static inline void CopyMem(const void *s, void *d, ULONG n) { REG_A0 = (ULONG)s; REG_A1 = (ULONG)d; REG_D0 = n; call_os(SysBase, -624); }

/* dos.library */
static inline BPTR Open(STRPTR n, LONG m) { REG_D1 = (ULONG)n; REG_D2 = (ULONG)m; return (BPTR)call_os(DOSBase, -30); }
static inline LONG Close(BPTR f) { REG_D1 = (ULONG)f; return (LONG)call_os(DOSBase, -36); }
static inline LONG Read(BPTR f, APTR b, LONG l) { REG_D1 = (ULONG)f; REG_D2 = (ULONG)b; REG_D3 = (ULONG)l; return (LONG)call_os(DOSBase, -42); }
static inline LONG Write(BPTR f, const void *b, LONG l) { REG_D1 = (ULONG)f; REG_D2 = (ULONG)b; REG_D3 = (ULONG)l; return (LONG)call_os(DOSBase, -48); }
static inline BPTR Output(void) { return (BPTR)call_os(DOSBase, -60); }
static inline LONG Seek(BPTR f, LONG p, LONG m) { REG_D1 = (ULONG)f; REG_D2 = (ULONG)p; REG_D3 = (ULONG)m; return (LONG)call_os(DOSBase, -66); }
static inline LONG DeleteFile(STRPTR n) { REG_D1 = (ULONG)n; return (LONG)call_os(DOSBase, -72); }
static inline BPTR Lock(STRPTR n, LONG m) { REG_D1 = (ULONG)n; REG_D2 = (ULONG)m; return (BPTR)call_os(DOSBase, -84); }
static inline void UnLock(BPTR l) { REG_D1 = (ULONG)l; call_os(DOSBase, -90); }
static inline LONG Examine(BPTR l, struct FileInfoBlock *f) { REG_D1 = (ULONG)l; REG_D2 = (ULONG)f; return (LONG)call_os(DOSBase, -102); }
static inline LONG ExNext(BPTR l, struct FileInfoBlock *f) { REG_D1 = (ULONG)l; REG_D2 = (ULONG)f; return (LONG)call_os(DOSBase, -108); }
static inline BPTR CreateDir(STRPTR n) { REG_D1 = (ULONG)n; return (BPTR)call_os(DOSBase, -120); }
static inline BPTR CurrentDir(BPTR l) { REG_D1 = (ULONG)l; return (BPTR)call_os(DOSBase, -126); }
static inline LONG IoErr(void) { return (LONG)call_os(DOSBase, -132); }
static inline LONG ExamineFH(BPTR fh, struct FileInfoBlock *f) { REG_D1 = (ULONG)fh; REG_D2 = (ULONG)f; return (LONG)call_os(DOSBase, -390); }
static inline LONG NameFromFH(BPTR fh, char *b, LONG n) { REG_D1 = (ULONG)fh; REG_D2 = (ULONG)b; REG_D3 = (ULONG)n; return (LONG)call_os(DOSBase, -408); }
static inline LONG LockRecord(BPTR fh, ULONG off, ULONG len, ULONG mode, ULONG timeout) { REG_D1 = (ULONG)fh; REG_D2 = off; REG_D3 = len; REG_D4 = mode; REG_D5 = timeout; return (LONG)call_os(DOSBase, -270); }
static inline struct DateStamp *DateStamp(struct DateStamp *d) { REG_D1 = (ULONG)d; return (struct DateStamp *)call_os(DOSBase, -192); }
static inline void Delay(LONG t) { REG_D1 = (ULONG)t; call_os(DOSBase, -198); }
static inline LONG FPuts(BPTR f, STRPTR s) { REG_D1 = (ULONG)f; REG_D2 = (ULONG)s; return (LONG)call_os(DOSBase, -342); }
static inline LONG VFPrintf(BPTR f, STRPTR s, const void *a) { REG_D1 = (ULONG)f; REG_D2 = (ULONG)s; REG_D3 = (ULONG)a; return (LONG)call_os(DOSBase, -354); }
static inline LONG NameFromLock(BPTR l, char *b, LONG n) { REG_D1 = (ULONG)l; REG_D2 = (ULONG)b; REG_D3 = (ULONG)n; return (LONG)call_os(DOSBase, -402); }
static inline LONG Fault(LONG c, STRPTR h, char *b, LONG n) { REG_D1 = (ULONG)c; REG_D2 = (ULONG)h; REG_D3 = (ULONG)b; REG_D4 = (ULONG)n; return (LONG)call_os(DOSBase, -468); }
static inline APTR CreateNewProc(const struct TagItem *t) { REG_D1 = (ULONG)t; return (APTR)call_os(DOSBase, -498); }
#define NP_Entry (TAG_USER + 1003)
#define NP_StackSize (TAG_USER + 1011)
#define NP_Name (TAG_USER + 1012)
static inline APTR ReadArgs(STRPTR t, LONG *a, APTR r) { REG_D1 = (ULONG)t; REG_D2 = (ULONG)a; REG_D3 = (ULONG)r; return (APTR)call_os(DOSBase, -798); }
static inline void FreeArgs(APTR r) { REG_D1 = (ULONG)r; call_os(DOSBase, -858); }
static inline LONG GetProgramName(char *b, LONG n) { REG_D1 = (ULONG)b; REG_D2 = (ULONG)n; return (LONG)call_os(DOSBase, -576); }
static inline STRPTR FilePart(STRPTR p) { REG_D1 = (ULONG)p; return (STRPTR)call_os(DOSBase, -870); }
static inline LONG AddPart(char *d, STRPTR f, ULONG n) { REG_D1 = (ULONG)d; REG_D2 = (ULONG)f; REG_D3 = n; return (LONG)call_os(DOSBase, -882); }
static inline LONG PutStr(STRPTR s) { REG_D1 = (ULONG)s; return (LONG)call_os(DOSBase, -948); }
static inline LONG VPrintf(STRPTR s, const void *a) { REG_D1 = (ULONG)s; REG_D2 = (ULONG)a; return (LONG)call_os(DOSBase, -954); }
static inline LONG MatchPatternNoCase(STRPTR p, STRPTR s) { REG_D1 = (ULONG)p; REG_D2 = (ULONG)s; return (LONG)call_os(DOSBase, -972); }

/* utility.library */
static inline struct TagItem *FindTagItem(ULONG t, const struct TagItem *l) { REG_D0 = t; REG_A0 = (ULONG)l; return (struct TagItem *)call_os(UtilityBase, -30); }
static inline ULONG GetTagData(ULONG t, ULONG d, const struct TagItem *l) { REG_D0 = t; REG_D1 = d; REG_A0 = (ULONG)l; return call_os(UtilityBase, -36); }
static inline ULONG CallHookPkt(struct Hook *h, APTR o, APTR m) { REG_A0 = (ULONG)h; REG_A2 = (ULONG)o; REG_A1 = (ULONG)m; return call_os(UtilityBase, -102); }
static inline LONG Stricmp(STRPTR a, STRPTR b) { REG_A0 = (ULONG)a; REG_A1 = (ULONG)b; return (LONG)call_os(UtilityBase, -162); }
static inline ULONG UDivMod32(ULONG a, ULONG b) { REG_D0 = a; REG_D1 = b; return call_os(UtilityBase, -156); }

/* intuition.library */
static inline APTR OpenWindowTagList(APTR nw, const struct TagItem *t) { REG_A0 = (ULONG)nw; REG_A1 = (ULONG)t; return (APTR)call_os(IntuitionBase, -606); }
static inline void CloseWindow(APTR w) { REG_A0 = (ULONG)w; call_os(IntuitionBase, -72); }
static inline APTR LockPubScreen(STRPTR n) { REG_A0 = (ULONG)n; return (APTR)call_os(IntuitionBase, -510); }
static inline void UnlockPubScreen(STRPTR n, APTR s) { REG_A0 = (ULONG)n; REG_A1 = (ULONG)s; call_os(IntuitionBase, -516); }
static inline void SetWindowTitles(APTR w, STRPTR t, STRPTR s) { REG_A0 = (ULONG)w; REG_A1 = (ULONG)t; REG_A2 = (ULONG)s; call_os(IntuitionBase, -276); }
#define WA_Left (TAG_USER + 100)
#define WA_Top (TAG_USER + 101)
#define WA_IDCMP (TAG_USER + 106)
#define WA_Title (TAG_USER + 110)
#define WA_InnerWidth (TAG_USER + 118)
#define WA_InnerHeight (TAG_USER + 119)
#define WA_PubScreen (TAG_USER + 121)
#define WA_DepthGadget (TAG_USER + 131)
#define WA_DragBar (TAG_USER + 130)
#define WA_CloseGadget (TAG_USER + 132)
#define WA_Activate (TAG_USER + 137)
#define IDCMP_MOUSEBUTTONS 0x8UL
#define IDCMP_CLOSEWINDOW 0x200UL
#define IDCMP_VANILLAKEY 0x200000UL
/* struct Window / Screen fields used by the tests (32-bit layout) */
#define WIN_RPORT(w) (*(APTR *)((char *)(w) + 50))
#define WIN_USERPORT(w) (*(APTR *)((char *)(w) + 86))
#define WIN_BORDERLEFT(w) (*((UBYTE *)(w) + 54))
#define WIN_BORDERTOP(w) (*((UBYTE *)(w) + 55))
#define SCR_WIDTH(s) (*(WORD *)((char *)(s) + 12))
#define SCR_HEIGHT(s) (*(WORD *)((char *)(s) + 14))
struct IntuiMessage {
    UBYTE msg[20];
    ULONG Class;
    UWORD Code, Qualifier;
    APTR IAddress;
    WORD MouseX, MouseY;
    ULONG Seconds, Micros;
    APTR IDCMPWindow, SpecialLink;
};

static inline ULONG SetMenuStrip(APTR w, APTR menu) { REG_A0 = (ULONG)w; REG_A1 = (ULONG)menu; return call_os(IntuitionBase, -264); }
static inline void ClearMenuStrip(APTR w) { REG_A0 = (ULONG)w; call_os(IntuitionBase, -54); }
static inline APTR ItemAddress(APTR menu, ULONG n) { REG_A0 = (ULONG)menu; REG_D0 = n; return (APTR)call_os(IntuitionBase, -144); }
#define IDCMP_MENUPICK 0x100UL
#define MENUNULL 0xFFFF
#define ITEM_NEXTSELECT(i) (*(UWORD *)((char *)(i) + 32))
#define ITEM_FLAGS(i) (*(UWORD *)((char *)(i) + 12))
#define ITEM_USERDATA(i) (*(ULONG *)((char *)(i) + 34))
#define CHECKED 0x100

/* gadtools.library */
struct NewMenu {
    UBYTE nm_Type, nm_Pad;
    STRPTR nm_Label, nm_CommKey;
    UWORD nm_Flags;
    LONG nm_MutualExclude;
    APTR nm_UserData;
} __attribute__((packed, aligned(2)));
#define NM_TITLE 1
#define NM_ITEM 2
#define NM_END 0
#define CHECKIT 0x0001
#define MENUTOGGLE 0x0008
static inline APTR CreateMenusA(const struct NewMenu *nm, APTR t) { REG_A0 = (ULONG)nm; REG_A1 = (ULONG)t; return (APTR)call_os(GadToolsBase, -48); }
static inline void FreeMenus(APTR m) { REG_A0 = (ULONG)m; call_os(GadToolsBase, -54); }
static inline ULONG LayoutMenusA(APTR m, APTR vi, APTR t) { REG_A0 = (ULONG)m; REG_A1 = (ULONG)vi; REG_A2 = (ULONG)t; return call_os(GadToolsBase, -66); }
static inline APTR GetVisualInfoA(APTR s, APTR t) { REG_A0 = (ULONG)s; REG_A1 = (ULONG)t; return (APTR)call_os(GadToolsBase, -126); }
static inline void FreeVisualInfo(APTR vi) { REG_A0 = (ULONG)vi; call_os(GadToolsBase, -132); }

/* graphics.library */
static inline void SetAPen(APTR rp, ULONG p) { REG_A1 = (ULONG)rp; REG_D0 = p; call_os(GfxBase, -342); }
static inline void Move(APTR rp, LONG x, LONG y) { REG_A1 = (ULONG)rp; REG_D0 = x; REG_D1 = y; call_os(GfxBase, -240); }
static inline void Draw(APTR rp, LONG x, LONG y) { REG_A1 = (ULONG)rp; REG_D0 = x; REG_D1 = y; call_os(GfxBase, -246); }
static inline void RectFill(APTR rp, LONG a, LONG b, LONG c, LONG d) { REG_A1 = (ULONG)rp; REG_D0 = a; REG_D1 = b; REG_D2 = c; REG_D3 = d; call_os(GfxBase, -306); }
static inline void Text(APTR rp, STRPTR s, ULONG n) { REG_A1 = (ULONG)rp; REG_A0 = (ULONG)s; REG_D0 = n; call_os(GfxBase, -60); }
static inline ULONG TextLength(APTR rp, STRPTR s, ULONG n) { REG_A1 = (ULONG)rp; REG_A0 = (ULONG)s; REG_D0 = n; return call_os(GfxBase, -54); }
static inline void DrawEllipse(APTR rp, LONG x, LONG y, LONG a, LONG b) { REG_A1 = (ULONG)rp; REG_D0 = x; REG_D1 = y; REG_D2 = a; REG_D3 = b; call_os(GfxBase, -180); }
static inline void PolyDraw(APTR rp, LONG n, const WORD *xy) { REG_A1 = (ULONG)rp; REG_D0 = n; REG_A0 = (ULONG)xy; call_os(GfxBase, -336); }
static inline LONG ReadPixel(APTR rp, LONG x, LONG y) { REG_A1 = (ULONG)rp; REG_D0 = x; REG_D1 = y; return (LONG)call_os(GfxBase, -318); }

/* cybergraphics.library */
static inline ULONG FillPixelArray(APTR rp, ULONG x, ULONG y, ULONG w, ULONG h, ULONG argb) { REG_A1 = (ULONG)rp; REG_D0 = x; REG_D1 = y; REG_D2 = w; REG_D3 = h; REG_D4 = argb; return call_os(CyberGfxBase, -150); }
static inline ULONG WritePixelArray(APTR src, ULONG sx, ULONG sy, ULONG mod, APTR rp, ULONG x, ULONG y, ULONG w, ULONG h, ULONG fmt) { REG_A0 = (ULONG)src; REG_D0 = sx; REG_D1 = sy; REG_D2 = mod; REG_A1 = (ULONG)rp; REG_D3 = x; REG_D4 = y; REG_D5 = w; REG_D6 = h; REG_D7 = fmt; return call_os(CyberGfxBase, -126); }
static inline ULONG ReadRGBPixel(APTR rp, ULONG x, ULONG y) { REG_A1 = (ULONG)rp; REG_D0 = x; REG_D1 = y; return call_os(CyberGfxBase, -108); }
#define RECTFMT_RGB 0

/* muimaster.library and BOOPSI as MorphOS programs use them: DoMethod() is
 * CallHookPkt() on the object's class (OCLASS(obj) = obj[-4]). */
static inline APTR MUI_NewObjectA(STRPTR cls, const struct TagItem *t) { REG_A0 = (ULONG)cls; REG_A1 = (ULONG)t; return (APTR)call_os(MUIMasterBase, -30); }
static inline void MUI_DisposeObject(APTR o) { REG_A0 = (ULONG)o; call_os(MUIMasterBase, -36); }
static inline APTR MUI_MakeObjectA(ULONG type, const ULONG *params) { REG_D0 = type; REG_A0 = (ULONG)params; return (APTR)call_os(MUIMasterBase, -120); }
static inline ULONG SetAttrsA(APTR o, const struct TagItem *t) { REG_A0 = (ULONG)o; REG_A1 = (ULONG)t; return call_os(IntuitionBase, -648); }
static inline ULONG GetAttr(ULONG attr, APTR o, ULONG *store) { REG_D0 = attr; REG_A0 = (ULONG)o; REG_A1 = (ULONG)store; return call_os(IntuitionBase, -654); }
static inline ULONG DoMethodA(APTR o, const ULONG *msg) { return CallHookPkt((struct Hook *)((APTR *)o)[-1], o, (APTR)msg); }
#define DoMethod(o, ...) ({ ULONG _m[] = { __VA_ARGS__ }; DoMethodA((o), _m); })
#define MUIA_Application_Title 0x804281B8UL
#define MUIA_Application_Base 0x8042E07AUL
#define MUIA_Application_Window 0x8042BFE0UL
#define MUIA_Window_Title 0x8042AD3DUL
#define MUIA_Window_ID 0x804201BDUL
#define MUIA_Window_LeftEdge 0x80426C65UL
#define MUIA_Window_TopEdge 0x80427C66UL
#define MUIA_Window_RootObject 0x8042CBA5UL
#define MUIA_Window_Open 0x80428AA0UL
#define MUIA_Window_CloseRequest 0x8042E86EUL
#define MUIA_Group_Child 0x804226E6UL
#define MUIA_Text_Contents 0x8042F8DCUL
#define MUIA_String_Contents 0x80428FFDUL
#define MUIA_Frame 0x8042AC64UL
#define MUIA_Pressed 0x80423535UL
#define MUIM_Notify 0x8042C9CBUL
#define MUIM_Set 0x8042549AUL
#define MUIM_CallHook 0x8042B96BUL
#define MUIM_Application_NewInput 0x80423BA6UL
#define MUIM_Application_ReturnID 0x804276EFUL
#define MUIV_Notify_Application 3
#define MUIV_Notify_Self 1
#define MUIV_EveryTime 0x49893131UL
#define MUIV_TriggerValue 0x49893131UL
#define MUIV_Application_ReturnID_Quit 0xFFFFFFFFUL
#define MUIV_Frame_String 4
#define MUIO_Button 2
#define OM_GET 0x104
#define OM_SET 0x103

/* screens, gadgets, bitmaps, fonts (screen.c, gadgets.c) */
static inline APTR OpenScreenTagList(APTR ns, const struct TagItem *t) { REG_A0 = (ULONG)ns; REG_A1 = (ULONG)t; return (APTR)call_os(IntuitionBase, -612); }
static inline ULONG CloseScreen(APTR s) { REG_A0 = (ULONG)s; return call_os(IntuitionBase, -66); }
static inline void ScreenToFront(APTR s) { REG_A0 = (ULONG)s; call_os(IntuitionBase, -252); }
static inline ULONG AddGList(APTR w, APTR g, ULONG pos, LONG n, APTR r) { REG_A0 = (ULONG)w; REG_A1 = (ULONG)g; REG_D0 = pos; REG_D1 = (ULONG)n; REG_A2 = (ULONG)r; return call_os(IntuitionBase, -438); }
static inline void RefreshGList(APTR g, APTR w, APTR r, LONG n) { REG_A0 = (ULONG)g; REG_A1 = (ULONG)w; REG_A2 = (ULONG)r; REG_D0 = (ULONG)n; call_os(IntuitionBase, -432); }
static inline ULONG RemoveGList(APTR w, APTR g, LONG n) { REG_A0 = (ULONG)w; REG_A1 = (ULONG)g; REG_D0 = (ULONG)n; return call_os(IntuitionBase, -444); }
#define SA_Left (TAG_USER + 33)
#define SA_Top (TAG_USER + 34)
#define SA_Width (TAG_USER + 35)
#define SA_Height (TAG_USER + 36)
#define SA_Depth (TAG_USER + 37)
#define SA_Title (TAG_USER + 40)
#define SA_ErrorCode (TAG_USER + 42)
#define SA_Type (TAG_USER + 45)
#define SA_ShowTitle (TAG_USER + 54)
#define SA_LikeWorkbench (TAG_USER + 71)
#define CUSTOMSCREEN 0x000F
#define WA_CustomScreen (TAG_USER + 112)
#define WA_Width (TAG_USER + 102)
#define WA_Height (TAG_USER + 103)
#define WA_Borderless (TAG_USER + 136)
#define WA_Backdrop (TAG_USER + 133)
#define WA_Gadgets (TAG_USER + 108)
#define IDCMP_GADGETUP 0x40UL
#define IDCMP_GADGETDOWN 0x20UL
#define IDCMP_REFRESHWINDOW 0x4UL
#define SCR_RASTPORT(s) ((APTR)((char *)(s) + 84))
#define SCR_VIEWPORT(s) ((APTR)((char *)(s) + 44))
#define SCR_BITMAP(s) ((APTR)((char *)(s) + 184))
#define SCR_COLORMAP(s) (*(APTR *)((char *)(s) + 48))
#define SCR_WBORTOP(s) (*((UBYTE *)(s) + 35))
#define SCR_WBORLEFT(s) (*((UBYTE *)(s) + 36))
#define RP_BITMAP(rp) (*(APTR *)((char *)(rp) + 4))
#define RP_FONT(rp) (*(APTR *)((char *)(rp) + 52))
#define RP_TXHEIGHT(rp) (*(UWORD *)((char *)(rp) + 58))
/* struct Gadget (44 bytes) */
#define GAD_NEXT(g) (*(APTR *)(g))
#define GAD_LEFT(g) (*(WORD *)((char *)(g) + 4))
#define GAD_TOP(g) (*(WORD *)((char *)(g) + 6))
#define GAD_WIDTH(g) (*(WORD *)((char *)(g) + 8))
#define GAD_HEIGHT(g) (*(WORD *)((char *)(g) + 10))
#define GAD_SPECIALINFO(g) (*(APTR *)((char *)(g) + 34))
#define GAD_ID(g) (*(UWORD *)((char *)(g) + 38))
#define GAD_USERDATA(g) (*(ULONG *)((char *)(g) + 40))
#define SINFO_BUFFER(si) (*(char **)(si))
#define SINFO_LONGINT(si) (*(LONG *)((char *)(si) + 28))
struct NewGadget {
    WORD ng_LeftEdge, ng_TopEdge, ng_Width, ng_Height;
    STRPTR ng_GadgetText;
    APTR ng_TextAttr;
    UWORD ng_GadgetID;
    ULONG ng_Flags;
    APTR ng_VisualInfo, ng_UserData;
} __attribute__((packed, aligned(2)));
struct TextAttr {
    STRPTR ta_Name;
    UWORD ta_YSize;
    UBYTE ta_Style, ta_Flags;
};
#define BUTTON_KIND 1
#define CHECKBOX_KIND 2
#define INTEGER_KIND 3
#define LISTVIEW_KIND 4
#define CYCLE_KIND 7
#define SLIDER_KIND 11
#define STRING_KIND 12
#define TEXT_KIND 13
#define PLACETEXT_IN 0x10
#define PLACETEXT_LEFT 0x01
#define GT_TagBase (TAG_USER + 0x80000)
#define GTCB_Checked (GT_TagBase + 4)
#define GTLV_Labels (GT_TagBase + 6)
#define GTTX_Text (GT_TagBase + 11)
#define GTCY_Labels (GT_TagBase + 14)
#define GTCY_Active (GT_TagBase + 15)
#define GTSL_Min (GT_TagBase + 38)
#define GTSL_Max (GT_TagBase + 39)
#define GTSL_Level (GT_TagBase + 40)
#define GTST_String (GT_TagBase + 45)
#define GTST_MaxChars (GT_TagBase + 46)
#define GTIN_Number (GT_TagBase + 47)
#define GT_VisualInfo (GT_TagBase + 52)
#define GTLV_Selected (GT_TagBase + 54)
#define GTBB_Recessed (GT_TagBase + 51)
#define GTCB_Scaled (GT_TagBase + 68)
#define GA_Disabled (TAG_USER + 0x30000 + 14)
static inline APTR CreateContext(APTR *glist) { REG_A0 = (ULONG)glist; return (APTR)call_os(GadToolsBase, -114); }
static inline APTR CreateGadgetA(ULONG kind, APTR prev, const struct NewGadget *ng, const struct TagItem *t) { REG_D0 = kind; REG_A0 = (ULONG)prev; REG_A1 = (ULONG)ng; REG_A2 = (ULONG)t; return (APTR)call_os(GadToolsBase, -30); }
static inline void FreeGadgets(APTR g) { REG_A0 = (ULONG)g; call_os(GadToolsBase, -36); }
static inline void GT_SetGadgetAttrsA(APTR g, APTR w, APTR r, const struct TagItem *t) { REG_A0 = (ULONG)g; REG_A1 = (ULONG)w; REG_A2 = (ULONG)r; REG_A3 = (ULONG)t; call_os(GadToolsBase, -42); }
static inline LONG GT_GetGadgetAttrsA(APTR g, APTR w, APTR r, const struct TagItem *t) { REG_A0 = (ULONG)g; REG_A1 = (ULONG)w; REG_A2 = (ULONG)r; REG_A3 = (ULONG)t; return (LONG)call_os(GadToolsBase, -174); }
static inline APTR GT_GetIMsg(APTR port) { REG_A0 = (ULONG)port; return (APTR)call_os(GadToolsBase, -72); }
static inline void GT_ReplyIMsg(APTR m) { REG_A1 = (ULONG)m; call_os(GadToolsBase, -78); }
static inline void GT_BeginRefresh(APTR w) { REG_A0 = (ULONG)w; call_os(GadToolsBase, -90); }
static inline void GT_EndRefresh(APTR w, ULONG c) { REG_A0 = (ULONG)w; REG_D0 = c; call_os(GadToolsBase, -96); }
static inline void GT_RefreshWindow(APTR w, APTR r) { REG_A0 = (ULONG)w; REG_A1 = (ULONG)r; call_os(GadToolsBase, -84); }
static inline void DrawBevelBoxA(APTR rp, LONG l, LONG t, LONG w, LONG h, const struct TagItem *tags) { REG_A0 = (ULONG)rp; REG_D0 = l; REG_D1 = t; REG_D2 = w; REG_D3 = h; REG_A1 = (ULONG)tags; call_os(GadToolsBase, -120); }
static inline APTR AllocBitMap(ULONG w, ULONG h, ULONG d, ULONG f, APTR fr) { REG_D0 = w; REG_D1 = h; REG_D2 = d; REG_D3 = f; REG_A0 = (ULONG)fr; return (APTR)call_os(GfxBase, -918); }
static inline void FreeBitMap(APTR bm) { REG_A0 = (ULONG)bm; call_os(GfxBase, -924); }
static inline ULONG GetBitMapAttr(APTR bm, ULONG a) { REG_A0 = (ULONG)bm; REG_D1 = a; return call_os(GfxBase, -960); }
static inline void InitRastPort(APTR rp) { REG_A1 = (ULONG)rp; call_os(GfxBase, -198); }
static inline void InitBitMap(APTR bm, LONG d, LONG w, LONG h) { REG_A0 = (ULONG)bm; REG_D0 = d; REG_D1 = w; REG_D2 = h; call_os(GfxBase, -390); }
static inline APTR AllocRaster(ULONG w, ULONG h) { REG_D0 = w; REG_D1 = h; return (APTR)call_os(GfxBase, -492); }
static inline void FreeRaster(APTR p, ULONG w, ULONG h) { REG_A0 = (ULONG)p; REG_D0 = w; REG_D1 = h; call_os(GfxBase, -498); }
static inline void BltBitMapRastPort(APTR bm, LONG sx, LONG sy, APTR rp, LONG dx, LONG dy, LONG w, LONG h, ULONG mt) { REG_A0 = (ULONG)bm; REG_D0 = sx; REG_D1 = sy; REG_A1 = (ULONG)rp; REG_D2 = dx; REG_D3 = dy; REG_D4 = w; REG_D5 = h; REG_D6 = mt; call_os(GfxBase, -606); }
static inline LONG BltBitMap(APTR s, LONG sx, LONG sy, APTR d, LONG dx, LONG dy, LONG w, LONG h, ULONG mt, ULONG mask, APTR tmp) { REG_A0 = (ULONG)s; REG_D0 = sx; REG_D1 = sy; REG_A1 = (ULONG)d; REG_D2 = dx; REG_D3 = dy; REG_D4 = w; REG_D5 = h; REG_D6 = mt; REG_D7 = mask; REG_A2 = (ULONG)tmp; return (LONG)call_os(GfxBase, -30); }
static inline void SetRGB32(APTR vp, ULONG n, ULONG r, ULONG g, ULONG b) { REG_A0 = (ULONG)vp; REG_D0 = n; REG_D1 = r; REG_D2 = g; REG_D3 = b; call_os(GfxBase, -852); }
static inline void GetRGB32(APTR cm, ULONG f, ULONG n, ULONG *t) { REG_A0 = (ULONG)cm; REG_D0 = f; REG_D1 = n; REG_A1 = (ULONG)t; call_os(GfxBase, -900); }
static inline void SetFont(APTR rp, APTR f) { REG_A1 = (ULONG)rp; REG_A0 = (ULONG)f; call_os(GfxBase, -66); }
static inline void CloseFont(APTR f) { REG_A1 = (ULONG)f; call_os(GfxBase, -78); }
static inline void SetBPen(APTR rp, ULONG p) { REG_A1 = (ULONG)rp; REG_D0 = p; call_os(GfxBase, -348); }
static inline APTR LockBitMapTagList(APTR bm, const struct TagItem *t) { REG_A0 = (ULONG)bm; REG_A1 = (ULONG)t; return (APTR)call_os(CyberGfxBase, -168); }
static inline void UnLockBitMap(APTR h) { REG_A0 = (ULONG)h; call_os(CyberGfxBase, -174); }
static inline APTR OpenDiskFont(const struct TextAttr *ta) { REG_A0 = (ULONG)ta; return (APTR)call_os(DiskfontBase, -30); }
static inline LONG AvailFonts(APTR buf, LONG n, ULONG f) { REG_A0 = (ULONG)buf; REG_D0 = (ULONG)n; REG_D1 = f; return (LONG)call_os(DiskfontBase, -36); }
#define BMF_CLEAR 1
#define BMA_WIDTH 8
#define BMA_DEPTH 4
#define LBMI_WIDTH 0x84001001UL
#define LBMI_HEIGHT 0x84001002UL
#define LBMI_PIXFMT 0x84001004UL
#define LBMI_BYTESPERPIX 0x84001005UL
#define LBMI_BYTESPERROW 0x84001006UL
#define LBMI_BASEADDRESS 0x84001007UL
#define PIXFMT_ARGB32 11
#define AFF_MEMORY 1
#define AFF_DISK 2

/* MUI custom classes (mcc.c) */
static inline APTR MUI_CreateCustomClass(APTR base, STRPTR super, APTR supermcc, ULONG size, APTR disp) { REG_A0 = (ULONG)base; REG_A1 = (ULONG)super; REG_A2 = (ULONG)supermcc; REG_D0 = size; REG_A3 = (ULONG)disp; return (APTR)call_os(MUIMasterBase, -108); }
static inline ULONG MUI_DeleteCustomClass(APTR mcc) { REG_A0 = (ULONG)mcc; return call_os(MUIMasterBase, -114); }
static inline void MUI_Redraw(APTR o, ULONG f) { REG_A0 = (ULONG)o; REG_D0 = f; call_os(MUIMasterBase, -102); }
static inline APTR NewObjectA(APTR cl, STRPTR id, const struct TagItem *t) { REG_A0 = (ULONG)cl; REG_A1 = (ULONG)id; REG_A2 = (ULONG)t; return (APTR)call_os(IntuitionBase, -636); }
static inline void DisposeObject(APTR o) { REG_A0 = (ULONG)o; call_os(IntuitionBase, -642); }
/* struct MUI_CustomClass: mcc_Super at 20, mcc_Class at 24; struct IClass: cl_Super at 24, cl_InstOffset at 32 */
#define MCC_CLASS(mcc) (*(APTR *)((char *)(mcc) + 24))
#define CL_SUPER(cl) (*(APTR *)((char *)(cl) + 24))
#define INST_DATA(cl, o) ((void *)((char *)(o) + *(UWORD *)((char *)(cl) + 32)))
static inline ULONG DoSuperMethodA(APTR cl, APTR o, const ULONG *msg) { return CallHookPkt((struct Hook *)CL_SUPER(cl), o, (APTR)msg); }
/* MUI_NotifyData (28 bytes) and MUI_AreaData in front of the instance data */
#define MUI_RI(o) (*(ULONG **)((char *)(o) + 28))
#define _win(o) ((APTR)MUI_RI(o)[0])
#define _pens(o) ((UWORD *)MUI_RI(o)[3])
#define _rp(o) ((APTR)MUI_RI(o)[5])
#define _left(o) (*(WORD *)((char *)(o) + 52))
#define _top(o) (*(WORD *)((char *)(o) + 54))
#define _width(o) (*(WORD *)((char *)(o) + 56))
#define _height(o) (*(WORD *)((char *)(o) + 58))
#define _mleft(o) (_left(o) + *((signed char *)(o) + 60))
#define _mtop(o) (_top(o) + *((signed char *)(o) + 61))
#define _mwidth(o) (_width(o) - *((signed char *)(o) + 62))
#define _mheight(o) (_height(o) - *((signed char *)(o) + 63))
#define _mright(o) (_mleft(o) + _mwidth(o) - 1)
#define _mbottom(o) (_mtop(o) + _mheight(o) - 1)
struct MUI_MinMax { WORD MinWidth, MinHeight, MaxWidth, MaxHeight, DefWidth, DefHeight; };
struct MUI_EventHandlerNode {
    APTR ehn_Node[2];
    UBYTE ehn_Reserved, ehn_Priority;
    UWORD ehn_Flags;
    APTR ehn_Object, ehn_Class;
    ULONG ehn_Events;
};
#define OM_NEW 0x101
#define OM_DISPOSE 0x102
#define MUIM_AskMinMax 0x80423874UL
#define MUIM_Cleanup 0x8042D985UL
#define MUIM_Draw 0x80426F3FUL
#define MUIM_HandleEvent 0x80426D66UL
#define MUIM_Setup 0x80428354UL
#define MUIM_Window_AddEventHandler 0x804203B7UL
#define MUIM_Window_RemEventHandler 0x8042679EUL
#define MUIA_LeftEdge 0x8042BEC6UL
#define MUIA_TopEdge 0x8042509BUL
#define MUIA_Width 0x8042B59CUL
#define MUIA_Height 0x80423237UL
#define MUIA_Group_Horiz 0x8042536BUL
#define MADF_DRAWOBJECT 1
#define MPEN_SHINE 0
#define MPEN_TEXT 5
#define MPEN_FILL 6
#define MUI_EventHandlerRC_Eat 1
#define SELECTDOWN 0x68

/* printf with RawDoFmt semantics: all arguments are passed as LONGs, so
 * use %ld/%lu/%lx/%s. */
#define Printf(fmt, ...) do { ULONG _a[] = { 0, ##__VA_ARGS__ }; VPrintf(fmt, _a + 1); } while (0)

/* freestanding helpers (rt.c) */
void *memset(void *d, int c, unsigned long n);
void *memcpy(void *d, const void *s, unsigned long n);
int strcmp(const char *a, const char *b);
unsigned long strlen(const char *s);

int main(char *args, ULONG len);

#endif
