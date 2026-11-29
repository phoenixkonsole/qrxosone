/* Aura's settings and models, see aura_prefs.h. Plain AROS C. */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "aura_prefs.h"

aura_model models[MAX_MODELS];
int nmodels, host_ok;
char local_files[MAX_LOCAL][96];
int nlocal;

/* ------------------------------------------------------------------ settings */
void prefs_default(aura_prefs *ap)
{
    memset(ap, 0, sizeof *ap);
    aura_params_default(&ap->p);
    ap->lang = 1;                 /* German, with the German system prompt (aura_default_system) */
    snprintf(ap->p.system, sizeof ap->p.system, "%s", aura_default_system(1));
    ap->autoload = 1;
}

static void put_esc(BPTR f, const char *key, const char *v)
{
    char line[2200];
    int n = snprintf(line, sizeof line, "%s=", key);
    for (; *v && n < (int)sizeof line - 3; v++) {
        if (*v == '\n') { line[n++] = '\\'; line[n++] = 'n'; }
        else if (*v == '\\') { line[n++] = '\\'; line[n++] = '\\'; }
        else line[n++] = *v;
    }
    line[n++] = '\n';
    line[n] = 0;
    FPuts(f, (CONST_STRPTR)line);
}
static void get_esc(char *d, int cap, const char *v)
{
    int n = 0;
    for (; *v && n < cap - 1; v++) {
        if (*v == '\\' && v[1] == 'n') { d[n++] = '\n'; v++; }
        else if (*v == '\\' && v[1] == '\\') { d[n++] = '\\'; v++; }
        else d[n++] = *v;
    }
    d[n] = 0;
}

int prefs_save(const aura_prefs *ap)
{
    const aura_params *p = &ap->p;
    char b[160];
    BPTR dir = CreateDir((STRPTR)AURA_DIR);
    if (dir) UnLock(dir);
    BPTR f = Open((STRPTR)AURA_PREFS_FILE, MODE_NEWFILE);
    if (!f) return -1;
    FPuts(f, (CONST_STRPTR)"# Aura - AI Assistant Settings\n");
    put_esc(f, "model", p->model);
#define PI(k, v) snprintf(b, sizeof b, "%s=%d\n", k, (int)(v)), FPuts(f, (CONST_STRPTR)b)
#define PF(k, v) snprintf(b, sizeof b, "%s=%d\n", k, (int)((v) * 1000.0f + 0.5f)), FPuts(f, (CONST_STRPTR)b)
    PI("threads", p->threads); PI("ctx", p->ctx); PI("batch", p->batch); PI("max_tokens", p->max_tokens);
    PF("temp_milli", p->temp); PF("top_p_milli", p->top_p); PF("min_p_milli", p->min_p); PF("repeat_penalty_milli", p->repeat_penalty);
    PI("top_k", p->top_k); PI("repeat_last_n", p->repeat_last_n); PI("seed", p->seed);
    PI("kv_f32", p->kv_f32); PI("flash_attn", p->flash_attn); PI("poll", p->poll);
    PI("lang", ap->lang); PI("autoload", ap->autoload); PI("knowledge", p->use_knowledge);
    put_esc(f, "name", p->name);
    put_esc(f, "system", p->system);
    Close(f);
    return 0;
}

