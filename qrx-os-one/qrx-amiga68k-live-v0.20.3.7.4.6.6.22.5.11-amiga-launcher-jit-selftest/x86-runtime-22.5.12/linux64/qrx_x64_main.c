/* QRX OS One - qrx-x64: run Linux x86-64 ELF programs through qrx64core.
 *   qrx-x64 [-r ROOT] [-t] [-L LOG] [-b BUDGET] [-e VAR=VALUE]... PROGRAM [ARGS...]
 * -L: the emulator's own messages (and the -t trace) go to the file LOG instead of stderr. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../core/qrx_bigstack.h"
#include "qrx64linux.h"
#ifdef __AROS__
#include <dos/dosextens.h>
#include <proto/exec.h>
#endif

static int real_main(int argc, char **argv)
{
    lx64opts o;
    char *env[64];
    int envc = 0, i = 1;
    memset(&o, 0, sizeof(o));
#ifdef __AROS__
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;   /* a missing volume is an error, never a requester */
#endif
    o.root = "";
    env[envc++] = "PATH=/bin:/usr/bin:/sbin:/usr/sbin";
    env[envc++] = "HOME=/";
    env[envc++] = "TERM=dumb";
    env[envc++] = "LANG=C";
    while (i < argc && argv[i][0] == '-') {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) o.root = argv[++i];
        else if (!strcmp(argv[i], "-t")) o.trace++;                       /* -t -t: also what poll() finds ready */
        else if (!strcmp(argv[i], "-L") && i + 1 < argc) { if (!freopen(argv[++i], "w", stderr)) return 2; setvbuf(stderr, NULL, _IOLBF, 0); }
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) o.budget = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-e") && i + 1 < argc && envc < 63) {
            const char *v = argv[++i], *eq = strchr(v, '=');
            size_t n = eq ? (size_t)(eq - v) + 1 : strlen(v);
            int k;
            for (k = 0; k < envc; k++) if (!strncmp(env[k], v, n)) break;   /* -e HOME=... replaces the default */
            env[k] = (char *)v;
            if (k == envc) envc++;
        }
        else if (!strcmp(argv[i], "--")) { i++; break; }
        else { fprintf(stderr, "usage: qrx-x64 [-r ROOT] [-t] [-L LOG] [-b BUDGET] [-e VAR=VALUE]... PROGRAM [ARGS...]\n"); return 2; }
        i++;
    }
    if (i >= argc) { fprintf(stderr, "usage: qrx-x64 [-r ROOT] [-t] [-L LOG] [-b BUDGET] [-e VAR=VALUE]... PROGRAM [ARGS...]\n"); return 2; }
    env[envc] = NULL;
    return lx64_run(&o, argv[i], argc - i, argv + i, env);
}

QRX_BIGSTACK_MAIN(real_main)
