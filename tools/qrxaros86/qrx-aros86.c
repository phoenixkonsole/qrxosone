/*
 * QRXAROS86 front end: run an AROS i386 or x86_64 program.
 *
 *   QRXAROS86 [--trace] [--stats] [--budget N] [--sample N] [--wb] [--shot FILE] [--assign NAME=dir]... <program> [arguments...]
 *   (--wb or QRX_AROS86_WB=1: started as from the Workbench)
 *
 * The architecture comes from the program's ELF header. See docs/QRXAROS86.md.
 */
#include "qrx_aros86.h"
#ifdef __AROS__
#include <proto/dos.h>
#endif

#include <stdlib.h>
#include <string.h>

static uint8_t *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb");
    uint8_t *b = NULL;
    long sz;
    if (!f) return NULL;
    if (!fseek(f, 0, SEEK_END) && (sz = ftell(f)) > 0 && !fseek(f, 0, SEEK_SET) && (b = (uint8_t *)malloc((size_t)sz))) {
        if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { free(b); b = NULL; }
        *n = (size_t)sz;
    }
    fclose(f);
    return b;
}

int main(int argc, char **argv)
{
    static qa_ctx q;
    int i, trace = 0, stats = 0, wb = 0, rc, nassign = 0;
    const char *assign[16];
    char args[4096] = "";
    size_t alen = 0, size = 0;
    uint8_t *elf;
    uint64_t entry, budget = 0, sample = 0;
    const char *path, *slash, *shot = NULL;
    for (i = 1; i < argc && !strncmp(argv[i], "--", 2); i++) {
        if (!strcmp(argv[i], "--trace")) trace = 1;
        else if (!strcmp(argv[i], "--stats")) stats = 1;
        else if (!strcmp(argv[i], "--wb")) wb = 1;
        else if (!strcmp(argv[i], "--budget") && i + 1 < argc) budget = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--sample") && i + 1 < argc) sample = budget = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--assign") && i + 1 < argc && nassign < 16) assign[nassign++] = argv[++i];
        else if (!strcmp(argv[i], "--")) { i++; break; }
        else break;
    }
    if (i >= argc) {
        fprintf(stderr, "usage: %s [--trace] [--stats] [--wb] [--shot FILE] [--assign NAME=dir]... <aros-i386-x86_64-or-aarch64-program> [arguments...]\n", argv[0]);
        return 2;
    }
    path = argv[i++];
    for (; i < argc; i++) {
        int quote = strchr(argv[i], ' ') != NULL || !argv[i][0];
        int n = snprintf(args + alen, sizeof(args) - alen, "%s%s%s%s", alen ? " " : "", quote ? "\"" : "", argv[i], quote ? "\"" : "");
        if (n < 0 || (size_t)n >= sizeof(args) - alen) { fprintf(stderr, "argument line too long\n"); return 2; }
        alen += (size_t)n;
    }
    if (!(elf = slurp(path, &size))) { perror(path); return 20; }
    if (size < 20 || memcmp(elf, "\177ELF", 4) || (elf[4] != 1 && elf[4] != 2)) {
        fprintf(stderr, "QRXAROS86: %s is not an ELF program\n", path);
        return 20;
    }
    if (qa_init(&q, elf[4] != 2 ? ((size > 20 && elf[18] == 40) ? QA_ARM : QA_I386) : (size > 20 && elf[18] == 183) ? (qa_arm_short_task(elf, size) ? QA_AARCH64_SHORTTASK : QA_AARCH64) : QA_X86_64)) { fprintf(stderr, "QRXAROS86: no memory for the guest\n"); return 20; }
    q.trace = trace;
    q.sample = sample;
    if (elf[4] != 2) {   /* i386 of an older SDK: pr_CLI where its startup reads it, too */
        uint32_t co = q.arm32 ? qa_arm32_cli_offset(elf, size) : qa_i386_cli_offset(elf, size);
        if (co && co != q.L->Process_pr_CLI) {
            uint64_t et = q.L->Process_pr_Task + q.L->Task_tc_SigRecvd + 8;   /* tc_SigExcept, then tc_ETask */
            q.cli_alias = co; qa_wrptr(&q, q.process + co, q.cli);
            /* its arosc keeps its per-task data in the ETask (FindTask(NULL)->tc_ETask + 0x6c): one,
             * zeroed, for that */
            et = (et + q.psize - 1) & ~(uint64_t)(q.psize - 1);
            if (!qa_rdptr(&q, q.process + et)) qa_wrptr(&q, q.process + et, qa_alloc(&q, 1024, 1));
        }
    }
    q.shot = shot ? shot : getenv("QRX_AROS86_SHOT");
    q.wb = wb || getenv("QRX_AROS86_WB") != NULL;
    slash = strrchr(path, '/');
    if (!slash) slash = strrchr(path, ':');
    snprintf(q.progname, sizeof(q.progname), "%s", slash ? slash + 1 : path);
    if (slash) snprintf(q.progdir, sizeof(q.progdir), "%.*s", (int)(slash - path + (*slash == ':')), path);
    else snprintf(q.progdir, sizeof(q.progdir), ".");
#ifdef __AROS__
    if (!strchr(q.progdir, ':')) {   /* AROS has no ".": PROGDIR: is the full name of the program's drawer */
        char cur[QA_PATH];
        if (GetCurrentDirName((STRPTR)cur, sizeof(cur))) {
            if (strcmp(q.progdir, ".")) AddPart((STRPTR)cur, (CONST_STRPTR)q.progdir, sizeof(cur));
            snprintf(q.progdir, sizeof(q.progdir), "%s", cur);
        }
    }
#endif
    for (i = 0; i < nassign; i++) {
        const char *eq = strchr(assign[i], '=');
        if (!eq || q.nassign >= 16) continue;
        snprintf(q.assign_name[q.nassign], sizeof(q.assign_name[0]), "%.*s", (int)(eq - assign[i]), assign[i]);
        snprintf(q.assign_dir[q.nassign], sizeof(q.assign_dir[0]), "%s", eq + 1);
        q.nassign++;
    }
    if (qa_load(&q, elf, size, &entry)) { fprintf(stderr, "QRXAROS86: %s: %s\n", path, q.error); return 20; }
    free(elf);
    if (budget) {   /* --budget N (x86): the run stops after N instructions and says where (a program that hangs) */
        if (q.arm || q.arm32) ; else if (q.is64) q.c64.budget = budget; else q.c32.budget = budget;
    }
    rc = qa_run(&q, entry, args);
    if (rc < 0 && q.error[0]) {
#ifdef __AROS__
        printf("QRXAROS86: %s stopped: %s\n", q.progname, q.error);   /* stderr of a Run'd command can hang */
        fflush(stdout);
#else
        fprintf(stderr, "QRXAROS86: %s stopped: %s\n", q.progname, q.error);
#endif
        rc = 20;
    }
    if (stats) {
        uint32_t k;
        fprintf(stderr, "QRXAROS86 (%s): %llu instructions, %llu library calls\n", q.arm ? "AArch64" : q.is64 ? "x86_64" : "i386",
                (unsigned long long)(q.arm ? q.ca.icount : q.arm32 ? q.cr.icount : q.is64 ? x64_icount(&q.c64) : x86_icount(&q.c32)), (unsigned long long)q.lib_calls);
        for (k = 0; k < q.nlibs; k++)
            fprintf(stderr, "  %-22s %6u calls, %u not implemented\n", q.libs[k].def->name, q.libs[k].calls, q.libs[k].missing);
    }
    qa_free_all(&q);
    return rc;
}
