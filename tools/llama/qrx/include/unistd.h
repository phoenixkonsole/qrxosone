/* AROS 64's unistd.h defines _POSIX_MAPPED_FILES and _POSIX_MEMLOCK_RANGE as -1, POSIX's "not
 * supported"; llama.cpp only asks whether they are defined and would map and lock model files. Here
 * they are not defined: llama.cpp reads the model into memory (which also converts its byte order). */
#include_next <unistd.h>
#ifndef QRX_LLAMA_UNISTD_H
#define QRX_LLAMA_UNISTD_H
#if defined(_POSIX_MAPPED_FILES) && _POSIX_MAPPED_FILES < 0
#undef _POSIX_MAPPED_FILES
#endif
#if defined(_POSIX_MEMLOCK_RANGE) && _POSIX_MEMLOCK_RANGE < 0
#undef _POSIX_MEMLOCK_RANGE
#endif
#endif