int prefs_load(aura_prefs *ap)
{
    prefs_default(ap);
    BPTR f = Open((STRPTR)AURA_PREFS_FILE, MODE_OLDFILE);
    if (!f) return -1;
    static char line[2300];
    aura_params *p = &ap->p;
    while (FGets(f, (STRPTR)line, sizeof line)) {
        char *e = strchr(line, '='), *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (line[0] == '#' || !e) continue;
        *e++ = 0;
        int v = atoi(e);
        if (!strcmp(line, "model")) get_esc(p->model, sizeof p->model, e);
        else if (!strcmp(line, "name")) get_esc(p->name, sizeof p->name, e);
        else if (!strcmp(line, "system")) get_esc(p->system, sizeof p->system, e);
        else if (!strcmp(line, "threads")) p->threads = v;
        else if (!strcmp(line, "ctx")) p->ctx = v;
        else if (!strcmp(line, "batch")) p->batch = v;
        else if (!strcmp(line, "max_tokens")) p->max_tokens = v;
        else if (!strcmp(line, "temp_milli")) p->temp = v / 1000.0f;
        else if (!strcmp(line, "top_p_milli")) p->top_p = v / 1000.0f;
        else if (!strcmp(line, "min_p_milli")) p->min_p = v / 1000.0f;
        else if (!strcmp(line, "repeat_penalty_milli")) p->repeat_penalty = v / 1000.0f;
        else if (!strcmp(line, "top_k")) p->top_k = v;
        else if (!strcmp(line, "repeat_last_n")) p->repeat_last_n = v;
        else if (!strcmp(line, "seed")) p->seed = (unsigned)v;
        else if (!strcmp(line, "kv_f32")) p->kv_f32 = v;
        else if (!strcmp(line, "flash_attn")) p->flash_attn = v;
        else if (!strcmp(line, "poll")) p->poll = v;
        else if (!strcmp(line, "lang")) ap->lang = v;
        else if (!strcmp(line, "autoload")) ap->autoload = v;
        else if (!strcmp(line, "knowledge")) p->use_knowledge = v;
    }
    Close(f);
    if (!p->name[0]) snprintf(p->name, sizeof p->name, "Aura");
    prefs_match_language(ap);
    return 0;
}

/* the built-in prompt follows the language: German with German, English otherwise (a prompt the user
 * wrote stays as it is) */
void prefs_match_language(aura_prefs *ap)
{
    const char *de = aura_default_system(1), *en = aura_default_system(0);
    if (ap->lang == 1 && !strcmp(ap->p.system, en)) snprintf(ap->p.system, sizeof ap->p.system, "%s", de);
    if (ap->lang != 1 && !strcmp(ap->p.system, de)) snprintf(ap->p.system, sizeof ap->p.system, "%s", en);
}

void prefs_engine_params(const aura_prefs *ap, aura_params *out)
{
    *out = ap->p;
    snprintf(out->knowledge, sizeof out->knowledge, "%s", AURA_KNOWLEDGE_FILE);
    out->lang = ap->lang == 2 ? 2 : 1;
    /* the German built-in prompt says the language itself */
    if (!strcmp(out->system, aura_default_system(1))) return;
    const char *rule = ap->lang == 1 ? " Always answer in German." : ap->lang == 2 ? " Always answer in English." : "";
    size_t n = strlen(out->system);
    snprintf(out->system + n, sizeof out->system - n, "%s", rule);
}

/* ------------------------------------------------------------------ the host (door service 11) */
static ULONG q[32] __attribute__((aligned(16)));
static char args[512] __attribute__((aligned(16)));
static char hout[16384] __attribute__((aligned(16)));
int host_ctl(const char *a0, const char *a1, char *out, int outlen)
{
    const char *a[2] = { a0, a1 };
    int n = 0;
    memset(args, 0, sizeof args);
    for (int i = 0; i < 2 && a[i]; i++) {
        int l = (int)strlen(a[i]);
        if (n + l + 2 > (int)sizeof args) return -1;
        memcpy(args + n, a[i], l);
        n += l + 1;
    }
    hout[0] = 0;
    memset(q, 0, sizeof q);
    q[0] = 11; q[4] = (ULONG)(IPTR)args; q[5] = (ULONG)(IPTR)hout; q[6] = sizeof hout - 1;
    if (*(volatile UQUAD *)0xFFFFFFFF00000000UL != 0x5152584543363442UL) return -1;
    *(volatile UQUAD *)0xFFFFFFFF00000400UL = (UQUAD)(IPTR)q;
    __asm__ volatile("" ::: "memory");
    if (q[12] == 0xFFFFFFFFUL) return -1;
    hout[q[12] < sizeof hout ? q[12] : sizeof hout - 1] = 0;
    if (out && outlen > 0) snprintf(out, outlen, "%s", hout);
    return (int)q[13];
}

