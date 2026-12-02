/*
 * References and repository commands: rev-parse, for-each-ref, branch, show-ref, symbolic-ref,
 * update-ref, tag, merge-base, var, --version, init, remote, ls-remote --get-url, worktree list,
 * ls-tree, check-attr, interpret-trailers, count-objects, lfs (stand-in), merge-tree.
 * (lib/git/rev-parse.ts, for-each-ref.ts, branch.ts, refs.ts, update-ref.ts, tag.ts, merge.ts,
 * var.ts, init.ts, remote.ts, worktree.ts, apply.ts, lfs.ts, interpret-trailers.ts, merge-tree.ts)
 */
#include "gp.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

/* ---------------------------------------------------------------- helpers ----------------- */
static const char *short_ref(const char *n)
{
    if (!strncmp(n, "refs/heads/", 11)) return n + 11;
    if (!strncmp(n, "refs/remotes/", 13)) return n + 13;
    if (!strncmp(n, "refs/tags/", 10)) return n + 10;
    if (!strncmp(n, "refs/", 5)) return n + 5;
    return n;
}

/* the upstream of a local branch as a full ref name (refs/remotes/<r>/<b>), "" when none */
static void upstream_of(gp_ctx *c, const char *ref, char *out, size_t cap)
{
    out[0] = 0;
    if (strncmp(ref, "refs/heads/", 11)) return;
    git_buf b = GIT_BUF_INIT;
    if (!git_branch_upstream_name(&b, c->repo, ref)) snprintf(out, cap, "%s", b.ptr);
    git_buf_dispose(&b);
    git_error_clear();
}

static int head_branch(gp_ctx *c, char *out, size_t cap)
{
    git_reference *h = NULL;
    out[0] = 0;
    if (git_reference_lookup(&h, c->repo, "HEAD")) { git_error_clear(); return -1; }
    if (git_reference_type(h) == GIT_REFERENCE_SYMBOLIC) snprintf(out, cap, "%s", git_reference_symbolic_target(h));
    git_reference_free(h);
    return 0;
}

/* ---------------------------------------------------------------- ref formats ------------- */
typedef struct { char *name; } rname;

static int cmp_rname(const void *a, const void *b) { return strcmp(((const rname *)a)->name, ((const rname *)b)->name); }

static void ref_format(gp_ctx *c, buf_t *b, git_reference *ref, const char *fmt, const char *headref)
{
    const char *n = git_reference_name(ref);
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { buf_addc(b, *p); continue; }
        p++;
        if (*p == '%') { buf_addc(b, '%'); continue; }
        if (*p == '0' && p[1] == '0') { buf_addc(b, 0); p++; continue; }
        if (*p == 'x' && p[1] && p[2]) { char h[3] = { p[1], p[2], 0 }; buf_addc(b, (char)strtol(h, NULL, 16)); p += 2; continue; }
        if (*p != '(') { buf_addc(b, '%'); buf_addc(b, *p); continue; }
        const char *e = strchr(p, ')');
        if (!e) break;
        char atom[128];
        snprintf(atom, sizeof atom, "%.*s", (int)(e - p - 1), p + 1);
        p = e;
        if (!strcmp(atom, "refname")) buf_adds(b, n);
        else if (!strcmp(atom, "refname:short")) buf_adds(b, short_ref(n));
        else if (!strcmp(atom, "objectname") || !strcmp(atom, "objectname:short")) {
            const git_oid *id = git_reference_target(ref);
            git_reference *res = NULL;
            if (!id && !git_reference_resolve(&res, ref)) id = git_reference_target(res);
            if (id) { gp_oid_str(id, hex); if (atom[10] == ':') hex[7] = 0; buf_adds(b, hex); }
            git_reference_free(res);
            git_error_clear();
        } else if (!strcmp(atom, "upstream") || !strcmp(atom, "upstream:short")) {
            char up[512];
            upstream_of(c, n, up, sizeof up);
            buf_adds(b, atom[8] == ':' ? (up[0] ? short_ref(up) : "") : up);
        } else if (!strcmp(atom, "symref")) {
            if (git_reference_type(ref) == GIT_REFERENCE_SYMBOLIC) buf_adds(b, git_reference_symbolic_target(ref));
        } else if (!strcmp(atom, "HEAD")) buf_addc(b, headref && !strcmp(headref, n) ? '*' : ' ');
        else if (!strcmp(atom, "objecttype")) {
            git_object *o = NULL;
            if (!git_reference_peel(&o, ref, GIT_OBJECT_ANY)) { buf_adds(b, git_object_type2string(git_object_type(o))); git_object_free(o); }
            git_error_clear();
        } else if (!strcmp(atom, "subject") || !strcmp(atom, "contents:subject")) {
            git_commit *cm = NULL; git_object *o = NULL;
            if (!git_reference_peel(&o, ref, GIT_OBJECT_COMMIT)) { cm = (git_commit *)o; buf_adds(b, git_commit_summary(cm)); git_object_free(o); }
            git_error_clear();
        } else if (!strcmp(atom, "committerdate:unix") || !strcmp(atom, "committerdate")) {
            git_object *o = NULL;
            if (!git_reference_peel(&o, ref, GIT_OBJECT_COMMIT)) { buf_printf(b, "%lld", (long long)git_commit_time((git_commit *)o)); git_object_free(o); }
            git_error_clear();
        }
    }
}

typedef struct { const char *const *pats; int npat; rname *v; size_t n, cap; } refcol;

/* "*" and "?" (for-each-ref patterns such as refs/heads/feature/...) */
static int wild(const char *p, const char *s)
{
    for (; *p; p++, s++) {
        if (*p == '*') { for (const char *t = s; ; t++) { if (wild(p + 1, t)) return 1; if (!*t) return 0; } }
        if (!*s || (*p != '?' && *p != *s)) return 0;
    }
    return !*s;
}

static int match_pattern(const char *name, const char *pat)
{
    if (strpbrk(pat, "*?")) return wild(pat, name);
    size_t l = strlen(pat);
    while (l && pat[l - 1] == '/') l--;
    return !strncmp(name, pat, l) && (name[l] == '/' || !name[l]);
}

static int col_cb(const char *name, void *payload)
{
    refcol *r = payload;
    if (r->npat) {
        int ok = 0;
        for (int i = 0; i < r->npat && !ok; i++) ok = match_pattern(name, r->pats[i]);
        if (!ok) return 0;
    }
    if (r->n == r->cap) { r->cap = r->cap ? r->cap * 2 : 64; r->v = realloc(r->v, r->cap * sizeof *r->v); }
    r->v[r->n++].name = strdup(name);
    return 0;
}

/* the refs below the patterns, sorted by name */
static void refs_collect(gp_ctx *c, refcol *r)
{
    git_reference_foreach_name(c->repo, col_cb, r);
    git_error_clear();
    qsort(r->v, r->n, sizeof *r->v, cmp_rname);
}

static void refs_free(refcol *r) { for (size_t i = 0; i < r->n; i++) free(r->v[i].name); free(r->v); }

/* --merged / --points-at filters for branch */
static int ref_points_at(gp_ctx *c, git_reference *ref, const git_oid *at)
{
    git_object *o = NULL;
    if (git_reference_peel(&o, ref, GIT_OBJECT_COMMIT)) { git_error_clear(); return 0; }
    int r = git_oid_equal(git_object_id(o), at);
    git_object_free(o);
    return r;
}

