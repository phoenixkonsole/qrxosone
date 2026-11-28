/* AROS 64's arpa/inet.h plus inet_pton/inet_ntop (qrx/posix) and the classic calls as plain
 * functions (there is no bsdsocket.library behind them here). */
#include_next <arpa/inet.h>
#ifndef QRX_ARPA_INET_H
#define QRX_ARPA_INET_H
#include <sys/socket.h>
#ifdef __cplusplus
extern "C" {
#endif
int inet_pton(int af, const char *src, void *dst);
const char *inet_ntop(int af, const void *src, char *dst, socklen_t size);
in_addr_t inet_addr(const char *cp);
int inet_aton(const char *cp, struct in_addr *inp);
char *inet_ntoa(struct in_addr in);
#ifdef __cplusplus
}
#endif
#endif
