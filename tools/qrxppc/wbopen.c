/* WBOpen <file>: opens a file as a Workbench double-click does (workbench.library
 * OpenWorkbenchObjectA), for tests in QRX OS One 64 without Wanderer. A MorphOS program
 * started this way goes through dos.library's LoadSeg() to C:QRXMorphOS, which finds it
 * from its WBStartup message (test_mos_guest.sh). */
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/workbench.h>
#include <stdio.h>

struct Library *WorkbenchBase;

int main(int argc, char **argv)
{
    BOOL ok;
    if (argc < 2) {
        printf("usage: WBOpen <file>\n");
        return 10;
    }
    WorkbenchBase = OpenLibrary((CONST_STRPTR)"workbench.library", 44);
    if (!WorkbenchBase) {
        printf("WBOpen: no workbench.library\n");
        return 20;
    }
    ok = OpenWorkbenchObjectA((STRPTR)argv[1], NULL);
    printf("WBOpen %s: %s\n", argv[1], ok ? "started" : "failed");
    CloseLibrary(WorkbenchBase);
    return ok ? 0 : 10;
}