static int ref_merged_into(gp_ctx *c, git_reference *ref, const git_oid *into)
{
    git_object *o = NULL;
    if (git_reference_peel(&o, ref, GIT_OBJECT_COMMIT)) { git_error_clear(); return 0; }
    int r = git_oid_equal(git_object_id(o), into) || git_graph_descendant_of(c->repo, into, git_object_id(o)) == 1;
    git_object_free(o);
    return r;
}

int gp_cmd_for_each_ref(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *fmt = "%(objectname) %(objecttype)\t%(refname)";
    const char *pats[64]; int np = 0;
    int dd = gp_dashdash(c);
    for (int i = 1; i < c->argc; i++) {
        const char *a = c->argv[i];
        if (i == dd) continue;
        if (!strncmp(a, "--format=", 9)) fmt = a + 9;
        else if (a[0] == '-' && i < dd) continue;
        else if (np < 64) pats[np++] = a;
    }
    refcol r = { pats, np, NULL, 0, 0 };
    refs_collect(c, &r);
    char headref[512];
    head_branch(c, headref, sizeof headref);
    buf_t b; buf_init(&b);
    for (size_t i = 0; i < r.n; i++) {
        git_reference *ref = NULL;
        if (git_reference_lookup(&ref, c->repo, r.v[i].name)) { git_error_clear(); continue; }
        ref_format(c, &b, ref, fmt, headref);
        buf_addc(&b, '\n');
        git_reference_free(ref);
    }
    gp_write(c, b.p, b.n);
    buf_free(&b);
    refs_free(&r);
    return 0;
}

/* ---------------------------------------------------------------- branch ------------------ */
static int set_upstream(gp_ctx *c, const char *branch, const char *remote_ref)
{
    /* refs/remotes/<remote>/<name> -> branch.<b>.remote / branch.<b>.merge */
    if (strncmp(remote_ref, "refs/remotes/", 13)) return 0;
    git_reference *br = NULL;
    if (git_branch_lookup(&br, c->repo, branch, GIT_BRANCH_LOCAL)) { git_error_clear(); return -1; }
    int r = git_branch_set_upstream(br, remote_ref + 13);
    git_reference_free(br);
    git_error_clear();
    return r;
}

int gp_cmd_branch(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int dd = gp_dashdash(c);
    const char *fmt = NULL, *points = NULL, *merged = NULL;
    int del = 0, force_del = 0, move = 0, force_move = 0, notrack = 0, track = 0, all = 0, remotes = 0;
    const char *args[8]; int na = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *a = c->argv[i];
        if (i == dd) continue;
        if (i < dd && a[0] == '-') {
            if (!strncmp(a, "--format=", 9)) fmt = a + 9;
            else if (!strncmp(a, "--points-at=", 12)) points = a + 12;
            else if (!strcmp(a, "--points-at") && i + 1 < dd) points = c->argv[++i];
            else if (!strncmp(a, "--merged=", 9)) merged = a + 9;
            else if (!strcmp(a, "--merged")) merged = i + 1 < dd && c->argv[i + 1][0] != '-' ? c->argv[++i] : "HEAD";
            else if (!strcmp(a, "-d") || !strcmp(a, "--delete")) del = 1;
            else if (!strcmp(a, "-D")) del = force_del = 1;
            else if (!strcmp(a, "-m") || !strcmp(a, "--move")) move = 1;
            else if (!strcmp(a, "-M")) move = force_move = 1;
            else if (!strcmp(a, "--no-track")) notrack = 1;
            else if (!strcmp(a, "--track") || !strcmp(a, "-t")) track = 1;
            else if (!strcmp(a, "-a") || !strcmp(a, "--all")) all = 1;
            else if (!strcmp(a, "-r") || !strcmp(a, "--remotes")) remotes = 1;
            else if (!strncmp(a, "--set-upstream-to=", 18) || !strcmp(a, "-u")) {
                const char *up = a[1] == 'u' ? (i + 1 < dd ? c->argv[++i] : "") : a + 18;
                char cur[512]; head_branch(c, cur, sizeof cur);
                const char *b = i + 1 < c->argc && c->argv[i + 1][0] != '-' ? c->argv[++i] : short_ref(cur);
                git_reference *br = NULL;
                if (git_branch_lookup(&br, c->repo, b, GIT_BRANCH_LOCAL)) return gp_fatal(c, "branch '%s' does not exist", b);
                int r = git_branch_set_upstream(br, up);
                git_reference_free(br);
                if (r) return gp_fatal(c, "the requested upstream branch '%s' does not exist", up);
                gp_printf(c, "branch '%s' set up to track '%s'.\n", b, up);
                return 0;
            }
            continue;
        }
        if (na < 8) args[na++] = a;
    }
    if (del) {
        int code = 0;
        for (int i = 0; i < na; i++) {
            git_reference *br = NULL;
            if (git_branch_lookup(&br, c->repo, args[i], remotes ? GIT_BRANCH_REMOTE : GIT_BRANCH_LOCAL)) {
                git_error_clear();
                gp_err(c, "error: branch '%s' not found\n", args[i]);
                code = 1;
                continue;
            }
            char hex[GIT_OID_MAX_HEXSIZE + 1] = "";
            git_buf sb = GIT_BUF_INIT; git_object *o = NULL;
            if (!git_reference_peel(&o, br, GIT_OBJECT_COMMIT) && !git_object_short_id(&sb, o)) snprintf(hex, sizeof hex, "%s", sb.ptr);
            git_buf_dispose(&sb); git_object_free(o);
            if (!force_del) {
                /* -d: only when merged into HEAD */
                git_object *h = NULL, *t = NULL;
                int merged_ok = 1;
                if (!gp_revparse(c, "HEAD", &h) && !git_reference_peel(&t, br, GIT_OBJECT_COMMIT))
                    merged_ok = git_oid_equal(git_object_id(h), git_object_id(t)) || git_graph_descendant_of(c->repo, git_object_id(h), git_object_id(t)) == 1;
                git_object_free(h); git_object_free(t);
                if (!merged_ok) {
                    gp_err(c, "error: the branch '%s' is not fully merged\n", args[i]);
                    git_reference_free(br);
                    code = 1;
                    continue;
                }
            }
            if (git_branch_is_checked_out(br) == 1) {
                gp_err(c, "error: cannot delete branch '%s' used by worktree at '%s'\n", args[i], git_repository_workdir(c->repo));
                git_reference_free(br);
                code = 1;
                continue;
            }
            if (git_branch_delete(br)) { git_reference_free(br); return gp_lg2(c, "branch"); }
            git_reference_free(br);
            gp_printf(c, "Deleted %sbranch %s (was %s).\n", remotes ? "remote-tracking " : "", args[i], hex);
        }
        return code;
    }
    if (move) {
        char cur[512];
        head_branch(c, cur, sizeof cur);
        const char *from = na >= 2 ? args[0] : short_ref(cur), *to = na >= 2 ? args[1] : args[0];
        if (!to) return gp_fatal(c, "branch name required");
        git_reference *br = NULL, *nw = NULL;
        if (git_branch_lookup(&br, c->repo, from, GIT_BRANCH_LOCAL)) {
            git_error_clear();
            return gp_fatal(c, "no branch named '%s'", from);
        }
        if (!force_move && strcasecmp(from, to)) {
            git_reference *ex = NULL;
            if (!git_branch_lookup(&ex, c->repo, to, GIT_BRANCH_LOCAL)) {
                git_reference_free(ex); git_reference_free(br);
                return gp_fatal(c, "a branch named '%s' already exists", to);
            }
            git_error_clear();
        }
        int r = git_branch_move(&nw, br, to, force_move || !strcasecmp(from, to));
        git_reference_free(br);
        if (r) {
            if (r == GIT_EEXISTS) return gp_fatal(c, "a branch named '%s' already exists", to);
            if (r == GIT_EINVALIDSPEC) return gp_fatal(c, "'%s' is not a valid branch name", to);
            return gp_lg2(c, "Branch rename failed");
        }
        git_reference_free(nw);
        return 0;
    }
    if (na >= 1 && !fmt && !points && !merged) {
        /* create */
        const char *name = args[0], *start = na >= 2 ? args[1] : "HEAD";
        git_object *o = NULL;
        if (gp_revparse(c, start, &o)) return gp_fatal(c, "not a valid object name: '%s'", start);
        git_object *cm = NULL;
        int r = git_object_peel(&cm, o, GIT_OBJECT_COMMIT);
        git_object_free(o);
        if (r) return gp_fatal(c, "not a valid object name: '%s'", start);
        git_reference *nb = NULL;
        r = git_branch_create(&nb, c->repo, name, (git_commit *)cm, 0);
        git_object_free(cm);
        if (r == GIT_EEXISTS) return gp_fatal(c, "a branch named '%s' already exists", name);
        if (r == GIT_EINVALIDSPEC) return gp_fatal(c, "'%s' is not a valid branch name", name);
        if (r) return gp_lg2(c, "branch");
        git_reference_free(nb);
        /* branch.autoSetupMerge: a remote-tracking start point becomes the upstream */
        if (!notrack) {
            git_reference *sr = NULL;
            if (!git_reference_dwim(&sr, c->repo, start)) {
                if (!strncmp(git_reference_name(sr), "refs/remotes/", 13) || track) {
                    set_upstream(c, name, git_reference_name(sr));
                    gp_printf(c, "branch '%s' set up to track '%s'.\n", name, short_ref(git_reference_name(sr)));
                }
                git_reference_free(sr);
            }
            git_error_clear();
        }
        return 0;
    }
    /* list */
    git_oid at, into;
    if (points) {
        git_object *o = NULL, *cm = NULL;
        if (gp_revparse(c, points, &o) || git_object_peel(&cm, o, GIT_OBJECT_COMMIT)) { git_object_free(o); return gp_fatal(c, "malformed object name %s", points); }
        git_oid_cpy(&at, git_object_id(cm)); git_object_free(o); git_object_free(cm);
    }
    if (merged) {
        git_object *o = NULL, *cm = NULL;
        if (gp_revparse(c, merged, &o) || git_object_peel(&cm, o, GIT_OBJECT_COMMIT)) { git_object_free(o); return gp_fatal(c, "malformed object name %s", merged); }
        git_oid_cpy(&into, git_object_id(cm)); git_object_free(o); git_object_free(cm);
    }
    const char *pats[2]; int np = 0;
    if (all || !remotes) pats[np++] = "refs/heads";
    if (all || remotes) pats[np++] = "refs/remotes";
    refcol r = { pats, np, NULL, 0, 0 };
    refs_collect(c, &r);
    char headref[512];
    head_branch(c, headref, sizeof headref);
    buf_t b; buf_init(&b);
    for (size_t i = 0; i < r.n; i++) {
        git_reference *ref = NULL;
        if (git_reference_lookup(&ref, c->repo, r.v[i].name)) { git_error_clear(); continue; }
        if ((points && !ref_points_at(c, ref, &at)) || (merged && !ref_merged_into(c, ref, &into))) { git_reference_free(ref); continue; }
        if (fmt) ref_format(c, &b, ref, fmt, headref);
        else {
            int cur = !strcmp(r.v[i].name, headref);
            buf_printf(&b, "%c %s", cur ? '*' : ' ', all && !strncmp(r.v[i].name, "refs/remotes/", 13) ? r.v[i].name + 5 : short_ref(r.v[i].name));
        }
        buf_addc(&b, '\n');
        git_reference_free(ref);
    }
    gp_write(c, b.p, b.n);
    buf_free(&b);
    refs_free(&r);
    return 0;
}

