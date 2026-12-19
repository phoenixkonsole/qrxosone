/* QRXMorphOS front end: run a MorphOS PowerPC program like a native one.
 *
 *   QRXMorphOS [options] <program> [arguments...]
 *
 *   --info            print the loaded image and stop
 *   --trace           log every library call to stderr
 *   --stats           print instruction and call counts at exit
 *   --wb              start as from the Workbench (also QRX_MOS_WB=1): no CLI, a WBStartup message
 *   --heartbeat <s>   every s seconds: counts and every task's state and pc
 *   --nojit           QRX OS One 64: interpret all PPC code (no 68100EC64 JIT)
 *   --mem <MiB>       guest memory size (default: by the program's size, 96 to 1024)
 *   --root <dir>      host directory holding unknown volumes as <dir>/<VOL>
 *   --assign N=<dir>  map the Amiga volume or assign N: to a host directory
 *   --seconds <s>     end the program after s seconds (unattended runs)
 *   --start-at <s>    on the 68100EC64 board: start once the machine has run s seconds
 *
 * The exit code is the program's return code, or 20 if it stopped on a
 * fault (the reason is printed on stderr). */
#include "qrx_mos.h"

/* --mount: a MorphOS file system handler (a PPC DOS handler such as NG-nfs-handler's) as an AROS
 * device, with the bridge QRXOS3 has for 68k handlers (qrx_os3_handler.c) */
int qrx_os3_handler_driver(const char *file, char *handler, size_t hn, char *startup, size_t sn);
int qrx_os3_handler_setup(qrx_mos_t *m, const char *dev, const char *startup);
int qrx_os3_handler_poll(qrx_mos_t *m);
void qrx_os3_handler_end(qrx_mos_t *m);
extern const char *qrx_hb_prog;

unsigned qrx_os3_bridge_reaction_defs(const qrx_mos_libdef_t **out, unsigned max);
void qrx_os3_bridge_init(qrx_mos_t *m);
int qrx_os3_bridge_call(qrx_mos_t *m, uint32_t libi, int32_t lvo, uint32_t *r);

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#ifdef __AROS__
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dosextens.h>
#include <workbench/startup.h>
extern struct WBStartup *WBenchMsg;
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
            "usage: %s [--info] [--trace] [--log file] [--stats] [--wb] [--mem MiB] [--root dir]\n"
            "          [--assign NAME=dir]... <morphos-program> [arguments...]\n",
            argv0);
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

/* the 68100EC64 board's uptime in ms (0 elsewhere), for --start-at */
static uint64_t board_uptime_ms(void)
{
#if defined(__AROS__) && defined(__m68k64__)
    if (*(volatile uint64_t *)0xFFFFFFFF00000000UL == 0x5152584543363442ULL)   /* "QRXEC64B" */
        return *(volatile uint64_t *)(0xFFFFFFFF00000000UL + 0x0368u) / 1000u;    /* QEC64_UPTIME_US */
#endif
    return 0;
}

#ifdef __AROS__
/* Started as a MorphOS program itself: dos.library's LoadSeg() gives a MorphOS PowerPC ELF as
 * C:QRXMorphOS (tools/armithlon/aros-qrx, the foreign-program patch), so typing its name in a
 * shell or double-clicking its icon runs it here. The program is the file the shell found
 * (PROGDIR: and the command name) or the icon Workbench started (its WBStartup). Returns 1 and
 * the full path, or 0 when started as QRXMorphOS. */
static int is_runner_name(const char *name)
{
    return strcasecmp((const char *)FilePart((CONST_STRPTR)name), "QRXMorphOS") == 0;
}

static int foreign_self(int argc, char *path, size_t len, int *wb)
{
    char name[256];
    BPTR dir;
    if (argc == 0 && WBenchMsg && WBenchMsg->sm_NumArgs > 0) {
        struct WBArg *a = &WBenchMsg->sm_ArgList[0];
        if (!a->wa_Name || is_runner_name((const char *)a->wa_Name) ||
            !NameFromLock(a->wa_Lock, (STRPTR)path, (LONG)len) ||
            !AddPart((STRPTR)path, (CONST_STRPTR)a->wa_Name, (ULONG)len))
            return 0;
        *wb = 1;
        return 1;
    }
    if (argc == 0 || !GetProgramName((STRPTR)name, sizeof(name)) || !name[0] || is_runner_name(name))
        return 0;
    dir = GetProgramDir();
    if (!dir || !NameFromLock(dir, (STRPTR)path, (LONG)len) ||
        !AddPart((STRPTR)path, FilePart((CONST_STRPTR)name), (ULONG)len))
        return 0;
    return 1;
}
#endif

/* Without --mem: guest memory by the program's size (BlueFox, 110 MB of code, needs about
 * 1 GB), at least 384 MB where the machine has room, at most three quarters of the largest
 * free block of this machine */
