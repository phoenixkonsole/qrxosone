/* AROS 64's signal.h; SIGWINCH also with _POSIX_SOURCE (GLib's unix signal sources name it). */
#include_next <signal.h>
#ifndef SIGWINCH
#define SIGWINCH 27
#endif
