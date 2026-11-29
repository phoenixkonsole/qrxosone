/* The public message port "ARES" of the running ARES AV (window or DAEMON): one loaded engine
 * serves the window, the shell (ARESAV SCAN FILE), QRX Web's download check and the desktop. */
#ifndef ARES_PORT_H
#define ARES_PORT_H
#include <exec/ports.h>

enum { ARES_CMD_SCAN = 1, ARES_CMD_PING, ARES_CMD_RELOAD, ARES_CMD_QUIT, ARES_CMD_SHOW };
struct ares_msg {
    struct Message msg;
    LONG cmd;
    LONG result;           /* SCAN: 1 found, 0 clean, -1 error, -2 engine not ready; PING: engine state */
    char path[512];        /* SCAN: AmigaDOS path of one file */
    char virus[128];
};
/* sends one request to a running ARES AV and waits; -100: none running */
int ares_port_call(struct ares_msg *m);

int ares_cli_main(int argc, char **argv);   /* the shell commands, see ares_cli.c */
#endif
