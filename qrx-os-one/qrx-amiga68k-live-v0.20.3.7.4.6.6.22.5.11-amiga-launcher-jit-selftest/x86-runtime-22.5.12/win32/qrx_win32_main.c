/* QRX OS One 22.5.12 - qrx-win32: run 32-bit Windows GUI programs (PE/i386).
 *   qrx-win32 [-s SCRIPT] [-o OUTDIR] [-l LANGID] [-v] [-T] PROGRAM.EXE [ARGS...]
 * Without -s on AROS the program opens real windows (Intuition/RTG backend);
 * with -s (or on a host build) the headless backend runs the test script. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include "../core/qrx_bigstack.h"
#include "qrxwin.h"
#ifdef __AROS__
#include <proto/dos.h>
#include <proto/exec.h>
#include <dos/dosextens.h>
#endif

static qwin g_w;

#include <unistd.h>
#include <ctype.h>
static void usage(void)
{
    fprintf(stderr, "usage: qrx-win32 [-s SCRIPT] [-o OUTDIR] [-l LANGID] [-L LOGFILE] [-e VAR=VALUE] [-G FILE N] [-v] [-T] (--lnk FILE.lnk | PROGRAM.EXE) [ARGS...]\n"
                    "  Runs a 32-bit Windows GUI program with the QRX Win32 HLE subsystem.\n"
                    "  No Windows/ReactOS DLLs are used; x86 code runs in the qrx86core interpreter.\n");
}

/* Started by another Windows program: everything is in the file it wrote (see compat.c). */
static char g_status[80];
/* A child that reports its exit code also reports each thread's ("<file>.x.t<index>"): its parent
   may wait on one of them through DuplicateHandle (msiexec -Embedding hands the custom action
   thread to the msi.dll that started it). */
void qw_thread_report_exit(int idx, uint32_t code)
{
    char t[100];
    FILE *f;
    if (!g_status[0]) return;
    snprintf(t, sizeof(t), "%s.t%d", g_status, idx);
    if ((f = fopen(t, "w"))) { fprintf(f, "%u\n", (unsigned)code); fclose(f); }
}
static char g_cmdline[1100];
static int read_child_file(qwin *w, const char *file, char **argv)
{
    static char host[1200];
    char root[1024], cwd[512], log[600], num[32];
    int report = 0;
    FILE *f = fopen(file, "r");
#define LINE(buf) do { if (!fgets(buf, sizeof(buf), f)) { fclose(f); return 0; } buf[strcspn(buf, "\r\n")] = 0; } while (0)
    if (!f) return 0;
    LINE(host); LINE(w->exe_win); LINE(root); LINE(cwd); LINE(g_cmdline); LINE(log);
    LINE(num); w->windowed = atoi(num);
    LINE(num); w->verbose = atoi(num);
    LINE(num); report = atoi(num);
#undef LINE
    fclose(f);
    if (log[0]) {
        FILE *lf = fopen(log, "w");
        if (lf) { w->log = lf; snprintf(w->log_path, sizeof(w->log_path), "%s", log); }
    }
    qw_fs_inherit(root, cwd);
    if (report) snprintf(g_status, sizeof(g_status), "%s.x", file);
    remove(file);
    argv[0] = host;
    return 1;
}