/* ------------------------------------------------------------------ the catalog and the files */
static int split(char *line, char **f, int n)
{
    int k = 0;
    while (k < n) {
        f[k++] = line;
        char *t = strchr(line, '\t');
        if (!t) break;
        *t = 0;
        line = t + 1;
    }
    return k;
}
#define CP(d, s) snprintf((d), sizeof (d), "%s", (s))

void model_path(const aura_model *m, char *buf, int len) { snprintf(buf, len, "%s/%s", AURA_MODELS_DIR, m->file); }

static unsigned long file_size(const char *path)
{
    BPTR l = Lock((STRPTR)path, ACCESS_READ);
    if (!l) return 0;
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
    unsigned long n = 0;
    if (fib && Examine(l, fib)) n = (unsigned long)fib->fib_Size;
    if (fib) FreeDosObject(DOS_FIB, fib);
    UnLock(l);
    return n;
}
int model_installed(const aura_model *m)
{
    char p[160];
    model_path(m, p, sizeof p);
    return m->bytes && file_size(p) == m->bytes;
}

static void scan_local(void)
{
    nlocal = 0;
    BPTR l = Lock((STRPTR)AURA_MODELS_DIR, ACCESS_READ);
    if (!l) return;
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
    if (fib && Examine(l, fib)) {
        while (ExNext(l, fib) && nlocal < MAX_LOCAL) {
            const char *n = (const char *)fib->fib_FileName;
            int len = (int)strlen(n);
            if (fib->fib_DirEntryType > 0 || len < 6 || strcasecmp(n + len - 5, ".gguf")) continue;
            int known = 0;
            for (int i = 0; i < nmodels; i++) if (!strcasecmp(models[i].file, n)) known = 1;
            if (!known) CP(local_files[nlocal++], n);
        }
    }
    if (fib) FreeDosObject(DOS_FIB, fib);
    UnLock(l);
}

static void parse_catalog_line(char *p, int from_host)
{
    char *f[12];
    int nf = split(p, f, 12);
    if (nmodels >= MAX_MODELS || f[0][0] == '#' || !f[0][0]) return;
    aura_model *m = &models[nmodels];
    memset(m, 0, sizeof *m);
    if (from_host) {      /* id name params quant file bytes license lang state de en */
        if (nf < 11) return;
        CP(m->id, f[0]); CP(m->name, f[1]); CP(m->params, f[2]); CP(m->quant, f[3]); CP(m->file, f[4]);
        m->bytes = strtoul(f[5], NULL, 10); CP(m->license, f[6]); CP(m->lang, f[7]); CP(m->state, f[8]);
        CP(m->desc_de, f[9]); CP(m->desc_en, f[10]);
    } else {              /* id name params quant file bytes sha url license lang de en */
        if (nf < 12) return;
        CP(m->id, f[0]); CP(m->name, f[1]); CP(m->params, f[2]); CP(m->quant, f[3]); CP(m->file, f[4]);
        m->bytes = strtoul(f[5], NULL, 10); CP(m->license, f[8]); CP(m->lang, f[9]);
        CP(m->desc_de, f[10]); CP(m->desc_en, f[11]);
        CP(m->state, model_installed(m) ? "installed" : "get");
    }
    m->total = m->bytes;
    nmodels++;
}

void models_load(void)
{
    static char out[16384];
    nmodels = 0;
    host_ok = host_ctl("aura-catalog", NULL, out, sizeof out) == 0;
    if (host_ok) {
        char *p = out;
        while (*p) {
            char *e = strchr(p, '\n');
            if (e) *e = 0;
            parse_catalog_line(p, 1);
            if (!e) break;
            p = e + 1;
        }
        /* the host sees the files; the guest decides with its own view as well */
        for (int i = 0; i < nmodels; i++)
            if (!strcmp(models[i].state, "get") && model_installed(&models[i])) CP(models[i].state, "installed");
    } else {
        BPTR f = Open((STRPTR)AURA_CATALOG_FILE, MODE_OLDFILE);
        if (f) {
            static char line[1024];
            while (FGets(f, (STRPTR)line, sizeof line)) {
                char *nl = strchr(line, '\n');
                if (nl) *nl = 0;
                parse_catalog_line(line, 0);
            }
            Close(f);
        }
    }
    scan_local();
}

