/* QRXOS4 front end: run an AmigaOS 4 PowerPC program like a native one (see qrx_os4.h). */
#include "qrx_os4.h"

#ifdef __AROS__
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dosextens.h>
#include <aros/libcall.h>
#include <workbench/startup.h>
#include <strings.h>
extern struct WBStartup *WBenchMsg;
#endif

int qrx_os4_trace_after_loadseg;

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef __AROS__
#include <signal.h>
void qrx_os4_headless_dump(void);
static void on_term(int sig) { (void)sig; qrx_os4_headless_dump(); exit(130); }   /* atexit handlers (profiles) run */
#endif

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--info] [--trace] [--stats] [--wb] [--heartbeat ms] [--mem MiB] [--root dir] [--log file]\n"
            "          [--assign NAME=dir]... <amigaos4-program> [arguments...]\n",
            argv0);
}

static uint8_t *read_file(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    long n;
    uint8_t *buf;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0 || (unsigned long)n > 0x7FFFFFFFUL ||
        fseek(f, 0, SEEK_SET) != 0) {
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

static int qrx_main(int argc, char **argv);

#ifdef __AROS__
/* Started as an AmigaOS 4 program itself: dos.library's LoadSeg() gives a PowerPC ELF executable
 * as C:QRXOS4 (tools/armithlon/aros-qrx, the foreign-program patch), so typing its name in a
 * shell or double-clicking its icon runs it here. The program is the file the shell found
 * (PROGDIR: and the command name) or the icon Workbench started (its WBStartup), as in
 * QRXMorphOS. Returns 1 and the full path, or 0 when started as QRXOS4. */
static int is_runner_name(const char *name)
{
    return strcasecmp((const char *)FilePart((CONST_STRPTR)name), "QRXOS4") == 0;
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

/* Without --mem: guest memory by the program's size (Odyssey, 145 MB, runs in 800 MB), at most
 * three quarters of the largest free block of this machine */
static uint32_t auto_mem_mb(uint32_t file_size)
{
    uint32_t mb = QRX_MOS_DEFAULT_MEM >> 20;
    if (file_size > (64u << 20))
        mb = 800;
    else if (file_size > (16u << 20))
        mb = 500;
    else if (file_size > (2u << 20))
        mb = 256;
#ifdef __AROS__
    {
        IPTR largest = AvailMem(MEMF_ANY | MEMF_LARGEST) / 4u * 3u;
        if ((largest >> 20) < mb)
            mb = (uint32_t)(largest >> 20);
        if (mb < QRX_MOS_DEFAULT_MEM >> 20)
            mb = QRX_MOS_DEFAULT_MEM >> 20;
    }
#endif
    return mb;
}

#ifdef __AROS__
static struct Library *mui_keep;
#define QRX_OS4_SYS_RESERVE 256u      /* MB left to the system beside the guest memory */
#endif

#ifdef __AROS__
/* The PowerPC program's hooks and MUI dispatchers run nested in QRXOS4's own C calls (Zune calls
 * the bridge, the bridge the PowerPC dispatcher, that one Zune again...): a deep MUI layout needs
 * far more than a shell's stack. QRXOS4 runs on its own stack of QRX_OS4_STACK bytes. */
#define QRX_OS4_STACK (8u << 20)
static IPTR stack_main(IPTR argc, IPTR argv)
{
    return (IPTR)qrx_main((int)argc, (char **)argv);
}

int main(int argc, char **argv)
{
    struct Task *me = FindTask(NULL);
    struct StackSwapStruct sss;
    static char tname[] = "QRXOS4";
    me->tc_Node.ln_Name = tname;          /* (Run names it "Shell": profilers find it by this) */
    struct StackSwapArgs a;
    APTR stack;
    if ((IPTR)me->tc_SPUpper - (IPTR)me->tc_SPLower >= QRX_OS4_STACK ||
        !(stack = AllocVec(QRX_OS4_STACK, MEMF_ANY)))
        return qrx_main(argc, argv);
    sss.stk_Lower = stack;
    sss.stk_Upper = (APTR)((IPTR)stack + QRX_OS4_STACK);
    sss.stk_Pointer = (APTR)((IPTR)stack + QRX_OS4_STACK);
    memset(&a, 0, sizeof(a));
    a.Args[0] = (IPTR)argc;
    a.Args[1] = (IPTR)argv;
    return (int)NewStackSwap(&sss, (LONG_FUNC)stack_main, &a);
}
#else
int main(int argc, char **argv)
{
    return qrx_main(argc, argv);
}
#endif

static int qrx_main(int argc, char **argv)
{
#ifndef __AROS__
    signal(SIGTERM, on_term);
#endif
    static qrx_mos_t m;
    static qrx_os4_t o;
    int info = 0, trace = 0, stats = 0, nojit = 0, wb = 0, foreign = 0, i, rc, nassigns = 0;
    uint32_t heartbeat = 0;
    uint32_t mem_mb = 0, size;
    const char *root = NULL, *assigns[QRX_MOS_MAX_ASSIGNS], *path;
    char args[4096];
    size_t alen = 0;
    uint8_t *data;
    qrx_mos_status_t st;
#ifdef __AROS__
    static char self_path[1024];

    foreign = foreign_self(argc, self_path, sizeof(self_path), &wb);
#endif
    (void)foreign;
    /* the log of a program started by its name or icon (no options then): as --log */
    if (getenv("QRX_OS4_LOG") && freopen(getenv("QRX_OS4_LOG"), "w", stderr)) {
        static char logp[256];
        snprintf(logp, sizeof(logp), "%s", getenv("QRX_OS4_LOG"));
        qrx_os4_log_path = logp;
        setvbuf(stderr, NULL, _IOLBF, 0);
    }
    i = 1;
    if (!foreign)
    for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1] == '-'; i++) {
        if (!strcmp(argv[i], "--info"))
            info = 1;
        else if (!strcmp(argv[i], "--wb"))
            wb = 1;
        else if (!strcmp(argv[i], "--trace"))
            trace = 1;
        else if (!strcmp(argv[i], "--trace-after-loadseg")) {
            extern int qrx_os4_trace_after_loadseg;
            qrx_os4_trace_after_loadseg = 1;   /* trace from the first LoadSeg on */
        }
        else if (!strcmp(argv[i], "--trace-after-dialog")) {
            extern int qrx_os4_trace_after_dialog;
            qrx_os4_trace_after_dialog = 1;   /* trace from the first MUI dialog answered on */
        }
        else if (!strcmp(argv[i], "--sample") && i + 1 < argc) {
            extern unsigned long qrx_mos_sample_every;
            qrx_mos_sample_every = strtoul(argv[++i], NULL, 10);
        }
        else if (!strcmp(argv[i], "--heartbeat") && i + 1 < argc)
            heartbeat = (uint32_t)strtoul(argv[++i], NULL, 10);   /* ms: progress and the tasks */
        else if (!strcmp(argv[i], "--nojit"))
            nojit = 1;                       /* PowerPC here, interpreted: no JIT, no door */
        else if (!strcmp(argv[i], "--stats"))
            stats = 1;
        else if (!strcmp(argv[i], "--mem") && i + 1 < argc)
            mem_mb = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--root") && i + 1 < argc)
            root = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) {
            /* the trace and messages into a file (shells without stderr redirection) */
            if (!freopen(argv[++i], "w", stderr))
                return 2;
            qrx_os4_log_path = argv[i];
            setvbuf(stderr, NULL, _IOLBF, 0);   /* each line at once: the log of a crash is whole */
#ifdef __AROS__
            /* where QRXOS4 itself was loaded: a crash address in the log becomes a symbol
             * (address - main + main's value in nm) */
            fprintf(stderr, "QRXOS4: main at %p\n", (void *)main);
            if (getenv("QRX_OS4_MUIDEBUG")) {
                /* and muimaster's code: MUI_NewObjectA (nm: MUIMaster_5_MUI_NewObjectA) */
                struct Library *mb = OpenLibrary((CONST_STRPTR)"muimaster.library", 0);
                if (mb) {
                    fprintf(stderr, "QRXOS4: muimaster MUI_NewObjectA at %p\n", __AROS_GETVECADDR(mb, 5));
                    CloseLibrary(mb);
                }
            }
#endif
        }
        else if (!strcmp(argv[i], "--assign") && i + 1 < argc && nassigns < (int)QRX_MOS_MAX_ASSIGNS)
            assigns[nassigns++] = argv[++i];
        else if (!strcmp(argv[i], "--")) {
            i++;
            break;
        } else {
            usage(argv[0]);
            return 2;
        }
    }