/* ---------------------------------------------------------------- rev-parse --------------- */
static void abs_dir(const char *p, char *out, size_t cap)
{
    snprintf(out, cap, "%s", p);
    size_t l = strlen(out);
    while (l > 1 && out[l - 1] == '/') out[--l] = 0;
}

int gp_cmd_rev_parse(gp_ctx *c)
{
    int need_repo = 0;
    for (int i = 1; i < c->argc; i++) if (strcmp(c->argv[i], "--is-inside-work-tree")) need_repo = 1;
    if (need_repo && gp_repo(c)) {
        /* git's message (dugite NotAGitRepository) */
        return 128;
    }
    int verify = 0, quiet = 0, absolute = 0, symbolic_full = 0, abbrev_ref = 0, eoo = 0;
    char gd[2048], wd[2048];
    abs_dir(git_repository_path(c->repo), gd, sizeof gd);
    const char *w = git_repository_workdir(c->repo);
    if (w) abs_dir(w, wd, sizeof wd); else wd[0] = 0;
    char cwd[2048];
    abs_dir(c->cwd, cwd, sizeof cwd);
    buf_t b; buf_init(&b);
    int code = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *a = c->argv[i];
        if (!eoo && a[0] == '-' && a[1]) {
            if (!strcmp(a, "--end-of-options")) eoo = 1;
            else if (!strcmp(a, "--")) eoo = 1;
            else if (!strcmp(a, "--verify")) verify = 1;
            else if (!strcmp(a, "--quiet") || !strcmp(a, "-q")) quiet = 1;
            else if (!strcmp(a, "--path-format=absolute")) absolute = 1;
            else if (!strcmp(a, "--path-format=relative")) absolute = 0;
            else if (!strcmp(a, "--symbolic-full-name")) symbolic_full = 1;
            else if (!strcmp(a, "--abbrev-ref")) abbrev_ref = 1;
            else if (!strcmp(a, "--is-bare-repository")) buf_adds(&b, git_repository_is_bare(c->repo) ? "true\n" : "false\n");
            else if (!strcmp(a, "--is-inside-work-tree")) buf_adds(&b, c->repo && w ? "true\n" : "false\n");
            else if (!strcmp(a, "--is-inside-git-dir")) buf_adds(&b, !strncmp(cwd, gd, strlen(gd)) ? "true\n" : "false\n");
            else if (!strcmp(a, "--show-toplevel")) { buf_adds(&b, wd); buf_addc(&b, '\n'); }
            else if (!strcmp(a, "--show-ref-format")) buf_adds(&b, "files\n");
            else if (!strcmp(a, "--show-cdup")) {
                /* "../" for every level below the top */
                if (wd[0] && !strncmp(cwd, wd, strlen(wd))) {
                    for (const char *s = cwd + strlen(wd); *s; s++) if (*s == '/') buf_adds(&b, "../");
                }
                buf_addc(&b, '\n');
            } else if (!strcmp(a, "--show-prefix")) {
                if (wd[0] && !strncmp(cwd, wd, strlen(wd)) && cwd[strlen(wd)]) { buf_adds(&b, cwd + strlen(wd) + 1); buf_addc(&b, '/'); }
                buf_addc(&b, '\n');
            } else if (!strcmp(a, "--git-dir")) {
                char rel[2100];
                snprintf(rel, sizeof rel, "%s/.git", cwd);
                buf_adds(&b, !absolute && !strcmp(rel, gd) ? ".git" : !absolute && !strcmp(cwd, gd) ? "." : gd);
                buf_addc(&b, '\n');
            } else if (!strcmp(a, "--absolute-git-dir")) { buf_adds(&b, gd); buf_addc(&b, '\n'); }
            else if (!strcmp(a, "--git-common-dir")) {
                char cd[2048]; abs_dir(git_repository_commondir(c->repo), cd, sizeof cd);
                char rel[2100]; snprintf(rel, sizeof rel, "%s/.git", cwd);
                buf_adds(&b, !absolute && !strcmp(rel, cd) ? ".git" : cd);
                buf_addc(&b, '\n');
            } else if (!strcmp(a, "--git-path") && i + 1 < c->argc) {
                const char *p = c->argv[++i];
                const char *base = gd;
                char cd[2048]; abs_dir(git_repository_commondir(c->repo), cd, sizeof cd);
                /* objects, refs/..., hooks, config live in the common dir */
                if (!strncmp(p, "objects", 7) || !strncmp(p, "refs/", 5) || !strcmp(p, "hooks") || !strcmp(p, "config")) base = cd;
                if (!strcmp(p, "hooks")) {
                    git_config *cfg = NULL; const char *hp = NULL;
                    if (!git_repository_config_snapshot(&cfg, c->repo) && !git_config_get_string(&hp, cfg, "core.hooksPath")) {
                        buf_adds(&b, hp); buf_addc(&b, '\n'); git_config_free(cfg); continue;
                    }
                    git_config_free(cfg);
                    git_error_clear();
                }
                char rel[2100]; snprintf(rel, sizeof rel, "%s/.git", cwd);
                if (!absolute && !strcmp(rel, base)) buf_printf(&b, ".git/%s\n", p);
                else buf_printf(&b, "%s/%s\n", base, p);
            } else if (!strncmp(a, "--short", 7)) {
                const char *spec = i + 1 < c->argc ? c->argv[++i] : "HEAD";
                git_object *o = NULL; git_buf sb = GIT_BUF_INIT;
                if (gp_revparse(c, spec, &o) || git_object_short_id(&sb, o)) { code = gp_fatal(c, "Needed a single revision"); break; }
                buf_printf(&b, "%s\n", sb.ptr); git_buf_dispose(&sb); git_object_free(o);
            }
            continue;
        }
        /* a revision */
        if (symbolic_full || abbrev_ref) {
            git_reference *ref = NULL;
            char spec[600];
            const char *at = strstr(a, "@{u");
            if (at) {
                /* <branch>@{upstream} */
                char br[512], cur[512];
                snprintf(br, sizeof br, "%.*s", (int)(at - a), a);
                if (!br[0] || !strcmp(br, "HEAD")) { head_branch(c, cur, sizeof cur); snprintf(br, sizeof br, "%s", cur); }
                else { snprintf(spec, sizeof spec, "refs/heads/%s", br); snprintf(br, sizeof br, "%s", spec); }
                char up[512]; upstream_of(c, br, up, sizeof up);
                if (!up[0]) { code = gp_fatal(c, "no upstream configured for branch '%s'", short_ref(br)); break; }
                buf_printf(&b, "%s\n", abbrev_ref ? short_ref(up) : up);
                continue;
            }
            if (!git_reference_dwim(&ref, c->repo, a)) {
                git_reference *res = NULL;
                const char *n = git_reference_name(ref);
                if (!strcmp(a, "HEAD") && git_reference_type(ref) == GIT_REFERENCE_SYMBOLIC) n = git_reference_symbolic_target(ref);
                buf_printf(&b, "%s\n", abbrev_ref ? short_ref(n) : n);
                git_reference_free(res);
                git_reference_free(ref);
                continue;
            }
            git_error_clear();
        }
        git_object *o = NULL;
        if (gp_revparse(c, a, &o)) {
            if (verify) { if (!quiet) gp_fatal(c, "Needed a single revision"); code = quiet ? 1 : 128; break; }
            gp_err(c, "%s\nfatal: ambiguous argument '%s': unknown revision or path not in the working tree.\n"
                      "Use '--' to separate paths from revisions, like this:\n'git <command> [<revision>...] -- [<file>...]'\n", a, a);
            code = 128;
            break;
        }
        char hex[GIT_OID_MAX_HEXSIZE + 1];
        gp_oid_str(git_object_id(o), hex);
        buf_printf(&b, "%s\n", hex);
        git_object_free(o);
    }
    if (!code || !verify) gp_write(c, b.p, b.n);
    buf_free(&b);
    return code;
}

