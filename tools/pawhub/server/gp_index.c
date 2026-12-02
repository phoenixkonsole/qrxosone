/*
 * Index and working tree: update-index, add, rm, reset, checkout, checkout-index, apply, commit,
 * commit-tree, stash, check-ignore (lib/git/update-index.ts, add.ts, rm.ts, reset.ts, checkout.ts,
 * checkout-index.ts, apply.ts, commit.ts, stash.ts).
 */
#include "gp.h"
#include <stdio.h>
#include <stdlib.h>

/* paths from stdin, separated by NUL (-z) or newline */
static char **stdin_paths(gp_ctx *c, int z, size_t *n)
{
    char sep = z ? 0 : '\n';
    size_t cap = 16; *n = 0;
    char **v = malloc(cap * sizeof *v);
    for (const char *p = c->in; p && p < c->in + c->inlen; ) {
        const char *e = memchr(p, sep, (size_t)(c->in + c->inlen - p));
        size_t l = e ? (size_t)(e - p) : (size_t)(c->in + c->inlen - p);
        if (l) {
            if (*n + 1 >= cap) { cap *= 2; v = realloc(v, cap * sizeof *v); }
            char *s = strndup(p, l);
            v[(*n)++] = gp_rel_path(c, s);
            free(s);
        }
        p = e ? e + 1 : c->in + c->inlen;
    }
    v[*n] = NULL;
    return v;
}

static char **arg_paths(gp_ctx *c, int from, size_t *n)
{
    char **v = calloc((size_t)(c->argc - from + 1), sizeof *v);
    *n = 0;
    for (int i = from; i < c->argc; i++) v[(*n)++] = gp_rel_path(c, c->argv[i]);
    return v;
}

static void free_paths(char **v, size_t n) { for (size_t i = 0; i < n; i++) free(v[i]); free(v); }

static int wt_exists(gp_ctx *c, const char *rel)
{
    char abs[2048], nat[2100];
    fstat_t st;
    snprintf(abs, sizeof abs, "%s%s", git_repository_workdir(c->repo), rel);
    return !path_to_native(abs, nat, sizeof nat) && !plat_stat(nat, &st);
}

/* ---------------------------------------------------------------- update-index ------------ */
int gp_cmd_update_index(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int add = gp_has(c, "--add"), rem = gp_has(c, "--remove"), force_rem = gp_has(c, "--force-remove"), z = gp_has(c, "-z");
    git_index *idx = NULL;
    if (git_repository_index(&idx, c->repo)) return gp_lg2(c, "index");
    int code = 0;
    for (int i = 1; i < c->argc; i++) {
        if (!strcmp(c->argv[i], "--cacheinfo") && i + 3 < c->argc) {
            /* --cacheinfo <mode> <oid> <path> (also the "mode,oid,path" form) */
            git_index_entry e;
            memset(&e, 0, sizeof e);
            e.mode = (uint32_t)strtoul(c->argv[i + 1], NULL, 8);
            if (git_oid_fromstr(&e.id, c->argv[i + 2])) { code = gp_fatal(c, "git update-index: --cacheinfo cannot add %s", c->argv[i + 3]); break; }
            char *p = gp_rel_path(c, c->argv[i + 3]);
            e.path = p;
            if (git_index_add(idx, &e)) code = gp_lg2(c, "update-index");
            free(p);
            i += 3;
        }
    }
    if (!code && gp_has(c, "--stdin")) {
        size_t n;
        char **paths = stdin_paths(c, z, &n);
        for (size_t i = 0; i < n && !code; i++) {
            int exists = wt_exists(c, paths[i]);
            if (force_rem || (!exists && rem)) {
                if (git_index_remove_bypath(idx, paths[i])) { git_error_clear(); }
                continue;
            }
            if (!exists) { gp_err(c, "error: %s: does not exist and --remove not passed\nfatal: Unable to process path %s\n", paths[i], paths[i]); code = 128; break; }
            if (!add && !git_index_get_bypath(idx, paths[i], 0)) {
                gp_err(c, "error: %s: cannot add to the index - missing --add option?\nfatal: Unable to process path %s\n", paths[i], paths[i]);
                code = 128; break;
            }
            if (git_index_add_bypath(idx, paths[i])) code = gp_lg2(c, "update-index");
        }
        free_paths(paths, n);
    }
    if (!code && git_index_write(idx)) code = gp_lg2(c, "index write");
    git_index_free(idx);
    return code;
}

/* ---------------------------------------------------------------- add / rm ---------------- */
int gp_cmd_add(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int update = gp_has(c, "--update") || gp_has(c, "-u"), all = gp_has(c, "-A") || gp_has(c, "--all"), force = gp_has(c, "-f") || gp_has(c, "--force");
    int dd = gp_dashdash(c);
    size_t n = 0;
    char **paths = calloc((size_t)c->argc + 1, sizeof *paths);
    for (int i = 1; i < c->argc; i++) {
        if (i == dd) continue;
        if (i < dd && c->argv[i][0] == '-') continue;
        paths[n++] = gp_rel_path(c, c->argv[i]);
    }
    git_strarray ps = { paths, n };
    git_index *idx = NULL;
    if (git_repository_index(&idx, c->repo)) { free_paths(paths, n); return gp_lg2(c, "index"); }
    int e = 0;
    /* git add <paths> stages new, changed and deleted files below the paths (git 2.x) */
    if (!update) e = git_index_add_all(idx, n ? &ps : NULL, force ? GIT_INDEX_ADD_FORCE : GIT_INDEX_ADD_DEFAULT, NULL, NULL);
    if (!e) e = git_index_update_all(idx, n ? &ps : NULL, NULL, NULL);
    (void)all;
    int code = e ? gp_lg2(c, "add") : (git_index_write(idx) ? gp_lg2(c, "index write") : 0);
    git_index_free(idx);
    free_paths(paths, n);
    return code;
}

