/* QRX OS One 64: AROS's errno.h has the BSD socket errors only under __BSD_VISIBLE, which
   _GNU_SOURCE does not set there. Boost.Asio names them in its error categories. Values as AROS's. */
#ifndef QRX_PAWSLIC3_ERRNO_H
#define QRX_PAWSLIC3_ERRNO_H
#include_next <errno.h>
#ifndef EHOSTDOWN
#define EHOSTDOWN       64
#endif
#ifndef EPFNOSUPPORT
#define EPFNOSUPPORT    46
#endif
#ifndef ESOCKTNOSUPPORT
#define ESOCKTNOSUPPORT 44
#endif
#ifndef ESHUTDOWN
#define ESHUTDOWN       58
#endif
#endif
