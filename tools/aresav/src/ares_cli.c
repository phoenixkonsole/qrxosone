/* ARES AV in the shell:
 *   ARESAV SCAN [QUARANTINE] [THREADS n] PATH...   files and folders, all cores; return 0 clean,
 *                                                 10 something found, 20 error
 *   ARESAV FILE                                    one file (QRX Web's download check, the 32-bit
 *                                                 ARESAntivirus interface): CLEAN/FOUND, 0 or 10
 *   ARESAV UPDATE                                  new signatures through the host (/qrx/netctl ares-update)
 *   ARESAV INFO                                    engine and signature databases
 * A single file goes to a running ARES AV (port "ARES") when there is one: its engine is loaded. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "ares_engine.h"
#include "ares_port.h"

int ares_port_call(struct ares_msg *m)
{
    struct MsgPort *reply = CreateMsgPort();
    if (!reply) return -100;
    m->msg.mn_ReplyPort = reply;
    m->msg.mn_Length = sizeof *m;
    m->msg.mn_Node.ln_Type = NT_MESSAGE;
    Forbid();
    struct MsgPort *p = FindPort((CONST_STRPTR)ARES_PORT_NAME);
    if (p) PutMsg(p, &m->msg);
    Permit();
    if (!p) { DeleteMsgPort(reply); return -100; }
    WaitPort(reply);
    GetMsg(reply);
    DeleteMsgPort(reply);
    return m->result;
}

static int is_file(const char *amiga)
{
    char up[600]; struct stat st;
    ares_to_unix(up, sizeof up, amiga);
    return stat(up, &st) == 0 && S_ISREG(st.st_mode);
}

static int local_engine(ares_prefs *p)
{
    if (ares_eng.state == ARES_ENG_READY) return 0;
    printf("ARES AV: loading signatures from %s ...\n", ARES_DB_DIR);
    fflush(stdout);
    if (ares_engine_load(p)) { printf("ARES AV: %s\n", ares_eng.error); return -1; }
    printf("ARES AV: %u signatures (%lu ms)\n", ares_eng.sigs, ares_eng.load_ms);
    return 0;
}

static int scan_one_file(const char *path, ares_prefs *p)
{
    struct ares_msg m;
    memset(&m, 0, sizeof m);
    m.cmd = ARES_CMD_SCAN;
    snprintf(m.path, sizeof m.path, "%s", path);
    int r = ares_port_call(&m);
    if (r == -100 || r == -2) {
        if (local_engine(p)) return 20;
        r = ares_scan_one(path, m.virus, sizeof m.virus);
    }
    if (r == 1) { printf("FOUND: %s: %s\n", path, m.virus); ares_log("FOUND %s: %s (shell)", path, m.virus); return 10; }
    if (r == 0) { printf("CLEAN: %s\n", path); return 0; }
    printf("ERROR: %s cannot be scanned\n", path);
    return 20;
}

static void fmt_bytes(char *b, int n, unsigned long long v)
{
    if (v >= 1024ull * 1024 * 1024) snprintf(b, n, "%.1f GB", v / (1024.0 * 1024 * 1024));
    else snprintf(b, n, "%.1f MB", v / (1024.0 * 1024));
}

static int cmd_scan(int argc, char **argv, ares_prefs *p)
{
    const char *roots[16];
    int nroots = 0;
    for (int i = 0; i < argc; i++) {
        if (!strcasecmp(argv[i], "QUARANTINE")) { p->auto_quarantine = 1; continue; }
        if (!strcasecmp(argv[i], "THREADS") && i + 1 < argc) { p->threads = atoi(argv[++i]); continue; }
        if (nroots < 16) roots[nroots++] = argv[i];
    }
    if (!nroots) { printf("usage: ARESAV SCAN [QUARANTINE] [THREADS n] PATH...\n"); return 20; }
    if (nroots == 1 && is_file(roots[0]) && !p->auto_quarantine) return scan_one_file(roots[0], p);
    if (local_engine(p)) return 20;
    if (ares_job_start(roots, nroots, p, NULL, NULL)) { printf("ARES AV: cannot start the scan\n"); return 20; }
    unsigned long last = 0;
    int shown = 0;
    while (ares_job_state.running) {
        usleep(200000);
        if (SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C) { printf("*** Break\n"); ares_job_cancel(); }
        while (shown < ares_job_state.nfinds) {
            ares_find *f = &ares_job_state.finds[shown++];
            printf("FOUND: %s: %s%s\n", f->path, f->virus, f->quarantined ? " (quarantined)" : "");
        }
        unsigned long now = ares_now_ms();
        if (now - last > 5000) {
            last = now;
            printf("  ... %lu files scanned\n", ares_job_state.files_done);
            fflush(stdout);
        }
    }
    while (shown < ares_job_state.nfinds) {
        ares_find *f = &ares_job_state.finds[shown++];
        printf("FOUND: %s: %s%s\n", f->path, f->virus, f->quarantined ? " (quarantined)" : "");
    }
    ares_job_reap();
    ares_job *s = &ares_job_state;
    unsigned long ms = s->end_ms - s->start_ms;
    char b[32];
    fmt_bytes(b, sizeof b, s->bytes_done);
    printf("\n----------- SCAN SUMMARY -----------\n");
    printf("Engine version: ClamAV %s (ARES AV %s)\n", ares_engine_version(), ARES_VERSION_STR);
    printf("Known signatures: %u\n", ares_eng.sigs);
    printf("Scanned files: %lu\nInfected files: %d\nErrors: %lu\nData scanned: %s\n", s->files_done, s->nfinds, s->errors, b);
    printf("Threads: %d\nTime: %lu.%03lu s (%.1f files/s)\n", s->threads, ms / 1000, ms % 1000,
           ms ? s->files_done * 1000.0 / ms : 0.0);
    return s->nfinds ? 10 : 0;
}

static int cmd_update(void)
{
    char out[2048];
    int r = ares_host_ctl("ares-update", NULL, out, sizeof out);
    if (r < 0) { printf("ARES AV: no host for downloads here. Copy main.cvd, daily.cvd and bytecode.cvd into %s.\n", ARES_DB_DIR); return 20; }
    printf("%s", out);
    if (r) return 20;
    for (int i = 0; i < 3600; i++) {
        usleep(1000000);
        r = ares_host_ctl("ares-status", NULL, out, sizeof out);
        if (r < 0) return 20;
        if (!strncmp(out, "loading", 7)) { if (i % 10 == 0) { printf("  %s", out); fflush(stdout); } continue; }
        printf("%s", out);
        break;
    }
    if (!strncmp(out, "done", 4) || !strncmp(out, "current", 7)) {
        struct ares_msg m; memset(&m, 0, sizeof m); m.cmd = ARES_CMD_RELOAD;
        if (ares_port_call(&m) != -100) printf("ARES AV: the running engine loads the new signatures\n");
        return 0;
    }
    return 20;
}

static int cmd_info(void)
{
    ares_dbfile f[24];
    int n = ares_db_list(f, 24);
    printf("ARES AV %s, engine ClamAV %s, %d cores\n", ARES_VERSION_STR, ares_engine_version(), ares_cores());
    printf("Signatures in %s:\n", ARES_DB_DIR);
    if (!n) printf("  none - run ARESAV UPDATE\n");
    for (int i = 0; i < n; i++)
        if (f[i].version) printf("  %-16s version %-6u %8u signatures  %s\n", f[i].name, f[i].version, f[i].sigs, f[i].date);
        else printf("  %-16s %lld bytes%s\n", f[i].name, f[i].bytes, f[i].ok ? "" : " (damaged)");
    printf("RAM: the signatures need about %lu MB, %lu MB free\n", ares_db_need_mb(), ares_free_mb());
    struct ares_msg m; memset(&m, 0, sizeof m); m.cmd = ARES_CMD_PING;
    int st = ares_port_call(&m);
    printf("Running engine: %s\n", st == -100 ? "none" : st == ARES_ENG_READY ? "ready" : st == ARES_ENG_LOADING ? "loading" : "not loaded");
    return 0;
}

int ares_cli_main(int argc, char **argv)
{
    ares_prefs p;
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;     /* no volume requesters */
    ares_prefs_load(&p);
    if (argc >= 2 && !strcasecmp(argv[1], "SCAN")) return cmd_scan(argc - 2, argv + 2, &p);
    if (argc >= 2 && !strcasecmp(argv[1], "UPDATE")) return cmd_update();
    if (argc >= 2 && !strcasecmp(argv[1], "INFO")) return cmd_info();
    if (argc == 2) return scan_one_file(argv[1], &p);
    printf("usage: ARESAV [DAEMON | SCAN [QUARANTINE] [THREADS n] PATH... | UPDATE | INFO | FILE]\n");
    return 20;
}