static int run_main(int argc, char **argv)
{
    qwin *w = &g_w;
    const char *script = NULL;
    int i = 1, rc, chdir_exe = 0;
    uint64_t t0;
    char *child_argv[2] = { NULL, NULL };
    const char *lnk_path = NULL;
    static char lnk_argv[64 + 1][600];
    char *lnk_av[66];
    memset(w, 0, sizeof(*w));
    /* As on Windows: a program that asks for the display gets it. Alt+Enter toggles at any
     * time; SetEnv QRX_WIN_MODE window starts in a window. */
    w->windowed = getenv("QRX_WIN_MODE") && !strcmp(getenv("QRX_WIN_MODE"), "window");
    w->no_vsync = getenv("QRX_WIN_NOVSYNC") != NULL;
    qrx_syslocale_get(&qw_sysloc);   /* the language and region of QRX Settings (Sys/locale.prefs) */
    w->lang = getenv("QRX_LANG") ? (uint16_t)strtoul(getenv("QRX_LANG"), NULL, 0) : qw_sysloc.lcid;   /* -l, for started programs too */
    w->log = stderr;
    snprintf(w->outdir, sizeof(w->outdir), ".");
    while (i < argc && argv[i][0] == '-') {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) script = argv[++i];
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) snprintf(w->outdir, sizeof(w->outdir), "%s", argv[++i]);
        else if (!strcmp(argv[i], "-l") && i + 1 < argc) w->lang = (uint16_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "-v")) w->verbose = 1;
        else if (!strcmp(argv[i], "-vv")) w->verbose = 2;
        else if (!strcmp(argv[i], "-L") && i + 1 < argc) { FILE *lf = fopen(argv[++i], "w"); if (lf) { w->log = lf; snprintf(w->log_path, sizeof(w->log_path), "%s", argv[i]); } }
        else if (!strcmp(argv[i], "-P") && i + 1 < argc) {
            if (!read_child_file(w, argv[i + 1], child_argv)) return 2;
            if (getenv("QRX_CHILD_TRACE")) w->trace = 1;        /* -T for started programs */
            argv = child_argv; argc = 1; i = -1;
            break;
        }
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) { char kv[300], *eq; snprintf(kv, sizeof(kv), "%s", argv[++i]); eq = strchr(kv, '='); if (eq) { *eq = 0; qw_env_set(kv, eq + 1); } }
        else if (!strcmp(argv[i], "-G") && i + 2 < argc) { snprintf(w->grab_path, sizeof(w->grab_path), "%s", argv[i + 1]); w->grab_at = atoi(argv[i + 2]); i += 2; }
        else if (!strcmp(argv[i], "-T")) w->trace = 1;
        else if (!strcmp(argv[i], "--lnk") && i + 1 < argc) { lnk_path = argv[++i]; }
        else if (!strcmp(argv[i], "--chdir")) chdir_exe = 1;
        else if (!strcmp(argv[i], "--fullscreen")) w->windowed = 0;
        else if (!strcmp(argv[i], "--window")) w->windowed = 1;
        else { usage(); return 2; }
        i++;
    }
    if (i < 0) i = 0;
    if (lnk_path) {
        /* start the program a .lnk points at: its target (a C:\\ path), arguments and working folder.
         * C: is the install tree in QRX_WIN_DRIVE_C; a PE32+ target is handed to qrx-win64. */
        char target[600] = "", args[600] = "", wdir[600] = "", host[1200];
        const char *cdir = getenv("QRX_WIN_DRIVE_C");
        FILE *pf; unsigned char mz[2]; long pe; unsigned short magic = 0; int n, q;
        char *p; size_t hl; const char *self = argv[0];
        if (!qw_lnk_read(lnk_path, target, args, wdir, sizeof(target))) { fprintf(stderr, "qrx-win32: cannot read link %s\n", lnk_path); return 2; }
#if defined(__AROS__) || defined(__m68k64__)
        /* QRX OS One: drive C: of installed programs is SYS:Home/Windows (the QRX start menu's
           "Windows Software" lists its Start Menu folders); the rest of qrx-win32 sees it too */
        if (!cdir || !*cdir) { cdir = "SYS:Home/Windows"; setenv("QRX_WIN_DRIVE_C", cdir, 1); }
#endif
        if (!cdir || !*cdir) { fprintf(stderr, "qrx-win32: --lnk needs QRX_WIN_DRIVE_C (drive C:)\n"); return 2; }
        /* C:\a\b\x.exe -> <cdir>/a/b/x.exe */
        { const char *t = target; if ((t[0] && t[1] == ':')) t += 2; while (*t == '\\' || *t == '/') t++;
          hl = (size_t)snprintf(host, sizeof host, "%s/%s", cdir, t);
          for (p = host; *p; p++) if (*p == '\\') *p = '/'; (void)hl; }
        pf = fopen(host, "rb");
        if (pf) { if (fread(mz, 1, 2, pf) == 2 && mz[0] == 'M' && mz[1] == 'Z') { fseek(pf, 0x3C, SEEK_SET);
            { unsigned char b4[4]; if (fread(b4, 1, 4, pf) == 4) { pe = b4[0] | (b4[1] << 8) | (b4[2] << 16) | ((long)b4[3] << 24);
              fseek(pf, pe + 24, SEEK_SET); { unsigned char m2[2]; if (fread(m2, 1, 2, pf) == 2) magic = (unsigned short)(m2[0] | (m2[1] << 8)); } } } }
          fclose(pf); }
        else { fprintf(stderr, "qrx-win32: link target not found: %s (%s)\n", target, host); return 2; }
        /* build argv: host target, then the arguments split on spaces (double quotes group) */
        snprintf(lnk_argv[0], sizeof lnk_argv[0], "%s", host); lnk_av[0] = lnk_argv[0]; n = 1;
        { const char *a = args; while (*a && n < 65) { char *o = lnk_argv[n]; size_t k = 0; int inq = 0;
            while (*a == ' ' || *a == '\t') a++; if (!*a) break;
            while (*a && (inq || (*a != ' ' && *a != '\t'))) { if (*a == '"') { inq = !inq; a++; continue; } if (k + 1 < 600) o[k++] = *a; a++; }
            o[k] = 0; lnk_av[n] = o; n++; } }
        lnk_av[n] = NULL; argv = lnk_av; argc = n; i = 0;
        if (wdir[0]) { const char *t = wdir; char hd[1200], *pp; if (t[0] && t[1] == ':') t += 2; while (*t == '\\' || *t == '/') t++;
            snprintf(hd, sizeof hd, "%s/%s", cdir, t); for (pp = hd; *pp; pp++) if (*pp == '\\') *pp = '/'; chdir(hd); }
        if (magic == 0x20B) {                       /* PE32+: qrx-win64 PROGRAM ARGS (the resolved target) */
            static char sib[1200]; static char *ev[68]; char *w32; int e;
            snprintf(sib, sizeof sib, "%s", self);
            if ((w32 = strstr(sib, "win32"))) memcpy(w32, "win64", 5);
            else snprintf(sib, sizeof sib, "qrx-win64");
            ev[0] = sib; for (e = 0; e < n && e < 66; e++) ev[e + 1] = lnk_av[e]; ev[e + 1] = NULL;
            execvp(sib, ev); ev[0] = (char *)"qrx-win64"; execvp("qrx-win64", ev);
            fprintf(stderr, "qrx-win32: cannot run qrx-win64 for %s\n", target); return 2;
        }
        (void)q;
    }
    if (i >= argc) { usage(); return 2; }
