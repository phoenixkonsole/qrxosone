/* QRX OS One 22.5.12 - qrx-i386: run Linux i386 ELF programs through qrx86core.
 *   qrx-i386 [-r ROOT] [-t] [-b BUDGET] [-e VAR=VALUE]... PROGRAM [ARGS...]
 * PROGRAM is a guest path below ROOT (default ROOT: none = host paths). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../core/qrx_bigstack.h"
#include "../../../../tools/qrxlocale/qrx_syslocale.h"
#include "qrx86linux.h"

static void usage(void)
{
    fprintf(stderr, "usage: qrx-i386 [-r ROOT] [-t] [-b BUDGET] [-e VAR=VALUE]... PROGRAM [ARGS...]\n"
                    "  Runs a Linux i386 ELF (static or with its ld-linux.so.2 below ROOT) in the\n"
                    "  QRX qrx86core interpreter.  No native x86 code is executed.\n"
                    "  Experimental embedded X11 display: pass -e DISPLAY=:0.\n");
}

static int real_main(int argc, char **argv)
{
    lxopts o;
    char *env[64];
    int envc = 0, i = 1;
    memset(&o, 0, sizeof(o));
    o.root = "";
    env[envc++] = "PATH=/bin:/usr/bin:/sbin:/usr/sbin";
    env[envc++] = "HOME=/";
    env[envc++] = "TERM=dumb";
    {   /* the system's language and region (QRX Settings, Language & Region), as LANG and LANGUAGE */
        static char lang[48], language[48];
        qrx_syslocale_t l;
        qrx_syslocale_get(&l);
        snprintf(lang, sizeof(lang), "LANG=%s", strcmp(l.iso, "en") || l.from_prefs ? l.posix : "C");
        snprintf(language, sizeof(language), "LANGUAGE=%s_%s:%s", l.iso, l.country, l.iso);
        env[envc++] = lang;
        env[envc++] = language;
    }
    while (i < argc && argv[i][0] == '-') {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) o.root = argv[++i];
        else if (!strcmp(argv[i], "-t")) o.trace = 1;
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) o.budget = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-e") && i + 1 < argc && envc < 63) env[envc++] = argv[++i];
        else if (!strcmp(argv[i], "--")) { i++; break; }
        else { usage(); return 2; }
        i++;
    }
    if (i >= argc) { usage(); return 2; }
    {   /* -e VAR=VALUE replaces a default of the same name (LANG, LANGUAGE, PATH...) */
        int a, b, k;
        for (a = 0; a < envc; a++)
            for (b = a + 1; b < envc; b++) {
                size_t n = strcspn(env[a], "=");
                if (!strncmp(env[a], env[b], n) && env[b][n] == '=') {
                    for (k = a; k + 1 < envc; k++) env[k] = env[k + 1];
                    envc--; a--;
                    break;
                }
            }
    }
    env[envc] = NULL;
    return lx_run(&o, argv[i], argc - i, argv + i, env);
}

QRX_BIGSTACK_MAIN(real_main)
