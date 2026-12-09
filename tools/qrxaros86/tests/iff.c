/* QRXAROS86 test: iffparse.library. Text to the clipboard as FORM FTXT/CHRS and read back; an
 * ILBM-like FORM written to a file and parsed with a property, a collection and a stop chunk. */
#include "aros.h"

APTR SysBase, DOSBase, IFFParseBase;
static int fails;

#define ID(a, b, c, d) (((ULONG)(a) << 24) | ((ULONG)(b) << 16) | ((ULONG)(c) << 8) | (ULONG)(d))
#define ID_FORM ID('F', 'O', 'R', 'M')
#define ID_FTXT ID('F', 'T', 'X', 'T')
#define ID_CHRS ID('C', 'H', 'R', 'S')
#define ID_ILBM ID('I', 'L', 'B', 'M')
#define ID_BMHD ID('B', 'M', 'H', 'D')
#define ID_CRNG ID('C', 'R', 'N', 'G')
#define ID_BODY ID('B', 'O', 'D', 'Y')

struct IFFHandle { IPTR iff_Stream; ULONG iff_Flags; LONG iff_Depth; };
struct ContextNode { APTR succ, pred; LONG cn_ID, cn_Type, cn_Size, cn_Scan; };
struct StoredProperty { LONG sp_Size; APTR sp_Data; };
struct CollectionItem { struct CollectionItem *ci_Next; LONG ci_Size; APTR ci_Data; };

#define AllocIFF() LC0(struct IFFHandle *, IFFParseBase, 30)
#define OpenIFF(h, m) LC2(LONG, IFFParseBase, 36, struct IFFHandle *, h, LONG, m)
#define ParseIFF(h, m) LC2(LONG, IFFParseBase, 42, struct IFFHandle *, h, LONG, m)
#define CloseIFF(h) LC1(void, IFFParseBase, 48, struct IFFHandle *, h)
#define FreeIFF(h) LC1(void, IFFParseBase, 54, struct IFFHandle *, h)
#define ReadChunkBytes(h, b, n) LC3(LONG, IFFParseBase, 60, struct IFFHandle *, h, APTR, b, LONG, n)
#define WriteChunkBytes(h, b, n) LC3(LONG, IFFParseBase, 66, struct IFFHandle *, h, const void *, b, LONG, n)
#define PushChunk(h, t, i, s) LC4(LONG, IFFParseBase, 84, struct IFFHandle *, h, LONG, t, LONG, i, LONG, s)
#define PopChunk(h) LC1(LONG, IFFParseBase, 90, struct IFFHandle *, h)
#define PropChunk(h, t, i) LC3(LONG, IFFParseBase, 108, struct IFFHandle *, h, LONG, t, LONG, i)
#define StopChunk(h, t, i) LC3(LONG, IFFParseBase, 120, struct IFFHandle *, h, LONG, t, LONG, i)
#define CollectionChunk(h, t, i) LC3(LONG, IFFParseBase, 132, struct IFFHandle *, h, LONG, t, LONG, i)
#define FindProp(h, t, i) LC3(struct StoredProperty *, IFFParseBase, 150, struct IFFHandle *, h, LONG, t, LONG, i)
#define FindCollection(h, t, i) LC3(struct CollectionItem *, IFFParseBase, 156, struct IFFHandle *, h, LONG, t, LONG, i)
#define CurrentChunk(h) LC1(struct ContextNode *, IFFParseBase, 168, struct IFFHandle *, h)
#define InitIFFasDOS(h) LC1(void, IFFParseBase, 228, struct IFFHandle *, h)
#define InitIFFasClip(h) LC1(void, IFFParseBase, 234, struct IFFHandle *, h)
#define OpenClipboard(u) LC1(APTR, IFFParseBase, 240, LONG, u)
#define CloseClipboard(c) LC1(void, IFFParseBase, 246, APTR, c)
#define IDtoStr(i, b) LC2(char *, IFFParseBase, 264, LONG, i, char *, b)

static void check(const char *what, int ok)
{
    IPTR a[1];
    a[0] = (IPTR)what;
    VPrintf(ok ? "PASS %s\n" : "FAIL %s\n", a);
    if (!ok) fails++;
}
static int memeq(const char *a, const char *b, int n) { while (n--) if (*a++ != *b++) return 0; return 1; }

