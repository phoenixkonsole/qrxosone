/* QRX OS One 22.5.12 - qrx-win32: PE image loader and resource lookup. */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "qrxwin.h"

static uint16_t le16(const uint8_t *b) { return (uint16_t)(b[0] | (b[1] << 8)); }
static uint32_t le32(const uint8_t *b) { return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24); }

#include <ctype.h>
#include <dirent.h>
#include <unistd.h>

static qmod *pe_map(qwin *w, const uint8_t *b, size_t n, const char *name, int is_dll);

static void lower_base(char *d, const char *s, size_t max)
{
    const char *b = strrchr(s, '/'), *b2 = strrchr(s, '\\'), *c2 = strrchr(s, ':');
    size_t k;
    if (b2 && (!b || b2 > b)) b = b2;
    if (c2 && (!b || c2 > b)) b = c2;
    b = b ? b + 1 : s;
    for (k = 0; b[k] && k + 1 < max; k++) d[k] = (char)tolower((unsigned char)b[k]);
    d[k] = 0;
    if (!strchr(d, '.') && k + 4 < max) strcat(d, ".dll");
}

qmod *pe_find_module(qwin *w, uint32_t hmod)
{
    int i;
    for (i = 0; i < w->nmod; i++) if (w->mod[i].base == hmod) return &w->mod[i];
    return NULL;
}

qmod *pe_module_by_name(qwin *w, const char *name)
{
    char n[64];
    int i;
    lower_base(n, name, sizeof(n));
    for (i = 0; i < w->nmod; i++) if (!strcmp(w->mod[i].name, n)) return &w->mod[i];
    return NULL;
}

/* a free, page-aligned range for a DLL that cannot use its preferred base */
static int range_free(qwin *w, uint32_t a, uint32_t size)
{
    uint32_t p;
    if (a < 0x00400000u || (uint64_t)a + size > QW_DLL_LIMIT) return 0;
    if (a < QW_HEAP_LIMIT && (uint64_t)a + size > QW_HEAP_BASE) return 0;
    for (p = 0; p < size; p += X86_PAGE_SIZE) if (x86_is_mapped(&w->cpu, a + p)) return 0;
    return 1;
}

static void apply_relocs(qwin *w, uint32_t base, uint32_t rva, uint32_t size, uint32_t delta)
{
    x86cpu *c = &w->cpu;
    uint32_t off = 0;
    while (off + 8 <= size) {
        uint32_t page = x86_rd32(c, base + rva + off), bs = x86_rd32(c, base + rva + off + 4), i;
        if (bs < 8) break;
        for (i = 8; i + 2 <= bs; i += 2) {
            uint16_t e = x86_rd16(c, base + rva + off + i);
            uint32_t at = base + page + (e & 0xFFFu);
            switch (e >> 12) {
            case 0: break;                                           /* padding */
            case 3: x86_wr32(c, at, x86_rd32(c, at) + delta); break; /* HIGHLOW */
            case 2: x86_wr16(c, at, (uint16_t)(x86_rd16(c, at) + delta)); break;
            case 1: x86_wr16(c, at, (uint16_t)(x86_rd16(c, at) + (delta >> 16))); break;
            default: qw_log(w, "unsupported relocation type %u", e >> 12); break;
            }
        }
        off += bs;
    }
}

/* A program that brings its own MSVCRT.DLL runs on that one: the built-in table covers only a
 * part of it, and heap and exceptions cannot be split between the two. */
static int g_native_crt;
/* OLE Automation (oleaut32, olepro32) from ReactOS, whole, instead of the built-in one: for Visual
   Basic 5/6 programs, whose runtime needs all of it (typelibs, IFont, IPicture, DispCallFunc,
   variants), when QRX_REACTOS_DIR names the ReactOS DLLs. QRX_NATIVE_OLEAUT=1 or 0 decides it for
   any program. */
static int g_native_oleaut = -1;
int qw_native_oleaut(void)
{
    const char *e = getenv("QRX_NATIVE_OLEAUT");
    if (e && *e) return *e == '1';
    return g_native_oleaut > 0;
}
static void native_oleaut_for(const uint8_t *b, size_t n)
{
    size_t i;
    const char *ros = getenv("QRX_REACTOS_DIR");
#ifdef __AROS__
    if (!ros) ros = "SYS:WINDOWS/ReactOS";
#endif
    g_native_oleaut = 0;
    if (!ros || !*ros) return;
    for (i = 0; i + 12 <= n; i++)
        if ((b[i] == 'M' || b[i] == 'm') && !strncasecmp((const char *)b + i, "msvbvm", 6) && (b[i + 6] == '5' || b[i + 6] == '6') && b[i + 7] == '0' && !strncasecmp((const char *)b + i + 8, ".dll", 4)) { g_native_oleaut = 1; return; }
}

/* ReactOS's rpcrt4 instead of the HLE one once msi.dll is in the process: Windows Installer
   runs DLL custom actions in a msiexec child that calls back over ncalrpc (named pipes).
   QRX_NATIVE_RPCRT4=1 always, =0 never. */
static int g_msi_loaded;
int qw_native_rpcrt4(void)
{
    const char *e = getenv("QRX_NATIVE_RPCRT4");
    if (e && *e) return *e == '1';
    return g_msi_loaded;
}
int qw_is_hle_dll(const char *dll)
{
    static const char *hle[] = { "lz32", "kernel32", "user32", "gdi32", "advapi32", "msvcrt", "comctl32", "shell32", "winmm", "ntdll",
                                 "ddraw", "dsound", "dinput", "ole32", "oleaut32", "version", "imm32", "comdlg32", "msvcrt40", "crtdll", "dsetup", "advpack", "winspool", "rpcrt4", "shfolder", "wininet", "advapi32_vista", "kernel32_vista", "dbghelp", "urlmon", "apphelp", NULL };
    char n[64];
    size_t k;
    int i;
    for (k = 0; dll[k] && dll[k] != '.' && k < 63; k++) n[k] = (char)tolower((unsigned char)dll[k]);
    n[k] = 0;
    if (g_native_crt && !strcmp(n, "msvcrt")) return 0;
    if ((!strcmp(n, "oleaut32") || !strcmp(n, "olepro32")) && qw_native_oleaut()) return 0;
    if (!strcmp(n, "rpcrt4") && qw_native_rpcrt4()) return 0;   /* ncalrpc over named pipes (MSI custom actions) */
    for (i = 0; hle[i]; i++) if (!strcmp(n, hle[i])) return 1;
    return 0;
}