static uint32_t auto_mem_mb(uint32_t file_size)
{
    uint32_t mb = QRX_MOS_DEFAULT_MEM >> 20;
    if (file_size > (16u << 20))
        mb = 1024;
    else if (file_size > (2u << 20))
        mb = 256;
#ifdef __AROS__
    {
        IPTR avail = AvailMem(MEMF_ANY | MEMF_LARGEST), largest = avail / 4u * 3u;
        /* The guest's memory is only reserved (qrx_mos_init), but in AROS the reservation
         * still leaves the free list: half of the free block for each program starved the
         * next ones (four MorphOS programs at once in 512 MB hung the machine).  So with
         * 1.5 GB free or more a third of the free block, up to a gigabyte (QRX OS One 64's
         * 2 GB: about 570 MB; Resonance needs about 490 MB for its piano samples); with
         * 1 GB free, 384 MB */
        if ((avail >> 20) >= 1536 && avail / 3u > ((IPTR)mb << 20))
            mb = avail / 3u >= (1024u << 20) ? 1024 : (uint32_t)((avail / 3u) >> 20);
        else if ((avail >> 20) >= 1024 && mb < 384)
            mb = 384;
        if ((largest >> 20) < mb)
            mb = (uint32_t)(largest >> 20);
        if (mb < QRX_MOS_DEFAULT_MEM >> 20)
            mb = QRX_MOS_DEFAULT_MEM >> 20;
    }
#endif
    return mb;
}

/* --seconds for HLE calls that wait for the user (an EasyRequest) */
static int mos_time_over(qrx_mos_t *m)
{
    return m->deadline_ms && qrx_mos_now_ms() >= m->deadline_ms;
}

/* DOSBase->dl_Root (34): a RootNode (rn_Info 24 a BPTR to an empty DosInfo, rn_CliList 32 an
 * empty MinList, rn_Flags 52). libnix' startup of Directory Opus 5 sets RNF_WILDSTAR in
 * rn_Flags and stopped with a memory fault at 0x34 while dl_Root was NULL. */
static void mos_dos_root(qrx_mos_t *m)
{
    uint32_t dos = qrx_mos_find_lib(m, "dos.library", 0), root, info;
    if (!dos || qrx_mos_rd32(m, dos + 34u))
        return;
    root = qrx_mos_perm(m, 56, 4);
    info = qrx_mos_perm(m, 160, 4);
    if (!root || !info)
        return;
    qrx_mos_wr32(m, root + 24u, info >> 2);
    qrx_mos_wr32(m, root + 32u, root + 36u);
    qrx_mos_wr32(m, root + 36u, 0);
    qrx_mos_wr32(m, root + 40u, root + 32u);
    qrx_mos_wr32(m, dos + 34u, root);
}

int main(int argc, char **argv)
{
    static qrx_mos_t m;
    uint32_t seconds = 0, start_at = 0;
    int info = 0, trace = 0, wb = 0, stats = 0, i, rc;
    uint32_t heartbeat = 0;
    int nojit = 0, jitbench = 0, mostrace_on = 0;
    const char *tracelib = NULL;
    uint32_t mem_mb = 0;
    int foreign = 0;
    (void)foreign;
#ifdef __AROS__
    static char self_path[1024];
#endif
    const char *root = NULL;
    const char *mount_dev = NULL, *mount_driver = NULL;
    static char mount_handler[512], mount_startup[1024];
    const char *assigns[QRX_MOS_MAX_ASSIGNS];
    int nassigns = 0;
    const char *path;
    char args[4096];
    size_t alen = 0;
    const char *argfile = NULL;
    uint8_t *data;
    uint32_t size;
    qrx_mos_status_t st;

#ifdef __AROS__
    foreign = foreign_self(argc, self_path, sizeof(self_path), &wb);
    i = 1;
    if (!foreign)
#endif
    for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1] == '-'; i++) {
        if (strcmp(argv[i], "--info") == 0)
            info = 1;
        else if (strcmp(argv[i], "--trace") == 0)
            trace = 1;
        else if (strcmp(argv[i], "--log") == 0 && i + 1 < argc) {
            /* the diagnostics (and --trace) into a file: in a guest whose console keeps only
             * the start of a long trace */
            if (!freopen(argv[++i], "w", stderr)) {
                fprintf(stdout, "QRXMorphOS: cannot write %s\n", argv[i]);
                return 20;
            }
            setvbuf(stderr, NULL, _IOFBF, 1u << 16);   /* (flushed at exit) */
        }
        else if (strcmp(argv[i], "--wb") == 0)
            wb = 1;
        else if (strcmp(argv[i], "--seconds") == 0 && i + 1 < argc)
            seconds = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--start-at") == 0 && i + 1 < argc)
            start_at = (uint32_t)strtoul(argv[++i], NULL, 10);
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
            mount_dev = argv[++i];       /* --mount NFS0: DEVS:DOSDrivers/NFS0 */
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
            fprintf(stderr, "QRXMorphOS: %s: no Handler in the DOSDriver\n", mount_driver);
            return 20;
        }
        path = mount_handler;
    } else
