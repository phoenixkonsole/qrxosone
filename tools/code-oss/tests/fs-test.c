/* Guest test of qrxcode-server's file system and search parts without the network: lists a
 * directory, stats, greps and finds, with progress lines (the console shows how far it got). */
#include "../server/qrxcode.h"
#include <stdio.h>
#include <string.h>

static int cb(void *ctx, const char *name, const fstat_t *st)
{
    (*(int *)ctx)++;
    char u[512];
    name_to_utf8(name, u, sizeof u);
    printf("  %-30s type %d size %llu\n", u, st->type, (unsigned long long)st->size);
    fflush(stdout);
    return 0;
}

static int count_cb(void *ctx, const char *name, const fstat_t *st) { (void)name; (void)st; (*(int *)ctx)++; return 0; }

static void emit_count(void *ctx, const char *d, size_t n)
{
    (void)ctx;
    if (n > 200) printf("%.80s ... (%lu bytes)\n", d, (unsigned long)n); else fwrite(d, 1, n, stdout);
    fflush(stdout);
}

static void emit(void *ctx, const char *d, size_t n) { (void)ctx; fwrite(d, 1, n, stdout); fflush(stdout); }

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "SYS:C";
    char nat[1024];
    plat_init();
    printf("cpus %d\n", plat_cpu_count()); fflush(stdout);
    path_to_native("/Work/proj/src", nat, sizeof nat);
    printf("native of /Work/proj/src: %s\n", nat); fflush(stdout);
    fstat_t st;
    printf("stat %s: %d\n", dir, plat_stat(dir, &st)); fflush(stdout);
    int n = 0;
    printf("list %s:\n", dir); fflush(stdout);
    int r = plat_list(dir, cb, &n);
    printf("list: %d entries, result %d\n", n, r); fflush(stdout);
    n = 0;
    r = plat_list("", cb, &n);
    printf("root: %d entries, result %d\n", n, r); fflush(stdout);
    grep_opts_t o = { 0 };
    o.pattern = "hello_world"; o.max_results = 1000; o.max_file_size = 1 << 24;
    volatile int cancel = 0;
    printf("grep:\n"); fflush(stdout);
    search_text(dir, &o, emit, NULL, &cancel);
    printf("find:\n"); fflush(stdout);
    search_files(dir, "mc", NULL, NULL, 100, emit, NULL);
    /* many new files: does the listing see all of them (afs-handler's hash chains)? */
    char p[256];
    for (int i = 0; i < 40; i++) {
        snprintf(p, sizeof p, "%s/f%02d.txt", dir, i);
        plat_write_file(p, "hello_world\n", 12);
    }
    plat_write_file("Work:proj/m\xfcll2.txt", "x\n", 2);
    n = 0;
    r = plat_list(dir, count_cb, &n);
    printf("after 41 new files: %d entries (want 44), result %d\n", n, r);
    char *data; size_t len;
    printf("read m\xfcll2.txt: %d\n", plat_read_file("Work:proj/m\xfcll2.txt", &data, &len, 0));
    printf("read m\xfcll.txt (from the image): %d\n", plat_read_file("Work:proj/m\xfcll.txt", &data, &len, 0));
    {
        static char big[25000];
        for (int i = 0; i < 1000; i++) memcpy(big + 25 * i, "line 1\nhello_world again\n", 25);
        printf("write new.txt: %d\n", plat_write_file("Work:proj/new.txt", big, sizeof big));
        printf("read new.txt: %d", plat_read_file("Work:proj/new.txt", &data, &len, 1 << 24));
        printf(" len %lu\n", (unsigned long)len);
        printf("grep after:\n"); fflush(stdout);
        o.max_results = 100000;
        search_text(dir, &o, emit_count, NULL, &cancel);
    }
    printf("FS TEST END\n");
    return 0;
}