/* ---------------------------------------------------------------- small ones -------------- */
int gp_cmd_merge_base(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *r[2]; int n = 0;
    int is_anc = gp_has(c, "--is-ancestor");
    for (int i = 1; i < c->argc; i++) if (c->argv[i][0] != '-' && n < 2) r[n++] = c->argv[i];
    if (n < 2) return gp_fatal(c, "usage: git merge-base <commit> <commit>");
    git_commit *a = NULL, *b = NULL;
    if (gp_resolve_commit(c, r[0], &a)) return gp_fatal(c, "Not a valid object name %s", r[0]);
    if (gp_resolve_commit(c, r[1], &b)) { git_commit_free(a); return gp_fatal(c, "Not a valid object name %s", r[1]); }
    int code;
    if (is_anc) {
        code = git_oid_equal(git_commit_id(a), git_commit_id(b)) || git_graph_descendant_of(c->repo, git_commit_id(b), git_commit_id(a)) == 1 ? 0 : 1;
    } else {
        git_oid base;
        if (git_merge_base(&base, c->repo, git_commit_id(a), git_commit_id(b))) { git_error_clear(); code = 1; }
        else { char hex[GIT_OID_MAX_HEXSIZE + 1]; gp_oid_str(&base, hex); gp_printf(c, "%s\n", hex); code = 0; }
    }
    git_commit_free(a); git_commit_free(b);
    return code;
}