int gp_cmd_rm(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int cached = gp_has(c, "--cached"), rec = gp_has(c, "-r"), quiet = gp_has(c, "-q") || gp_has(c, "--quiet");
    int dd = gp_dashdash(c);
    git_index *idx = NULL;
    if (git_repository_index(&idx, c->repo)) return gp_lg2(c, "index");
    int code = 0;
    for (int i = 1; i < c->argc; i++) {
        if (i == dd || (i < dd && c->argv[i][0] == '-')) continue;
        char *p = gp_rel_path(c, c->argv[i]);
        int dir = !strcmp(p, ".") || !*p;
        if (dir || rec) {
            git_strarray ps = { &p, 1 };
            if (dir) {
                if (!quiet) for (size_t k = 0; k < git_index_entrycount(idx); k++) {
                    const git_index_entry *ie = git_index_get_byindex(idx, k);
                    if (ie && !git_index_entry_stage(ie)) gp_printf(c, "rm '%s'\n", ie->path);
                }
                git_index_remove_all(idx, NULL, NULL, NULL);
            }
            else git_index_remove_all(idx, &ps, NULL, NULL);
        } else {
            git_index_conflict_remove(idx, p);
            git_index_remove_bypath(idx, p);
        }
        git_error_clear();
        if (!cached && !dir) {
            char abs[2048], nat[2100];
            snprintf(abs, sizeof abs, "%s%s", git_repository_workdir(c->repo), p);
            if (!path_to_native(abs, nat, sizeof nat)) plat_remove(nat, rec);
        }
        if (!quiet && !dir) gp_printf(c, "rm '%s'\n", p);
        free(p);
    }
    if (git_index_write(idx)) code = gp_lg2(c, "index write");
    git_index_free(idx);
    return code;
}

/* ---------------------------------------------------------------- reset ------------------- */
int gp_cmd_reset(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int hard = gp_has(c, "--hard"), soft = gp_has(c, "--soft");
    int dd = gp_dashdash(c), eoo = 0;
    const char *rev = NULL;
    for (int i = 1; i < dd; i++) {
        const char *a = c->argv[i];
        if (!eoo && a[0] == '-' && a[1]) { if (!strcmp(a, "--end-of-options")) eoo = 1; continue; }
        if (!rev) rev = a;
    }
    size_t np = 0;
    char **paths = NULL;
    if (gp_has(c, "--stdin")) paths = stdin_paths(c, gp_has(c, "-z"), &np);
    else if (dd < c->argc) paths = arg_paths(c, dd + 1, &np);
    git_object *target = NULL;
    int unborn = 0;
    if (gp_revparse(c, rev ? rev : "HEAD", &target)) {
        if (rev && strcmp(rev, "HEAD")) { free_paths(paths, np); return gp_fatal(c, "ambiguous argument '%s': unknown revision or path not in the working tree.", rev); }
        unborn = 1;
    }
    int code = 0;
    if (np) {
        int all = np == 1 && (!strcmp(paths[0], ".") || !*paths[0]);
        git_strarray ps = { paths, np };
        if (unborn) {
            /* no HEAD: unstaging removes the entries */
            git_index *idx = NULL;
            if (!git_repository_index(&idx, c->repo)) {
                git_index_remove_all(idx, all ? NULL : &ps, NULL, NULL);
                git_index_write(idx);
                git_index_free(idx);
            }
        } else {
            char *star = "*";
            git_strarray every = { &star, 1 };
            if (git_reset_default(c->repo, target, all ? &every : &ps)) code = gp_lg2(c, "reset");
            else if (!hard) {
                /* git's report of what is left unstaged */
                git_diff *d = NULL;
                git_diff_options o = GIT_DIFF_OPTIONS_INIT;
                if (!git_diff_index_to_workdir(&d, c->repo, NULL, &o) && git_diff_num_deltas(d)) {
                    gp_puts(c, "Unstaged changes after reset:\n");
                    for (size_t i = 0; i < git_diff_num_deltas(d); i++) {
                        const git_diff_delta *dl = git_diff_get_delta(d, i);
                        gp_printf(c, "%c\t%s\n", dl->status == GIT_DELTA_DELETED ? 'D' : 'M', dl->new_file.path);
                    }
                }
                git_diff_free(d);
            }
        }
        if (!code && hard && !unborn) {
            git_checkout_options co = GIT_CHECKOUT_OPTIONS_INIT;
            co.checkout_strategy = GIT_CHECKOUT_FORCE;
            if (!all) { co.paths = ps; co.checkout_strategy |= GIT_CHECKOUT_DISABLE_PATHSPEC_MATCH; }
            git_checkout_tree(c->repo, target, &co);
        }
        git_error_clear();
    } else {
        if (unborn) { free_paths(paths, np); return gp_fatal(c, "Failed to resolve 'HEAD' as a valid ref."); }
        git_object *cm = NULL;
        git_object_peel(&cm, target, GIT_OBJECT_COMMIT);
        if (git_reset(c->repo, cm ? cm : target, hard ? GIT_RESET_HARD : soft ? GIT_RESET_SOFT : GIT_RESET_MIXED, NULL)) code = gp_lg2(c, "reset");
        else if (hard && cm) {
            git_buf sb = GIT_BUF_INIT;
            git_object_short_id(&sb, cm);
            gp_printf(c, "HEAD is now at %s %s\n", sb.ptr, git_commit_summary((git_commit *)cm));
            git_buf_dispose(&sb);
        }
        git_object_free(cm);
    }
    git_object_free(target);
    free_paths(paths, np);
    return code;
}

/* ---------------------------------------------------------------- checkout ---------------- */
typedef struct { gp_ctx *c; buf_t conflicts; int progress, last; } cstate;

static int co_notify(git_checkout_notify_t why, const char *path, const git_diff_file *b, const git_diff_file *t,
                     const git_diff_file *w, void *payload)
{
    cstate *s = payload;
    (void)b; (void)t; (void)w;
    if (why == GIT_CHECKOUT_NOTIFY_CONFLICT) { buf_adds(&s->conflicts, "\t"); buf_adds(&s->conflicts, path); buf_adds(&s->conflicts, "\n"); }
    return 0;
}