#ifdef __AROS__
    if (foreign)
        path = self_path;     /* its arguments are all the program's */
    else
#endif
    {
        if (i >= argc) {
            usage(argc > 0 ? argv[0] : "QRXMorphOS");
            return 2;
        }
        path = argv[i++];
    }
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

    data = read_file(path, &size);
    if (!data) {
        perror(path);
        return 20;
    }
    if (!mem_mb)
        mem_mb = auto_mem_mb(size);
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
    /* ReAction (window.class, layout.gadget...) for MorphOS programs that use it (AmiArcadiaMOS):
     * QRXOS3's bridge to QRXOS4's classes, as extra libraries after QRXMorphOS' own */
    qrx_mos_nextra = qrx_os3_bridge_reaction_defs(qrx_mos_extra_libraries, QRX_MOS_MAX_EXTRA);
    st = qrx_mos_init(&m, mem_mb << 20);
    if (st != QRX_MOS_OK) {
        fprintf(stderr, "QRXMorphOS: %s\n", qrx_mos_status_string(st));
        return 20;
    }
    qrx_os3_bridge_init(&m);
    m.lib_override = qrx_os3_bridge_call;
    m.trace = trace;
    m.wb_start = wb || getenv("QRX_MOS_WB") != NULL;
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

    st = qrx_mos_load(&m, data, size);
    if (st != QRX_MOS_OK) {
        fprintf(stderr, "QRXMorphOS: %s: %s%s%s\n", path, qrx_mos_status_string(st),
                m.error[0] ? ": " : "", m.error);
        if (st != QRX_MOS_ERR_ENCRYPTED || !info) {
            free(data);
            qrx_mos_free(&m);
            return 20;
        }
    }
    if (qrx_mos_is_encrypted(data, size)) {
        fprintf(stderr,
                "QRXMorphOS: %s carries an encrypted \\x7fMOS payload; only its loader "
                "stub can run here, and the payload needs MorphOS' objdata.library.\n",
                path);
    }
    if (info) {
        uint32_t k;
        printf("%s: MorphOS PPC ELF, %s, %u relocations, entry 0x%08x\n", path,
               m.has_abox ? "__abox__" : "no __abox__ marker", m.relocs, m.entry);
        for (k = 0; k < m.nsec; k++) {
            if (m.sec[k].base)
                printf("  %-16s 0x%08x %8u bytes\n", m.sec[k].name, m.sec[k].base,
                       m.sec[k].size);
        }
        free(data);
        qrx_mos_free(&m);
        return 0;
    }
    free(data);
    if (!m.has_abox)
        fprintf(stderr, "QRXMorphOS: warning: %s has no __abox__ marker\n", path);

    while (start_at && board_uptime_ms() && board_uptime_ms() < (uint64_t)start_at * 1000u)
        usleep(100000);
    if (seconds)
    {
        m.deadline_ms = qrx_mos_now_ms() + (uint64_t)seconds * 1000u;
        m.time_over = mos_time_over;
    }
    mos_dos_root(&m);
    if (mount_dev) {
        qrx_hb_prog = "QRXMorphOS";
        if (!qrx_os3_handler_setup(&m, mount_dev, mount_startup)) {
            fprintf(stderr, "QRXMorphOS: cannot mount %s\n", mount_dev);
            qrx_mos_free(&m);
            return 20;
        }
        if (!m.idle_pump)
            m.idle_pump = qrx_os3_handler_poll;   /* AROS' packets while the handler waits */
    }
    rc = qrx_mos_run(&m, args);
    if (mount_dev)
        qrx_os3_handler_end(&m);
    fflush(stdout);
    if (rc < 0) {
        fprintf(stderr, "QRXMorphOS: %s stopped: %s\n", path, m.error);
        rc = 20;
    }
    if (stats) {
        uint32_t k;
        fprintf(stderr, "QRXMorphOS: %llu instructions, %u library calls, %u task switches, heap peak %u KiB\n",
                (unsigned long long)m.insns, m.lib_calls, m.switches, m.heap_peak >> 10);
        qrx_mos_jit_report(&m);
        for (k = 0; k < m.nlibs; k++) {
            if (m.libs[k].calls)
                fprintf(stderr, "  %-20s %6u calls, %u unimplemented\n",
                        m.libs[k].def->name, m.libs[k].calls, m.libs[k].unknown);
        }
    }
    qrx_mos_free(&m);
    return rc;
}
