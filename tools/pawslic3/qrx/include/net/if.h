/* QRX OS One 64: POSIX's IF_NAMESIZE next to AROS's (BSD) IFNAMSIZ. Boost.Asio sizes its scope-id
   buffers with it (PawSlic3: serial ports, Bonjour, the HTTP client's address parsing). */
#ifndef QRX_PAWSLIC3_NET_IF_H
#define QRX_PAWSLIC3_NET_IF_H
#include_next <net/if.h>
#ifndef IF_NAMESIZE
#define IF_NAMESIZE IFNAMSIZ
#endif
#endif