int models_any_loading(void)
{
    for (int i = 0; i < nmodels; i++) if (!strcmp(models[i].state, "loading")) return 1;
    return 0;
}

int models_poll(int i)
{
    static char out[512];
    aura_model *m = &models[i];
    if (host_ctl("aura-status", m->id, out, sizeof out) != 0) return 0;
    char *f[4], *nl = strchr(out, '\n');
    if (nl) *nl = 0;
    int nf = split(out, f, 4);
    if (nf < 3) return 0;
    int was = !strcmp(m->state, "loading");
    CP(m->state, f[0]);
    m->done = strtoul(f[1], NULL, 10);
    m->total = strtoul(f[2], NULL, 10);
    CP(m->msg, nf > 3 ? f[3] : "");
    return was && strcmp(m->state, "loading") != 0;
}

int models_get(int i, unsigned long *need, unsigned long *free_b, char *msg, int msglen)
{
    static char out[512];
    aura_model *m = &models[i];
    msg[0] = 0;
    /* the guest's own check first: the folder's volume must hold the file and 64 MB more */
    BPTR dir = CreateDir((STRPTR)AURA_MODELS_DIR);
    if (dir) UnLock(dir);
    unsigned long fr = models_dir_free();
    *need = m->bytes + 64UL * 1024 * 1024;
    *free_b = fr;
    if (fr && fr < *need) return -2;
    int r = host_ctl("aura-get", m->id, out, sizeof out);
    if (r < 0) return -1;
    if (r == 4) {           /* the host's check: "space need free" */
        char *f[3];
        char *nl = strchr(out, '\n');
        if (nl) *nl = 0;
        if (split(out, f, 3) == 3) { *need = strtoul(f[1], NULL, 10); *free_b = strtoul(f[2], NULL, 10); }
        return -2;
    }
    if (r != 0) {
        char *nl = strchr(out, '\n');
        if (nl) *nl = 0;
        snprintf(msg, msglen, "%s", out);
        CP(m->state, "failed");
        CP(m->msg, out);
        return -3;
    }
    CP(m->state, "loading");
    m->done = 0;
    m->total = m->bytes;
    m->msg[0] = 0;
    return 0;
}

int models_remove(int i)
{
    static char out[256];
    aura_model *m = &models[i];
    int r = host_ctl("aura-remove", m->id, out, sizeof out);
    if (r < 0) {            /* no host: delete it here */
        char p[160];
        model_path(m, p, sizeof p);
        r = DeleteFile((STRPTR)p) ? 0 : 1;
    }
    if (r == 0) { CP(m->state, "get"); m->done = 0; }
    return r;
}

unsigned long models_dir_free(void)
{
    BPTR l = Lock((STRPTR)AURA_MODELS_DIR, ACCESS_READ);
    if (!l) l = Lock((STRPTR)AURA_DIR, ACCESS_READ);
    if (!l) l = Lock((STRPTR)"SYS:", ACCESS_READ);
    if (!l) return 0;
    struct InfoData *id = AllocVec(sizeof(struct InfoData), MEMF_ANY | MEMF_CLEAR);    /* longword aligned */
    unsigned long n = 0;
    if (id && Info(l, id) && id->id_NumBlocks > 0)
        n = (unsigned long)(id->id_NumBlocks - id->id_NumBlocksUsed) * (unsigned long)id->id_BytesPerBlock;
    if (id) FreeVec(id);
    UnLock(l);
    return n;
}

unsigned long ram_total(void) { return (unsigned long)AvailMem(MEMF_ANY | MEMF_TOTAL); }
unsigned long ram_free(void) { return (unsigned long)AvailMem(MEMF_ANY); }
