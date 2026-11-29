/* gitpaw-server on the build host (tests): the folder dialog answers with $GITPAW_PICK_FOLDER. */
#ifndef __AROS__
#include <stdio.h>
#include <stdlib.h>
int plat_pick_folder(const char *title, const char *start, char *out, size_t cap)
{
    (void)title; (void)start;
    const char *p = getenv("GITPAW_PICK_FOLDER");
    if (!p || !*p) return -1;
    snprintf(out, cap, "%s", p);
    return 0;
}
#endif
