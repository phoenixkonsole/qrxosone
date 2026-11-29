/*
 * PawHub's git: entry point, global options, the repository cache, output and helpers.
 *
 * GitHub Desktop runs "git <args>" (through dugite) and parses what git prints. gp_git() takes the
 * same argv and prints the same output, implemented on libgit2 in this process: no git program,
 * no fork (AROS has none), no shell. Global options handled here: -c key=value, -C dir,
 * --no-pager, --no-optional-locks, --literal-pathspecs, --glob-pathspecs, -P, --no-replace-objects.
 *
 * Speed: opened repositories are kept (four, least recently used first out); libgit2 then keeps
 * its object cache and pack indexes between Desktop's many small commands. Commands on one
 * repository run one after the other (a git_repository is not to be shared between threads).
 */
#include "gp.h"
#include <errno.h>
#include <stdarg.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>

static char g_home[1024];

typedef struct { gp_fn fn; const char *name; } gp_entry;
static const gp_entry cmds[] = {
    { gp_cmd_status, "status" }, { gp_cmd_log, "log" }, { gp_cmd_rev_list, "rev-list" },
    { gp_cmd_rev_parse, "rev-parse" }, { gp_cmd_diff, "diff" }, { gp_cmd_diff_index, "diff-index" },
    { gp_cmd_diff_tree, "diff-tree" }, { gp_cmd_show, "show" }, { gp_cmd_cat_file, "cat-file" },
    { gp_cmd_for_each_ref, "for-each-ref" }, { gp_cmd_config, "config" }, { gp_cmd_add, "add" },
    { gp_cmd_update_index, "update-index" }, { gp_cmd_reset, "reset" }, { gp_cmd_commit, "commit" },
    { gp_cmd_branch, "branch" }, { gp_cmd_checkout, "checkout" }, { gp_cmd_init, "init" },
    { gp_cmd_remote, "remote" }, { gp_cmd_symbolic_ref, "symbolic-ref" }, { gp_cmd_update_ref, "update-ref" },
    { gp_cmd_fetch, "fetch" }, { gp_cmd_push, "push" }, { gp_cmd_pull, "pull" }, { gp_cmd_clone, "clone" },
    { gp_cmd_ls_remote, "ls-remote" }, { gp_cmd_merge_base, "merge-base" }, { gp_cmd_tag, "tag" },
    { gp_cmd_stash, "stash" }, { gp_cmd_ls_files, "ls-files" }, { gp_cmd_ls_tree, "ls-tree" },
    { gp_cmd_check_ignore, "check-ignore" }, { gp_cmd_check_attr, "check-attr" },
    { gp_cmd_hash_object, "hash-object" }, { gp_cmd_apply, "apply" }, { gp_cmd_checkout_index, "checkout-index" },
    { gp_cmd_rm, "rm" }, { gp_cmd_reflog, "reflog" }, { gp_cmd_var, "var" }, { gp_cmd_version, "version" },
    { gp_cmd_version, "--version" }, { gp_cmd_merge, "merge" }, { gp_cmd_cherry_pick, "cherry-pick" },
    { gp_cmd_revert, "revert" }, { gp_cmd_count_objects, "count-objects" }, { gp_cmd_describe, "describe" },
    { gp_cmd_name_rev, "name-rev" }, { gp_cmd_submodule, "submodule" }, { gp_cmd_worktree, "worktree" },
    { gp_cmd_lfs, "lfs" }, { gp_cmd_credential, "credential" }, { gp_cmd_merge_tree, "merge-tree" },
    { gp_cmd_interpret_trailers, "interpret-trailers" }, { gp_cmd_rebase, "rebase" },
    { gp_cmd_format_patch, "format-patch" }, { gp_cmd_show_ref, "show-ref" }, { gp_cmd_commit_tree, "commit-tree" },
    { gp_cmd_hook, "hook" },
    { NULL, NULL }
};

/* ---------------------------------------------------------------- repository cache -------- */
#define NREPO 4
typedef struct {
    char path[1024];          /* the directory the repository was found from (cwd) */
    git_repository *repo;
    pthread_mutex_t mu;
    uint64_t used;
    int busy;
} rslot;
static rslot r_cache[NREPO];
static pthread_mutex_t r_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t r_cv = PTHREAD_COND_INITIALIZER;
static uint64_t r_clock;