static void co_progress(const char *path, size_t cur, size_t total, void *payload)
{
    cstate *s = payload;
    (void)path;
    if (!s->progress || !total) return;
    int p = (int)(cur * 100 / total);
    if (p == s->last && cur != total) return;
    s->last = p;
    if (cur == total) gp_err(s->c, "Checking out files: 100%% (%lu/%lu), done.\n", (unsigned long)cur, (unsigned long)total);
    else gp_err(s->c, "Checking out files: %3d%% (%lu/%lu)\r", p, (unsigned long)cur, (unsigned long)total);
}

/* safe checkout of a tree; the overwrite message of git when local changes are in the way */
int gp_checkout_safe(gp_ctx *c, git_object *tree_ish, int progress, const char *what)
{
    cstate s = { c, { 0 }, progress, -1 };
    buf_init(&s.conflicts);
    git_checkout_options co = GIT_CHECKOUT_OPTIONS_INIT;
    co.checkout_strategy = GIT_CHECKOUT_SAFE;
    co.notify_flags = GIT_CHECKOUT_NOTIFY_CONFLICT;
    co.notify_cb = co_notify; co.notify_payload = &s;
    co.progress_cb = co_progress; co.progress_payload = &s;
    int e = git_checkout_tree(c->repo, tree_ish, &co);
    int code = 0;
    if (e == GIT_ECONFLICT || (e && s.conflicts.n)) {
        git_error_clear();
        gp_err(c, "error: Your local changes to the following files would be overwritten by %s:\n%s"
                  "Please commit your changes or stash them before you switch branches.\nAborting\n", what, s.conflicts.p ? s.conflicts.p : "");
        code = 1;
    } else if (e) code = gp_lg2(c, what);
    buf_free(&s.conflicts);
    return code;
}

static int checkout_paths(gp_ctx *c, const char *rev, char **paths, size_t np)
{
    git_checkout_options co = GIT_CHECKOUT_OPTIONS_INIT;
    co.checkout_strategy = GIT_CHECKOUT_FORCE | GIT_CHECKOUT_DISABLE_PATHSPEC_MATCH;
    co.paths.strings = paths; co.paths.count = np;
    int e;
    if (rev) {
        git_object *o = NULL;
        if (gp_revparse(c, rev, &o)) return gp_fatal(c, "invalid reference: %s", rev);
        e = git_checkout_tree(c->repo, o, &co);
        if (!e) {
            /* git checkout <rev> -- paths also updates the index */
            git_index *idx = NULL; git_object *t = NULL;
            if (!git_object_peel(&t, o, GIT_OBJECT_TREE) && !git_repository_index(&idx, c->repo)) {
                for (size_t i = 0; i < np; i++) {
                    git_tree_entry *te = NULL;
                    if (!git_tree_entry_bypath(&te, (git_tree *)t, paths[i])) {
                        git_index_entry ie; memset(&ie, 0, sizeof ie);
                        ie.mode = git_tree_entry_filemode(te); git_oid_cpy(&ie.id, git_tree_entry_id(te)); ie.path = paths[i];
                        git_index_add(idx, &ie);
                        git_tree_entry_free(te);
                    }
                }
                git_index_write(idx);
            }
            git_index_free(idx); git_object_free(t);
        }
        git_object_free(o);
    } else e = git_checkout_index(c->repo, NULL, &co);
    if (e) return gp_lg2(c, "checkout");
    return 0;
}

/* --ours / --theirs: the file from stage 2 or 3 */
static int checkout_stage(gp_ctx *c, int stage, char **paths, size_t np)
{
    git_index *idx = NULL;
    if (git_repository_index(&idx, c->repo)) return gp_lg2(c, "index");
    int code = 0;
    for (size_t i = 0; i < np && !code; i++) {
        const git_index_entry *e = git_index_get_bypath(idx, paths[i], stage);
        if (!e) { gp_err(c, "error: path '%s' does not have %s version\n", paths[i], stage == 2 ? "our" : "their"); code = 1; break; }
        git_blob *b = NULL;
        if (git_blob_lookup(&b, c->repo, &e->id)) { code = gp_lg2(c, "checkout"); break; }
        char abs[2048], nat[2100];
        snprintf(abs, sizeof abs, "%s%s", git_repository_workdir(c->repo), paths[i]);
        if (path_to_native(abs, nat, sizeof nat) || plat_write_file(nat, git_blob_rawcontent(b), (size_t)git_blob_rawsize(b))) code = gp_fatal(c, "unable to write %s", paths[i]);
        git_blob_free(b);
    }
    git_index_free(idx);
    return code;
}