int gp_cmd_symbolic_ref(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int quiet = gp_has(c, "-q") || gp_has(c, "--quiet"), shortn = gp_has(c, "--short"), del = gp_has(c, "-d") || gp_has(c, "--delete");
    const char *a[2]; int n = 0;
    for (int i = 1; i < c->argc; i++) if (c->argv[i][0] != '-' && n < 2) a[n++] = c->argv[i];
    if (!n) return gp_fatal(c, "usage: git symbolic-ref [-q] <name> [<ref>]");
    if (n == 2) {
        git_reference *r = NULL;
        if (git_reference_symbolic_create(&r, c->repo, a[0], a[1], 1, NULL)) return gp_lg2(c, "symbolic-ref");
        git_reference_free(r);
        return 0;
    }
    git_reference *r = NULL;
    if (git_reference_lookup(&r, c->repo, a[0])) { git_error_clear(); if (!quiet) gp_fatal(c, "ref %s is not a symbolic ref", a[0]); return quiet ? 1 : 128; }
    if (del) { int e = git_reference_delete(r); git_reference_free(r); return e ? gp_lg2(c, "symbolic-ref") : 0; }
    if (git_reference_type(r) != GIT_REFERENCE_SYMBOLIC) {
        git_reference_free(r);
        if (!quiet) gp_fatal(c, "ref %s is not a symbolic ref", a[0]);
        return quiet ? 1 : 128;
    }
    const char *t = git_reference_symbolic_target(r);
    gp_printf(c, "%s\n", shortn ? short_ref(t) : t);
    git_reference_free(r);
    return 0;
}

int gp_cmd_update_ref(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *msg = NULL, *a[3]; int n = 0, del = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *x = c->argv[i];
        if (!strcmp(x, "-m") && i + 1 < c->argc) msg = c->argv[++i];
        else if (!strcmp(x, "-d")) del = 1;
        else if (!strcmp(x, "--stdin")) return gp_fatal(c, "update-ref --stdin is not supported by PawHub");
        else if (x[0] != '-' && n < 3) a[n++] = x;
    }
    if (!n) return gp_fatal(c, "usage: git update-ref [<options>] <refname> <new-oid> [<old-oid>]");
    git_reference *r = NULL;
    if (del) {
        if (git_reference_lookup(&r, c->repo, a[0])) { git_error_clear(); return 0; }
        int e = git_reference_delete(r);
        git_reference_free(r);
        return e ? gp_lg2(c, "update-ref") : 0;
    }
    if (n < 2) return gp_fatal(c, "usage: git update-ref [<options>] <refname> <new-oid> [<old-oid>]");
    git_object *o = NULL;
    if (gp_revparse(c, a[1], &o)) return gp_fatal(c, "%s: not a valid SHA1", a[1]);
    int e;
    if (n == 3 && strspn(a[2], "0") != strlen(a[2])) {
        git_oid old;
        if (git_oid_fromstr(&old, a[2])) { git_object_free(o); return gp_fatal(c, "%s: not a valid old SHA1", a[2]); }
        e = git_reference_create_matching(&r, c->repo, a[0], git_object_id(o), 1, &old, msg);
    } else e = git_reference_create(&r, c->repo, a[0], git_object_id(o), n == 3 ? 0 : 1, msg);
    git_object_free(o);
    git_reference_free(r);
    if (e) return gp_lg2(c, "update-ref");
    return 0;
}

int gp_cmd_show_ref(gp_ctx *c);
int gp_cmd_show_ref(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int tags = gp_has(c, "--tags"), heads = gp_has(c, "--heads") || gp_has(c, "--branches"), deref = gp_has(c, "-d") || gp_has(c, "--dereference");
    const char *pats[2]; int np = 0;
    if (tags) pats[np++] = "refs/tags";
    if (heads) pats[np++] = "refs/heads";
    refcol r = { pats, np, NULL, 0, 0 };
    refs_collect(c, &r);
    buf_t b; buf_init(&b);
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    for (size_t i = 0; i < r.n; i++) {
        git_reference *ref = NULL;
        if (git_reference_lookup(&ref, c->repo, r.v[i].name) || git_reference_type(ref) != GIT_REFERENCE_DIRECT) { git_reference_free(ref); git_error_clear(); continue; }
        gp_oid_str(git_reference_target(ref), hex);
        buf_printf(&b, "%s %s\n", hex, r.v[i].name);
        if (deref) {
            git_tag *t = NULL;
            if (!git_tag_lookup(&t, c->repo, git_reference_target(ref))) {
                git_object *p = NULL;
                if (!git_tag_peel(&p, t)) { gp_oid_str(git_object_id(p), hex); buf_printf(&b, "%s %s^{}\n", hex, r.v[i].name); git_object_free(p); }
                git_tag_free(t);
            }
            git_error_clear();
        }
        git_reference_free(ref);
    }
    int code = r.n ? 0 : 1;
    gp_write(c, b.p, b.n);
    buf_free(&b);
    refs_free(&r);
    return code;
}

int gp_cmd_tag(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *msg = NULL, *a[2]; int n = 0, del = 0, annotated = 0, force = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *x = c->argv[i];
        if (!strcmp(x, "-m") && i + 1 < c->argc) { msg = c->argv[++i]; annotated = 1; }
        else if (!strncmp(x, "--message=", 10)) { msg = x + 10; annotated = 1; }
        else if (!strcmp(x, "-a")) annotated = 1;
        else if (!strcmp(x, "-d") || !strcmp(x, "--delete")) del = 1;
        else if (!strcmp(x, "-f")) force = 1;
        else if (x[0] != '-' && n < 2) a[n++] = x;
    }
    if (del) {
        int code = 0;
        for (int i = 0; i < n; i++) {
            git_reference *r = NULL;
            char full[600];
            snprintf(full, sizeof full, "refs/tags/%s", a[i]);
            if (git_reference_lookup(&r, c->repo, full)) { git_error_clear(); gp_err(c, "error: tag '%s' not found.\n", a[i]); code = 1; continue; }
            git_buf sb = GIT_BUF_INIT; git_object *o = NULL;
            char hx[64] = "";
            if (!git_object_lookup(&o, c->repo, git_reference_target(r), GIT_OBJECT_ANY) && !git_object_short_id(&sb, o)) snprintf(hx, sizeof hx, "%s", sb.ptr);
            git_buf_dispose(&sb); git_object_free(o);
            git_reference_delete(r);
            git_reference_free(r);
            gp_printf(c, "Deleted tag '%s' (was %s)\n", a[i], hx);
        }
        return code;
    }
    if (!n) {
        git_strarray names;
        if (git_tag_list(&names, c->repo)) return gp_lg2(c, "tag");
        for (size_t i = 0; i < names.count; i++) gp_printf(c, "%s\n", names.strings[i]);
        git_strarray_dispose(&names);
        return 0;
    }
    git_object *t = NULL;
    if (gp_revparse(c, n == 2 ? a[1] : "HEAD", &t)) return gp_fatal(c, "Failed to resolve '%s' as a valid ref.", n == 2 ? a[1] : "HEAD");
    git_oid id;
    int e;
    if (annotated) {
        git_signature *sig = NULL;
        if (gp_signature(c, &sig, 1)) { git_object_free(t); return 128; }
        /* git cleans the message: an empty one stays empty */
        char *m = NULL;
        if (msg && *msg) { m = malloc(strlen(msg) + 2); sprintf(m, "%s\n", msg); }
        e = git_tag_create(&id, c->repo, a[0], t, sig, m ? m : "", force);
        free(m);
        git_signature_free(sig);
    } else e = git_tag_create_lightweight(&id, c->repo, a[0], t, force);
    git_object_free(t);
    if (e == GIT_EEXISTS) return gp_fatal(c, "tag '%s' already exists", a[0]);
    if (e) return gp_lg2(c, "tag");
    return 0;
}

