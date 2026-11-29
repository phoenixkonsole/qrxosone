/*
 * pawhub-server on QRX OS One 64: the folder dialog of "Add local repository", "Clone" and
 * "Create repository" is AROS's own ASL requester (drawers only), opened by the server on the
 * Workbench screen. The answer is a Unix style path for the UI (Work:src/repo -> /Work/src/repo).
 */
#ifdef __AROS__
#include <stdio.h>
#include <string.h>
#include <proto/exec.h>
#include <proto/asl.h>
#include <proto/dos.h>
#include <libraries/asl.h>
#include <pthread.h>

static pthread_mutex_t d_mu = PTHREAD_MUTEX_INITIALIZER;   /* one requester at a time */

int plat_pick_folder(const char *title, const char *start, char *out, size_t cap)
{
    int r = -1;
    pthread_mutex_lock(&d_mu);
    struct Library *AslBase = OpenLibrary("asl.library", 39);
    if (!AslBase) { pthread_mutex_unlock(&d_mu); return -1; }
    char drawer[1024] = "SYS:";
    if (start && start[0] == '/' && start[1]) {
        /* /Work/src -> Work:src */
        const char *v = start + 1, *sl = strchr(v, '/');
        if (sl) snprintf(drawer, sizeof drawer, "%.*s:%s", (int)(sl - v), v, sl + 1);
        else snprintf(drawer, sizeof drawer, "%s:", v);
    }
    struct FileRequester *fr = AllocAslRequestTags(ASL_FileRequest,
        ASLFR_TitleText, (IPTR)title, ASLFR_InitialDrawer, (IPTR)drawer,
        ASLFR_DrawersOnly, TRUE, ASLFR_DoSaveMode, FALSE, TAG_END);
    if (fr) {
        if (AslRequestTags(fr, TAG_END) && fr->fr_Drawer && fr->fr_Drawer[0]) {
            const char *d = (const char *)fr->fr_Drawer, *colon = strchr(d, ':');
            if (colon) {
                size_t rl = strlen(colon + 1);
                while (rl && colon[rl] == '/') rl--;
                snprintf(out, cap, "/%.*s%s%.*s", (int)(colon - d), d, rl ? "/" : "", (int)rl, colon + 1);
                r = 0;
            }
        }
        FreeAslRequest(fr);
    }
    CloseLibrary(AslBase);
    pthread_mutex_unlock(&d_mu);
    return r;
}
#endif
