/* AROS 64's limits.h, with SSIZE_MAX corrected.
 *
 * The AROS SDK (aros/posixc/limits.h) defines SSIZE_MAX as _POSIX_SSIZE_MAX, 32767: the smallest
 * value POSIX allows, not the range of ssize_t, which is 64 bits wide here. Programs that size
 * allocations or reads by it fail above 32 KB: CPython's PY_SSIZE_T_MAX comes from it, and every
 * allocation over 32 KB returned NULL (MemoryError at start). Found with the PawCAD port. */
#include_next <limits.h>
#ifndef QRX_LIMITS_FIX_H
#define QRX_LIMITS_FIX_H
#if defined(__AROS__) && defined(__LP64__)
#undef SSIZE_MAX
#define SSIZE_MAX __LONG_MAX__
#endif
#endif