int gp_cmd_var(gp_ctx *c)
{
    if (c->argc < 2) return gp_fatal(c, "usage: git var (-l | <variable>)");
    gp_repo(c);
    git_error_clear();
    int committer = !strcmp(c->argv[1], "GIT_COMMITTER_IDENT");
    if (!committer && strcmp(c->argv[1], "GIT_AUTHOR_IDENT")) {
        if (!strcmp(c->argv[1], "GIT_EDITOR")) { gp_puts(c, ":\n"); return 0; }
        return gp_fatal(c, "variable '%s' not found", c->argv[1]);
    }
    /* silence the identity message the way git var does it: exit 128 */
    git_signature *s = NULL;
    gp_out *save = c->out;
    if (gp_signature(c, &s, committer)) { (void)save; return 128; }
    int off = s->when.offset, ao = off < 0 ? -off : off;
    gp_printf(c, "%s <%s> %lld %c%02d%02d\n", s->name, s->email, (long long)s->when.time, off < 0 ? '-' : '+', ao / 60, ao % 60);
    git_signature_free(s);
    return 0;
}

int gp_cmd_version(gp_ctx *c)
{
    gp_puts(c, "git version 2.56.1.pawhub (libgit2 " LIBGIT2_VERSION ")\n");
    return 0;
}

/* git lfs: QRX OS One has no git-lfs; Desktop runs "lfs install --skip-repo" at every start and
 * "lfs track --json" to see whether a repository uses LFS */
int gp_cmd_lfs(gp_ctx *c)
{
    const char *sub = c->argc > 1 ? c->argv[1] : "";
    if (!strcmp(sub, "install")) { gp_puts(c, "Git LFS initialized.\n"); return 0; }
    if (!strcmp(sub, "track") && gp_has(c, "--json")) { gp_puts(c, "{\"patterns\":[]}\n"); return 0; }
    if (!strcmp(sub, "version")) { gp_puts(c, "git-lfs/0.0.0 (PawHub: not available)\n"); return 0; }
    gp_err(c, "git-lfs is not available on QRX OS One\n");
    return 1;
}

/* ---------------------------------------------------------------- init -------------------- */
int gp_cmd_init(gp_ctx *c)
{
    const char *branch = gp_cfg(c, "init.defaultBranch"), *dir = NULL;
    int bare = 0, quiet = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *a = c->argv[i];
        if (!strncmp(a, "--initial-branch=", 17)) branch = a + 17;
        else if ((!strcmp(a, "-b") || !strcmp(a, "--initial-branch")) && i + 1 < c->argc) branch = c->argv[++i];
        else if (!strcmp(a, "--bare")) bare = 1;
        else if (!strcmp(a, "-q") || !strcmp(a, "--quiet")) quiet = 1;
        else if (a[0] != '-') dir = a;
    }
    char path[2048];
    if (dir) snprintf(path, sizeof path, "%s%s%s", dir[0] == '/' ? "" : c->cwd, dir[0] == '/' ? "" : "/", dir);
    else snprintf(path, sizeof path, "%s", c->cwd);
    if (!branch) {
        git_config *g = NULL; const char *v = NULL;
        static char tmp[256];
        if (!git_config_open_default(&g) && !git_config_get_string(&v, g, "init.defaultBranch")) { snprintf(tmp, sizeof tmp, "%s", v); branch = tmp; }
        git_config_free(g);
        git_error_clear();
    }
    /* an existing repository: git re-initializes it, which is harmless */
    git_repository *ex = NULL;
    int exists = !git_repository_open_ext(&ex, path, GIT_REPOSITORY_OPEN_NO_SEARCH, NULL);
    git_repository_free(ex);
    git_error_clear();
    git_repository_init_options o = GIT_REPOSITORY_INIT_OPTIONS_INIT;
    o.flags = GIT_REPOSITORY_INIT_MKPATH | (bare ? GIT_REPOSITORY_INIT_BARE : 0);
    o.initial_head = branch ? branch : "main";
    git_repository *r = NULL;
    if (git_repository_init_ext(&r, path, &o)) return gp_lg2(c, "init");
    if (!quiet) gp_printf(c, "%s empty Git repository in %s\n", exists ? "Reinitialized existing" : "Initialized", git_repository_path(r));
    git_repository_free(r);
    return 0;
}

/* ---------------------------------------------------------------- remote ------------------ */
int gp_cmd_remote(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *a[4]; int n = 0, verbose = 0, autohead = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *x = c->argv[i];
        if (!strcmp(x, "--")) continue;
        if (!strcmp(x, "-v") || !strcmp(x, "--verbose")) verbose = 1;
        else if (!strcmp(x, "-a") || !strcmp(x, "--auto")) autohead = 1;
        else if (x[0] == '-' && n == 0) continue;
        else if (n < 4) a[n++] = x;
    }
    if (!n) {
        git_strarray names;
        if (git_remote_list(&names, c->repo)) return gp_lg2(c, "remote");
        for (size_t i = 0; i < names.count; i++) {
            if (!verbose) { gp_printf(c, "%s\n", names.strings[i]); continue; }
            git_remote *r = NULL;
            if (git_remote_lookup(&r, c->repo, names.strings[i])) continue;
            gp_printf(c, "%s\t%s (fetch)\n%s\t%s (push)\n", names.strings[i], git_remote_url(r), names.strings[i],
                      git_remote_pushurl(r) ? git_remote_pushurl(r) : git_remote_url(r));
            git_remote_free(r);
        }
        git_strarray_dispose(&names);
        return 0;
    }
    const char *sub = a[0];
    if (!strcmp(sub, "add") && n >= 3) {
        git_remote *r = NULL;
        int e = git_remote_create(&r, c->repo, a[1], a[2]);
        if (e == GIT_EEXISTS) { gp_err(c, "error: remote %s already exists.\n", a[1]); return 3; }
        if (e) return gp_lg2(c, "remote");
        git_remote_free(r);
        return 0;
    }
    if ((!strcmp(sub, "remove") || !strcmp(sub, "rm")) && n >= 2) {
        int e = git_remote_delete(c->repo, a[1]);
        if (e == GIT_ENOTFOUND) { gp_err(c, "error: No such remote: '%s'\n", a[1]); return 2; }
        return e ? gp_lg2(c, "remote") : 0;
    }
    if (!strcmp(sub, "set-url") && n >= 3) {
        git_remote *r = NULL;
        if (git_remote_lookup(&r, c->repo, a[1])) { git_error_clear(); gp_err(c, "error: No such remote '%s'\n", a[1]); return 2; }
        git_remote_free(r);
        return git_remote_set_url(c->repo, a[1], a[2]) ? gp_lg2(c, "remote") : 0;
    }
    if (!strcmp(sub, "get-url") && n >= 2) {
        git_remote *r = NULL;
        if (git_remote_lookup(&r, c->repo, a[1])) { git_error_clear(); gp_err(c, "error: No such remote '%s'\n", a[1]); return 2; }
        gp_printf(c, "%s\n", git_remote_url(r));
        git_remote_free(r);
        return 0;
    }
    if (!strcmp(sub, "rename") && n >= 3) {
        git_strarray problems = { 0 };
        int e = git_remote_rename(&problems, c->repo, a[1], a[2]);
        git_strarray_dispose(&problems);
        return e ? gp_lg2(c, "remote") : 0;
    }
    if (!strcmp(sub, "set-head") && n >= 2) {
        git_remote *r = NULL;
        if (git_remote_lookup(&r, c->repo, a[1])) { git_error_clear(); gp_err(c, "error: No such remote '%s'\n", a[1]); return 2; }
        char target[600] = "";
        if (n >= 3 && !autohead) snprintf(target, sizeof target, "refs/remotes/%s/%s", a[1], a[2]);
        else {
            /* -a: ask the remote which branch its HEAD names */
            git_remote_callbacks cb = GIT_REMOTE_CALLBACKS_INIT;
            gp_remote_callbacks(c, &cb);
            git_buf db = GIT_BUF_INIT;
            if (git_remote_connect(r, GIT_DIRECTION_FETCH, &cb, NULL, NULL) || git_remote_default_branch(&db, r)) {
                git_remote_free(r);
                git_buf_dispose(&db);
                return gp_fatal(c, "Cannot determine remote HEAD");
            }
            snprintf(target, sizeof target, "refs/remotes/%s/%s", a[1], short_ref(db.ptr));
            git_buf_dispose(&db);
            git_remote_disconnect(r);
        }
        git_remote_free(r);
        char name[600];
        snprintf(name, sizeof name, "refs/remotes/%s/HEAD", a[1]);
        git_reference *ref = NULL;
        if (git_reference_symbolic_create(&ref, c->repo, name, target, 1, "remote set-head")) return gp_lg2(c, "remote set-head");
        git_reference_free(ref);
        gp_printf(c, "%s/HEAD set to %s\n", a[1], short_ref(target) + strlen(a[1]) + 1);
        return 0;
    }
    return gp_fatal(c, "unsupported 'git remote %s'", sub);
}

