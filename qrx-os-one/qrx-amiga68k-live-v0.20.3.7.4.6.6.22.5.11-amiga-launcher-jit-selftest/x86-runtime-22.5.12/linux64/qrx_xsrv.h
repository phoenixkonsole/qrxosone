/* QRX OS One - qrx-x64: the in-process X server for desktop programs (qrx_xsrv.c). */
#ifndef QRX_XSRV_H
#define QRX_XSRV_H
#include <stddef.h>
#include <stdint.h>
typedef struct qxs qxs;
qxs *qxs_new(void);                                  /* a new client connection */
void qxs_free(qxs *c);                               /* the client is gone: its resources too */
int qxs_write(qxs *c, const void *data, size_t n);   /* requests from the client; -1: protocol error */
int qxs_read(qxs *c, void *data, size_t n);          /* replies, events and errors for it */
int qxs_ready(qxs *c);                               /* bytes waiting for it */
void qxs_pump(void);                                 /* present what changed, take the host's input */
#endif