/* takes the slot of cwd (waits while another command uses it); NULL: no free slot, open privately */
static rslot *slot_take(const char *cwd)
{
    pthread_mutex_lock(&r_mu);
    for (;;) {
        rslot *hit = NULL, *victim = NULL;
        for (int i = 0; i < NREPO; i++) {
            rslot *s = &r_cache[i];
            if (s->path[0] && !strcmp(s->path, cwd)) { hit = s; break; }
            if (!s->busy && (!victim || s->used < victim->used)) victim = s;
        }
        if (hit) {
            if (hit->busy) { pthread_cond_wait(&r_cv, &r_mu); continue; }
            hit->busy = 1; hit->used = ++r_clock;
            pthread_mutex_unlock(&r_mu);
            return hit;
        }
        if (!victim) { pthread_mutex_unlock(&r_mu); return NULL; }
        if (victim->repo) { git_repository_free(victim->repo); victim->repo = NULL; }
        snprintf(victim->path, sizeof victim->path, "%s", cwd);
        victim->busy = 1; victim->used = ++r_clock;
        pthread_mutex_unlock(&r_mu);
        return victim;
    }
}

static void slot_give(rslot *s, int drop)
{
    pthread_mutex_lock(&r_mu);
    if (drop && s->repo) { git_repository_free(s->repo); s->repo = NULL; s->path[0] = 0; }
    s->busy = 0;
    pthread_cond_broadcast(&r_cv);
    pthread_mutex_unlock(&r_mu);
}

/* forget every cached repository below path (after init, clone, a removed .git) */
static void cache_forget(const char *path)
{
    size_t l = strlen(path);
    pthread_mutex_lock(&r_mu);
    for (int i = 0; i < NREPO; i++) {
        rslot *s = &r_cache[i];
        if (!s->busy && s->path[0] && !strncmp(s->path, path, l)) {
            if (s->repo) git_repository_free(s->repo);
            s->repo = NULL; s->path[0] = 0;
        }
    }
    pthread_mutex_unlock(&r_mu);
}

/* ---------------------------------------------------------------- output ------------------ */
void gp_write(gp_ctx *c, const char *d, size_t n) { if (n) c->out->write(c->out, 1, d, n); }
void gp_puts(gp_ctx *c, const char *s) { gp_write(c, s, strlen(s)); }
int gp_cancelled(gp_ctx *c) { return c->out->cancel && *c->out->cancel; }

static void vout(gp_ctx *c, int fd, const char *pre, const char *fmt, va_list ap)
{
    char small[1024];
    va_list aq;
    va_copy(aq, ap);
    int n = vsnprintf(small, sizeof small, fmt, ap);
    if (n < 0) { va_end(aq); return; }
    if ((size_t)n < sizeof small) {
        if (pre) c->out->write(c->out, fd, pre, strlen(pre));
        c->out->write(c->out, fd, small, (size_t)n);
    } else {
        char *big = malloc((size_t)n + 1);
        if (big) {
            vsnprintf(big, (size_t)n + 1, fmt, aq);
            if (pre) c->out->write(c->out, fd, pre, strlen(pre));
            c->out->write(c->out, fd, big, (size_t)n);
            free(big);
        }
    }
    va_end(aq);
}

void gp_printf(gp_ctx *c, const char *fmt, ...) { va_list ap; va_start(ap, fmt); vout(c, 1, NULL, fmt, ap); va_end(ap); }
void gp_err(gp_ctx *c, const char *fmt, ...) { va_list ap; va_start(ap, fmt); vout(c, 2, NULL, fmt, ap); va_end(ap); }
void gp_progress(gp_ctx *c, const char *fmt, ...) { va_list ap; va_start(ap, fmt); vout(c, 2, NULL, fmt, ap); va_end(ap); }

int gp_fatal(gp_ctx *c, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vout(c, 2, "fatal: ", fmt, ap); va_end(ap);
    c->out->write(c->out, 2, "\n", 1);
    return 128;
}

int gp_lg2(gp_ctx *c, const char *what)
{
    const git_error *e = git_error_last();
    return gp_fatal(c, "%s%s%s", what ? what : "", what ? ": " : "", e && e->message ? e->message : "unknown error");
}

/* ---------------------------------------------------------------- env / config ------------ */
const char *gp_getenv(gp_ctx *c, const char *name)
{
    size_t l = strlen(name);
    for (char **e = c->env; e && *e; e++) if (!strncmp(*e, name, l) && (*e)[l] == '=') return *e + l + 1;
    return NULL;
}