/* ---- Functions of a loaded DLL that pass through QRX first and then go on to the DLL itself.
   D3DXCompileShader (D3DX from Wine or Microsoft): the HLSL source loses its sampler_state
   initializers, which only the effect framework reads; compiling one function ignores them, but
   Wine's compiler stops at some of them (MinFilter = point: "point" is a keyword). */
static struct { uint32_t thunk, target; } g_wrap[16];
static int g_nwrap;
extern uint32_t qw_cur_thunk;
void qw_api_jump(void);
static uint32_t wrap_target(void)
{
    int i;
    for (i = 0; i < g_nwrap; i++) if (g_wrap[i].thunk == QW_THUNK_BASE + qw_cur_thunk) return g_wrap[i].target;
    return 0;
}
/* the source without "= sampler_state { ... }" (comments inside are skipped along) */
static size_t strip_sampler_state(char *s, size_t n)
{
    size_t i = 0, o = 0;
    while (i < n) {
        if (s[i] == '=') {
            size_t j = i + 1;
            while (j < n && (s[j] == ' ' || s[j] == '\t' || s[j] == '\r' || s[j] == '\n')) j++;
            if (j + 13 <= n && !strncmp(s + j, "sampler_state", 13)) {
                j += 13;
                while (j < n && s[j] != '{') j++;
                while (j < n && s[j] != '}') j++;
                if (j < n) { i = j + 1; continue; }
            }
        }
        s[o++] = s[i++];
    }
    return o;
}
static uint32_t wr_D3DXCompileShader(qwin *w, uint32_t *a)
{
    x86cpu *c = &w->cpu;
    uint32_t to = wrap_target(), n = a[1];
    if (w->verbose) {
        char fn[64] = "", prof[16] = "";
        if (a[4]) qw_rd_str(w, a[4], fn, sizeof(fn));
        if (a[5]) qw_rd_str(w, a[5], prof, sizeof(prof));
        qw_log(w, "D3DXCompileShader %s %s (%u bytes) defines %08x include %08x flags %08x thread %u", fn, prof, n, a[2], a[3], a[6], qw_thread_current_id());
    }
    if (a[0] && n && n < (16u << 20)) {
        char *src = (char *)malloc(n + 1);
        if (src) {
            size_t m;
            x86_read_mem(c, a[0], src, n);
            m = strip_sampler_state(src, n);
            {   /* QRX_SHADER_DUMP=dir: the sources as compiled, numbered */
                const char *dd = getenv("QRX_SHADER_DUMP");
                static unsigned nd;
                if (dd) { char p[600]; FILE *f; snprintf(p, sizeof(p), "%s/shader%03u.hlsl", dd, nd++); if ((f = fopen(p, "wb"))) { fwrite(src, 1, m, f); fclose(f); } }
            }
            if (m != n) {
                uint32_t g = qw_alloc(w, (uint32_t)m + 1u);
                if (g) {
                    src[m] = 0;
                    x86_write_mem(c, g, src, (uint32_t)m + 1u);
                    x86_wr32(c, c->r[X86_ESP] + 4, g);
                    x86_wr32(c, c->r[X86_ESP] + 8, (uint32_t)m);
                }
            }
            free(src);
        }
    }
    c->eip = to;
    qw_api_jump();
    return 0;
}
static const qhle g_wrap_fns[] = { { "d3dx9", "D3DXCompileShader", 10, wr_D3DXCompileShader } };
static uint32_t wrap_import(qwin *w, const char *dll, const char *fn, uint32_t addr)
{
    size_t i;
    extern uint32_t qw_thunk_dyn(qwin *w, const qhle *e, const char *name);
    if (!addr || g_nwrap >= 16) return addr;
    for (i = 0; i < sizeof(g_wrap_fns) / sizeof(g_wrap_fns[0]); i++) {
        uint32_t th;
        int k;
        if (strncasecmp(dll, g_wrap_fns[i].dll, strlen(g_wrap_fns[i].dll)) || strcmp(fn, g_wrap_fns[i].name)) continue;
        for (k = 0; k < g_nwrap; k++) if (g_wrap[k].target == addr) return g_wrap[k].thunk;
        if (!(th = qw_thunk_dyn(w, &g_wrap_fns[i], fn))) return addr;
        g_wrap[g_nwrap].thunk = th; g_wrap[g_nwrap++].target = addr;
        return th;
    }
    return addr;
}

uint32_t pe_export(qwin *w, qmod *m, const char *name, uint32_t ordinal)
{
    x86cpu *c = &w->cpu;
    uint32_t d, nfn, nnames, fns, names, ords, i, rva = 0;
    if (!m || !m->exp_rva) return 0;
    d = m->base + m->exp_rva;
    nfn = x86_rd32(c, d + 20); nnames = x86_rd32(c, d + 24);
    fns = m->base + x86_rd32(c, d + 28); names = m->base + x86_rd32(c, d + 32); ords = m->base + x86_rd32(c, d + 36);
    if (name) {
        for (i = 0; i < nnames; i++) {
            char s[512];
            qw_rd_str(w, m->base + x86_rd32(c, names + i * 4), s, sizeof(s));
            if (!strcmp(s, name)) { uint16_t o = x86_rd16(c, ords + i * 2); if (o < nfn) rva = x86_rd32(c, fns + o * 4u); break; }
        }
    } else {
        uint32_t o = ordinal - x86_rd32(c, d + 16);           /* minus ordinal base */
        if (o < nfn) rva = x86_rd32(c, fns + o * 4);
    }
    if (!rva) return 0;
    if (rva >= m->exp_rva && rva < m->exp_rva + m->exp_size) {  /* forwarder "DLL.Function" */
        char fw[128], *dot;
        qw_rd_str(w, m->base + rva, fw, sizeof(fw));
        dot = strchr(fw, '.');
        if (!dot) return 0;
        *dot = 0;
        if (qw_is_hle_dll(fw)) return qw_thunk(w, fw, dot + 1);
        return pe_export(w, pe_load_dll(w, fw), dot + 1, 0);
    }
    return m->base + rva;
}