int __startup_entry(char *argstr, ULONG argsize, APTR sysbase)
{
    struct IFFHandle *h;
    struct StoredProperty *sp;
    struct CollectionItem *ci;
    struct ContextNode *cn;
    APTR clip;
    char buf[64];
    int n;
    SysBase = sysbase;
    DOSBase = OpenLibrary("dos.library", 36);
    IFFParseBase = OpenLibrary("iffparse.library", 39);
    if (!DOSBase) return 20;
    check("OpenLibrary iffparse.library", IFFParseBase != 0);
    if (!IFFParseBase) return 20;

    h = AllocIFF();
    clip = OpenClipboard(0);
    check("AllocIFF, OpenClipboard", h && clip);
    h->iff_Stream = (IPTR)clip;
    InitIFFasClip(h);
    check("OpenIFF clipboard for writing", OpenIFF(h, 1) == 0);
    check("PushChunk FORM FTXT", PushChunk(h, ID_FTXT, ID_FORM, -1) == 0);
    check("PushChunk CHRS", PushChunk(h, 0, ID_CHRS, -1) == 0);
    check("WriteChunkBytes", WriteChunkBytes(h, "Hello, clipboard", 16) == 16);
    check("PopChunk twice", PopChunk(h) == 0 && PopChunk(h) == 0);
    CloseIFF(h);
    check("OpenIFF clipboard for reading", OpenIFF(h, 0) == 0);
    StopChunk(h, ID_FTXT, ID_CHRS);
    check("ParseIFF stops at CHRS", ParseIFF(h, 0) == 0);
    cn = CurrentChunk(h);
    check("CurrentChunk CHRS of FTXT, 16 bytes", cn && cn->cn_ID == (LONG)ID_CHRS && cn->cn_Type == (LONG)ID_FTXT && cn->cn_Size == 16);
    n = ReadChunkBytes(h, buf, 64);
    check("ReadChunkBytes the text", n == 16 && memeq(buf, "Hello, clipboard", 16));
    check("ParseIFF then ends (EOF)", ParseIFF(h, 0) == -1);
    CloseIFF(h);
    CloseClipboard(clip);

    h->iff_Stream = Open("T:qrxaros86-iff", MODE_NEWFILE);
    InitIFFasDOS(h);
    check("OpenIFF file for writing", h->iff_Stream && OpenIFF(h, 1) == 0);
    PushChunk(h, ID_ILBM, ID_FORM, -1);
    PushChunk(h, 0, ID_BMHD, 5); WriteChunkBytes(h, "\1\2\3\4\5", 5); PopChunk(h);
    PushChunk(h, 0, ID_CRNG, 2); WriteChunkBytes(h, "c1", 2); PopChunk(h);
    PushChunk(h, 0, ID_CRNG, 2); WriteChunkBytes(h, "c2", 2); PopChunk(h);
    PushChunk(h, 0, ID_BODY, -1); WriteChunkBytes(h, "pixels", 6); PopChunk(h);
    check("PopChunk FORM", PopChunk(h) == 0);
    CloseIFF(h);
    Close(h->iff_Stream);
    h->iff_Stream = Open("T:qrxaros86-iff", MODE_OLDFILE);
    n = Read(h->iff_Stream, buf, 64);
    check("file is FORM, 4+14+10+10+14 bytes", n == 60 && memeq(buf, "FORM\0\0\0\064ILBMBMHD\0\0\0\5\1\2\3\4\5\0CRNG", 30));
    Close(h->iff_Stream);
    h->iff_Stream = Open("T:qrxaros86-iff", MODE_OLDFILE);
    check("OpenIFF file for reading", OpenIFF(h, 0) == 0);
    PropChunk(h, ID_ILBM, ID_BMHD);
    CollectionChunk(h, ID_ILBM, ID_CRNG);
    StopChunk(h, ID_ILBM, ID_BODY);
    check("ParseIFF stops at BODY", ParseIFF(h, 0) == 0);
    sp = FindProp(h, ID_ILBM, ID_BMHD);
    check("FindProp BMHD", sp && sp->sp_Size == 5 && memeq(sp->sp_Data, "\1\2\3\4\5", 5));
    ci = FindCollection(h, ID_ILBM, ID_CRNG);
    check("FindCollection CRNG: c2 then c1", ci && memeq(ci->ci_Data, "c2", 2) && ci->ci_Next && memeq(ci->ci_Next->ci_Data, "c1", 2) && !ci->ci_Next->ci_Next);
    check("BODY data", ReadChunkBytes(h, buf, 64) == 6 && memeq(buf, "pixels", 6));
    check("iff_Depth 2", h->iff_Depth == 2);
    CloseIFF(h);
    Close(h->iff_Stream);
    DeleteFile("T:qrxaros86-iff");
    check("IDtoStr", memeq(IDtoStr(ID_ILBM, buf), "ILBM", 5));
    FreeIFF(h);
    {
        ULONG a[1];
        a[0] = fails;
        VPrintf("iff: %ld failure(s)\n", a);
    }
    CloseLibrary(IFFParseBase);
    CloseLibrary(DOSBase);
    return fails ? 10 : 0;
}
