/* AROS 64's netinet/in.h plus the IPv6 address tests and constants it lacks. */
#include_next <netinet/in.h>
#ifndef QRX_NETINET_IN_H
#define QRX_NETINET_IN_H
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif
extern const struct in6_addr in6addr_any;
extern const struct in6_addr in6addr_loopback;
#ifdef __cplusplus
}
#endif
#define QRX_A6(a) ((const unsigned char *)(a)->s6_addr)
#define IN6_IS_ADDR_UNSPECIFIED(a) (!memcmp(QRX_A6(a), "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 16))
#define IN6_IS_ADDR_LOOPBACK(a) (!memcmp(QRX_A6(a), "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\1", 16))
#define IN6_IS_ADDR_MULTICAST(a) (QRX_A6(a)[0] == 0xff)
#define IN6_IS_ADDR_LINKLOCAL(a) (QRX_A6(a)[0] == 0xfe && (QRX_A6(a)[1] & 0xc0) == 0x80)
#define IN6_IS_ADDR_SITELOCAL(a) (QRX_A6(a)[0] == 0xfe && (QRX_A6(a)[1] & 0xc0) == 0xc0)
#define IN6_IS_ADDR_V4MAPPED(a) (!memcmp(QRX_A6(a), "\0\0\0\0\0\0\0\0\0\0\xff\xff", 12))
#define IN6_IS_ADDR_V4COMPAT(a) (!memcmp(QRX_A6(a), "\0\0\0\0\0\0\0\0\0\0\0\0", 12) && QRX_A6(a)[15] > 1)
#define IN6_IS_ADDR_MC_NODELOCAL(a) (IN6_IS_ADDR_MULTICAST(a) && (QRX_A6(a)[1] & 0xf) == 0x1)
#define IN6_IS_ADDR_MC_LINKLOCAL(a) (IN6_IS_ADDR_MULTICAST(a) && (QRX_A6(a)[1] & 0xf) == 0x2)
#define IN6_IS_ADDR_MC_SITELOCAL(a) (IN6_IS_ADDR_MULTICAST(a) && (QRX_A6(a)[1] & 0xf) == 0x5)
#define IN6_IS_ADDR_MC_ORGLOCAL(a) (IN6_IS_ADDR_MULTICAST(a) && (QRX_A6(a)[1] & 0xf) == 0x8)
#define IN6_IS_ADDR_MC_GLOBAL(a) (IN6_IS_ADDR_MULTICAST(a) && (QRX_A6(a)[1] & 0xf) == 0xe)
#ifndef IP_MULTICAST_IF
#define IP_MULTICAST_IF 9
#define IP_MULTICAST_TTL 10
#define IP_MULTICAST_LOOP 11
#define IP_ADD_MEMBERSHIP 12
#define IP_DROP_MEMBERSHIP 13
struct ip_mreq { struct in_addr imr_multiaddr; struct in_addr imr_interface; };
#endif
struct ipv6_mreq { struct in6_addr ipv6mr_multiaddr; unsigned int ipv6mr_interface; };
#ifndef IPPROTO_IPV6
#define IPPROTO_IPV6 41
#endif
#ifndef IPV6_UNICAST_HOPS
#define IPV6_UNICAST_HOPS 4
#define IPV6_MULTICAST_IF 9
#define IPV6_MULTICAST_HOPS 10
#define IPV6_MULTICAST_LOOP 11
#define IPV6_JOIN_GROUP 12
#define IPV6_LEAVE_GROUP 13
#endif
#ifndef IPV6_TCLASS
#define IPV6_TCLASS 61
#define IPV6_RECVTCLASS 57
#define IP_TOS 3
#define IP_RECVTOS 27
#endif
#endif