#if defined(__AROS__) || defined(__m68k64__)
    /* An installer started from anywhere (a download folder, a CD) installs into QRX OS One's
       drive C:, SYS:Home/Windows, whose Start Menu folders the QRX start menu lists. A program
       below a C:-like layout or a portable one keeps its own folder as before. */
    if (!getenv("QRX_WIN_DRIVE_C") || !*getenv("QRX_WIN_DRIVE_C")) {
        const char *b = argv[i], *q;
        char low[256]; size_t k;
        for (q = b; *q; q++) if (*q == '/' || *q == ':' || *q == '\\') b = q + 1;
        for (k = 0; b[k] && k < sizeof low - 1; k++) low[k] = (char)tolower((unsigned char)b[k]);
        low[k] = 0;
        if (k > 4 && !strcmp(low + k - 4, ".exe") &&
            (!strncmp(low, "setup", 5) || !strncmp(low, "install", 7) || strstr(low, "setup.exe") || strstr(low, "install")) &&
            !strstr(low, "uninst"))
            setenv("QRX_WIN_DRIVE_C", "SYS:Home/Windows", 1);
    }
#endif
#ifdef __AROS__
    /* Started from a file manager: a Windows program's current directory is its own. */
    if (chdir_exe) {
        char dir[512];
        BPTR lock;
        snprintf(dir, sizeof(dir), "%s", argv[i]);
        *PathPart((STRPTR)dir) = 0;
        lock = Lock((STRPTR)dir, ACCESS_READ);
        if (lock) CurrentDir(lock);                 /* kept for the life of the process */
    }
#endif
    if(getenv("QRX_WIN_FRAME_MARKERS")){
        const char *first=getenv("QRX_WIN_FRAME_START"),*last=getenv("QRX_WIN_FRAME_END");
        char *aend,*bend;unsigned long a,b;
        if(!first||!last){fprintf(stderr,"frame markers require start/end frame numbers\n");return 2;}
        a=strtoul(first,&aend,10);b=strtoul(last,&bend,10);
        if(*aend||*bend||!a||a>=b||b>0x7fffffffu){fprintf(stderr,"invalid frame marker interval\n");return 2;}
        w->bench_frame_start=(unsigned)a;w->bench_frame_end=(unsigned)b;
        snprintf(w->bench_marker_dir,sizeof w->bench_marker_dir,"%s",getenv("QRX_WIN_FRAME_MARKERS"));
    }

#if defined(__AROS__) && !defined(QRX_NO_AROS_BACKEND)
    w->be = script ? &qw_headless : &qw_aros;
#else
    w->be = &qw_headless;
