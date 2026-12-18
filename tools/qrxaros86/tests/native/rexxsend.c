/* rexxsend PORT COMMAND: sends COMMAND to the ARexx port PORT as RXCOMM with RXFF_RESULT, as rx
 * "ADDRESS PORT 'COMMAND'" with OPTIONS RESULTS would, and prints the return code and RESULT.
 * A native QRX OS One 64 program (cc64 from tools/qrxaros86/build64.sh); it needs no interpreter,
 * so the ARexx ports of AROS programs under QRXAROS86 can be checked without RexxMast. */
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/rexxsyslib.h>
#include <rexx/storage.h>
#include <rexx/errors.h>
#include <stdio.h>
#include <string.h>

struct RxsLib *RexxSysBase;

int main(int argc, char **argv)
{
    struct MsgPort *reply, *port;
    struct RexxMsg *rm;
    int rc = 0;
    if (argc != 3) { printf("usage: rexxsend PORT COMMAND\n"); return RETURN_ERROR; }
    if (!(RexxSysBase = (struct RxsLib *)OpenLibrary((CONST_STRPTR)"rexxsyslib.library", 33))) return RETURN_FAIL;
    reply = CreateMsgPort();
    rm = reply ? CreateRexxMsg(reply, NULL, NULL) : NULL;
    if (!rm) { CloseLibrary((struct Library *)RexxSysBase); return RETURN_FAIL; }
    rm->rm_Action = RXCOMM | RXFF_RESULT;
    rm->rm_Args[0] = (IPTR)CreateArgstring((UBYTE *)argv[2], strlen(argv[2]));
    Forbid();
    port = FindPort((CONST_STRPTR)argv[1]);
    if (port) PutMsg(port, (struct Message *)rm);
    Permit();
    if (!port) { printf("rexxsend: no port %s\n", argv[1]); rc = RETURN_WARN; }
    else {
        WaitPort(reply);
        GetMsg(reply);
        printf("rexxsend: rc %ld", (long)rm->rm_Result1);
        if (rm->rm_Result1 == 0 && rm->rm_Result2) {
            printf(", result \"%s\"", (char *)rm->rm_Result2);
            DeleteArgstring((UBYTE *)rm->rm_Result2);
        }
        printf("\n");
        rc = rm->rm_Result1 >= 10 ? RETURN_ERROR : rm->rm_Result1 ? RETURN_WARN : 0;
    }
    DeleteArgstring((UBYTE *)rm->rm_Args[0]);
    DeleteRexxMsg(rm);
    DeleteMsgPort(reply);
    CloseLibrary((struct Library *)RexxSysBase);
    return rc;
}
