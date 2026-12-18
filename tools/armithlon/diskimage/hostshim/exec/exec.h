/* Host test shim (Linux/macOS): just enough of exec and dos for QRXUnSit to build with cc.
 * Not used for QRX OS One; see ../test-unsit-host.sh. */
#ifndef QRX_HOSTSHIM_EXEC_H
#define QRX_HOSTSHIM_EXEC_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <unistd.h>
typedef char *STRPTR;
typedef const char *CONST_STRPTR;
typedef long LONG;
typedef unsigned long ULONG;
typedef uintptr_t IPTR;
typedef intptr_t BPTR;
typedef void *APTR;
#define MEMF_ANY 0
#define MEMF_PUBLIC 0
#define MEMF_CLEAR (1 << 16)
static inline void *AllocMem(ULONG n, ULONG f) { return (f & MEMF_CLEAR) ? calloc(1, n) : malloc(n); }
static inline void FreeMem(void *p, ULONG n) { (void)n; free(p); }
static inline void *AllocVec(ULONG n, ULONG f) { return AllocMem(n, f); }
static inline void FreeVec(void *p) { free(p); }
#endif