int gp_cmd_checkout(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int progress = gp_has(c, "--progress"), force = gp_has(c, "-f") || gp_has(c, "--force");
    int ours = gp_has(c, "--ours"), theirs = gp_has(c, "--theirs");
    int dd = gp_dashdash(c);
    const char *newb = NULL, *pos[4]; int np = 0;
    for (int i = 1; i < dd; i++) {
        const char *a = c->argv[i];
        if ((!strcmp(a, "-b") || !strcmp(a, "-B")) && i + 1 < dd) { newb = c->argv[++i]; continue; }
        if (a[0] == '-') continue;
        if (np < 4) pos[np++] = a;
    }
    size_t npaths = 0;
    char **paths = dd < c->argc ? arg_paths(c, dd + 1, &npaths) : NULL;
    if (npaths) {
        int code = ours || theirs ? checkout_stage(c, ours ? 2 : 3, paths, npaths) : checkout_paths(c, np ? pos[0] : NULL, paths, npaths);
        free_paths(paths, npaths);
        return code;
    }
    free_paths(paths, npaths);
    if (!np && !newb) return gp_fatal(c, "you must specify a branch to checkout");
    const char *target = np ? pos[0] : "HEAD";
    char from[512] = "HEAD";
    git_reference *h = NULL;
    if (!git_repository_head(&h, c->repo)) {
        if (git_repository_head_detached(c->repo) == 1) { char hex[GIT_OID_MAX_HEXSIZE + 1]; gp_oid_str(git_reference_target(h), hex); snprintf(from, sizeof from, "%s", hex); }
        else snprintf(from, sizeof from, "%s", git_reference_shorthand(h));
        git_reference_free(h);
    }
    git_error_clear();
    git_object *o = NULL;
    git_reference *br = NULL;
    int code = 0;
    if (newb) {
        git_object *cm = NULL;
        if (gp_revparse(c, target, &o) || git_object_peel(&cm, o, GIT_OBJECT_COMMIT)) {
            git_object_free(o);
            return gp_fatal(c, "'%s' is not a commit and a branch '%s' cannot be created from it", target, newb);
        }
        if ((code = force ? 0 : gp_checkout_safe(c, cm, progress, "checkout"))) { git_object_free(cm); git_object_free(o); return code; }
        if (git_branch_create(&br, c->repo, newb, (git_commit *)cm, 0)) {
            git_object_free(cm); git_object_free(o);
            if (git_error_last() && git_error_last()->klass == GIT_ERROR_REFERENCE) return gp_fatal(c, "a branch named '%s' already exists", newb);
            return gp_lg2(c, "checkout");
        }
        git_object_free(cm);
        /* the upstream when the start point is a remote-tracking branch */
        git_reference *sr = NULL;
        if (!git_reference_dwim(&sr, c->repo, target) && !strncmp(git_reference_name(sr), "refs/remotes/", 13)) {
            if (!git_branch_set_upstream(br, git_reference_name(sr) + 13))
                gp_printf(c, "branch '%s' set up to track '%s'.\n", newb, git_reference_name(sr) + 13);
        }
        git_reference_free(sr);
        git_error_clear();
        char msg[1200];
        snprintf(msg, sizeof msg, "checkout: moving from %s to %s", from, newb);
        git_reference *hr = NULL;
        git_reference_symbolic_create(&hr, c->repo, "HEAD", git_reference_name(br), 1, msg);
        git_reference_free(hr);
        gp_err(c, "Switched to a new branch '%s'\n", newb);
        git_reference_free(br);
        git_object_free(o);
        return 0;
    }
    /* an existing local branch, or a commit (detached) */
    char lname[600];
    snprintf(lname, sizeof lname, "refs/heads/%s", target);
    int is_branch = !git_reference_lookup(&br, c->repo, lname);
    git_error_clear();
    if (!is_branch) {
        /* a remote branch of the same name: git's DWIM creates a tracking branch */
        if (gp_revparse(c, target, &o)) { gp_err(c, "error: pathspec '%s' did not match any file(s) known to git\n", target); return 1; }
    } else git_reference_peel(&o, br, GIT_OBJECT_COMMIT);
    git_object *cm = NULL;
    if (git_object_peel(&cm, o, GIT_OBJECT_COMMIT)) { git_object_free(o); git_reference_free(br); return gp_fatal(c, "reference is not a tree: %s", target); }
    if ((code = force ? 0 : gp_checkout_safe(c, cm, progress, "checkout"))) { git_object_free(cm); git_object_free(o); git_reference_free(br); return code; }
    if (force) {
        git_checkout_options co = GIT_CHECKOUT_OPTIONS_INIT;
        co.checkout_strategy = GIT_CHECKOUT_FORCE;
        git_checkout_tree(c->repo, cm, &co);
    }
    char msg[1200];
    if (is_branch) {
        snprintf(msg, sizeof msg, "checkout: moving from %s to %s", from, target);
        git_reference *hr = NULL;
        if (git_reference_symbolic_create(&hr, c->repo, "HEAD", lname, 1, msg)) code = gp_lg2(c, "checkout");
        git_reference_free(hr);
        if (!code) {
            if (!strcmp(from, target)) gp_err(c, "Already on '%s'\n", target);
            else gp_err(c, "Switched to branch '%s'\n", target);
        }
    } else {
        char hex[GIT_OID_MAX_HEXSIZE + 1];
        gp_oid_str(git_object_id(cm), hex);
        snprintf(msg, sizeof msg, "checkout: moving from %s to %s", from, hex);
        if (git_repository_set_head_detached(c->repo, git_object_id(cm))) code = gp_lg2(c, "checkout");
        else {
            /* set_head_detached writes its own reflog message; git's is the one above */
            gp_err(c, "Note: switching to '%s'.\n\nYou are in 'detached HEAD' state.\nHEAD is now at %.7s %s\n", target, hex, git_commit_summary((git_commit *)cm));
        }
    }
    git_object_free(cm); git_object_free(o); git_reference_free(br);
    return code;
}

int gp_cmd_checkout_index(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    size_t n = 0;
    char **paths = gp_has(c, "--stdin") ? stdin_paths(c, gp_has(c, "-z"), &n) : NULL;
    if (!paths) {
        int dd = gp_dashdash(c);
        if (dd < c->argc) paths = arg_paths(c, dd + 1, &n);
    }
    git_checkout_options co = GIT_CHECKOUT_OPTIONS_INIT;
    co.checkout_strategy = (gp_has(c, "-f") ? GIT_CHECKOUT_FORCE : GIT_CHECKOUT_SAFE) | GIT_CHECKOUT_DISABLE_PATHSPEC_MATCH | GIT_CHECKOUT_DONT_UPDATE_INDEX;
    co.paths.strings = paths; co.paths.count = n;
    int code = 0;
    if ((n || gp_has(c, "-a")) && git_checkout_index(c->repo, NULL, &co)) code = gp_has(c, "-q") ? 1 : gp_lg2(c, "checkout-index");
    git_error_clear();
    free_paths(paths, n);
    return code;
}