#endif
    if (getenv("QRX86_JIT") && strcmp(getenv("QRX86_JIT"), "off") &&
        strcmp(getenv("QRX86_JIT"), "experimental")) {
        fprintf(stderr,"qrx-win32: QRX86_JIT must be off or experimental\n");return 2;
    }
    /* A program started by another one (-P) has no script of its own, and the headless backend
     * ends at its first wait without one: the InstallShield engine an installer starts quit at
     * once. QRX_CHILD_SCRIPT gives it one: "path" for every started program, or
     * "part=path[;part=path]" for those whose file name holds that part (any case). */
    {
        static char cs[512];
        const char *e = getenv("QRX_CHILD_SCRIPT");
        if (child_argv[0] && !script && e && *e) {
            char list[1024], *tok, *save = NULL;
            snprintf(list, sizeof(list), "%s", e);
            for (tok = strtok_r(list, ";", &save); tok; tok = strtok_r(NULL, ";", &save)) {
                char *eq = strchr(tok, '=');
                if (!eq) { snprintf(cs, sizeof(cs), "%s", tok); script = cs; break; }
                *eq = 0;
                {   char lo[512], part[128]; size_t k;
                    snprintf(lo, sizeof(lo), "%s", argv[i]); snprintf(part, sizeof(part), "%s", tok);
                    for (k = 0; lo[k]; k++) lo[k] = (char)tolower((unsigned char)lo[k]);
                    for (k = 0; part[k]; k++) part[k] = (char)tolower((unsigned char)part[k]);
                    if (strstr(lo, part)) { snprintf(cs, sizeof(cs), "%s", eq + 1); script = cs; break; }
                }
            }
        }
    }
    if (script && !headless_set_script(w, script)) { fprintf(stderr, "qrx-win32: cannot open script %s\n", script); return 2; }
    if (!w->be->init(w)) { fprintf(stderr, "qrx-win32: backend %s unavailable\n", w->be->name); return 20; }
    {   /* 2: a DOS self-extractor that has unpacked itself, nothing more to run */
        extern const char *qw_cmdline_override;
        int r;
        qw_cmdline_override = g_cmdline;
        r = qw_load(w, argv[i], argc - i, argv + i);
        if (!r) return 127;
        if (r == 2) return 0;
    }
    if (g_cmdline[0]) a2w(w->cmdline, g_cmdline, 512);
    if (getenv("QRX_WIN_BUDGET")) w->cpu.budget = strtoull(getenv("QRX_WIN_BUDGET"), NULL, 0);   /* profiling: stop after N instructions */
    if (getenv("QRX86_JIT") && strcmp(getenv("QRX86_JIT"), "off")) {
        unsigned profile = 0;
        const char *p = getenv("QRX86_JIT_CPU");
        if (p && strcmp(p,"auto")) {
            char *end; unsigned long n = strtoul(p,&end,0);
            profile = (end==p || *end || (n!=0 && n!=20 && n!=30 && n!=40 && n!=60)) ? 99u : (unsigned)n;
        }
        if (strcmp(getenv("QRX86_JIT"), "experimental")) {
            fprintf(stderr, "qrx-win32: QRX86_JIT must be off or experimental\n"); return 2;
        }
        fprintf(stderr, "qrx-win32: experimental m68k JIT %s (default remains interpreter)\n",
                x86_jit_enable(&w->cpu, profile, getenv("QRX86_JIT_TIMING") != NULL) ? "enabled" : "unavailable; interpreter fallback");
    }
    t0 = w->be->now(w);
    rc = qw_run(w);
    if (getenv("QRX_WIN_STATS")) {      /* backend clock: real time on AROS, virtual time headless */
        uint64_t ms = w->be->now(w) - t0, n = x86_icount(&w->cpu);
        char m[200];
        snprintf(m, sizeof(m), "%llu guest instructions in %llu ms (%llu per second), %d DirectDraw frames, %u HLE imports, %llu API transitions",
                 (unsigned long long)n, (unsigned long long)ms, (unsigned long long)(ms ? n * 1000u / ms : 0), w->frames, w->nthunk, (unsigned long long)w->api_calls);
        fprintf(stderr, "qrx-win32: %s\n", m);
        qw_log(w, "%s", m);
    }
