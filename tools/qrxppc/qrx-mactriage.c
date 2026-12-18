/*
 * qrx-mactriage - host triage of a classic MacOS or Mac OS X application.
 *
 *   qrx-mactriage <data-fork|MacBinary|Mach-O> [resource-fork] [--imports] [--trace N]
 *
 * Plain C, built with the host cc (test_mactriage.sh); no AROS SDK.  The file is
 * classified first:
 *   - Mach-O (thin or fat with a PPC slice): segments, dylibs and every
 *     undefined symbol the dyld HLE cannot bind (qrx_dyld);
 *   - PEF application ('cfrg' in the resource fork or 'Joy!' data fork): the
 *     QRXAppRun loader, the list of imports without an HLE entry, then a run
 *     to the first missing trap or import;
 *   - 68k application ('CODE' resources): QRX68KRun's runtime, the trap trace
 *     and the first trap the HLE does not implement.
 * A fat classic application (68k 'CODE' and a PEF fragment) runs both paths.
 *
 * Output lines start with a tag the checklist script greps for:
 *   KIND <68k|ppc|fat|macho|none>   RESULT <status>   FIRST <trap or import>
 *   MISSING <library>::<symbol>     (one per PEF import without an HLE entry)
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qrx_m68k.h"
#include "qrx_macapp.h"
#include "qrx_apprun.h"
#include "qrx_appstub.h"
#include "qrx_pef.h"
#include "qrx_ppc.h"
#include "qrx_macho.h"

#define APP_MEM_MIN (4u * 1024u * 1024u)
#define APP_MEM_MAX (128u * 1024u * 1024u)
#define APP_ZONE_BASE 0x1000u
#define APP_GLUE 0x0800u
#define APP_LOAD_BASE 0x00100000u
#define APP_ZONE_SIZE (APP_LOAD_BASE - APP_ZONE_BASE)

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static uint8_t *slurp(const char *path, uint32_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long n;

    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 0x10000000L) {
        fclose(f);
        return NULL;
    }
    buf = (uint8_t *)malloc((size_t)n + 1u);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *len = (uint32_t)n;
    return buf;
}

static uint8_t *wrap_macbinary(const uint8_t *data, uint32_t dlen,
                               const uint8_t *rsrc, uint32_t rlen,
                               const char *name, uint32_t *out_len)
{
    uint32_t pad_d = (dlen + 127u) & ~127u;
    uint32_t pad_r = (rlen + 127u) & ~127u;
    uint32_t total = QRX_MACBIN_HEADER + pad_d + pad_r;
    uint8_t *img = (uint8_t *)calloc(1, total);
    const char *base = name, *p;
    unsigned len = 0;

    if (!img)
        return NULL;
    for (p = name; *p; p++)
        if (*p == '/' || *p == ':')
            base = p + 1;
    while (base[len] && len < QRX_MACBIN_NAME_MAX)
        len++;
    img[1] = (uint8_t)len;
    memcpy(img + 2, base, len);
    put32(img + 65, 0x4150504Cu);
    put32(img + 69, 0x71525841u);
    put32(img + 83, dlen);
    put32(img + 87, rlen);
    if (dlen)
        memcpy(img + QRX_MACBIN_HEADER, data, dlen);
    if (rlen)
        memcpy(img + QRX_MACBIN_HEADER + pad_d, rsrc, rlen);
    *out_len = total;
    return img;
}

static int looks_macbinary(const uint8_t *img, uint32_t size)
{
    uint32_t dlen, rlen;

    if (size < QRX_MACBIN_HEADER || img[0] != 0 || img[1] < 1 ||
        img[1] > QRX_MACBIN_NAME_MAX || img[74] != 0)
        return 0;
    dlen = be32(img + 83);
    rlen = be32(img + 87);
    if (dlen > QRX_MACBIN_FORK_MAX || rlen > QRX_MACBIN_FORK_MAX)
        return 0;
    return QRX_MACBIN_HEADER + ((dlen + 127u) & ~127u) +
           ((rlen + 127u) & ~127u) <= size;
}

/* Count resources of one type in a resource fork. */
static unsigned rsrc_count(const uint8_t *r, uint32_t len, uint32_t type)
{
    uint32_t map, tl;
    unsigned n, i;

    if (len < 16)
        return 0;
    map = be32(r + 4);
    if (map + 30u > len)
        return 0;
    tl = map + ((uint32_t)r[map + 24] << 8 | r[map + 25]);
    if (tl + 2u > len)
        return 0;
    n = ((unsigned)r[tl] << 8 | r[tl + 1]) + 1u;
    if (n > 4096u)
        return 0;
    for (i = 0; i < n; i++) {
        const uint8_t *t = r + tl + 2u + i * 8u;

        if (tl + 2u + i * 8u + 8u > len)
            break;
        if (be32(t) == type)
            return ((unsigned)t[4] << 8 | t[5]) + 1u;
    }
    return 0;
}

