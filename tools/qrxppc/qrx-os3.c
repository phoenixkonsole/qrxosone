/* QRXOS3 front end: run a classic AmigaOS 3.x 68k program like a native one (docs/QRXOS3.md).
 *
 *   QRXOS3 [options] <program> [arguments...]
 *
 *   --info            print the loaded image and stop
 *   --trace           log every library call to stderr
 *   --log file        write those messages (stderr) into a file
 *   --stats           print instruction and call counts at exit
 *   --heartbeat <s>   every s seconds: counts and every task's state and pc
 *   --nojit           QRX OS One 64: interpret all PPC code (no 68100EC64 JIT)
 *   --mem <MiB>       guest memory size (default 96)
 *   --root <dir>      host directory holding unknown volumes as <dir>/<VOL>
 *   --assign N=<dir>  map the Amiga volume or assign N: to a host directory
 *   --seconds <s>     end the program after s seconds (unattended runs)
 *   --hold            with --seconds: a program that ends earlier still takes s seconds
 *   --start-at s      on the 68100EC64 board: start once the machine has run s seconds
 *
 * The exit code is the program's return code, or 20 if it stopped on a
 * fault (the reason is printed on stderr). */
#include "qrx_os3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __AROS__
#include <proto/exec.h>
#include <dos/dosextens.h>
#else
#include <signal.h>

/* debugging on a host: SIGUSR1 switches the call trace on and off */
static qrx_mos_t *trace_target;
static void toggle_trace(int sig)
{
    (void)sig;
    if (trace_target)
        trace_target->trace = !trace_target->trace;
}

/* SIGUSR2: every task with its state, signals and the PPC pc/lr/back chain */
static void dump_tasks(int sig)
{
    (void)sig;
    if (trace_target)
        qrx_mos_dump_tasks(trace_target);
}
#endif

/* profiling inside QRX OS One (tools/armithlon/ec64prof.py): its address
 * gives the program's load base; printed with --heartbeat */
void qrx_bt_anchor(void);
void qrx_bt_anchor(void) {}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--info] [--trace] [--log file] [--stats] [--wb] [--cx-popup] [--mem MiB] [--root dir] [--seconds s [--hold]] [--start-at s]\n"
            "          [--assign NAME=dir]... <amigaos-68k-program> [arguments...]\n"
            "       %s [options] --mount DEV: DOSDriver   (a 68k file system handler as an AROS device)\n",
            argv0, argv0);
}

static uint8_t *read_file(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    long n;
    uint8_t *buf;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 ||
        (unsigned long)n > 0x7FFFFFFFUL || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = (uint8_t *)malloc(n ? (size_t)n : 1u);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *size = (uint32_t)n;
    return buf;
}

/* the machine's uptime in ms on the 68100EC64 board (--start-at); 0 elsewhere */
static uint64_t board_uptime_ms(void)
{
#if defined(__AROS__) && defined(__m68k64__)
    if (*(volatile uint64_t *)0xFFFFFFFF00000000UL == 0x5152584543363442ULL)   /* "QRXEC64B" */
        return *(volatile uint64_t *)(0xFFFFFFFF00000000UL + 0x0368u) / 1000u;    /* QEC64_UPTIME_US */
#endif
    return 0;
}

