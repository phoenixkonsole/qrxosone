#ifndef QRX_HOSTSHIM_DOS_H
#define QRX_HOSTSHIM_DOS_H
#include <exec/exec.h>
#define MODE_OLDFILE 1005
#define MODE_NEWFILE 1006
#define OFFSET_BEGINNING -1
#define OFFSET_CURRENT 0
#define OFFSET_END 1
static inline BPTR Open(CONST_STRPTR name, LONG mode)
{
    return (BPTR)fopen(name, mode == MODE_NEWFILE ? "wb" : "rb");
}
static inline LONG Close(BPTR f) { return f ? fclose((FILE *)f) == 0 : 0; }
static inline LONG Read(BPTR f, void *buf, LONG n) { return (LONG)fread(buf, 1, n, (FILE *)f); }
static inline LONG Write(BPTR f, const void *buf, LONG n) { return (LONG)fwrite(buf, 1, n, (FILE *)f); }
static inline LONG Seek(BPTR f, LONG pos, LONG mode)
{
    long old = ftell((FILE *)f);
    fseek((FILE *)f, pos, mode == OFFSET_BEGINNING ? SEEK_SET : mode == OFFSET_END ? SEEK_END : SEEK_CUR);
    return old;
}
static inline BPTR CreateDir(CONST_STRPTR name) { return mkdir(name, 0755) == 0; }
static inline LONG DeleteFile(CONST_STRPTR name) { return unlink(name) == 0; }
static inline LONG PutStr(CONST_STRPTR s) { fputs(s, stdout); return 0; }
#define Printf(fmt, ...) printf((const char *)(fmt), ##__VA_ARGS__)
#endif