static int run_68k(const uint8_t *img, uint32_t len, unsigned ntrace)
{
    static qrx_m68k_t m;
    qrx_m68k_status_t st;
    unsigned i, from;

    memset(&m, 0, sizeof m);
    st = qrx_m68k_load(&m, img, len);
    printf("68K load: %s (%s)\n", qrx_m68k_status_name(st), m.detail);
    if (st != QRX_M68K_OK) {
        printf("RESULT 68k-%s\n", qrx_m68k_status_name(st));
        return 1;
    }
    st = qrx_m68k_start(&m, 4000000000u);
    from = m.ntrace > ntrace ? m.ntrace - ntrace : 0;
    for (i = from; i < m.ntrace; i++)
        printf("  trap 0x%04X pc=0x%08X d0=0x%08X a0=0x%08X -> 0x%08X%s\n",
               (unsigned)m.trace[i].trap, (unsigned)m.trace[i].pc,
               (unsigned)m.trace[i].d0, (unsigned)m.trace[i].a0,
               (unsigned)m.trace[i].result,
               m.trace[i].implemented ? "" : " MISSING");
    printf("68K run: %s, %u trap(s) implemented, detail: %s\n",
           qrx_m68k_status_name(st), m.nimplemented, m.detail);
    printf("RESULT 68k-%s\n", qrx_m68k_status_name(st));
    if (m.stop_trap)
        printf("FIRST 68k trap 0x%04X\n", (unsigned)m.stop_trap);
    qrx_m68k_unload(&m);
    return 0;
}

static int run_ppc(const uint8_t *img, uint32_t len, int list_imports,
                   unsigned ntrace)
{
    static qrx_apprun_t run;
    qrx_ppc_t ppc;
    qrx_apprun_status_t st;
    uint32_t mem_size = APP_MEM_MIN;
    uint8_t *mem;
    unsigned i, nmiss = 0, from;

    if (len + 16u * 1024u * 1024u > mem_size)
        mem_size = (len + 16u * 1024u * 1024u + 0xFFFFFu) & ~0xFFFFFu;
    if (mem_size > APP_MEM_MAX)
        mem_size = APP_MEM_MAX;
    mem = (uint8_t *)calloc(1, mem_size);
    if (!mem)
        return 1;
    memset(&run, 0, sizeof run);
    qrx_ppc_init(&ppc, mem, mem_size);
    st = qrx_apprun_init(&run, &ppc, APP_ZONE_BASE, APP_ZONE_SIZE, APP_GLUE,
                         mem_size - 0x1000u, mem_size - 0x8000u);
    if (st == QRX_APPRUN_OK)
        st = qrx_apprun_load(&run, img, len, APP_LOAD_BASE);
    printf("PPC load: %s (%s)\n", qrx_apprun_strerror(st), run.detail);
    if (st != QRX_APPRUN_OK) {
        printf("RESULT ppc-load-%s\n", qrx_apprun_strerror(st));
        free(mem);
        return 1;
    }
    printf("PPC imports: %u total, %u with a trap, %u indirect, %u without HLE\n",
           (unsigned)run.pef.import_count, run.nimport_stub,
           run.nimport_wrapper, run.nimport_missing);
    for (i = 0; i < run.pef.import_count; i++) {
        const qrx_pef_import_t *im = &run.pef.imports[i];
        const char *name = qrx_pef_string(&run.pef, im->name_offset);
        const char *lib = "?";

        if (im->library_index >= 0 &&
            (uint32_t)im->library_index < run.pef.library_count)
            lib = qrx_pef_string(&run.pef,
                                 run.pef.libraries[im->library_index].name_offset);
        if (!qrx_appimport_find(lib, name)) {
            nmiss++;
            if (list_imports)
                printf("MISSING %s::%s\n", lib, name);
        }
    }
    printf("PPC imports without a table entry: %u\n", nmiss);
    st = qrx_apprun_start(&run, 20000000u);
    from = run.ntrace > ntrace ? run.ntrace - ntrace : 0;
    for (i = from; i < run.ntrace && i < QRX_APPRUN_TRACE; i++)
        printf("  trap 0x%08X sel=%u r4=0x%08X -> 0x%08X%s\n",
               (unsigned)run.trace[i].trap, (unsigned)run.trace[i].selector,
               (unsigned)run.trace[i].arg0, (unsigned)run.trace[i].result,
               run.trace[i].implemented ? "" : " MISSING");
    printf("PPC run: %s after %u trap(s), %u implemented; %s\n",
           qrx_apprun_strerror(st), run.ntrace_total, run.nimplemented,
           run.detail);
    printf("RESULT ppc-%s\n", qrx_apprun_strerror(st));
    {
        const char *lib = NULL;
        const char *imp = qrx_apprun_missing_import(&run, &lib);

        if (imp)
            printf("FIRST ppc import %s::%s\n", lib ? lib : "?", imp);
        else if (run.unimplemented_trap)
            printf("FIRST ppc trap 0x%08X\n", (unsigned)run.unimplemented_trap);
    }
    free(mem);
    return 0;
}