/* ---------------------------------------------------------------- worktree ---------------- */
static void wt_block(gp_ctx *c, buf_t *b, git_repository *r, int z)
{
    char eol = z ? 0 : '\n';
    const char *wd = git_repository_workdir(r);
    char p[2048];
    abs_dir(wd ? wd : git_repository_path(r), p, sizeof p);
    buf_printf(b, "worktree %s%c", p, eol);
    if (git_repository_is_bare(r)) { buf_printf(b, "bare%c%c", eol, eol); return; }
    git_reference *h = NULL;
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    if (!git_repository_head(&h, r)) {
        gp_oid_str(git_reference_target(h), hex);
        buf_printf(b, "HEAD %s%c", hex, eol);
        if (git_repository_head_detached(r) == 1) buf_printf(b, "detached%c", eol);
        else buf_printf(b, "branch %s%c", git_reference_name(h), eol);
        git_reference_free(h);
    } else {
        git_error_clear();
        git_reference *s = NULL;
        buf_printf(b, "HEAD 0000000000000000000000000000000000000000%c", eol);
        if (!git_reference_lookup(&s, r, "HEAD") && git_reference_type(s) == GIT_REFERENCE_SYMBOLIC)
            buf_printf(b, "branch %s%c", git_reference_symbolic_target(s), eol);
        git_reference_free(s);
        git_error_clear();
    }
    buf_addc(b, eol);
    (void)c;
}

int gp_cmd_worktree(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *sub = c->argc > 1 ? c->argv[1] : "list";
    if (strcmp(sub, "list")) return gp_fatal(c, "PawHub supports only 'git worktree list'");
    int z = gp_has(c, "-z");
    buf_t b; buf_init(&b);
    /* the main worktree first */
    git_repository *main = NULL;
    const char *common = git_repository_commondir(c->repo);
    if (git_repository_is_worktree(c->repo) && !git_repository_open(&main, common)) { wt_block(c, &b, main, z); git_repository_free(main); }
    else wt_block(c, &b, c->repo, z);
    git_strarray names = { 0 };
    if (!git_worktree_list(&names, c->repo)) {
        for (size_t i = 0; i < names.count; i++) {
            git_worktree *wt = NULL; git_repository *wr = NULL;
            if (git_worktree_lookup(&wt, c->repo, names.strings[i])) continue;
            if (!git_repository_open_from_worktree(&wr, wt)) { wt_block(c, &b, wr, z); git_repository_free(wr); }
            git_worktree_free(wt);
        }
        git_strarray_dispose(&names);
    }
    git_error_clear();
    gp_write(c, b.p, b.n);
    buf_free(&b);
    return 0;
}

/* ---------------------------------------------------------------- ls-tree, check-attr ------ */
int gp_cmd_ls_tree(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int dd = gp_dashdash(c), z = gp_has(c, "-z"), rec = gp_has(c, "-r");
    const char *spec = NULL;
    for (int i = 1; i < dd; i++) if (c->argv[i][0] != '-') { spec = c->argv[i]; break; }
    if (!spec) return gp_fatal(c, "usage: git ls-tree [<options>] <tree-ish> [<path>...]");
    git_object *o = NULL, *t = NULL;
    if (gp_revparse(c, spec, &o) || git_object_peel(&t, o, GIT_OBJECT_TREE)) { git_object_free(o); return gp_fatal(c, "Not a valid object name %s", spec); }
    git_object_free(o);
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    buf_t b; buf_init(&b);
    if (dd < c->argc) {
        for (int i = dd + 1; i < c->argc; i++) {
            char *p = gp_rel_path(c, c->argv[i]);
            git_tree_entry *e = NULL;
            if (!git_tree_entry_bypath(&e, (git_tree *)t, p)) {
                gp_oid_str(git_tree_entry_id(e), hex);
                buf_printf(&b, "%06o %s %s\t%s%c", git_tree_entry_filemode(e), git_object_type2string(git_tree_entry_type(e)), hex, p, z ? 0 : '\n');
                git_tree_entry_free(e);
            }
            git_error_clear();
            free(p);
        }
    } else {
        const git_tree *tr = (const git_tree *)t;
        for (size_t i = 0; i < git_tree_entrycount(tr); i++) {
            const git_tree_entry *e = git_tree_entry_byindex(tr, i);
            gp_oid_str(git_tree_entry_id(e), hex);
            buf_printf(&b, "%06o %s %s\t%s%c", git_tree_entry_filemode(e), git_object_type2string(git_tree_entry_type(e)), hex, git_tree_entry_name(e), z ? 0 : '\n');
        }
        (void)rec;
    }
    gp_write(c, b.p, b.n);
    buf_free(&b);
    git_object_free(t);
    return 0;
}

static void attr_one(gp_ctx *c, buf_t *b, const char *path, const char *attr, int z)
{
    const char *v = NULL;
    git_attr_get(&v, c->repo, 0, path, attr);
    git_error_clear();
    const char *s = "unspecified";
    switch (git_attr_value(v)) {
    case GIT_ATTR_VALUE_TRUE: s = "set"; break;
    case GIT_ATTR_VALUE_FALSE: s = "unset"; break;
    case GIT_ATTR_VALUE_STRING: s = v; break;
    default: break;
    }
    if (z) buf_printf(b, "%s%c%s%c%s%c", path, 0, attr, 0, s, 0);
    else buf_printf(b, "%s: %s: %s\n", path, attr, s);
}

