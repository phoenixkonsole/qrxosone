/* resolv.h for QRX OS One 64: see arpa/nameser.h */
#ifndef QRX_RESOLV_H
#define QRX_RESOLV_H
#include <arpa/nameser.h>
#ifdef __cplusplus
extern "C" {
#endif
int res_query(const char *dname, int klass, int type, unsigned char *answer, int anslen);
int res_init(void);
int dn_expand(const unsigned char *msg, const unsigned char *eom, const unsigned char *src, char *dst, int dstsiz);
#ifdef __cplusplus
}
#endif
#endif