static int run_macho(const uint8_t *buf, uint32_t len)
{
    static qrx_macho_t img;
    qrx_macho_status_t st;
    uint32_t size = 128u * 1024u * 1024u;
    uint8_t *mem;

    memset(&img, 0, sizeof img);
    st = qrx_macho_parse(&img, buf, len);
    printf("MACHO parse: %s\n", qrx_macho_status_string(st));
    if (st != QRX_MACHO_OK) {
        printf("RESULT macho-%s\n", qrx_macho_status_string(st));
        return 1;
    }
    mem = (uint8_t *)calloc(1, size);
    if (!mem)
        return 1;
    st = qrx_macho_map(&img, mem, size);
    printf("MACHO map: %s\n", qrx_macho_status_string(st));
    printf("RESULT macho-%s\n", st == QRX_MACHO_OK ? "mapped" :
           qrx_macho_status_string(st));
    free(mem);
    return 0;
}

int main(int argc, char **argv)
{
    const char *files[2] = {NULL, NULL};
    int nfiles = 0, list_imports = 0, i;
    unsigned ntrace = 12;
    uint8_t *data = NULL, *rsrc = NULL, *img = NULL;
    uint32_t dlen = 0, rlen = 0, ilen = 0;
    unsigned ncode, ncfrg;
    int fat;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--imports"))
            list_imports = 1;
        else if (!strcmp(argv[i], "--trace") && i + 1 < argc)
            ntrace = (unsigned)atoi(argv[++i]);
        else if (nfiles < 2)
            files[nfiles++] = argv[i];
    }
    if (!nfiles) {
        fprintf(stderr, "usage: %s <data|MacBinary|Mach-O> [rsrc] [--imports] [--trace N]\n",
                argv[0]);
        return 2;
    }
    data = slurp(files[0], &dlen);
    if (nfiles > 1)
        rsrc = slurp(files[1], &rlen);
    if (!data && !rsrc) {
        printf("KIND none\nRESULT unreadable\n");
        return 1;
    }
    if (data && dlen >= 4 &&
        (be32(data) == 0xFEEDFACEu || be32(data) == 0xCAFEBABEu ||
         be32(data) == 0xCEFAEDFEu)) {
        printf("KIND macho\n");
        return run_macho(data, dlen);
    }
    if (rsrc || !data || !looks_macbinary(data, dlen)) {
        img = wrap_macbinary(data ? data : (const uint8_t *)"", data ? dlen : 0,
                             rsrc, rlen, files[0], &ilen);
    } else {
        img = data;
        ilen = dlen;
        dlen = be32(data + 83);
        rlen = be32(data + 87);
        rsrc = data + QRX_MACBIN_HEADER + ((dlen + 127u) & ~127u);
        data = data + QRX_MACBIN_HEADER;
    }
    ncode = rsrc ? rsrc_count(rsrc, rlen, 0x434F4445u) : 0;    /* 'CODE' */
    ncfrg = rsrc ? rsrc_count(rsrc, rlen, 0x63667267u) : 0;    /* 'cfrg' */
    if (!ncfrg && data && dlen >= 4 && be32(data) == 0x4A6F7921u)  /* 'Joy!' */
        ncfrg = 1;
    fat = ncode && ncfrg;
    printf("KIND %s\n", fat ? "fat" : ncfrg ? "ppc" : ncode ? "68k" : "none");
    printf("FORKS data %u, rsrc %u, CODE %u, cfrg %u\n", (unsigned)dlen,
           (unsigned)rlen, ncode, ncfrg);
    if (ncfrg)
        run_ppc(img, ilen, list_imports, ntrace);
    if (ncode)
        run_68k(img, ilen, ntrace);
    if (!ncfrg && !ncode)
        printf("RESULT no-code\n");
    return 0;
}