#ifdef __AROS__
    if (foreign)
        path = self_path;     /* its arguments are all the program's */
    else
#endif
    {
        if (i >= argc) {
            usage(argc > 0 ? argv[0] : "QRXOS4");
            return 2;
        }
        path = argv[i++];
    }
    args[0] = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        int quote = strchr(a, ' ') != NULL || a[0] == 0;
        int n = snprintf(args + alen, sizeof(args) - alen, "%s%s%s%s", alen ? " " : "",
                         quote ? "\"" : "", a, quote ? "\"" : "");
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
    /* a MUI program: Zune is opened before the guest memory is taken. After a large --mem
     * (1200 MB) the 31-bit memory a library is loaded into is used up, and a muimaster.library
     * opened then hung in the loader (iGame, LumiGram: no window, no message). */
    {
        uint32_t k;
        for (k = 0; k + 17 <= size; k++)
            if (data[k] == 'm' && !memcmp(data + k, "muimaster.library", 17)) {
                mui_keep = OpenLibrary((CONST_STRPTR)"muimaster.library", 0);
                break;
            }
    }
#endif
#ifdef __AROS__
    {
        /* a --mem larger than the largest free block less a reserve for the system (libraries,
         * fonts, Zune's objects) is cut down: a malloc past it did not fail but hung AROS */
        uint32_t largest = (uint32_t)(AvailMem(MEMF_ANY | MEMF_LARGEST) >> 20), most;
        most = largest > QRX_OS4_SYS_RESERVE + 8u ? largest - QRX_OS4_SYS_RESERVE : 8u;
        if (mem_mb > most) {
            fprintf(stderr, "QRXOS4: --mem %u MB is more than this machine can spare, using %u MB\n",
                    (unsigned)mem_mb, (unsigned)most);
            mem_mb = most;
        }
    }