#ifdef QRX_EXEC_PROFILE
    qw_log(w, "PROFILE diagnostic-only: timings include instrumentation; API time is inclusive; PC groups sampled every1024 dispatches, collisions=%u", w->cpu.prof_pc_collisions);
    for (i=0;i<512;i++) if(w->cpu.prof_ops[i])
        qw_log(w,"PROFILE opcode=%03x dispatches=%u",i,w->cpu.prof_ops[i]);
    for(i=0;i<512;i++)for(unsigned g=0;g<16;g++)if(w->cpu.prof_operands[i][g])
        qw_log(w,"PROFILE operand=%03x type=%s group=%u dispatches=%u",i,g<8?"reg":"mem",g&7,w->cpu.prof_operands[i][g]);
    for (i=0;i<4096;i++) if(w->cpu.prof_pc_hits[i])
        qw_log(w,"PROFILE pc=%08x samples=%u",w->cpu.prof_pc[i],w->cpu.prof_pc_hits[i]);
    for (i=0;i<(int)w->nthunk;i++) if(w->prof_api_hits[i])
        qw_log(w,"PROFILE api=%s calls=%u inclusive_ms=%llu",w->thunk_name[i],w->prof_api_hits[i],(unsigned long long)w->prof_api_ms[i]);
#endif
    if (w->cpu.jit) {
        x86jit_stats s; x86_jit_snapshot(&w->cpu, &s);
        qw_log(w,"QRX86-JIT-FEATURES mask=%u max_ops=%u code_cap=%u (memory=1 write_continue=2 flag_liveness=4 keep_positive=8 compact_deopt=16 memory_cmp=32 compiled_loads=64 enabled_loads=128 carry_chain=256 persist_cc=512 loop_batch=1024 page_cache=2048 gp_cache=4096 range_cache=8192 loops_only=16384 native_imul=32768 hoist_alias=65536 immediate_alu=131072 compiled_backedges=262144 backedge_only=524288 cf_liveness=1048576 loop_carry=2097152)",s.features,s.max_ops,s.code_cap);
        char line[768];
        snprintf(line, sizeof(line), "QRX86-JIT profile=680%u native_blocks=%llu native_insns=%llu fallback=%llu compile=%llu hits=%llu misses=%llu invalidations=%llu evictions=%llu code_bytes=%llu live_code_bytes=%llu peak_code_bytes=%llu compile_ticks=%llu native_ticks=%llu interpreter_ticks=%llu ticks_per_second=%lu timing=%d cache_profile=%d clock_invalid=%llu\n",
            s.profile, (unsigned long long)s.native_blocks, (unsigned long long)s.native_instructions,
            (unsigned long long)s.fallback_instructions, (unsigned long long)s.compilations,
            (unsigned long long)s.hits, (unsigned long long)s.misses, (unsigned long long)s.invalidations,
            (unsigned long long)s.evictions, (unsigned long long)s.code_bytes,
            (unsigned long long)s.live_code_bytes, (unsigned long long)s.peak_code_bytes,
            (unsigned long long)s.compile_ticks, (unsigned long long)s.native_ticks,
            (unsigned long long)s.interpreter_ticks, (unsigned long)CLOCKS_PER_SEC, s.timing,s.cache_profile,(unsigned long long)s.clock_invalid);
        fputs(line,stderr); qw_log(w,"%s",line);
#ifdef QRX_JIT_PROFILE_DEOPT
        qw_log(w,"QRX86-DEOPT total=%u zero=%u partial=%u",s.deopts,s.zero_deopts,s.deopts-s.zero_deopts);
#endif
        x86_jit_disable(&w->cpu);
    }
    if (w->be->shutdown) w->be->shutdown(w);
    if (w->expect_ok || w->expect_fail) printf("QRXWIN-RESULT expect_ok=%d expect_fail=%d exit=%d\n", w->expect_ok, w->expect_fail, rc);
    if (w->expect_fail) return 1;
    return rc;
}

static int real_main(int argc, char **argv)
{
#ifdef __AROS__
    /* No "insert volume" requesters: a Windows program looks for DLLs in several places
       (APPS:windows_system among them), and a missing volume must be a failed lookup, not a
       wait for an answer nobody gives (headless, or the program's own full-screen window). */
    struct Process *me = (struct Process *)FindTask(NULL);
    APTR old_window = me->pr_WindowPtr;
    me->pr_WindowPtr = (APTR)-1;
#endif
    int rc = run_main(argc, argv);
#ifdef __AROS__
    me->pr_WindowPtr = old_window;
#endif
    if (g_status[0]) {
        FILE *f = fopen(g_status, "w");
        if (f) { fprintf(f, "%u\n", (unsigned)rc); fclose(f); }
    }
    return rc;
}

QRX_BIGSTACK_MAIN(real_main)
