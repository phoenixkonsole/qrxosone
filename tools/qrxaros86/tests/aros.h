/* Freestanding AROS x86 conventions for the QRXAROS86 test programs: a library function is the
 * vector at base - n * sizeof(void *), called with the C ABI and the library base as the last
 * argument (as AROS' AROS_LC macros do on i386 and x86_64). */
#ifndef AROS_TEST_H
#define AROS_TEST_H
typedef unsigned long IPTR;
typedef long SIPTR;
typedef int LONG;
typedef unsigned int ULONG;
typedef unsigned short UWORD;
typedef unsigned char UBYTE;
typedef void *APTR;
typedef IPTR BPTR;

#define VEC(base, lvo) (*(void **)((char *)(base) - ((lvo) / 6) * (long)sizeof(void *)))
#define LC0(r, base, lvo) ((r (*)(void *))VEC(base, lvo))(base)
#define LC1(r, base, lvo, t1, a1) ((r (*)(t1, void *))VEC(base, lvo))(a1, base)
#define LC2(r, base, lvo, t1, a1, t2, a2) ((r (*)(t1, t2, void *))VEC(base, lvo))(a1, a2, base)
#define LC3(r, base, lvo, t1, a1, t2, a2, t3, a3) ((r (*)(t1, t2, t3, void *))VEC(base, lvo))(a1, a2, a3, base)
#define LC4(r, base, lvo, t1, a1, t2, a2, t3, a3, t4, a4) ((r (*)(t1, t2, t3, t4, void *))VEC(base, lvo))(a1, a2, a3, a4, base)

extern APTR SysBase, DOSBase;
#define OpenLibrary(n, v) LC2(APTR, SysBase, 552, const char *, n, ULONG, v)
#define CloseLibrary(b) LC1(void, SysBase, 414, APTR, b)
#define AllocVec(s, f) LC2(APTR, SysBase, 684, IPTR, s, ULONG, f)
#define FreeVec(p) LC1(void, SysBase, 690, APTR, p)
#define FindTask(n) LC1(APTR, SysBase, 294, const char *, n)
#define RawDoFmt(f, d, p, s) LC4(APTR, SysBase, 522, const char *, f, APTR, d, APTR, p, APTR, s)
#define PutStr(s) LC1(LONG, DOSBase, 948, const char *, s)
#define VPrintf(f, a) LC2(LONG, DOSBase, 954, const char *, f, APTR, a)
#define Open(n, m) LC2(BPTR, DOSBase, 30, const char *, n, LONG, m)
#define Close(f) LC1(LONG, DOSBase, 36, BPTR, f)
#define Read(f, b, n) LC3(LONG, DOSBase, 42, BPTR, f, APTR, b, LONG, n)
#define Write(f, b, n) LC3(LONG, DOSBase, 48, BPTR, f, const void *, b, LONG, n)
#define Output() LC0(BPTR, DOSBase, 60)
#define ReadArgs(t, a, r) LC3(APTR, DOSBase, 798, const char *, t, IPTR *, a, APTR, r)
#define FreeArgs(r) LC1(void, DOSBase, 858, APTR, r)
#define IoErr() LC0(LONG, DOSBase, 132)
#define DeleteFile(n) LC1(LONG, DOSBase, 72, const char *, n)
#define MODE_OLDFILE 1005
#define MODE_NEWFILE 1006
#endif