/* locate NAME next to the program (case-insensitive, AmigaDOS-style file systems keep case) */
static int find_dll_file(qwin *w, const char *name, char *out, size_t max)
{
    char dir[1024], appdir[1024], want[64];
    const char *sl = strrchr(w->exe_path, '/');
    DIR *d;
    struct dirent *e;
    int searched_cwd = 0, searched_asm = 0, searched_sxs = 0, sys_stage = 0;
    lower_base(want, name, sizeof(want));
    /* A full path such as C:\WINDOWS\is-XXXX.tmp\_shfoldr.dll (Inno Setup) is where the file
       manager maps it, as for CreateFile. */
    if (isalpha((unsigned char)name[0]) && name[1] == ':' && (name[2] == '\\' || name[2] == '/')) {
        FILE *f;
        qw_fs_map(w, name, out, max);
        if ((f = fopen(out, "rb"))) { fclose(f); return 1; }
        {   /* the folder as mapped, the name in any case (ZDATAI51.DLL is ZDataI51.dll on disk:
               the InstallShield 5 engine) */
            char fdir[1024];
            const char *bs = strrchr(out, '/');
            if (bs && (size_t)(bs - out) < sizeof(fdir)) {
                DIR *fd;
                memcpy(fdir, out, (size_t)(bs - out)); fdir[bs - out] = 0;
                if ((fd = opendir(fdir)) != NULL) {
                    struct dirent *fe;
                    while ((fe = readdir(fd)) != NULL) {
                        char low[256];
                        size_t k;
                        for (k = 0; fe->d_name[k] && k < 255; k++) low[k] = (char)tolower((unsigned char)fe->d_name[k]);
                        low[k] = 0;
                        if (!strcmp(low, want)) { snprintf(out, max, "%s/%s", fdir, fe->d_name); closedir(fd); return 1; }
                    }
                    closedir(fd);
                }
            }
        }
    }
    if (sl) { size_t L = (size_t)(sl - w->exe_path); if (L >= sizeof(dir)) return 0; memcpy(dir, w->exe_path, L); dir[L] = 0; }
    else {
        const char *co = strrchr(w->exe_path, ':');
        if (co) { size_t L = (size_t)(co - w->exe_path) + 1; memcpy(dir, w->exe_path, L); dir[L] = 0; }
        else if (!getcwd(dir, sizeof(dir))) strcpy(dir, ".");   /* AROS posixc: "." is not a directory name */
    }
    /* A path in the name, as in LoadLibrary("TITLE\\OPENING\\OPENING.DLL"): below the program. */
    {
        const char *p = name, *end = NULL, *q;
        size_t L = strlen(dir);
        if (p[0] && p[1] == ':') p += 2;
        while (*p == '\\' || *p == '/' || (p[0] == '.' && (p[1] == '\\' || p[1] == '/'))) p += p[0] == '.' ? 2 : 1;
        for (q = p; *q; q++) if (*q == '\\' || *q == '/') end = q;
        /* Each folder in any case: Road Rash asks for ./Text/dDEU.dll, the folder is text. */
        while (end && p < end) {
            char comp[256];
            size_t n = 0;
            DIR *cd;
            while (p < end && *p != '\\' && *p != '/' && n < sizeof(comp) - 1) comp[n++] = *p++;
            comp[n] = 0;
            while (p < end && (*p == '\\' || *p == '/')) p++;
            if (!n || (n == 1 && comp[0] == '.')) continue;
            if ((cd = opendir(dir)) != NULL) {
                struct dirent *ce;
                while ((ce = readdir(cd)) != NULL) if (!strcasecmp(ce->d_name, comp)) { snprintf(comp, sizeof(comp), "%s", ce->d_name); break; }
                closedir(cd);
            }
            if (L + 1 + strlen(comp) + 1 >= sizeof(dir)) break;
            if (L && dir[L - 1] != ':' && dir[L - 1] != '/') dir[L++] = '/';
            memcpy(dir + L, comp, strlen(comp) + 1);
            L += strlen(comp);
        }
    }
    snprintf(appdir, sizeof(appdir), "%s", dir);
    for (;;) {
    d = opendir(dir);
    if (!d && w->verbose) qw_log(w, "cannot list %s for %s", dir, want);
    if (d) {
    while ((e = readdir(d))) {
        char low[256];
        size_t k;
        for (k = 0; e->d_name[k] && k < 255; k++) low[k] = (char)tolower((unsigned char)e->d_name[k]);
        low[k] = 0;
        if (!strcmp(low, want)) {
            size_t L = strlen(dir);
            snprintf(out, max, "%s%s%s", dir, (L && dir[L - 1] != '/' && dir[L - 1] != ':') ? "/" : "", e->d_name);
            closedir(d);
            return 1;
        }
    }
    closedir(d);
    }
    /* Then a private side-by-side assembly below the program, as its manifest names it:
       Microsoft.VC90.CRT\msvcr90.dll (Kaptain Brawe ships the C runtime that way). */
    if (!searched_asm) {
        DIR *ad = opendir(appdir);
        int hit = 0;
        searched_asm = 1;
        if (ad) {
            struct dirent *ae;
            while (!hit && (ae = readdir(ad)) != NULL) {
                size_t L = strlen(appdir);
                DIR *sd;
                struct dirent *se;
                char sub[1200];
                if (strncasecmp(ae->d_name, "Microsoft.VC", 12)) continue;
                snprintf(sub, sizeof(sub), "%s%s%s", appdir, (L && appdir[L - 1] != '/' && appdir[L - 1] != ':') ? "/" : "", ae->d_name);
                if (!(sd = opendir(sub))) continue;
                while ((se = readdir(sd)) != NULL) if (!strcasecmp(se->d_name, want)) { snprintf(out, max, "%s/%s", sub, se->d_name); hit = 1; break; }
                closedir(sd);
            }
            closedir(ad);
        }
        if (hit) return 1;
    }
    /* Then the shared side-by-side assemblies an installer put in C:\WINDOWS\winsxs (the
       Visual C++ 2005/2008 redistributables: MFC80, ATL80, OpenMP), the highest version of
       those that have it; the C runtime too, as on Windows (QRX_NATIVE_MSVCR80=0 keeps QRX's own
       msvcrt for it). */
    if (!searched_sxs) {
        char sxs[1200], best[1200], bestver[64] = "";
        DIR *xd;
        searched_sxs = 1;
        best[0] = 0;
        qw_fs_map(w, "C:\\WINDOWS\\winsxs", sxs, sizeof(sxs));
        if ((strncmp(want, "msvcr", 5) || !getenv("QRX_NATIVE_MSVCR80") || *getenv("QRX_NATIVE_MSVCR80") != '0') && (xd = opendir(sxs)) != NULL) {
            struct dirent *xe;
            while ((xe = readdir(xd)) != NULL) {
                char sub[1200], ver[64], fname[256];
                const char *v;
                DIR *sd;
                struct dirent *se;
                int have = 0;
                size_t k;
                if (strncasecmp(xe->d_name, "x86_", 4)) continue;
                snprintf(sub, sizeof(sub), "%s/%s", sxs, xe->d_name);
                if (!(sd = opendir(sub))) continue;
                while ((se = readdir(sd)) != NULL) if (!strcasecmp(se->d_name, want)) { have = 1; snprintf(fname, sizeof(fname), "%s", se->d_name); break; }
                closedir(sd);
                if (!have) continue;
                /* x86_Name_publickeytoken_VERSION_lang_hash: compare the version numerically */
                v = xe->d_name;
                for (k = 0; k < 3 && v; k++) { v = strchr(v, '_'); if (v) v++; }
                for (k = 0; v && v[k] && v[k] != '_' && k + 1 < sizeof(ver); k++) ver[k] = v[k];
                ver[k] = 0;
                {
                    unsigned a1 = 0, b1 = 0, c1 = 0, d1 = 0, a2 = 0, b2 = 0, c2 = 0, d2 = 0;
                    sscanf(ver, "%u.%u.%u.%u", &a1, &b1, &c1, &d1);
                    sscanf(bestver, "%u.%u.%u.%u", &a2, &b2, &c2, &d2);
                    if (!best[0] || a1 > a2 || (a1 == a2 && (b1 > b2 || (b1 == b2 && (c1 > c2 || (c1 == c2 && d1 > d2)))))) {
                        snprintf(best, sizeof(best), "%s/%s", sub, fname);
                        snprintf(bestver, sizeof(bestver), "%s", ver);
                    }
                }
            }
            closedir(xd);
        }
        if (best[0]) { snprintf(out, max, "%s", best); if (w->verbose) qw_log(w, "%s from winsxs %s", want, bestver); return 1; }
    }
    /* Then the current directory, as Windows does: Max Payne changes into its driver folder. */
    if (!searched_cwd) {
        extern int qw_fs_cwd_host(qwin *w, char *out, size_t max);
        searched_cwd = 1;
        if (qw_fs_cwd_host(w, dir, sizeof(dir))) continue;
    }
    /* Then C:\WINDOWS\SYSTEM as the program's files see it: what its installer put there
       (Lugaru's setup: DevIL, ILU, ILUT, FMOD). On AROS that is SYS:WINDOWS/SYSTEM. */
    if (sys_stage == 0) { sys_stage = 1; qw_fs_map(w, "C:\\WINDOWS\\SYSTEM", dir, sizeof(dir)); continue; }
    /* Then where tools/armithlon/install-directx.sh puts Microsoft's helper DLLs. */
    if (sys_stage == 1) { sys_stage = 2; strcpy(dir, "SYS:WINDOWS/SYSTEM"); continue; }   /* what installers put there */
    if (sys_stage == 2) { sys_stage = 3; strcpy(dir, "APPS:windows_system"); continue; }
    /* Then Wine's D3DX 9 and shader compiler (d3dx9_*, d3dcompiler_*, with wined3d.dll that holds
       vkd3d-shader), for programs that compile HLSL at run time and expect the DirectX runtime
       installed: tools/armithlon/install-wine-d3dx.sh puts them in QRX_WINE_DIR. Before ReactOS,
       whose d3dx9_43 and d3dcompiler_43 come from an older Wine and reject parts of today's HLSL
       (Limbo: "unexpected KW_TEXTURE"). */
    if (sys_stage == 3) {
        const char *wd = getenv("QRX_WINE_DIR");
        sys_stage = 4;
#ifdef __AROS__
        if (!wd) wd = "SYS:WINDOWS/Wine";
#endif
        if (wd && *wd && !qw_is_hle_dll(want)) { snprintf(dir, sizeof(dir), "%s", wd); continue; }
    }
    /* Last, the ReactOS system DLLs QRX runs as they are where it has no HLE of its own
       (msi.dll and cabinet.dll for Windows Installer packages) */
    if (sys_stage == 4) {
        const char *ros = getenv("QRX_REACTOS_DIR");
        sys_stage = 5;
#ifdef __AROS__
        if (!ros) ros = "SYS:WINDOWS/ReactOS";
#endif
        extern int qw_known_dll(const char *dll);
        if (ros && *ros && !qw_is_hle_dll(want) && (!qw_known_dll(want) || ((!strncasecmp(want, "oleaut32", 8) || !strncasecmp(want, "olepro32", 8)) && qw_native_oleaut()) || !strncasecmp(want, "rpcrt4", 6))) { snprintf(dir, sizeof(dir), "%s", ros); continue; }
    }
    return 0;
    }
}

