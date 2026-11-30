/* QRXMorphOS front end: run a MorphOS PowerPC program like a native one.
 *
 *   QRXMorphOS [options] <program> [arguments...]
 *
 *   --info            print the loaded image and stop
 *   --trace           log every library call to stderr
 *   --stats           print instruction and call counts at exit
 *   --mem <MiB>       guest memory size (default 96)
 *   --root <dir>      host directory holding unknown volumes as <dir>/<VOL>
 *   --assign N=<dir>  map the Amiga volume or assign N: to a host directory
 *
 * The exit code is the program's return code, or 20 if it stopped on a
 * fault (the reason is printed on stderr). */
#include "qrx_mos.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
    qrx_mos_t *m = trace_target;
    int i;
    (void)sig;
    if (!m)
        return;
    for (i = 0; i < (int)QRX_MOS_MAX_TASKS; i++) {
        qrx_mos_task_t *t = &m->tasks[i];
        const qrx_ppc_state_t *c = i == m->cur ? &m->ppc.cpu : &t->cpu;
        char name[48] = "?";
        uint32_t sp, k;
        if (t->state == QRX_MOS_TASK_FREE)
            continue;
        if (t->process)
            qrx_mos_str(m, qrx_mos_rd32(m, t->process + 10), name, sizeof(name));
        fprintf(stderr, "[task %d%s] %-24s st=%d wait=%08x recvd=%08x alloc=%08x obj=%08x wake=%llu pc=%08x lr=%08x bt:",
                i, i == m->cur ? "*" : "", name, t->state, t->sig_wait, t->sig_recvd, t->sig_alloc,
                t->wait_obj, (unsigned long long)t->wake_ms, c->pc, c->lr);
        sp = c->gpr[1];
        for (k = 0; k < 12 && sp && qrx_mos_valid(m, sp, 8); k++) {
            uint32_t next = qrx_mos_rd32(m, sp);
            if (!next || next <= sp || !qrx_mos_valid(m, next + 4, 4))
                break;
            fprintf(stderr, " %08x", qrx_mos_rd32(m, next + 4));
            sp = next;
        }
        fputc('\n', stderr);
    }
}
#endif

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--info] [--trace] [--stats] [--mem MiB] [--root dir]\n"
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

int main(int argc, char **argv)
{
    static qrx_mos_t m;
    int info = 0, trace = 0, stats = 0, i, rc;
    uint32_t mem_mb = QRX_MOS_DEFAULT_MEM >> 20;
    const char *root = NULL;
    const char *assigns[QRX_MOS_MAX_ASSIGNS];
    int nassigns = 0;
    const char *path;
    char args[4096];
    size_t alen = 0;
    uint8_t *data;
    uint32_t size;
    qrx_mos_status_t st;

    for (i = 1; i < argc && argv[i][0] == '-' && argv[i][1] == '-'; i++) {
        if (strcmp(argv[i], "--info") == 0)
            info = 1;
        else if (strcmp(argv[i], "--trace") == 0)
            trace = 1;
        else if (strcmp(argv[i], "--stats") == 0)
            stats = 1;
        else if (strcmp(argv[i], "--mem") == 0 && i + 1 < argc)
            mem_mb = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc)
            root = argv[++i];
        else if (strcmp(argv[i], "--assign") == 0 && i + 1 < argc &&
                 nassigns < (int)QRX_MOS_MAX_ASSIGNS)
            assigns[nassigns++] = argv[++i];
        else if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (i >= argc) {
        usage(argv[0]);
        return 2;
    }
    path = argv[i++];
    args[0] = 0;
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
    st = qrx_mos_init(&m, mem_mb << 20);
    if (st != QRX_MOS_OK) {
        fprintf(stderr, "QRXMorphOS: %s\n", qrx_mos_status_string(st));
        return 20;
    }
    m.trace = trace;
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

    rc = qrx_mos_run(&m, args);
    fflush(stdout);
    if (rc < 0) {
        fprintf(stderr, "QRXMorphOS: %s stopped: %s\n", path, m.error);
        rc = 20;
    }
    if (stats) {
        uint32_t k;
        fprintf(stderr, "QRXMorphOS: %llu instructions, %u library calls, %u task switches, heap peak %u KiB\n",
                (unsigned long long)m.insns, m.lib_calls, m.switches, m.heap_peak >> 10);
        for (k = 0; k < m.nlibs; k++) {
            if (m.libs[k].calls)
                fprintf(stderr, "  %-20s %6u calls, %u unimplemented\n",
                        m.libs[k].def->name, m.libs[k].calls, m.libs[k].unknown);
        }
    }
    qrx_mos_free(&m);
    return rc;
}