int gp_cmd_check_attr(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int dd = gp_dashdash(c), z = gp_has(c, "-z"), in = gp_has(c, "--stdin");
    const char *attrs[16]; int na = 0;
    const char *paths[256]; int np = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *a = c->argv[i];
        if (i == dd) continue;
        if (a[0] == '-' && i < dd) continue;
        if (i < dd && !in && dd == c->argc && na == 0) { attrs[na++] = a; continue; }
        if (i < dd && (in || dd < c->argc)) { if (na < 16) attrs[na++] = a; continue; }
        if (np < 256) paths[np++] = a;
    }
    /* "check-attr filter <path>": the last argument without -- is the path */
    if (!in && dd == c->argc && na >= 2 && !np) { paths[np++] = attrs[--na]; }
    buf_t b; buf_init(&b);
    if (in) {
        char sep = z ? 0 : '\n';
        for (const char *p = c->in; p && p < c->in + c->inlen; ) {
            const char *e = memchr(p, sep, (size_t)(c->in + c->inlen - p));
            size_t l = e ? (size_t)(e - p) : (size_t)(c->in + c->inlen - p);
            if (l) {
                char *path = strndup(p, l);
                for (int k = 0; k < na; k++) attr_one(c, &b, path, attrs[k], z);
                free(path);
            }
            p = e ? e + 1 : c->in + c->inlen;
        }
    } else {
        for (int i = 0; i < np; i++) for (int k = 0; k < na; k++) attr_one(c, &b, paths[i], attrs[k], z);
    }
    gp_write(c, b.p, b.n);
    buf_free(&b);
    return 0;
}

/* ---------------------------------------------------------------- interpret-trailers ------- */
int gp_cmd_interpret_trailers(gp_ctx *c)
{
    const char *msg_in = c->in ? c->in : "";
    char *msg = strndup(msg_in, c->inlen);
    if (gp_has(c, "--parse")) {
        git_message_trailer_array arr = { 0 };
        if (!git_message_trailers(&arr, msg)) {
            for (size_t i = 0; i < arr.count; i++) gp_printf(c, "%s: %s\n", arr.trailers[i].key, arr.trailers[i].value);
            git_message_trailer_array_free(&arr);
        }
        git_error_clear();
        free(msg);
        return 0;
    }
    /* add --trailer Key=Value (or Key: Value) lines to the trailer block of the message */
    buf_t out; buf_init(&out);
    size_t l = strlen(msg);
    while (l && (msg[l - 1] == '\n' || msg[l - 1] == ' ' || msg[l - 1] == '\t' || msg[l - 1] == '\r')) l--;
    buf_add(&out, msg, l);
    git_message_trailer_array arr = { 0 };
    int has_block = !git_message_trailers(&arr, msg) && arr.count > 0;
    git_error_clear();
    int added = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *t = NULL;
        if (!strcmp(c->argv[i], "--trailer") && i + 1 < c->argc) t = c->argv[++i];
        else if (!strncmp(c->argv[i], "--trailer=", 10)) t = c->argv[i] + 10;
        if (!t) continue;
        const char *sep = strpbrk(t, "=:");
        char key[256], val[1024];
        if (sep) {
            snprintf(key, sizeof key, "%.*s", (int)(sep - t), t);
            const char *v = sep + 1;
            while (*v == ' ') v++;
            snprintf(val, sizeof val, "%s", v);
        } else { snprintf(key, sizeof key, "%s", t); val[0] = 0; }
        size_t kl = strlen(key);
        while (kl && key[kl - 1] == ' ') key[--kl] = 0;
        /* trailer.ifExists = addIfDifferentNeighbor: not twice the same line in a row */
        int dup = 0;
        if (has_block && !added && arr.count) {
            const git_message_trailer *last = &arr.trailers[arr.count - 1];
            dup = !strcasecmp(last->key, key) && !strcmp(last->value, val);
        }
        if (dup) continue;
        if (!has_block && !added) buf_adds(&out, l ? "\n\n" : "\n");
        else buf_addc(&out, '\n');
        buf_printf(&out, "%s: %s", key, val);
        added = 1;
    }
    git_message_trailer_array_free(&arr);
    buf_addc(&out, '\n');
    gp_write(c, out.p, out.n);
    buf_free(&out);
    free(msg);
    return 0;
}

int gp_cmd_count_objects(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    /* loose object count and size, packs: what -v prints (assisted commit only) */
    gp_printf(c, "count: 0\nsize: 0\nin-pack: 0\npacks: 0\nsize-pack: 0\nprune-packable: 0\ngarbage: 0\nsize-garbage: 0\n");
    return 0;
}

/* merge-tree --write-tree --name-only --no-messages -z <ours> <theirs>: the conflicted paths */
int gp_cmd_merge_tree(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *a[2]; int n = 0;
    for (int i = 1; i < c->argc; i++) if (c->argv[i][0] != '-' && n < 2) a[n++] = c->argv[i];
    if (n < 2) return gp_fatal(c, "usage: git merge-tree --write-tree <branch1> <branch2>");
    git_commit *ours = NULL, *theirs = NULL;
    if (gp_resolve_commit(c, a[0], &ours)) return gp_fatal(c, "%s - not something we can merge", a[0]);
    if (gp_resolve_commit(c, a[1], &theirs)) { git_commit_free(ours); return gp_fatal(c, "%s - not something we can merge", a[1]); }
    git_oid base;
    if (git_merge_base(&base, c->repo, git_commit_id(ours), git_commit_id(theirs))) {
        git_error_clear();
        git_commit_free(ours); git_commit_free(theirs);
        return gp_fatal(c, "refusing to merge unrelated histories");
    }
    git_index *idx = NULL;
    git_merge_options mo = GIT_MERGE_OPTIONS_INIT;
    if (git_merge_commits(&idx, c->repo, ours, theirs, &mo)) { git_commit_free(ours); git_commit_free(theirs); return gp_lg2(c, "merge-tree"); }
    int z = gp_has(c, "-z");
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    git_oid tree;
    int conflicts = git_index_has_conflicts(idx);
    if (!conflicts && !git_index_write_tree_to(&tree, idx, c->repo)) gp_oid_str(&tree, hex);
    else strcpy(hex, "0000000000000000000000000000000000000000");
    buf_t b; buf_init(&b);
    buf_printf(&b, "%s%c", hex, z ? 0 : '\n');
    if (conflicts) {
        git_index_conflict_iterator *it = NULL;
        const git_index_entry *an, *ou, *th;
        if (!git_index_conflict_iterator_new(&it, idx)) {
            while (!git_index_conflict_next(&an, &ou, &th, it)) {
                const char *p = ou ? ou->path : th ? th->path : an->path;
                buf_printf(&b, "%s%c", p, z ? 0 : '\n');
            }
            git_index_conflict_iterator_free(it);
        }
    }
    gp_write(c, b.p, b.n);
    buf_free(&b);
    git_index_free(idx);
    git_commit_free(ours); git_commit_free(theirs);
    git_error_clear();
    return conflicts ? 1 : 0;
}