/* Exposed for SearchPath: resolve a bare name through the loader's own search
   (program dir, cwd, C:\WINDOWS\SYSTEM32, QRX_REACTOS_DIR, ...). */
int qw_find_dll_file(qwin *w, const char *name, char *out, size_t max) { return find_dll_file(w, name, out, max); }

qmod *pe_load_dll(qwin *w, const char *name)
{
    char path[1400], low[64];
    FILE *f;
    long n;
    uint8_t *b;
    qmod *m = pe_module_by_name(w, name);
    if (m) {
        if (m->unloaded) {
            /* Loaded again: its globals must be as new, games count on it. The pages and the
               code stayed, so only the writable sections go back. */
            uint32_t at = 0;
            int i;
            for (i = 0; i < m->snap_n; i++) { x86_write_mem(&w->cpu, m->base + m->snap_va[i], m->snap + at, m->snap_size[i]); at += m->snap_size[i]; }
            m->unloaded = 0;
            m->inited = 0;
            if (w->started) pe_init_dlls(w);
        }
        return m;
    }
    lower_base(low, name, sizeof(low));
    if (!find_dll_file(w, name, path, sizeof(path))) return NULL;
    if (!strcmp(low, "msi.dll")) g_msi_loaded = 1;
    f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = (uint8_t *)malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    fclose(f);
    m = pe_map(w, b, (size_t)n, low, 1);
    free(b);
    if (m) qw_file_hold(path);                                     /* in use while loaded */
    if (m) {                                                       /* the path it was asked by, else next to the program */
        if (strchr(name, '\\') || strchr(name, ':')) snprintf(m->win, sizeof(m->win), "%s", name);
        else {
            const char *d = w->exe_win[0] ? w->exe_win : "C:\\", *e = strrchr(d, '\\');
            int k = e ? (int)(e - d) + 1 : 0;
            snprintf(m->win, sizeof(m->win), "%.*s%s", k, d, name);
            if (!k) snprintf(m->win, sizeof(m->win), "C:\\%s", name);
        }
    }
    if (m && w->verbose) qw_log(w, "loaded %s at %08x (%u bytes)", m->name, m->base, m->size);
    if (m && w->started) pe_init_dlls(w);
    return m;
}

