/* QRXAROS86 test: the text on clipboard unit 0 (FORM FTXT/CHRS), read with iffparse.library and printed.
 * Put text there natively first (Clip PUT "...") to check pasting into an AROS program. */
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
#define PropChunk(h, t, i) LC3(LONG, IFFParseBase, 114, struct IFFHandle *, h, LONG, t, LONG, i)
#define StopChunk(h, t, i) LC3(LONG, IFFParseBase, 126, struct IFFHandle *, h, LONG, t, LONG, i)
#define CollectionChunk(h, t, i) LC3(LONG, IFFParseBase, 138, struct IFFHandle *, h, LONG, t, LONG, i)
#define FindProp(h, t, i) LC3(struct StoredProperty *, IFFParseBase, 156, struct IFFHandle *, h, LONG, t, LONG, i)
#define FindCollection(h, t, i) LC3(struct CollectionItem *, IFFParseBase, 162, struct IFFHandle *, h, LONG, t, LONG, i)
#define CurrentChunk(h) LC1(struct ContextNode *, IFFParseBase, 174, struct IFFHandle *, h)
#define InitIFFasDOS(h) LC1(void, IFFParseBase, 234, struct IFFHandle *, h)
#define InitIFFasClip(h) LC1(void, IFFParseBase, 240, struct IFFHandle *, h)
#define OpenClipboard(u) LC1(APTR, IFFParseBase, 246, LONG, u)
#define CloseClipboard(c) LC1(void, IFFParseBase, 252, APTR, c)
#define IDtoStr(i, b) LC2(char *, IFFParseBase, 270, LONG, i, char *, b)


int __startup_entry(char *argstr, ULONG argsize, APTR sysbase)
{
    struct IFFHandle *h;
    APTR clip;
    char buf[256];
    IPTR a[1];
    int n = -1, rc = 10;
    (void)argstr; (void)argsize;
    SysBase = sysbase;
    DOSBase = OpenLibrary("dos.library", 36);
    IFFParseBase = OpenLibrary("iffparse.library", 39);
    if (!DOSBase || !IFFParseBase) return 20;
    h = AllocIFF();
    clip = OpenClipboard(0);
    if (h && clip) {
        h->iff_Stream = (IPTR)clip;
        InitIFFasClip(h);
        if (OpenIFF(h, 0) == 0) {
            StopChunk(h, ID_FTXT, ID_CHRS);
            if (ParseIFF(h, 0) == 0) n = ReadChunkBytes(h, buf, 255);
            CloseIFF(h);
        }
        CloseClipboard(clip);
    }
    if (h) FreeIFF(h);
    if (n >= 0) {
        buf[n] = 0;
        a[0] = (IPTR)buf;
        VPrintf("clipboard: [%s]\n", a);
        rc = 0;
    } else VPrintf("clipboard: no text\n", a);
    CloseLibrary(IFFParseBase);
    CloseLibrary(DOSBase);
    return rc;
}