/* ---------------------------------------------------------------- apply ------------------- */
/* Desktop's patches have no "diff --git" line (lib/patch-formatter.ts); libgit2's parser needs it */
static char *gitify_patch(const char *in, size_t n, size_t *outn)
{
    buf_t b; buf_init(&b);
    const char *p = in, *end = in + n;
    while (p < end) {
        const char *e = memchr(p, '\n', (size_t)(end - p));
        size_t l = e ? (size_t)(e - p) + 1 : (size_t)(end - p);
        if (l > 4 && !strncmp(p, "--- ", 4) && (b.n == 0 || strncmp(b.p + b.n - 1, "\n", 1) == 0)) {
            /* is the line before a "diff --git"? */
            int has = 0;
            if (b.n) {
                const char *s = b.p, *last = NULL;
                for (const char *q = s; q < s + b.n; q++) if (*q == '\n' && q + 1 < s + b.n) last = q + 1;
                const char *ln = last ? last : s;
                has = !strncmp(ln, "diff --git ", 11) || !strncmp(ln, "index ", 6) || !strncmp(ln, "new file", 8) || !strncmp(ln, "deleted file", 12);
            }
            const char *nx = e ? e + 1 : end;
            const char *ne = nx < end ? memchr(nx, '\n', (size_t)(end - nx)) : NULL;
            if (!has && nx < end && !strncmp(nx, "+++ ", 4)) {
                char a[2048], bb[2048];
                snprintf(a, sizeof a, "%.*s", (int)(l - 5 - (p[l - 2] == '\r')), p + 4);
                size_t nl = ne ? (size_t)(ne - nx) : (size_t)(end - nx);
                snprintf(bb, sizeof bb, "%.*s", (int)(nl - 4), nx + 4);
                const char *an = !strncmp(a, "a/", 2) ? a + 2 : a, *bn = !strncmp(bb, "b/", 2) ? bb + 2 : bb;
                int isnew = !strcmp(a, "/dev/null"), isdel = !strcmp(bb, "/dev/null");
                buf_printf(&b, "diff --git a/%s b/%s\n", isnew ? bn : an, isdel ? an : bn);
                if (isnew) buf_adds(&b, "new file mode 100644\n");
                if (isdel) buf_adds(&b, "deleted file mode 100644\n");
            }
        }
        buf_add(&b, p, l);
        p += l;
    }
    *outn = b.n;
    return b.p;
}

int gp_cmd_apply(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int cached = gp_has(c, "--cached"), reverse = gp_has(c, "-R") || gp_has(c, "--reverse"), check = gp_has(c, "--check");
    size_t pn = 0;
    char *patch = gitify_patch(c->in ? c->in : "", c->inlen, &pn);
    if (!patch || !pn) { free(patch); return 0; }
    git_diff *diff = NULL;
    if (git_diff_from_buffer(&diff, patch, pn)) { free(patch); return gp_fatal(c, "corrupt patch: %s", git_error_last() ? git_error_last()->message : ""); }
    if (reverse) {
        /* no reverse in libgit2's apply: Desktop sends discards already reversed */
        git_diff_free(diff); free(patch);
        return gp_fatal(c, "PawHub does not support 'git apply -R'");
    }
    git_apply_options ao = GIT_APPLY_OPTIONS_INIT;
    if (check) ao.flags |= GIT_APPLY_CHECK;
    int e = git_apply(c->repo, diff, cached ? GIT_APPLY_LOCATION_INDEX : GIT_APPLY_LOCATION_WORKDIR, &ao);
    int code = 0;
    if (e) {
        const char *p = git_diff_num_deltas(diff) ? git_diff_get_delta(diff, 0)->new_file.path : "";
        gp_err(c, "error: %s: patch does not apply\n", p);
        git_error_clear();
        code = 1;
    }
    git_diff_free(diff);
    free(patch);
    return code;
}

/* ---------------------------------------------------------------- commit ------------------ */
static char *read_git_file(gp_ctx *c, const char *name)
{
    char abs[2048], nat[2100], *d = NULL; size_t n;
    snprintf(abs, sizeof abs, "%s%s", git_repository_path(c->repo), name);
    if (path_to_native(abs, nat, sizeof nat) || plat_read_file(nat, &d, &n, 0)) return NULL;
    return d;
}

static void remove_git_file(gp_ctx *c, const char *name)
{
    char abs[2048], nat[2100];
    snprintf(abs, sizeof abs, "%s%s", git_repository_path(c->repo), name);
    if (!path_to_native(abs, nat, sizeof nat)) plat_remove(nat, 0);
}

/* cleanup=strip: comment lines away; whitespace: trailing spaces and extra blank lines */
static char *clean_message(const char *m, int strip_comments)
{
    git_buf b = GIT_BUF_INIT;
    if (git_message_prettify(&b, m, strip_comments, '#')) { git_error_clear(); return strdup(m); }
    char *r = strdup(b.ptr ? b.ptr : "");
    git_buf_dispose(&b);
    return r;
}

/* prints "[<branch> <short>] <subject>" as git does (Desktop's parseCommitSHA reads it) */
static void commit_summary(gp_ctx *c, const git_oid *id, int root)
{
    git_commit *cm = NULL;
    if (git_commit_lookup(&cm, c->repo, id)) return;
    git_buf sb = GIT_BUF_INIT;
    git_object_short_id(&sb, (git_object *)cm);
    git_reference *h = NULL;
    const char *bn = "detached HEAD";
    char tmp[512];
    if (!git_reference_lookup(&h, c->repo, "HEAD") && git_reference_type(h) == GIT_REFERENCE_SYMBOLIC) {
        snprintf(tmp, sizeof tmp, "%s", git_reference_symbolic_target(h));
        bn = !strncmp(tmp, "refs/heads/", 11) ? tmp + 11 : tmp;
    }
    git_reference_free(h);
    gp_printf(c, "[%s%s %s] %s\n", bn, root ? " (root-commit)" : "", sb.ptr, git_commit_summary(cm));
    git_buf_dispose(&sb);
    git_commit_free(cm);
    git_error_clear();
}

int gp_commit_index(gp_ctx *c, const char *message, int amend, int allow_empty, const git_oid *const *extra_parents, size_t nextra,
                    const git_signature *author_override, git_oid *out);