void pe_free_dll(qwin *w, qmod *m)
{
    if (!m->is_dll || !m->snap || m->pinned || m->unloaded || m->refs <= 0 || --m->refs > 0) return;
    if (m->entry && m->inited) {
        uint32_t r = qw_call(w, m->base + m->entry, 3, m->base, 0 /* DLL_PROCESS_DETACH */, 0, 0);
        if (w->verbose) qw_log(w, "DllMain(%s, PROCESS_DETACH) = %u", m->name, r);
    }
    m->unloaded = 1;
}

void pe_init_dlls(qwin *w)
{
    int i;
    for (i = 0; i < w->ninit; i++) {
        qmod *m = &w->mod[w->init_order[i]];
        if (m->inited) continue;
        m->inited = 1;
        if (m->entry) {
            uint32_t r = qw_call(w, m->base + m->entry, 3, m->base, 1 /* DLL_PROCESS_ATTACH */, 0, 0);
            if (w->verbose) qw_log(w, "DllMain(%s, PROCESS_ATTACH) = %u", m->name, r);
        }
        {   /* WIC from ReactOS/Wine finds its codecs in the registry: they register once
               (D3DX loads it directly, not through CoCreateInstance) */
            extern void qw_ros_register_loaded(qwin *w, const char *dll);
            if (!strcasecmp(m->name, "windowscodecs.dll")) qw_ros_register_loaded(w, m->name);
        }
    }
}

/* A thread that starts or ends tells the DLLs that were attached to the process, as on Windows:
   Mono's garbage collector (Boehm GC) registers every thread that may run managed code there. */
void pe_thread_dlls(qwin *w, uint32_t reason)
{
    static int off = -1;
    int i;
    if (off < 0) off = getenv("QRX_NO_THREAD_ATTACH") != NULL;
    if (off) return;
    for (i = reason == 2 ? 0 : w->ninit - 1; reason == 2 ? i < w->ninit : i >= 0; i += reason == 2 ? 1 : -1) {
        qmod *m = &w->mod[w->init_order[i]];
        if (!m->inited || !m->entry || m->unloaded || m->no_thread_calls) continue;
        qw_call(w, m->base + m->entry, 3, m->base, reason, 0, 0);
    }
}

/* Static TLS (__declspec(thread), Delphi threadvars): every thread gets a copy of the image's
 * template, found through fs:[2C][index]: an array at TEB+0x1100, apart from the TlsAlloc
 * slots at TEB+0xE10, so the program's index is 0 as on Windows. */