const char *gp_cfg(gp_ctx *c, const char *key)
{
    const char *v = NULL;
    size_t l = strlen(key);
    for (int i = 0; i < c->ncfg; i++)
        if (!strncasecmp(c->cfg[i], key, l) && (c->cfg[i][l] == '=' || !c->cfg[i][l])) v = c->cfg[i][l] ? c->cfg[i] + l + 1 : "true";
    return v;
}

int gp_repo(gp_ctx *c)
{
    if (c->repo) return 0;
    if (git_repository_open_ext(&c->repo, c->cwd, 0, NULL)) {
        const git_error *e = git_error_last();
        LOG("open %s: %s", c->cwd, e && e->message ? e->message : "?");
        git_error_clear();
        return gp_fatal(c, "not a git repository (or any of the parent directories): .git");
    }
    return 0;
}

int gp_repo_cfg_bool(gp_ctx *c, const char *key, int def)
{
    const char *v = gp_cfg(c, key);
    if (v) { int b = def; git_config_parse_bool(&b, v); return b; }
    git_config *cfg;
    if (!c->repo || git_repository_config_snapshot(&cfg, c->repo)) return def;
    int b = def;
    if (git_config_get_bool(&b, cfg, key)) { git_error_clear(); b = def; }
    git_config_free(cfg);
    return b;
}

/* GIT_AUTHOR_NAME/EMAIL/DATE (and COMMITTER) from the environment Desktop sets, else user.name and
 * user.email from -c or the configuration */
int gp_signature(gp_ctx *c, git_signature **out, int committer)
{
    const char *n = gp_getenv(c, committer ? "GIT_COMMITTER_NAME" : "GIT_AUTHOR_NAME");
    const char *e = gp_getenv(c, committer ? "GIT_COMMITTER_EMAIL" : "GIT_AUTHOR_EMAIL");
    const char *d = gp_getenv(c, committer ? "GIT_COMMITTER_DATE" : "GIT_AUTHOR_DATE");
    char nb[256] = "", eb[256] = "";
    if (!n) n = gp_cfg(c, "user.name");
    if (!e) e = gp_cfg(c, "user.email");
    git_config *cfg = NULL;
    if ((!n || !e) && c->repo && !git_repository_config_snapshot(&cfg, c->repo)) {
        const char *v;
        if (!n && !git_config_get_string(&v, cfg, "user.name")) { snprintf(nb, sizeof nb, "%s", v); n = nb; }
        if (!e && !git_config_get_string(&v, cfg, "user.email")) { snprintf(eb, sizeof eb, "%s", v); e = eb; }
        git_error_clear();
    }
    if (cfg) git_config_free(cfg);
    if (!n || !*n || !e) {
        gp_err(c, "Author identity unknown\n\n*** Please tell me who you are.\n\nRun\n\n"
                  "  git config --global user.email \"you@example.com\"\n  git config --global user.name \"Your Name\"\n\n"
                  "to set your account's default identity.\n");
        return gp_fatal(c, "unable to auto-detect email address");
    }
    if (d && *d) {
        /* "@<seconds> <offset>" or "<seconds> <offset>" or ISO 8601 (Desktop uses the first forms) */
        long long t = 0; int off = 0; char sign = '+'; int hh = 0, mm = 0;
        const char *p = d[0] == '@' ? d + 1 : d;
        if (sscanf(p, "%lld %c%2d%2d", &t, &sign, &hh, &mm) >= 1) {
            off = (hh * 60 + mm) * (sign == '-' ? -1 : 1);
            if (!git_signature_new(out, n, e, (git_time_t)t, off)) return 0;
        }
    }
    if (git_signature_now(out, n, e)) return gp_lg2(c, "signature");
    return 0;
}

/* ---------------------------------------------------------------- arguments --------------- */
int gp_is(const char *a, const char *opt) { return a && !strcmp(a, opt); }

int gp_dashdash(gp_ctx *c)
{
    for (int i = 1; i < c->argc; i++) if (!strcmp(c->argv[i], "--")) return i;
    return c->argc;
}

int gp_has(gp_ctx *c, const char *opt)
{
    int dd = gp_dashdash(c);
    for (int i = 1; i < dd; i++) if (!strcmp(c->argv[i], opt)) return 1;
    return 0;
}

