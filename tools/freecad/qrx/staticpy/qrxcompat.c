/* QRX OS One 64: functions the AROS C library leaves out and that PawCAD's libraries call.
 * Linked into the program by relink.sh. */
#include <pthread.h>
#include <errno.h>

/* Netgen's task manager asks for system scope; AROS threads are all system threads */
int pthread_attr_setscope(pthread_attr_t *attr, int scope)
{
    (void)attr;
    return scope == PTHREAD_SCOPE_SYSTEM ? 0 : ENOTSUP;
}
