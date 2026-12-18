/* qd_pef.c - QRXDarwin: CFM (PEF) programs.
 *
 * Mac OS X runs Carbon programs built for the Code Fragment Manager too: a PEF container
 * ('Joy!peff', the data fork) whose imports name CFM libraries (CarbonLib, OpenGLLibrary,
 * "Apple;Carbon;Multimedia", ...). The same functions exist natively here under their Mach-O names,
 * so an import X binds to "_X". The container is read and relocated by tools/qrxppc/qrx_pef.c;
 * this file places it, gives every imported function a transition vector {stub, 0} (CFM calls go
 * through vectors and reload r2, the TOC), and runs the init routine and the main vector.
 * Native code calling back into the program follows transition vectors through qd_code_ptr().
 */
#include "qd.h"
#include "qrx_pef.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PEF_BASE 0x10000000u      /* below the mmap area, above Mach-O images */

static qrx_pef_t pef;
static uint8_t *file;
static uint32_t file_size;

int qd_pef_is_pef(const char *path)
{
    FILE *f = fopen(path, "rb");
    char m[12] = { 0 };
    if (!f) return 0;
    size_t n = fread(m, 1, 12, f);
    fclose(f);
    return n == 12 && !memcmp(m, "Joy!peffpwpc", 12);
}

typedef struct {
    qd_t *q;
    uint32_t next;               /* import index of the next resolver call (qrx_pef resolves in order) */
    uint32_t tvs, ntv;           /* the import transition vectors */
    unsigned missing;
} ctx_t;

/* the options byte of the library that imports symbol i (0x40: weak library) */
static int import_weak(uint32_t i)
{
    int lib = pef.imports[i].library_index;
    if (lib < 0) return 0;
    const uint8_t *l = pef.loader + 56 + 24 * (uint32_t)lib;
    return l[20] & 0x40;
}

/* transition vectors for names looked up at run time (FindSymbol) */
#define TV_POOL 4096
static uint32_t pool, npool;
static struct { char *name; uint32_t tv; } pool_names[TV_POOL];

/* an export by its Mach-O name; GL extension entry points also by their core name (glActiveTextureARB) */
const qd_export_t *qd_lookup_gl(const char *mname, char *out, size_t size)
{
    snprintf(out, size, "%s", mname);
    const qd_export_t *e = qd_lookup(out);
    if (e || strncmp(mname, "_gl", 3)) return e;
    static const char *const sfx[] = { "ARB", "EXT", "APPLE" };
    size_t n = strlen(mname);
    for (int k = 0; k < 3; k++) {
        size_t l = strlen(sfx[k]);
        if (n > l && !strcmp(mname + n - l, sfx[k])) {
            snprintf(out, size, "%.*s", (int)(n - l), mname);
            if ((e = qd_lookup(out))) return e;
        }
    }
    snprintf(out, size, "%s", mname);
    return NULL;
}

uint32_t qd_pef_symbol(qd_t *q, const char *mname)
{
    for (uint32_t i = 0; i < npool; i++) if (!strcmp(pool_names[i].name, mname)) return pool_names[i].tv;
    char name[512];
    const qd_export_t *e = qd_lookup_gl(mname, name, sizeof name);
    if (!e || npool >= TV_POOL) return 0;
    uint32_t a = qd_system_symbol(q, name);
    if (!e->fn) return a;
    uint32_t tv = pool + 8 * npool;
    qd_w32(q, tv, a);
    qd_w32(q, tv + 4, 0);
    pool_names[npool].name = strdup(mname);
    pool_names[npool++].tv = tv;
    return tv;
}

static uint32_t resolve(void *vctx, const char *library, uint8_t symclass, const char *name)
{
    ctx_t *c = vctx;
    qd_t *q = c->q;
    uint32_t i = c->next++;
    int weak = i < pef.import_count && (import_weak(i) || (pef.imports[i].symbol_class & 0x80));
    uint8_t cls = symclass & 0x0F;
    char mname[512], want[512];
    snprintf(want, sizeof want, "_%s", name);
    const qd_export_t *e = qd_lookup_gl(want, mname, sizeof mname);
    if (!e) {
        c->missing++;
        if (getenv("QRX_DARWIN_MISSING"))
            fprintf(stderr, "qrx-darwin: missing %s (%s%s)\n", name, library, weak ? ", weak" : "");
        /* missing weak data reads as absent; missing functions get a stub that reports the call
         * (programs often call weak imports without testing them first) */
        if (cls == 1) return weak ? QRX_PEF_RESOLVED_ZERO : qd_data_alloc(q, 64, 16);
    }
    uint32_t a = qd_system_symbol(q, mname);
    if (e && !e->fn) return a;                          /* data */
    if (cls == 1) return a;
    /* code: a transition vector {stub, TOC 0} */
    uint32_t tv = c->tvs + 8 * c->ntv++;
    qd_w32(q, tv, a);
    qd_w32(q, tv + 4, 0);
    return tv;
}