#define PE_TLS_MAX 16
static struct { uint32_t start, size, zero, index; } g_tls[PE_TLS_MAX];
static int g_ntls;
static void pe_tls_block(qwin *w, int i, uint32_t teb)
{
    x86cpu *c = &w->cpu;
    uint32_t mem = qw_alloc(w, g_tls[i].size + g_tls[i].zero + 16u), k;
    if (!mem) return;
    for (k = 0; k < g_tls[i].size; k++) x86_wr8(c, mem + k, x86_rd8(c, g_tls[i].start + k));
    for (k = 0; k < g_tls[i].zero; k++) x86_wr8(c, mem + g_tls[i].size + k, 0);
    x86_wr32(c, teb + 0x1100u + g_tls[i].index * 4u, mem);
}
void qw_tls_new_thread(qwin *w, uint32_t teb)
{
    int i;
    for (i = 0; i < g_ntls; i++) pe_tls_block(w, i, teb);
}
static void pe_tls_add(qwin *w, uint32_t dir, const char *name)
{
    extern uint32_t qw_thread_current_teb(void);
    x86cpu *c = &w->cpu;
    uint32_t start = x86_rd32(c, dir), end = x86_rd32(c, dir + 4), at = x86_rd32(c, dir + 8), cb = x86_rd32(c, dir + 12);
    if (g_ntls >= PE_TLS_MAX || end < start) { qw_log(w, "%s: too much static TLS", name); return; }
    g_tls[g_ntls].start = start; g_tls[g_ntls].size = end - start; g_tls[g_ntls].zero = x86_rd32(c, dir + 16);
    g_tls[g_ntls].index = (uint32_t)g_ntls;          /* the program's own TLS is index 0, as on Windows (UPX relies on it) */
    if (at) x86_wr32(c, at, g_tls[g_ntls].index);
    if (w->started) pe_tls_block(w, g_ntls, qw_thread_current_teb());   /* before that: qw_load, once the TEB exists */
    g_ntls++;
    if (cb && x86_rd32(c, cb)) qw_log(w, "%s: TLS callbacks are not run", name);
}

static qmod *pe_map(qwin *w, const uint8_t *b, size_t n, const char *name, int is_dll)
{
    x86cpu *c = &w->cpu;
    uint32_t pe, nsec, optsz, opt, base, pref, size, hdrsz, i, imp_rva, rel_rva, rel_size;
    qmod *m;
    int idx;
    if (n < 0x40 || b[0] != 'M' || b[1] != 'Z') { qw_log(w, "%s: not an MZ executable", name); return NULL; }
    pe = le32(b + 0x3C);
    if ((uint64_t)pe + 0xF8 > n || memcmp(b + pe, "PE\0\0", 4)) { qw_log(w, "%s: no PE header", name); return NULL; }
    if (le16(b + pe + 4) != 0x14C) { qw_log(w, "%s: not an i386 PE image (machine %04x)", name, le16(b + pe + 4)); return NULL; }
    if (w->nmod >= QW_MAXMOD) { qw_log(w, "%s: too many modules", name); return NULL; }
    nsec = le16(b + pe + 6);
    optsz = le16(b + pe + 20);
    opt = pe + 24;
    if (le16(b + opt) != 0x10B) { qw_log(w, "%s: not a PE32 image", name); return NULL; }
    pref = le32(b + opt + 28);
    size = le32(b + opt + 56);
    hdrsz = le32(b + opt + 60);
    imp_rva = le32(b + opt + 104);
    rel_rva = le32(b + opt + 136);
    rel_size = le32(b + opt + 140);
    if (!is_dll && le16(b + opt + 68) != 2 && le16(b + opt + 68) != 3) qw_log(w, "note: subsystem %u", le16(b + opt + 68));
    base = pref;
    if (!is_dll) {
        /* program: preferred base; relocate only if it collides with our fixed areas */
        extern uint32_t qw_hole_lo, qw_hole_hi;
        int in_hole = qw_hole_hi && base >= qw_hole_lo && (uint64_t)base + size <= qw_hole_hi;
        if (!in_hole && (base < 0x00400000u || (uint64_t)base + size > QW_HEAP_BASE)) {
            if (!rel_size) { qw_log(w, "image base %08x unusable and no relocations", base); return NULL; }
            base = QW_DLL_BASE;
            while (!range_free(w, base, size) && base < QW_DLL_LIMIT) base += 0x00100000u;
        }
    } else if (!range_free(w, base, size)) {
        if (!rel_size) { qw_log(w, "%s: preferred base %08x in use and no relocations", name, pref); return NULL; }
        if (!w->dll_next) w->dll_next = QW_DLL_BASE;
        base = w->dll_next;
        while (!range_free(w, base, size)) { base += 0x00100000u; if (base >= QW_DLL_LIMIT) { qw_log(w, "%s: no address space", name); return NULL; } }
    }
    if (!x86_map(c, base, size, 1)) return NULL;
    if (is_dll && base + size > w->dll_next && base >= QW_DLL_BASE) w->dll_next = (base + size + 0xFFFFFu) & ~0xFFFFFu;
    x86_write_mem(c, base, b, hdrsz < n ? hdrsz : (uint32_t)n);
    for (i = 0; i < nsec; i++) {
        const uint8_t *s = b + opt + optsz + i * 40;
        uint32_t vsz = le32(s + 8), va = le32(s + 12), rsz = le32(s + 16), rp = le32(s + 20);
        /* Windows loads the raw data up to the section's size rounded up to SectionAlignment:
           bytes past VirtualSize but inside that page are there (Mad Tracks starts in them) */
        {
            uint32_t al = le32(b + opt + 32), lim = vsz;
            if (al >= 0x200 && !(al & (al - 1))) lim = (vsz + al - 1) & ~(al - 1);
            if (rsz > lim && vsz) rsz = lim;
        }
        if ((uint64_t)rp + rsz > n) rsz = rp < n ? (uint32_t)(n - rp) : 0;
        /* Raw pointer 0 means uninitialised data, whatever the size field says
         * (Watcom-linked programs such as Doom95 fill it in for .bss). */
        if (rsz && rp) x86_write_mem(c, base + va, b + rp, rsz);
    }
    if (base != pref) {
        apply_relocs(w, base, rel_rva, rel_size, base - pref);
        if (w->verbose) qw_log(w, "%s relocated %08x -> %08x", name, pref, base);
    }
    idx = w->nmod++;
    m = &w->mod[idx];
    memset(m, 0, sizeof(*m));
    snprintf(m->name, sizeof(m->name), "%s", name);
    m->base = base; m->size = size; m->is_dll = is_dll;
    m->entry = le32(b + opt + 16);
    m->res_rva = le32(b + opt + 112);
    m->exp_rva = le32(b + opt + 96);
    if (optsz >= 96u + 10u * 8u && le32(b + opt + 96 + 9 * 8)) pe_tls_add(w, base + le32(b + opt + 96 + 9 * 8), name);
    m->exp_size = le32(b + opt + 100);
    /* imports: HLE DLLs bind to host thunks, other DLLs are loaded from the program directory */
    if (imp_rva) {
        uint32_t d;
        for (d = base + imp_rva; ; d += 20) {
            uint32_t ilt = x86_rd32(c, d), nm = x86_rd32(c, d + 12), iat = x86_rd32(c, d + 16), k;
            char dll[64];
            qmod *dm = NULL;
            if (!nm && !iat) break;
            qw_rd_str(w, base + nm, dll, sizeof(dll));
            if (!qw_is_hle_dll(dll)) {
                dm = pe_load_dll(w, dll);
                if (dm) dm->pinned = 1;
                m = &w->mod[idx];                       /* (array is static; keep the pointer obvious) */
                if (!dm) {
                    qw_log(w, "%s imports %s: not found next to the program", name, dll);
                    if (!strncasecmp(dll, "d3dx", 4) || !strncasecmp(dll, "xinput", 6) || !strncasecmp(dll, "d3dcompiler", 11) || !strncasecmp(dll, "x3daudio", 8) || !strncasecmp(dll, "xapofx", 6))
                        qw_log(w, "%s belongs to Microsoft's DirectX runtime: run tools/armithlon/install-directx.sh on the Mac", dll);
                }
            }
            if (!ilt) ilt = iat;
            for (k = 0; ; k++) {
                uint32_t e = x86_rd32(c, base + ilt + k * 4), addr = 0;
                char fn[512];
                if (!e) break;
                if (e & 0x80000000u) snprintf(fn, sizeof(fn), "#%u", e & 0xFFFF);
                else qw_rd_str(w, base + e + 2, fn, sizeof(fn));
                if (dm) addr = pe_export(w, dm, (e & 0x80000000u) ? NULL : fn, e & 0xFFFF);
                if (dm && !(e & 0x80000000u)) addr = wrap_import(w, dll, fn, addr);
                if (!addr) addr = qw_thunk(w, dll, fn);
                x86_wr32(c, base + iat + k * 4, addr);
            }
        }
    }
    if (is_dll && w->started) {                  /* LoadLibrary: keep what a later reload restores */
        uint32_t total = 0, at = 0;
        for (i = 0; i < nsec && m->snap_n < 16; i++) {
            const uint8_t *s = b + opt + optsz + i * 40;
            uint32_t sz = le32(s + 8) ? le32(s + 8) : le32(s + 16);
            if (!(le32(s + 36) & 0x80000000u) || !sz) continue;
            m->snap_va[m->snap_n] = le32(s + 12);
            m->snap_size[m->snap_n++] = sz;
            total += sz;
        }
        m->snap = total ? (uint8_t *)malloc(total) : NULL;
        if (m->snap) for (i = 0; i < (uint32_t)m->snap_n; i++) { x86_read_mem(c, base + m->snap_va[i], m->snap + at, m->snap_size[i]); at += m->snap_size[i]; }
    }
    if (is_dll && w->ninit < QW_MAXMOD) w->init_order[w->ninit++] = idx;   /* after its own imports */
    /* read-only protection is not applied: many old programs write to .rdata-adjacent data */
    return &w->mod[idx];
}