int main(int argc, char **argv)
{
    int hold = 0;
    uint32_t start_at = 0;
    uint64_t t0 = qrx_mos_now_ms();
    static qrx_mos_t m;
    int info = 0, trace = 0, wb = 0, cx_popup = 0, stats = 0, i, rc;
    uint32_t heartbeat = 0;
    int nojit = 0, jitbench = 0, mostrace_on = 0;
    const char *tracelib = NULL;
    uint32_t mem_mb = QRX_MOS_DEFAULT_MEM >> 20;
    const char *root = NULL;
    const char *assigns[QRX_MOS_MAX_ASSIGNS];
    int nassigns = 0;
    const char *path;
    const char *mount_dev = NULL, *mount_driver = NULL;
    char mount_handler[512], mount_startup[1024];
    char args[4096];
    size_t alen = 0;
    const char *argfile = NULL;
    uint8_t *data;
    uint32_t size;
    qrx_mos_status_t st;

    for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1] == '-'; i++) {
        if (strcmp(argv[i], "--info") == 0)
            info = 1;
        else if (strcmp(argv[i], "--log") == 0 && i + 1 < argc) {
            /* the messages (stderr) into a file: in a guest run's script, where Run gives only stdout */
            if (!freopen(argv[++i], "w", stderr))
                fprintf(stdout, "QRXOS3: cannot write %s\n", argv[i]);
            setvbuf(stderr, NULL, _IOLBF, 0);
        } else if (strcmp(argv[i], "--trace") == 0)
            trace = 1;
        else if (strcmp(argv[i], "--wb") == 0)
            wb = 1;   /* a Workbench start (also QRX_MOS_WB=1), see qrx_mos_run */
        else if (strcmp(argv[i], "--cx-popup") == 0)
            cx_popup = 1;   /* commodities get CXCMD_APPEAR once (Exchange's "Show"), see commodities.library */
        else if (strcmp(argv[i], "--heartbeat") == 0 && i + 1 < argc)
            heartbeat = (uint32_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "--tracelib") == 0 && i + 1 < argc)
            tracelib = argv[++i];
        else if (strcmp(argv[i], "--mostrace") == 0)
            mostrace_on = 1;
        else if (strcmp(argv[i], "--jitbench") == 0)
            jitbench = 1;
        else if (strcmp(argv[i], "--nojit") == 0)
            nojit = 1;
        else if (strcmp(argv[i], "--stats") == 0)
            stats = 1;
        else if (strcmp(argv[i], "--hold") == 0)
            hold = 1;
        else if (strcmp(argv[i], "--start-at") == 0 && i + 1 < argc)
            start_at = (uint32_t)strtoul(argv[++i], NULL, 10);   /* board uptime in s to start at */
        else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc)
            qrx_os3_seconds = (uint32_t)strtoul(argv[++i], NULL, 10);   /* end the program after so long */
        else if (strcmp(argv[i], "--argfile") == 0 && i + 1 < argc)
            argfile = argv[++i];   /* the program's arguments from a file (SystemTagList: long lines) */
        else if (strcmp(argv[i], "--mem") == 0 && i + 1 < argc)
            mem_mb = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc)
            root = argv[++i];
        else if (strcmp(argv[i], "--assign") == 0 && i + 1 < argc &&
                 nassigns < (int)QRX_MOS_MAX_ASSIGNS)
            assigns[nassigns++] = argv[++i];
        else if (strcmp(argv[i], "--mount") == 0 && i + 2 < argc) {
            /* --mount NFS0: DEVS:DOSDrivers/NFS0: the DOSDriver's handler as an AROS device */
            mount_dev = argv[++i];
            mount_driver = argv[++i];
        } else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (mount_driver) {
        if (!qrx_os3_handler_driver(mount_driver, mount_handler, sizeof(mount_handler), mount_startup,
                                    sizeof(mount_startup))) {
            fprintf(stderr, "QRXOS3: %s: no Handler in the DOSDriver\n", mount_driver);
            return 20;
        }
        path = mount_handler;
    } else if (i >= argc) {
        usage(argv[0]);
        return 2;
    } else
        path = argv[i++];
    args[0] = 0;
    if (argfile) {
        /* written by a parent's SystemTagList whose line was too long for the shell; read once */
        FILE *af = fopen(argfile, "rb");
        size_t n = af ? fread(args, 1, sizeof(args) - 1, af) : 0;
        if (af)
            fclose(af);
        remove(argfile);
        while (n && (args[n - 1] == '\n' || args[n - 1] == '\r'))
            n--;
        args[n] = 0;
        alen = n;
        i = argc;
    }
    for (; i < argc; i++) {
        const char *a = argv[i];
        int quote = strchr(a, ' ') != NULL || a[0] == 0;
        int n = snprintf(args + alen, sizeof(args) - alen, "%s%s%s%s",
                         alen ? " " : "", quote ? "\"" : "", a, quote ? "\"" : "");
        if (n < 0 || (size_t)n >= sizeof(args) - alen) {
            fprintf(stderr, "argument line too long\n");
            return 2;
        }
        alen += (size_t)n;
    }

    /* --start-at: wait for the machine's uptime (a batch's pictures then fall on its programs) */
    while (start_at && board_uptime_ms() && board_uptime_ms() < (uint64_t)start_at * 1000u)
        usleep(100000);
    t0 = qrx_mos_now_ms();
    if (qrx_os3_seconds)    /* also for the programs it starts (SystemTagList) */
        m.deadline_ms = t0 + (uint64_t)qrx_os3_seconds * 1000u;
    data = read_file(path, &size);
    if (!data) {
        perror(path);
        return 20;
    }
    if (mem_mb < 8 || mem_mb > 2048) {
        fprintf(stderr, "--mem must be 8..2048\n");
        return 2;
    }