/* writes the index as a commit on HEAD (and the MERGE_HEAD parents) */
int gp_commit_index(gp_ctx *c, const char *message, int amend, int allow_empty, const git_oid *const *extra_parents, size_t nextra,
                    const git_signature *author_override, git_oid *out)
{
    git_index *idx = NULL;
    if (git_repository_index(&idx, c->repo)) return gp_lg2(c, "index");
    if (git_index_has_conflicts(idx)) {
        git_index_free(idx);
        gp_err(c, "error: Committing is not possible because you have unmerged files.\nhint: Fix them up in the work tree, and then use 'git add/rm <file>'\n"
                  "hint: as appropriate to mark resolution and make a commit.\nfatal: Exiting because of an unresolved conflict.\n");
        return 128;
    }
    git_oid tree_id;
    if (git_index_write_tree(&tree_id, idx)) { git_index_free(idx); return gp_lg2(c, "write-tree"); }
    git_index_free(idx);
    git_tree *tree = NULL;
    git_tree_lookup(&tree, c->repo, &tree_id);
    git_commit *head = NULL;
    git_object *ho = NULL;
    if (!gp_revparse(c, "HEAD", &ho)) { git_object_peel((git_object **)&head, ho, GIT_OBJECT_COMMIT); git_object_free(ho); }
    if (amend && !head) { git_tree_free(tree); return gp_fatal(c, "You have nothing to amend."); }
    const git_commit *parents[8];
    size_t np = 0;
    git_commit *extra[8] = { 0 };
    if (amend) for (unsigned i = 0; i < git_commit_parentcount(head) && np < 8; i++) { git_commit *p = NULL; git_commit_parent(&p, head, i); extra[np] = p; parents[np++] = p; }
    else if (head) parents[np++] = head;
    for (size_t i = 0; i < nextra && np < 8; i++) { git_commit *p = NULL; if (!git_commit_lookup(&p, c->repo, extra_parents[i])) { extra[np] = p; parents[np++] = p; } }
    /* nothing to commit: the tree of HEAD again, no merge, no --allow-empty */
    if (!allow_empty && !amend && np == 1 && head && git_oid_equal(git_commit_tree_id(head), &tree_id)) {
        char bn[512] = "";
        git_reference *h = NULL;
        if (!git_repository_head(&h, c->repo)) { snprintf(bn, sizeof bn, "%s", git_reference_shorthand(h)); git_reference_free(h); }
        gp_printf(c, "On branch %s\nnothing to commit, working tree clean\n", bn);
        git_tree_free(tree); git_commit_free(head);
        return 1;
    }
    if (!allow_empty && !amend && !head) {
        git_index *ix = NULL;
        size_t cnt = 0;
        if (!git_repository_index(&ix, c->repo)) { cnt = git_index_entrycount(ix); git_index_free(ix); }
        if (!cnt) {
            gp_printf(c, "On branch main\n\nInitial commit\n\nnothing to commit (create/copy files and use \"git add\" to track)\n");
            git_tree_free(tree);
            return 1;
        }
    }
    git_signature *author = NULL, *committer = NULL;
    int code = 0;
    if (author_override) git_signature_dup(&author, author_override);
    else if (amend && !gp_getenv(c, "GIT_AUTHOR_NAME")) git_signature_dup(&author, git_commit_author(head));
    else if ((code = gp_signature(c, &author, 0))) goto out;
    if ((code = gp_signature(c, &committer, 1))) goto out;
    git_oid id;
    char reflog[1200];
    const char *subj_end = strchr(message, '\n');
    snprintf(reflog, sizeof reflog, "commit%s: %.*s", amend ? " (amend)" : !head ? " (initial)" : nextra ? " (merge)" : "",
             (int)(subj_end ? subj_end - message : (long)strlen(message)), message);
    if (git_commit_create(&id, c->repo, NULL, author, committer, NULL, message, tree, np, parents)) { code = gp_lg2(c, "commit"); goto out; }
    /* move HEAD (or the branch it names) with git's reflog message */
    git_reference *h = NULL, *nr = NULL;
    if (!git_reference_lookup(&h, c->repo, "HEAD")) {
        if (git_reference_type(h) == GIT_REFERENCE_SYMBOLIC) {
            const char *bn = git_reference_symbolic_target(h);
            if (git_reference_create(&nr, c->repo, bn, &id, 1, reflog)) code = gp_lg2(c, "commit");
        } else if (git_reference_create(&nr, c->repo, "HEAD", &id, 1, reflog)) code = gp_lg2(c, "commit");
    }
    git_reference_free(h); git_reference_free(nr);
    if (!code) { if (out) git_oid_cpy(out, &id); commit_summary(c, &id, !head); }
out:
    git_signature_free(author); git_signature_free(committer);
    for (size_t i = 0; i < 8; i++) git_commit_free(extra[i]);
    git_commit_free(head);
    git_tree_free(tree);
    return code;
}

static int read_merge_heads(gp_ctx *c, git_oid *ids, size_t max, size_t *n)
{
    *n = 0;
    char *d = read_git_file(c, "MERGE_HEAD");
    if (!d) return 0;
    for (char *l = strtok(d, "\n"); l && *n < max; l = strtok(NULL, "\n")) if (!git_oid_fromstr(&ids[*n], l)) (*n)++;
    free(d);
    return 0;
}