int pe_load(qwin *w, const uint8_t *b, size_t n)
{
    char name[64];
    qmod *m;
    lower_base(name, w->exe_path, sizeof(name));
    {
        char dll[1400];
        const char *sl = strrchr(w->exe_path, '/');
        size_t dl;
        if (!sl) sl = strrchr(w->exe_path, ':');           /* a program in the root of an AmigaDOS volume */
        dl = sl ? (size_t)(sl - w->exe_path) : 0;
        /* Only beside the program: the search also looks in the shared system folders. A program
           named without a path (qrx-win32 FR.exe in its folder) has it beside itself when the
           search finds it without a path too. */
        if (sl) g_native_crt = find_dll_file(w, "msvcrt.dll", dll, sizeof(dll)) && !strncmp(dll, w->exe_path, dl) && dll[dl] == *sl;
        else {
            char cwd[1024];
            size_t L;
            g_native_crt = 0;
            if (find_dll_file(w, "msvcrt.dll", dll, sizeof(dll)) && getcwd(cwd, sizeof(cwd)) && (L = strlen(cwd)) && !strncmp(dll, cwd, L)) {
                if (dll[L] == '/') g_native_crt = !strchr(dll + L + 1, '/');
                else if (cwd[L - 1] == ':' || cwd[L - 1] == '/') g_native_crt = !strchr(dll + L, '/');
            }
        }
        if (g_native_crt) qw_log(w, "running on the program's own MSVCRT.DLL");
        if (g_native_oleaut < 0) { native_oleaut_for(b, (size_t)n); if (g_native_oleaut > 0) qw_log(w, "Visual Basic program: OLE Automation from ReactOS"); }
    }
    m = pe_map(w, b, n, name, 0);
    if (!m) return 0;
    w->image_base = m->base;
    w->image_size = m->size;
    w->entry = m->entry;
    w->res_rva = m->res_rva;
    return 1;
}

