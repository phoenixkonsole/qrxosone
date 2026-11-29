/* AROS 64's arpa/inet.h; inet_aton (libqrxaroscompat) also without __BSD_VISIBLE. */
#include_next <arpa/inet.h>
#ifndef QRX_ARPA_INET_H
#define QRX_ARPA_INET_H
#ifdef __cplusplus
extern "C" {
#endif
int inet_aton(const char *cp, struct in_addr *inp);
#ifdef __cplusplus
}
#endif
#endif
