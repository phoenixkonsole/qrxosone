/* QRX OS One 64: AROS 64's netinet/in.h (and the GIMP port's additions) plus IPPROTO_ICMPV6, which
   Boost.Asio's ip::icmp names (IANA protocol number 58) */
#include_next <netinet/in.h>
#ifndef QRX_PAWSLIC3_NETINET_IN_H
#define QRX_PAWSLIC3_NETINET_IN_H
#ifndef IPPROTO_ICMPV6
#define IPPROTO_ICMPV6 58
#endif
#endif