int gp_cmd_commit(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int amend = gp_has(c, "--amend"), allow_empty = gp_has(c, "--allow-empty"), no_edit = gp_has(c, "--no-edit");
    int signoff = gp_has(c, "--signoff") || gp_has(c, "-s"), all = gp_has(c, "-a") || gp_has(c, "--all");
    const char *cleanup = gp_optval(c, "--cleanup=");
    buf_t msg; buf_init(&msg);
    int have_msg = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *a = c->argv[i];
        if ((!strcmp(a, "-m") || !strcmp(a, "--message")) && i + 1 < c->argc) {
            if (have_msg) buf_adds(&msg, "\n\n");
            buf_adds(&msg, c->argv[++i]); have_msg = 1;
        } else if (!strncmp(a, "--message=", 10)) { if (have_msg) buf_adds(&msg, "\n\n"); buf_adds(&msg, a + 10); have_msg = 1; }
        else if ((!strcmp(a, "-F") || !strcmp(a, "--file")) && i + 1 < c->argc) {
            const char *f = c->argv[++i];
            if (!strcmp(f, "-")) buf_add(&msg, c->in ? c->in : "", c->inlen);
            else {
                char abs[2048], nat[2100], *d = NULL; size_t n;
                snprintf(abs, sizeof abs, "%s%s%s", f[0] == '/' ? "" : c->cwd, f[0] == '/' ? "" : "/", f);
                if (path_to_native(abs, nat, sizeof nat) || plat_read_file(nat, &d, &n, 0)) { buf_free(&msg); return gp_fatal(c, "could not read log file '%s'", f); }
                buf_add(&msg, d, n); free(d);
            }
            have_msg = 1;
        }
    }
    git_oid mh[8]; size_t nmh = 0;
    read_merge_heads(c, mh, 8, &nmh);
    if (!have_msg) {
        /* --no-edit / GIT_EDITOR=: : the prepared message (MERGE_MSG, or the amended commit's) */
        char *m = read_git_file(c, "MERGE_MSG");
        if (!m) m = read_git_file(c, "SQUASH_MSG");
        if (m) { buf_adds(&msg, m); free(m); have_msg = 1; }
        else if (amend) {
            git_object *o = NULL;
            if (!gp_revparse(c, "HEAD", &o)) { git_commit *h = NULL; git_object_peel((git_object **)&h, o, GIT_OBJECT_COMMIT); if (h) { buf_adds(&msg, git_commit_message(h)); git_commit_free(h); have_msg = 1; } git_object_free(o); }
        }
        const char *ed = gp_getenv(c, "GIT_EDITOR");
        if (!have_msg && !no_edit && !(ed && !strcmp(ed, ":"))) { buf_free(&msg); return gp_fatal(c, "no commit message given (PawHub has no editor)"); }
    }
    if (all) {
        git_index *idx = NULL;
        if (!git_repository_index(&idx, c->repo)) { git_index_update_all(idx, NULL, NULL, NULL); git_index_write(idx); git_index_free(idx); }
    }
    int strip = cleanup ? !strcmp(cleanup, "strip") : !gp_has(c, "-F") && !gp_has(c, "--file") && !gp_has(c, "-m");
    if (nmh || (!have_msg)) strip = 1;
    char *m = clean_message(msg.p ? msg.p : "", strip);
    buf_free(&msg);
    if (signoff) {
        git_signature *s = NULL;
        if (!gp_signature(c, &s, 1)) {
            buf_t b; buf_init(&b);
            buf_adds(&b, m);
            char line[600];
            snprintf(line, sizeof line, "Signed-off-by: %s <%s>", s->name, s->email);
            if (!strstr(m, line)) {
                git_message_trailer_array arr = { 0 };
                int has = !git_message_trailers(&arr, m) && arr.count;
                git_message_trailer_array_free(&arr);
                git_error_clear();
                buf_adds(&b, has ? "" : "\n");
                buf_adds(&b, line); buf_addc(&b, '\n');
            }
            free(m);
            m = strdup(b.p);
            buf_free(&b);
            git_signature_free(s);
        }
    }
    if (!*m && !gp_has(c, "--allow-empty-message")) { free(m); gp_err(c, "Aborting commit due to empty commit message.\n"); return 1; }
    const git_oid *ep[8];
    for (size_t i = 0; i < nmh; i++) ep[i] = &mh[i];
    int code = gp_commit_index(c, m, amend, allow_empty || nmh > 0 || gp_getenv(c, "PAWHUB_CHERRY") != NULL, ep, nmh, NULL, NULL);
    free(m);
    if (!code) {
        git_repository_state_cleanup(c->repo);
        remove_git_file(c, "SQUASH_MSG");
        git_error_clear();
    }
    return code;
}

int gp_cmd_commit_tree(gp_ctx *c);
int gp_cmd_commit_tree(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *tree = NULL, *msg = NULL;
    git_commit *parents[8]; size_t np = 0;
    int code = 0;
    for (int i = 1; i < c->argc && !code; i++) {
        const char *a = c->argv[i];
        if (!strcmp(a, "-p") && i + 1 < c->argc) {
            git_commit *p = NULL;
            if (gp_resolve_commit(c, c->argv[++i], &p)) code = gp_fatal(c, "not a valid object name %s", c->argv[i]);
            else if (np < 8) parents[np++] = p;
        } else if (!strcmp(a, "-m") && i + 1 < c->argc) msg = c->argv[++i];
        else if (a[0] != '-') tree = a;
    }
    git_object *to = NULL, *t = NULL;
    if (!code && (!tree || gp_revparse(c, tree, &to) || git_object_peel(&t, to, GIT_OBJECT_TREE))) code = gp_fatal(c, "not a valid tree object");
    git_signature *a = NULL, *cm = NULL;
    if (!code && !(code = gp_signature(c, &a, 0)) && !(code = gp_signature(c, &cm, 1))) {
        git_oid id;
        char *m = malloc(strlen(msg ? msg : "") + 2);
        sprintf(m, "%s\n", msg ? msg : "");
        if (git_commit_create(&id, c->repo, NULL, a, cm, NULL, m, (git_tree *)t, np, (const git_commit **)parents)) code = gp_lg2(c, "commit-tree");
        else { char hex[GIT_OID_MAX_HEXSIZE + 1]; gp_oid_str(&id, hex); gp_printf(c, "%s\n", hex); }
        free(m);
    }
    git_signature_free(a); git_signature_free(cm);
    git_object_free(to); git_object_free(t);
    for (size_t i = 0; i < np; i++) git_commit_free(parents[i]);
    return code;
}

/* ---------------------------------------------------------------- stash ------------------- */
static int stash_index(const char *s)
{
    if (!s) return 0;
    const char *b = strstr(s, "@{");
    return b ? atoi(b + 2) : atoi(s);
}

typedef struct { const git_oid *want; size_t idx; int found; } stfind;