#ifdef __AROS__
    /* no "insert volume" requesters for the guest's paths (RANDOM:, a
     * MorphOS volume that is not there): they fail like on a real system
     * without the volume, instead of waiting for a click */
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;
#endif
    qrx_os3_prepare();      /* the class libraries and datatypes.library join QRXMorphOS' list */
    st = qrx_mos_init(&m, mem_mb << 20);
    if (st != QRX_MOS_OK) {
        fprintf(stderr, "QRXOS3: %s\n", qrx_mos_status_string(st));
        return 20;
    }
    m.trace = trace;
    m.heartbeat_ms = heartbeat * 1000u;
    if (jitbench) {             /* the JIT's translation speed on this machine */
        qrx_mos_jit_bench(&m);
        return 0;
    }
    m.no_jit = nojit;
    m.mostrace = mostrace_on;
    if (tracelib)
        snprintf(m.tracelib, sizeof(m.tracelib), "%s", tracelib);
    if (heartbeat)
        fprintf(stderr, "QRXBT anchor %p\n", (void *)qrx_bt_anchor);
#ifndef __AROS__
    trace_target = &m;
    signal(SIGUSR1, toggle_trace);
    signal(SIGUSR2, dump_tasks);
#endif
    if (root)
        snprintf(m.root, sizeof(m.root), "%s", root);
    for (i = 0; i < nassigns; i++) {
        char name[64];
        const char *eq = strchr(assigns[i], '=');
        size_t n = eq ? (size_t)(eq - assigns[i]) : 0;
        if (!eq || n == 0 || n >= sizeof(name)) {
            fprintf(stderr, "bad --assign %s (use NAME=dir)\n", assigns[i]);
            return 2;
        }
        memcpy(name, assigns[i], n);
        name[n] = 0;
        if (n && name[n - 1] == ':')
            name[n - 1] = 0;
        qrx_mos_assign(&m, name, eq + 1);
    }
    qrx_mos_set_program(&m, path);

    if (!qrx_os3_init(&m)) {
        fprintf(stderr, "QRXOS3: no memory for the 68k CPU\n");
        return 20;
    }
    m.trace = trace;
    m.wb_start = wb || getenv("QRX_MOS_WB") != NULL;
    m.cx_popup = cx_popup;
    {
        uint32_t seg = 0;
        st = qrx_os3_load(&m, data, size, &seg);
        if (st != QRX_MOS_OK) {
            fprintf(stderr, "QRXOS3: %s: %s%s%s\n", path, qrx_mos_status_string(st),
                    m.error[0] ? ": " : "", m.error);
            free(data);
            qrx_mos_free(&m);
            return 20;
        }
        qrx_os3_overlay(&m, path);
        /* the CLI's cli_Module: the program's seglist */
        qrx_mos_wr32(&m, m.cli + 60, seg);
    }
    if (info) {
        uint32_t k;
        printf("%s: AmigaOS HUNK executable, entry 0x%08x\n", path, m.entry);
        for (k = 0; k < m.nsec; k++)
            printf("  %-16s 0x%08x %8u bytes\n", m.sec[k].name, m.sec[k].base, m.sec[k].size);
        free(data);
        qrx_mos_free(&m);
        return 0;
    }
    free(data);
    if (mount_dev && !qrx_os3_handler_setup(&m, mount_dev, mount_startup)) {
        fprintf(stderr, "QRXOS3: cannot mount %s\n", mount_dev);
        qrx_mos_free(&m);
        return 20;
    }
    rc = qrx_mos_run(&m, args);
    qrx_os3_handler_end(&m);
    fflush(stdout);
    if (rc < 0) {
        fprintf(stderr, "QRXOS3: %s stopped: %s\n", path, m.error);
        rc = 20;
    }
    if (stats) {
        uint32_t k;
        fprintf(stderr, "QRXOS3: %llu instructions, %u library calls, %u task switches, heap peak %u KiB\n",
                (unsigned long long)m.insns, m.lib_calls, m.switches, m.heap_peak >> 10);
        qrx_mos_jit_report(&m);
        for (k = 0; k < m.nlibs; k++) {
            if (m.libs[k].calls)
                fprintf(stderr, "  %-20s %6u calls, %u unimplemented\n",
                        m.libs[k].def->name, m.libs[k].calls, m.libs[k].unknown);
        }
    }
    qrx_mos_free(&m);
    /* --hold: the rest of --seconds (a batch of programs then keeps its times) */
    while (hold && qrx_os3_seconds && qrx_mos_now_ms() - t0 < (uint64_t)qrx_os3_seconds * 1000u)
        usleep(100000);
    return rc;
}