const char *gp_optval(gp_ctx *c, const char *prefix)
{
    size_t l = strlen(prefix);
    int dd = gp_dashdash(c);
    const char *v = NULL;
    for (int i = 1; i < dd; i++) if (!strncmp(c->argv[i], prefix, l)) v = c->argv[i] + l;
    return v;
}

void gp_oid_str(const git_oid *id, char out[GIT_OID_MAX_HEXSIZE + 1]) { git_oid_tostr(out, GIT_OID_MAX_HEXSIZE + 1, id); }

int gp_revparse(gp_ctx *c, const char *spec, git_object **out)
{
    if (gp_repo(c)) return -1;
    if (!git_revparse_single(out, c->repo, spec)) return 0;
    git_error_clear();
    return -1;
}

int gp_resolve_commit(gp_ctx *c, const char *spec, git_commit **out)
{
    git_object *o;
    if (gp_revparse(c, spec, &o)) return -1;
    git_object *p;
    int r = git_object_peel(&p, o, GIT_OBJECT_COMMIT);
    git_object_free(o);
    if (r) { git_error_clear(); return -1; }
    *out = (git_commit *)p;
    return 0;
}

/* a path given relative to cwd, as a path relative to the work tree ("/" separators) */
char *gp_rel_path(gp_ctx *c, const char *p)
{
    /* pathspec magic Desktop uses: ":(literal)path" and ":(top,literal)path" (from the top) */
    int top = 0;
    if (!strncmp(p, ":(", 2)) {
        const char *e = strchr(p, ')');
        if (e) {
            top = strstr(p, "top") && strstr(p, "top") < e;
            p = e + 1;
        }
    } else if (!strncmp(p, ":/", 2)) { top = 1; p += 2; }
    if (top && p[0] != '/') {
        const char *wd = c->repo ? git_repository_workdir(c->repo) : NULL;
        if (wd) return strdup(p);
    }
    const char *wd = c->repo ? git_repository_workdir(c->repo) : NULL;
    char abs[2048];
    if (p[0] == '/') snprintf(abs, sizeof abs, "%s", p);
    else snprintf(abs, sizeof abs, "%s/%s", c->cwd, p);
    /* normalise "." and ".." segments */
    char out[2048]; size_t o = 0;
    for (const char *s = abs; *s; ) {
        while (*s == '/') s++;
        const char *e = strchr(s, '/');
        size_t l = e ? (size_t)(e - s) : strlen(s);
        if (!l) break;
        if (l == 1 && s[0] == '.') {}
        else if (l == 2 && s[0] == '.' && s[1] == '.') { while (o && out[o - 1] != '/') o--; if (o) o--; }
        else if (o + l + 2 < sizeof out) { out[o++] = '/'; memcpy(out + o, s, l); o += l; }
        s += l;
    }
    out[o] = 0;
    if (wd) {
        size_t wl = strlen(wd);
        while (wl && wd[wl - 1] == '/') wl--;
        if (!strncmp(out, wd, wl) && (out[wl] == '/' || !out[wl])) return strdup(out[wl] ? out + wl + 1 : "");
    }
    return strdup(p);
}

/* ---------------------------------------------------------------- entry ------------------- */
void gp_git_init(const char *home, const char *cafile)
{
    git_libgit2_init();
    snprintf(g_home, sizeof g_home, "%s", home);
    /* ~/.gitconfig is the home of PawHub; no system or XDG configuration on QRX OS One */
    git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH, GIT_CONFIG_LEVEL_GLOBAL, home);
    git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH, GIT_CONFIG_LEVEL_XDG, "");
    git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH, GIT_CONFIG_LEVEL_SYSTEM, "");
    git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH, GIT_CONFIG_LEVEL_PROGRAMDATA, "");
    if (cafile && *cafile) git_libgit2_opts(GIT_OPT_SET_SSL_CERT_LOCATIONS, cafile, NULL);
    git_libgit2_opts(GIT_OPT_SET_USER_AGENT, "git/2.47.0 (PawHub; QRX OS One)");
    /* speed on the emulated core: bigger caches, no fsync (the emulator's host does that), no
     * strict object creation checks beyond what git does by default */
    git_libgit2_opts(GIT_OPT_SET_CACHE_MAX_SIZE, (ssize_t)(64 << 20));
    git_libgit2_opts(GIT_OPT_SET_MWINDOW_MAPPED_LIMIT, (size_t)(256 << 20));
    /* pack windows are read, not mapped, on AROS (NO_MMAP): 32 MB pieces, not the 1 GB default */
    git_libgit2_opts(GIT_OPT_SET_MWINDOW_SIZE, (size_t)(32 << 20));
    git_libgit2_opts(GIT_OPT_ENABLE_FSYNC_GITDIR, 0);
    git_libgit2_opts(GIT_OPT_ENABLE_STRICT_HASH_VERIFICATION, 0);
    /* AROS has no file ownership: the safe.directory check would refuse every repository */
    git_libgit2_opts(GIT_OPT_SET_OWNER_VALIDATION, 0);
}

