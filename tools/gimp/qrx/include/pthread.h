/* AROS 64's pthread.h, without the Amiga type names it brings along.
 *
 * AROS's pthread.h includes exec/types.h, which defines BYTE, WORD, LONG, ULONG, BOOL, STRPTR, ...
 * as types and VOID, CONST, STATIC, ... as macros. Portable code that includes pthread.h (through
 * GLib, every GTK program) has names of its own like these (exiv2: BYTE, pango: WORD). So here
 * they are renamed to __qrx_<name> while AROS's headers are read, and gone afterwards.
 * Code for AROS itself (proto/*.h) defines QRX_AROS_NATIVE first, or includes exec/types.h first. */
#if !defined(QRX_AROS_NATIVE) && !defined(EXEC_TYPES_H)
#define QRX_PTHREAD_HIDES_EXEC_TYPES
#define APTR __qrx_APTR
#define CONST_APTR __qrx_CONST_APTR
#define STRPTR __qrx_STRPTR
#define CONST_STRPTR __qrx_CONST_STRPTR
#define WSTRPTR __qrx_WSTRPTR
#define CONST_WSTRPTR __qrx_CONST_WSTRPTR
#define LONG __qrx_LONG
#define ULONG __qrx_ULONG
#define QUAD __qrx_QUAD
#define UQUAD __qrx_UQUAD
#define WORD __qrx_WORD
#define UWORD __qrx_UWORD
#define BYTE __qrx_BYTE
#define UBYTE __qrx_UBYTE
#define IPTR __qrx_IPTR
#define SIPTR __qrx_SIPTR
#define STACKIPTR __qrx_STACKIPTR
#define STACKLONG __qrx_STACKLONG
#define STACKULONG __qrx_STACKULONG
#define STACKQUAD __qrx_STACKQUAD
#define STACKUQUAD __qrx_STACKUQUAD
#define STACKWORD __qrx_STACKWORD
#define STACKUWORD __qrx_STACKUWORD
#define STACKBYTE __qrx_STACKBYTE
#define STACKUBYTE __qrx_STACKUBYTE
#define STACKFLOAT __qrx_STACKFLOAT
#define STACKDOUBLE __qrx_STACKDOUBLE
#define FLOAT __qrx_FLOAT
#define DOUBLE __qrx_DOUBLE
#define BOOL __qrx_BOOL
#define TEXT __qrx_TEXT
#define BYTEBITS __qrx_BYTEBITS
#define WORDBITS __qrx_WORDBITS
#define LONGBITS __qrx_LONGBITS
#define RAWARG __qrx_RAWARG
#ifndef VOID
#define QRX_PTHREAD_UNDEF_VOID
#endif
#ifndef CONST
#define QRX_PTHREAD_UNDEF_CONST
#endif
#ifndef GLOBAL
#define QRX_PTHREAD_UNDEF_GLOBAL
#endif
#ifndef IMPORT
#define QRX_PTHREAD_UNDEF_IMPORT
#endif
#ifndef STATIC
#define QRX_PTHREAD_UNDEF_STATIC
#endif
#ifndef REGISTER
#define QRX_PTHREAD_UNDEF_REGISTER
#endif
#ifndef VOLATILE
#define QRX_PTHREAD_UNDEF_VOLATILE
#endif
#ifndef RESTRICT
#define QRX_PTHREAD_UNDEF_RESTRICT
#endif
#endif
#include_next <pthread.h>
#ifdef QRX_PTHREAD_HIDES_EXEC_TYPES
#undef QRX_PTHREAD_HIDES_EXEC_TYPES
#undef APTR
#undef CONST_APTR
#undef STRPTR
#undef CONST_STRPTR
#undef WSTRPTR
#undef CONST_WSTRPTR
#undef LONG
#undef ULONG
#undef QUAD
#undef UQUAD
#undef WORD
#undef UWORD
#undef BYTE
#undef UBYTE
#undef IPTR
#undef SIPTR
#undef STACKIPTR
#undef STACKLONG
#undef STACKULONG
#undef STACKQUAD
#undef STACKUQUAD
#undef STACKWORD
#undef STACKUWORD
#undef STACKBYTE
#undef STACKUBYTE
#undef STACKFLOAT
#undef STACKDOUBLE
#undef FLOAT
#undef DOUBLE
#undef BOOL
#undef TEXT
#undef BYTEBITS
#undef WORDBITS
#undef LONGBITS
#undef RAWARG
#ifdef QRX_PTHREAD_UNDEF_VOID
#undef VOID
#undef QRX_PTHREAD_UNDEF_VOID
#endif
#ifdef QRX_PTHREAD_UNDEF_CONST
#undef CONST
#undef QRX_PTHREAD_UNDEF_CONST
#endif
#ifdef QRX_PTHREAD_UNDEF_GLOBAL
#undef GLOBAL
#undef QRX_PTHREAD_UNDEF_GLOBAL
#endif
#ifdef QRX_PTHREAD_UNDEF_IMPORT
#undef IMPORT
#undef QRX_PTHREAD_UNDEF_IMPORT
#endif
#ifdef QRX_PTHREAD_UNDEF_STATIC
#undef STATIC
#undef QRX_PTHREAD_UNDEF_STATIC
#endif
#ifdef QRX_PTHREAD_UNDEF_REGISTER
#undef REGISTER
#undef QRX_PTHREAD_UNDEF_REGISTER
#endif
#ifdef QRX_PTHREAD_UNDEF_VOLATILE
#undef VOLATILE
#undef QRX_PTHREAD_UNDEF_VOLATILE
#endif
#ifdef QRX_PTHREAD_UNDEF_RESTRICT
#undef RESTRICT
#undef QRX_PTHREAD_UNDEF_RESTRICT
#endif
#endif