static int stash_find_cb(size_t index, const char *message, const git_oid *id, void *payload)
{
    stfind *f = payload;
    (void)message;
    if (git_oid_equal(id, f->want)) { f->idx = index; f->found = 1; return 1; }
    return 0;
}

int gp_cmd_stash(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *sub = c->argc > 1 ? c->argv[1] : "push";
    const char *msg = NULL, *ref = NULL;
    for (int i = 2; i < c->argc; i++) {
        const char *a = c->argv[i];
        if (!strcmp(a, "-m") && i + 1 < c->argc) msg = c->argv[++i];
        else if (a[0] != '-' && !ref) ref = a;
    }
    if (!strcmp(sub, "push") || !strcmp(sub, "save")) {
        git_signature *s = NULL;
        int code = gp_signature(c, &s, 1);
        if (code) return code;
        git_oid id;
        unsigned flags = GIT_STASH_DEFAULT;
        if (gp_has(c, "-u") || gp_has(c, "--include-untracked")) flags |= GIT_STASH_INCLUDE_UNTRACKED;
        int e = git_stash_save(&id, c->repo, s, msg, flags);
        git_signature_free(s);
        if (e == GIT_ENOTFOUND) { git_error_clear(); gp_puts(c, "No local changes to save\n"); return 0; }
        if (e) return gp_lg2(c, "stash");
        char bn[512] = "";
        git_reference *h = NULL;
        if (!git_repository_head(&h, c->repo)) { snprintf(bn, sizeof bn, "%s", git_reference_shorthand(h)); git_reference_free(h); }
        git_error_clear();
        gp_printf(c, "Saved working directory and index state On %s: %s\n", bn, msg ? msg : "");
        return 0;
    }
    if (!strcmp(sub, "pop") || !strcmp(sub, "apply")) {
        git_stash_apply_options ao = GIT_STASH_APPLY_OPTIONS_INIT;
        ao.flags = GIT_STASH_APPLY_REINSTATE_INDEX;
        size_t i = (size_t)stash_index(ref);
        int e = !strcmp(sub, "pop") ? git_stash_pop(c->repo, i, &ao) : git_stash_apply(c->repo, i, &ao);
        if (e == GIT_ENOTFOUND) { git_error_clear(); return gp_fatal(c, "log for 'stash' only has 0 entries"); }
        if (e == GIT_ECONFLICT || e == GIT_EMERGECONFLICT) {
            git_error_clear();
            gp_err(c, "error: Your local changes to the following files would be overwritten by merge:\n\nPlease commit your changes or stash them before you merge.\nAborting\n");
            return 1;
        }
        if (e) return gp_lg2(c, "stash");
        return 0;
    }
    if (!strcmp(sub, "drop")) {
        size_t i = (size_t)stash_index(ref);
        if (git_stash_drop(c->repo, i)) return gp_lg2(c, "stash drop");
        gp_printf(c, "Dropped %s\n", ref ? ref : "refs/stash@{0}");
        return 0;
    }
    if (!strcmp(sub, "store")) {
        if (!ref) return gp_fatal(c, "\"git stash store\" requires one <commit> argument");
        git_object *o = NULL;
        if (gp_revparse(c, ref, &o)) return gp_fatal(c, "%s: not a valid revision", ref);
        git_reference *r = NULL;
        int e = git_reference_create(&r, c->repo, "refs/stash", git_object_id(o), 1, msg ? msg : "Created via \"git stash store\".");
        /* libgit2 writes the reflog only for refs that have one: make sure refs/stash does */
        git_reference_free(r);
        git_object_free(o);
        return e ? gp_lg2(c, "stash store") : 0;
    }
    if (!strcmp(sub, "show")) {
        git_commit *cm = NULL;
        if (gp_resolve_commit(c, ref ? ref : "refs/stash", &cm)) { gp_err(c, "error: %s is not a valid reference\n", ref ? ref : "refs/stash"); return 1; }
        int raw = gp_has(c, "--raw"), num = gp_has(c, "--numstat"), z = gp_has(c, "-z");
        int gp_print_commit_diff(gp_ctx *, git_commit *, int, int, int, int, int, int, int, int, int, const char *const *, size_t, int);
        gp_print_commit_diff(c, cm, 0, raw, num, 0, 0, !raw && !num, z, 1, 0, NULL, 0, 1);
        /* stash.showIncludeUntracked: the untracked files of the third parent */
        if (git_commit_parentcount(cm) > 2 && gp_repo_cfg_bool(c, "stash.showIncludeUntracked", 0)) {
            git_commit *u = NULL;
            if (!git_commit_parent(&u, cm, 2)) { gp_print_commit_diff(c, u, 99, raw, num, 0, 0, !raw && !num, z, 0, 0, NULL, 0, 1); git_commit_free(u); }
        }
        git_commit_free(cm);
        return 0;
    }
    if (!strcmp(sub, "list")) {
        int gp_cmd_log(gp_ctx *);
        return gp_fatal(c, "use git log -g refs/stash");
    }
    (void)stash_find_cb;
    return gp_fatal(c, "PawHub does not support 'git stash %s'", sub);
}

/* ---------------------------------------------------------------- check-ignore ------------- */
int gp_cmd_check_ignore(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int z = gp_has(c, "-z"), any = 0;
    size_t n = 0;
    char **paths;
    if (gp_has(c, "--stdin")) paths = stdin_paths(c, z, &n);
    else {
        paths = calloc((size_t)c->argc + 1, sizeof *paths);
        for (int i = 1; i < c->argc; i++) if (c->argv[i][0] != '-') paths[n++] = gp_rel_path(c, c->argv[i]);
    }
    for (size_t i = 0; i < n; i++) {
        int ig = 0;
        if (!git_ignore_path_is_ignored(&ig, c->repo, paths[i]) && ig) { gp_printf(c, "%s%c", paths[i], z ? 0 : '\n'); any = 1; }
        git_error_clear();
    }
    free_paths(paths, n);
    return any ? 0 : 1;
}