/* ---------------------------------------------------------------- resources */
static int name_match(qwin *w, uint32_t dir_base, uint32_t ent, uint32_t name)
{
    x86cpu *c = &w->cpu;
    uint32_t id = x86_rd32(c, ent);
    if (name >= 0x10000u && x86_rd16(c, name) == '#') {    /* "#1024" is resource number 1024 */
        uint32_t n = 0, at = name + 2;
        uint16_t ch;
        while ((ch = x86_rd16(c, at)) >= '0' && ch <= '9') { n = n * 10u + (uint32_t)(ch - '0'); at += 2; }
        name = n;
    }
    if (name < 0x10000u) return !(id & 0x80000000u) && (id & 0xFFFF) == name;
    if (!(id & 0x80000000u)) return 0;
    {
        uint32_t s = dir_base + (id & 0x7FFFFFFFu);
        uint16_t len = x86_rd16(c, s), i;
        wchar16 want[64];
        int wl = qw_rd_wstr(w, name, want, 64);
        if (wl != len) return 0;
        for (i = 0; i < len; i++) {
            wchar16 a = x86_rd16(c, s + 2 + i * 2), b = want[i];
            if (a >= 'a' && a <= 'z') a = (wchar16)(a - 32);
            if (b >= 'a' && b <= 'z') b = (wchar16)(b - 32);
            if (a != b) return 0;
        }
        return 1;
    }
}

static uint32_t find_entry(qwin *w, uint32_t root, uint32_t dir, uint32_t name)
{
    x86cpu *c = &w->cpu;
    uint32_t nn = x86_rd16(c, dir + 12), ni = x86_rd16(c, dir + 14), i;
    for (i = 0; i < nn + ni; i++) {
        uint32_t e = dir + 16 + i * 8;
        if (name_match(w, root, e, name)) return x86_rd32(c, e + 4);
    }
    return 0xFFFFFFFFu;
}

int res_find(qwin *w, uint32_t type, uint32_t name, uint32_t *data, uint32_t *size)
{
    return res_find_in(w, w->image_base, type, name, data, size);
}

/* hmod: module handle (base); 0 or unknown -> the program itself */
int res_find_in(qwin *w, uint32_t hmod, uint32_t type, uint32_t name, uint32_t *data, uint32_t *size)
{
    x86cpu *c = &w->cpu;
    uint32_t root, t, nmd, ld, nn, i, best = 0xFFFFFFFFu, pick, mbase = w->image_base, mres = w->res_rva;
    int bestscore = -1;
    qmod *m = hmod ? pe_find_module(w, hmod) : NULL;
    if (m) { mbase = m->base; mres = m->res_rva; }
    if (!mres) return 0;
    root = mbase + mres;
    t = find_entry(w, root, root, type);
    if (t == 0xFFFFFFFFu || !(t & 0x80000000u)) return 0;
    nmd = find_entry(w, root, root + (t & 0x7FFFFFFFu), name);
    if (nmd == 0xFFFFFFFFu || !(nmd & 0x80000000u)) return 0;
    ld = root + (nmd & 0x7FFFFFFFu);
    nn = (uint32_t)x86_rd16(c, ld + 12) + x86_rd16(c, ld + 14);
    for (i = 0; i < nn; i++) {     /* language: exact > same primary > English > neutral > first */
        uint32_t e = ld + 16 + i * 8, lang = x86_rd32(c, e) & 0xFFFF;
        int sc = lang == w->lang ? 5 : (lang & 0x3FF) == (w->lang & 0x3FFu) ? 4 : lang == 0x409 ? 3 : (lang & 0x3FF) == 9 ? 2 : lang == 0 ? 1 : 0;
        if (sc > bestscore) { bestscore = sc; best = x86_rd32(c, e + 4); }
    }
    if (best == 0xFFFFFFFFu || (best & 0x80000000u)) return 0;
    pick = root + best;
    *data = mbase + x86_rd32(c, pick);
    *size = x86_rd32(c, pick + 4);
    return 1;
}

/* EnumResourceNames(module, type, callback, lparam): the callback gets each name of the type, an
   ID or a string (wide or ANSI copy, as the caller asked); it stops when the callback returns 0.
   The type is an ID, "#nnn", or a wide string (an ANSI caller converts first). Wine's DLL
   registration finds its "WINE_REGISTRY" scripts this way. */
uint32_t qw_enum_res_names(qwin *w, uint32_t hmod, uint32_t type, uint32_t cb_type, uint32_t proc, uint32_t lp, int wide)
{
    x86cpu *c = &w->cpu;
    uint32_t root, t, dir, nn, i, mbase = w->image_base, mres = w->res_rva, n = 0;
    qmod *m = hmod ? pe_find_module(w, hmod) : NULL;
    if (m) { mbase = m->base; mres = m->res_rva; }
    if (!mres || !proc) return 0;
    root = mbase + mres;
    t = find_entry(w, root, root, type);
    if (t == 0xFFFFFFFFu || !(t & 0x80000000u)) return 0;
    dir = root + (t & 0x7FFFFFFFu);
    nn = (uint32_t)x86_rd16(c, dir + 12) + x86_rd16(c, dir + 14);
    for (i = 0; i < nn; i++) {
        uint32_t id = x86_rd32(c, dir + 16 + i * 8), name = id & 0xFFFF, buf = 0, r;
        if (id & 0x80000000u) {
            uint32_t sp = root + (id & 0x7FFFFFFFu), len = x86_rd16(c, sp), k;
            buf = qw_alloc(w, (len + 1) * 2);
            for (k = 0; k < len; k++) { uint16_t ch = x86_rd16(c, sp + 2 + k * 2); if (wide) x86_wr16(c, buf + k * 2, ch); else x86_wr8(c, buf + k, (uint8_t)(ch < 256 ? ch : '?')); }
            if (wide) x86_wr16(c, buf + len * 2, 0); else x86_wr8(c, buf + len, 0);
            name = buf;
        }
        r = qw_call(w, proc, 4, hmod ? hmod : mbase, cb_type, name, lp);
        if (buf) qw_free(w, buf);
        n++;
        if (!r) break;
    }
    return n ? 1 : 0;
}

int res_find_id(qwin *w, int type, int id, uint32_t *data, uint32_t *size)
{
    return res_find(w, (uint32_t)type, (uint32_t)id, data, size);
}