uint32_t qd_pef_load(qd_t *q, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    file_size = (uint32_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    file = malloc(file_size);
    if (!file || fread(file, 1, file_size, f) != file_size) { fclose(f); return 0; }
    fclose(f);
    qrx_pef_status_t st = qrx_pef_parse(&pef, file, file_size);
    if (st == QRX_PEF_OK) st = qrx_pef_load(&pef, &q->p, PEF_BASE);
    if (st != QRX_PEF_OK) {
        fprintf(stderr, "qrx-darwin: %s: PEF container not loadable (error %d)\n", path, st);
        return 0;
    }
    ctx_t c = { q, 0, 0, 0, 0 };
    c.tvs = qd_data_alloc(q, 8 * (pef.import_count + 1 + TV_POOL), 16);
    pool = c.tvs + 8 * (pef.import_count + 1);
    q->tv_lo[1] = c.tvs;
    q->tv_hi[1] = pool + 8 * TV_POOL;
    st = qrx_pef_relocate(&pef, &q->p, resolve, &c);
    if (st != QRX_PEF_OK) {
        fprintf(stderr, "qrx-darwin: %s: relocation failed (error %d)\n", path, st);
        return 0;
    }
    if (c.missing)
        fprintf(stderr, "qrx-darwin: %u CFM imports not implemented yet (QRX_DARWIN_MISSING=1 lists them)\n", c.missing);
    /* the program's own transition vectors live in its data sections */
    uint32_t lo = 0xFFFFFFFFu, hi = 0;
    for (int i = 0; i < pef.section_count; i++) {
        const qrx_pef_section_t *s = &pef.sections[i];
        if (s->kind != 1 && s->kind != 2) continue;       /* unpacked or pattern-initialized data */
        uint32_t end = s->address + (s->total_size > s->unpacked_size ? s->total_size : s->unpacked_size);
        if (s->address < lo) lo = s->address;
        if (end > hi) hi = end;
    }
    q->tv_lo[0] = lo;
    q->tv_hi[0] = hi;
    if (getenv("QRX_DARWIN_TRACE_FILES"))
        for (int i = 0; i < pef.section_count; i++)
            fprintf(stderr, "qrx-darwin: PEF section %d kind %d at %08x size %u\n", i, pef.sections[i].kind,
                    pef.sections[i].address, pef.sections[i].total_size);
    uint32_t main_tv = qrx_pef_main_tvector(&pef);
    if (getenv("QRX_DARWIN_TRACE_FILES") && main_tv)
        fprintf(stderr, "qrx-darwin: PEF main at %08x, TOC %08x\n", qd_r32(q, main_tv), qd_r32(q, main_tv + 4));
    return main_tv;
}

/* the init routine gets a CFragInitBlock: contextID, closureID, connectionID, then the fragment
 * locator (where = kDataForkCFragLocator, a pointer to the file's FSSpec, offset, length) and the
 * library name (a Pascal string pointer at 28) */
void qd_pef_init(qd_t *q)
{
    uint32_t tv = qrx_pef_init_tvector(&pef);
    if (!tv) return;
    uint32_t blk = qd_data_alloc(q, 64, 16), spec = qd_data_alloc(q, 80, 16);
    qd_make_fsspec(q, spec, q->exe_path);
    qd_w32(q, blk + 12, 1);
    qd_w32(q, blk + 16, spec);
    qd_w32(q, blk + 20, 0);
    qd_w32(q, blk + 24, file_size);
    /* libName: the file's name as a Pascal string */
    const char *leaf = strrchr(q->exe_path, '/');
    leaf = leaf ? leaf + 1 : q->exe_path;
    uint32_t n = (uint32_t)strlen(leaf) > 63 ? 63 : (uint32_t)strlen(leaf), name = qd_data_alloc(q, 64, 4);
    *qd_ptr(q, name) = (uint8_t)n;
    memcpy(qd_ptr(q, name + 1), leaf, n);
    qd_w32(q, blk + 28, name);
    uint32_t args[1] = { blk };
    uint32_t r = qd_call(q, tv, 1, args);
    if (r && getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: CFM init returned %d\n", (int)r);
}