#endif
    st = qrx_mos_init(&m, mem_mb << 20);
#ifdef __AROS__
    if (st == QRX_MOS_OK && getenv("QRX_MOS_FAULTDUMP"))   /* the guest memory in the host's */
        fprintf(stderr, "QRXOS4: memory at %p..%p, %lu MB free after it\n", (void *)m.mem,
                (void *)(m.mem + m.mem_size), (unsigned long)(AvailMem(MEMF_ANY) >> 20));
#endif
    if (st != QRX_MOS_OK) {
        fprintf(stderr, "QRXOS4: %s\n", qrx_mos_status_string(st));
        return 20;
    }
    m.trace = trace;
    m.wb_start = wb || getenv("QRX_MOS_WB") != NULL;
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
        if (name[n - 1] == ':')
            name[n - 1] = 0;
        qrx_mos_assign(&m, name, eq + 1);
    }
#ifdef __AROS__
    {
        /* QRXOS4 looks for libraries and shared objects in places that may not exist
         * (SObjs:): no "insert volume" requesters for that */
        struct Process *self = (struct Process *)FindTask(NULL);
        self->pr_WindowPtr = (APTR)-1;
    }
#endif
    qrx_mos_set_program(&m, path);
    st = qrx_os4_load(&m, &o, data, size);
    free(data);
    if (st != QRX_MOS_OK) {
        fprintf(stderr, "QRXOS4: %s: %s%s%s\n", path, qrx_mos_status_string(st), m.error[0] ? ": " : "",
                m.error);
        qrx_mos_free(&m);
        return 20;
    }
    if (info) {
        printf("%s: AmigaOS 4 PPC ELF, image 0x%08x (%u bytes), %u relocations, entry 0x%08x, _SDA_BASE_ 0x%08x\n",
               path, o.image, o.image_size, m.relocs, m.entry, m.sda_base);
        qrx_mos_free(&m);
        return 0;
    }
    m.no_jit = nojit;
    m.heartbeat_ms = heartbeat;
    rc = qrx_mos_run(&m, args);
    fflush(stdout);
    if (rc < 0)
        fprintf(stderr, "QRXOS4: %s: %s\n", path, m.error);
    if (stats)
        fprintf(stderr, "QRXOS4: %llu instructions, %u interface calls, %u not implemented, heap peak %u bytes\n",
                (unsigned long long)m.insns, o.calls, o.unknown, m.heap_peak);
    qrx_mos_free(&m);
#ifdef __AROS__
    if (mui_keep)
        CloseLibrary(mui_keep);
#endif
    return rc < 0 ? 20 : rc;
}
