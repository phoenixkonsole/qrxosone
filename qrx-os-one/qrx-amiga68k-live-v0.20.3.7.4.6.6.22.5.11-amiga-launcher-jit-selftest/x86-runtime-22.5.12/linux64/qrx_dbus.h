/* QRX OS One - qrx-x64: the in-process D-Bus session bus (qrx_dbus.c). */
#ifndef QRX_DBUS_H
#define QRX_DBUS_H
#include <stddef.h>
#include <stdint.h>
typedef struct qdb qdb;
qdb *qdb_new(void);                                  /* a new connection to the bus */
void qdb_ref(qdb *c);
void qdb_free(qdb *c);
int qdb_write(qdb *c, const void *data, size_t n);   /* bytes from the program; -1: protocol error */
int qdb_read(qdb *c, void *data, size_t n);          /* bytes for the program; 0: none now */
int qdb_ready(qdb *c);                               /* bytes waiting for the program */
void qdb_set_pid(int pid);
#endif
