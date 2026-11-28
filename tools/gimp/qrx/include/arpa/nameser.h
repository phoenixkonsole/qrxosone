/* The DNS constants of arpa/nameser.h for QRX OS One 64. There is no resolver library: res_query()
 * (qrx/posix) fails, so GIO's SRV/MX/TXT lookups report "not found"; plain host names resolve
 * through getaddrinfo() (the host door, libqrxaroscompat). */
#ifndef QRX_ARPA_NAMESER_H
#define QRX_ARPA_NAMESER_H
#define NS_PACKETSZ 512
#define NS_MAXDNAME 1025
#define NS_HFIXEDSZ 12
#define NS_QFIXEDSZ 4
#define NS_RRFIXEDSZ 10
#define NS_INT16SZ 2
#define NS_INT32SZ 4
#define PACKETSZ NS_PACKETSZ
#define MAXDNAME NS_MAXDNAME
#define HFIXEDSZ NS_HFIXEDSZ
#define QFIXEDSZ NS_QFIXEDSZ
#define RRFIXEDSZ NS_RRFIXEDSZ
#define INT16SZ NS_INT16SZ
#define INT32SZ NS_INT32SZ
#define C_IN 1
#define T_A 1
#define T_NS 2
#define T_CNAME 5
#define T_SOA 6
#define T_PTR 12
#define T_MX 15
#define T_TXT 16
#define T_AAAA 28
#define T_SRV 33
#define NOERROR 0
#define FORMERR 1
#define SERVFAIL 2
#define NXDOMAIN 3
#define NOTIMP 4
#define REFUSED 5
typedef struct {
  unsigned id:16;
  unsigned qr:1, opcode:4, aa:1, tc:1, rd:1;
  unsigned ra:1, unused:1, ad:1, cd:1, rcode:4;
  unsigned qdcount:16, ancount:16, nscount:16, arcount:16;
} HEADER;
#define GETSHORT(s, cp) do { const unsigned char *t_cp = (const unsigned char *)(cp); (s) = (unsigned short)(t_cp[0] << 8 | t_cp[1]); (cp) += 2; } while (0)
#define GETLONG(l, cp) do { const unsigned char *t_cp = (const unsigned char *)(cp); (l) = (unsigned long)t_cp[0] << 24 | (unsigned long)t_cp[1] << 16 | (unsigned long)t_cp[2] << 8 | t_cp[3]; (cp) += 4; } while (0)
#endif
