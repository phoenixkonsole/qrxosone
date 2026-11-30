/* C:ARESAntivirus on QRX OS One 64: the name programs of QRX OS One know ("QRX:C/ARESAntivirus FILE":
 * QRX Web's download check, the desktop of the 32-bit system), handed on to ARES AV.
 *   ARESAntivirus FILE   asks the running ARES AV (port "ARES") to scan FILE, else runs
 *                        "SYS:ARES/ARESAV FILE"; prints CLEAN/FOUND, returns 0 clean, 10 found, 20 error
 *   ARESAntivirus        shows the window of the running ARES AV, or starts it
 * A few KB: the scanner itself (42 MB, the signatures) is loaded only once, by ARES AV. */
#include <exec/types.h>
#include <dos/dostags.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>
#include <string.h>
#include "ares_port.h"

static int call(struct ares_msg *m)
{
    struct MsgPort *reply = CreateMsgPort(), *p;
    if (!reply) return -100;
    m->msg.mn_ReplyPort = reply; m->msg.mn_Length = sizeof *m; m->msg.mn_Node.ln_Type = NT_MESSAGE;
    Forbid();
    p = FindPort((CONST_STRPTR)"ARES");
    if (p) PutMsg(p, &m->msg);
    Permit();
    if (p) { WaitPort(reply); GetMsg(reply); }
    DeleteMsgPort(reply);
    return p ? m->result : -100;
}

int main(int argc, char **argv)
{
    struct ares_msg m;
    char cmd[700];
    memset(&m, 0, sizeof m);
    if (argc < 2) {
        m.cmd = ARES_CMD_SHOW;
        if (call(&m) != -100) return 0;
        return SystemTags((CONST_STRPTR)"Run >NIL: SYS:ARES/ARESAV", TAG_DONE) ? 20 : 0;
    }
    m.cmd = ARES_CMD_SCAN;
    snprintf(m.path, sizeof m.path, "%s", argv[1]);
    int r = call(&m);
    if (r == 1) { printf("FOUND: %s: %s\n", argv[1], m.virus); return 10; }
    if (r == 0) { printf("CLEAN: %s\n", argv[1]); return 0; }
    /* no running engine: ARES AV loads the signatures itself */
    snprintf(cmd, sizeof cmd, "SYS:ARES/ARESAV \"%s\"", argv[1]);
    LONG rc = SystemTags((CONST_STRPTR)cmd, TAG_DONE);
    return rc < 0 ? 20 : (int)rc;
}
