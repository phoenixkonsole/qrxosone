/* AROS 64's math.h defines INFINITY and NAN as double constants (__builtin_inf(), __builtin_nan);
 * C requires float. llama.cpp's llama_cast<T>(-INFINITY) only knows float. */
#include_next <math.h>
#ifndef QRX_LLAMA_MATH_H
#define QRX_LLAMA_MATH_H
#undef INFINITY
#define INFINITY __builtin_inff()
#undef NAN
#define NAN __builtin_nanf("")
#endif