void gp_git_shutdown(void)
{
    pthread_mutex_lock(&r_mu);
    for (int i = 0; i < NREPO; i++) if (r_cache[i].repo) { git_repository_free(r_cache[i].repo); r_cache[i].repo = NULL; }
    pthread_mutex_unlock(&r_mu);
    git_libgit2_shutdown();
}

int gp_git(const char *cwd, int argc, char **argv, const char *in, size_t inlen, char **env, gp_out *out)
{
    gp_ctx c;
    memset(&c, 0, sizeof c);
    c.in = in; c.inlen = inlen; c.env = env; c.out = out;
    char dir[2048];
    snprintf(dir, sizeof dir, "%s", cwd);
    char **cfg = calloc((size_t)argc + 1, sizeof *cfg);
    int i = 0;
    /* global options */
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-c") && i + 1 < argc) { cfg[c.ncfg++] = argv[++i]; continue; }
        if (!strcmp(a, "-C") && i + 1 < argc) {
            const char *d = argv[++i];
            if (d[0] == '/') snprintf(dir, sizeof dir, "%s", d);
            else { char t[2048]; snprintf(t, sizeof t, "%s/%s", dir, d); snprintf(dir, sizeof dir, "%s", t); }
            continue;
        }
        if (!strcmp(a, "--no-pager") || !strcmp(a, "-P") || !strcmp(a, "--no-optional-locks") ||
            !strcmp(a, "--literal-pathspecs") || !strcmp(a, "--glob-pathspecs") || !strcmp(a, "--no-replace-objects") ||
            !strcmp(a, "--no-lazy-fetch")) continue;
        break;
    }
    c.cfg = cfg;
    c.cwd = dir;
    if (i >= argc) { free(cfg); gp_err(&c, "usage: git [-v | --version] [-h | --help] [-C <path>] [-c <name>=<value>] <command> [<args>]\n"); return 1; }
    c.argc = argc - i;
    c.argv = argv + i;
    const gp_entry *e = cmds;
    while (e->name && strcmp(e->name, c.argv[0])) e++;
    if (!e->name) {
        gp_err(&c, "git: '%s' is not a git command. See 'git --help'.\n", c.argv[0]);
        free(cfg);
        return 1;
    }
    /* commands that create or replace a repository do not use the cache */
    int uncached = !strcmp(c.argv[0], "init") || !strcmp(c.argv[0], "clone") || !strcmp(c.argv[0], "version") ||
                   !strcmp(c.argv[0], "--version") || !strcmp(c.argv[0], "credential") || !strcmp(c.argv[0], "ls-remote") ||
                   (!strcmp(c.argv[0], "config") && (gp_has(&c, "--global") || gp_has(&c, "--system")));
    rslot *s = uncached ? NULL : slot_take(dir);
    if (s) {
        if (!s->repo && git_repository_open_ext(&s->repo, dir, 0, NULL)) {
            const git_error *e = git_error_last();
            LOG("open %s: %s", dir, e && e->message ? e->message : "?");
            git_error_clear(); s->repo = NULL;
        }
        c.repo = s->repo;
        if (c.repo) {
            /* other programs may have changed the index or config since the last command */
            git_index *idx;
            if (!git_repository_index(&idx, c.repo)) { git_index_read(idx, 0); git_index_free(idx); }
            git_error_clear();
        }
    }
    int code = e->fn(&c);
    if (s) {
        /* the command may have opened the repository itself (s->repo was NULL) */
        if (!s->repo && c.repo) s->repo = c.repo;
        else if (c.repo != s->repo && c.repo) git_repository_free(c.repo);
        slot_give(s, 0);
    } else if (c.repo) git_repository_free(c.repo);
    if (uncached) cache_forget(dir);
    git_error_clear();
    free(cfg);
    return code;
}
