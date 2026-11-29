/*
 * git diff / diff-index / show and the diff output shared with log and stash show
 * (lib/git/diff.ts, diff-index.ts, show.ts, log.ts parseRawLogWithNumstat, lib/diff-parser.ts).
 *
 * Output forms: --raw (":<m1> <m2> <abbrev> <abbrev> <S>" + paths), --numstat, --name-only,
 * --name-status, -p / --patch-with-raw (raw, an extra NUL with -z, then the patch), --check
 * (leftover conflict markers). Binary files print "Binary files a/x and b/x differ", never a
 * binary patch: Desktop's parser needs a patch without NUL bytes.
 */
#include "gp.h"
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    int raw, numstat, name_only, name_status, patch, check, z, stat, quiet;
    int renames, copies, ignore_ws, cached, merge_base, no_index, exit_code, unified;
} dopt;

static void abbrev(gp_ctx *c, const git_oid *id, char out[GIT_OID_MAX_HEXSIZE + 1])
{
    if (git_oid_is_zero(id)) { strcpy(out, "0000000"); return; }
    /* git's default: 7 characters, more when that is ambiguous; one prefix lookup per id */
    gp_oid_str(id, out);
    git_odb *odb = NULL;
    if (c->repo && !git_repository_odb(&odb, c->repo)) {
        for (size_t l = 7; l < 40; l++) {
            git_oid full;
            size_t len; git_object_t t;
            git_oid sid; memset(&sid, 0, sizeof sid);
            if (git_oid_fromstrn(&sid, out, l)) break;
            int r = git_odb_exists_prefix(&full, odb, &sid, l);
            (void)len; (void)t;
            if (r != GIT_EAMBIGUOUS) { out[l] = 0; break; }
        }
        git_odb_free(odb);
    } else out[7] = 0;
    git_error_clear();
}

static char status_char(git_delta_t s)
{
    switch (s) {
    case GIT_DELTA_ADDED: return 'A'; case GIT_DELTA_DELETED: return 'D'; case GIT_DELTA_MODIFIED: return 'M';
    case GIT_DELTA_RENAMED: return 'R'; case GIT_DELTA_COPIED: return 'C'; case GIT_DELTA_TYPECHANGE: return 'T';
    case GIT_DELTA_UNTRACKED: return 'A'; case GIT_DELTA_CONFLICTED: return 'U'; default: return 'X';
    }
}

static void put_path(buf_t *b, const char *p, int z)
{
    buf_adds(b, p);
    buf_addc(b, z ? 0 : '\n');
}

typedef struct { buf_t *b; } pctx;

static int print_cb(const git_diff_delta *d, const git_diff_hunk *h, const git_diff_line *l, void *payload)
{
    buf_t *b = payload;
    (void)d; (void)h;
    switch (l->origin) {
    case GIT_DIFF_LINE_CONTEXT: case GIT_DIFF_LINE_ADDITION: case GIT_DIFF_LINE_DELETION:
        buf_addc(b, l->origin);
        break;
    default: break;
    }
    buf_add(b, l->content, l->content_len);
    return 0;
}

/* everything Desktop asks of one diff */
int gp_emit_diff(gp_ctx *c, git_diff *diff, const dopt *o)
{
    buf_t b; buf_init(&b);
    size_t n = git_diff_num_deltas(diff);
    char h1[GIT_OID_MAX_HEXSIZE + 1], h2[GIT_OID_MAX_HEXSIZE + 1];
    int any = 0;
    if (o->raw) {
        for (size_t i = 0; i < n; i++) {
            const git_diff_delta *d = git_diff_get_delta(diff, i);
            abbrev(c, &d->old_file.id, h1);
            abbrev(c, &d->new_file.id, h2);
            /* the worktree side of an unstaged change has no object id yet */
            if (!(d->new_file.flags & GIT_DIFF_FLAG_VALID_ID) && d->status != GIT_DELTA_DELETED) strcpy(h2, "0000000");
            unsigned m1 = d->status == GIT_DELTA_ADDED || d->status == GIT_DELTA_UNTRACKED ? 0 : d->old_file.mode;
            unsigned m2 = d->status == GIT_DELTA_DELETED ? 0 : d->new_file.mode;
            buf_printf(&b, ":%06o %06o %s %s %c", m1, m2, h1, h2, status_char(d->status));
            if (d->status == GIT_DELTA_RENAMED || d->status == GIT_DELTA_COPIED) buf_printf(&b, "%03d", d->similarity);
            if (o->z) {
                buf_addc(&b, 0);
                if (d->status == GIT_DELTA_RENAMED || d->status == GIT_DELTA_COPIED) put_path(&b, d->old_file.path, 1);
                put_path(&b, d->new_file.path, 1);
            } else {
                buf_addc(&b, '\t');
                if (d->status == GIT_DELTA_RENAMED || d->status == GIT_DELTA_COPIED) { buf_adds(&b, d->old_file.path); buf_addc(&b, '\t'); }
                put_path(&b, d->new_file.path, 0);
            }
            any = 1;
        }
    }
    if (o->name_only || o->name_status) {
        for (size_t i = 0; i < n; i++) {
            const git_diff_delta *d = git_diff_get_delta(diff, i);
            if (o->name_status) {
                buf_addc(&b, status_char(d->status));
                if (d->status == GIT_DELTA_RENAMED || d->status == GIT_DELTA_COPIED) buf_printf(&b, "%03d", d->similarity);
                buf_addc(&b, o->z ? 0 : '\t');
                if (d->status == GIT_DELTA_RENAMED || d->status == GIT_DELTA_COPIED) { buf_adds(&b, d->old_file.path); buf_addc(&b, o->z ? 0 : '\t'); }
            }
            put_path(&b, d->new_file.path, o->z);
        }
    }
    if (o->numstat || o->check) {
        for (size_t i = 0; i < n && !gp_cancelled(c); i++) {
            const git_diff_delta *d = git_diff_get_delta(diff, i);
            if (o->check && d->status == GIT_DELTA_CONFLICTED) {
                /* an unmerged file: the markers in the working tree file */
                char abs[2048], nat[2100], *data = NULL; size_t len = 0;
                snprintf(abs, sizeof abs, "%s%s", git_repository_workdir(c->repo), d->new_file.path);
                if (path_to_native(abs, nat, sizeof nat) || plat_read_file(nat, &data, &len, 0)) continue;
                int line = 1;
                for (size_t k = 0; k < len; ) {
                    const char *e = memchr(data + k, '\n', len - k);
                    size_t l = e ? (size_t)(e - (data + k)) : len - k;
                    const char *s = data + k;
                    if (l >= 7 && (!memcmp(s, "<<<<<<<", 7) || !memcmp(s, ">>>>>>>", 7) || !memcmp(s, "=======", 7) || !memcmp(s, "|||||||", 7)) &&
                        (l == 7 || s[7] == ' ' || s[7] == '\r')) {
                        buf_printf(&b, "%s:%d: leftover conflict marker\n", d->new_file.path, line);
                        any = 1;
                    }
                    line++;
                    k += l + 1;
                }
                free(data);
                continue;
            }
            git_patch *p = NULL;
            if (git_patch_from_diff(&p, diff, i)) { git_error_clear(); continue; }
            const git_diff_delta *pd = git_patch_get_delta(p);
            if (o->check) {
                /* leftover conflict markers in added lines: "<path>:<line>: leftover conflict marker" */
                for (size_t h = 0; h < git_patch_num_hunks(p); h++) {
                    size_t nl = 0;
                    git_patch_get_hunk(NULL, &nl, p, h);
                    for (size_t k = 0; k < nl; k++) {
                        const git_diff_line *l = NULL;
                        if (git_patch_get_line_in_hunk(&l, p, h, k) || l->origin != GIT_DIFF_LINE_ADDITION) continue;
                        if (l->content_len >= 7 && (!memcmp(l->content, "<<<<<<<", 7) || !memcmp(l->content, ">>>>>>>", 7) ||
                            !memcmp(l->content, "=======", 7) || !memcmp(l->content, "|||||||", 7))) {
                            buf_printf(&b, "%s:%d: leftover conflict marker\n", d->new_file.path, l->new_lineno);
                            any = 1;
                        }
                    }
                }
            } else {
                size_t ctx = 0, add = 0, del = 0;
                int binary = (pd->flags & GIT_DIFF_FLAG_BINARY) != 0;
                if (!binary) git_patch_line_stats(&ctx, &add, &del, p);
                if (binary) buf_adds(&b, "-\t-\t"); else buf_printf(&b, "%lu\t%lu\t", (unsigned long)add, (unsigned long)del);
                if (d->status == GIT_DELTA_RENAMED || d->status == GIT_DELTA_COPIED) {
                    if (o->z) { buf_addc(&b, 0); put_path(&b, d->old_file.path, 1); put_path(&b, d->new_file.path, 1); }
                    else buf_printf(&b, "%s => %s\n", d->old_file.path, d->new_file.path);
                } else put_path(&b, d->new_file.path, o->z);
            }
            git_patch_free(p);
        }
    }
    if (o->patch) {
        if (o->raw && o->z && n) buf_addc(&b, 0);
        else if (o->raw && n) buf_addc(&b, '\n');
        git_diff_print(diff, GIT_DIFF_FORMAT_PATCH, print_cb, &b);
        git_error_clear();
    }
    if (n) any = 1;
    gp_write(c, b.p, b.n);
    buf_free(&b);
    return any;
}

static void diff_options(const dopt *o, git_diff_options *d, char **paths, size_t np)
{
    d->flags |= GIT_DIFF_INCLUDE_TYPECHANGE;
    if (o->ignore_ws) d->flags |= GIT_DIFF_IGNORE_WHITESPACE;
    if (o->unified >= 0) d->context_lines = (uint32_t)o->unified;
    d->pathspec.strings = paths; d->pathspec.count = np;
    d->id_abbrev = 7;
}

static void find_similar(git_diff *diff, const dopt *o)
{
    if (!o->renames && !o->copies) return;
    git_diff_find_options f = GIT_DIFF_FIND_OPTIONS_INIT;
    f.flags = GIT_DIFF_FIND_RENAMES | (o->copies ? GIT_DIFF_FIND_COPIES : 0);
    git_diff_find_similar(diff, &f);
    git_error_clear();
}

/* the diff of a commit against one parent (log --raw/--numstat/-p, stash show) */
int gp_print_commit_diff(gp_ctx *c, git_commit *cm, int parent, int raw, int numstat, int name_only, int name_status,
                         int patch, int z, int renames, int copies, const char *const *paths, size_t npaths, int first)
{
    dopt o;
    memset(&o, 0, sizeof o);
    o.raw = raw; o.numstat = numstat; o.name_only = name_only; o.name_status = name_status; o.patch = patch; o.z = z;
    o.renames = renames; o.copies = copies; o.unified = -1;
    o.ignore_ws = gp_has(c, "-w") || gp_has(c, "--ignore-all-space");
    (void)first;
    git_tree *t = NULL, *pt = NULL;
    git_commit *p = NULL;
    if (git_commit_tree(&t, cm)) return gp_lg2(c, "tree");
    if ((unsigned)parent < git_commit_parentcount(cm) && !git_commit_parent(&p, cm, (unsigned)parent)) git_commit_tree(&pt, p);
    git_diff_options d = GIT_DIFF_OPTIONS_INIT;
    diff_options(&o, &d, (char **)paths, npaths);
    git_diff *diff = NULL;
    int r = git_diff_tree_to_tree(&diff, c->repo, pt, t, &d);
    if (!r) {
        find_similar(diff, &o);
        gp_emit_diff(c, diff, &o);
        git_diff_free(diff);
    }
    git_tree_free(t); git_tree_free(pt); git_commit_free(p);
    git_error_clear();
    return 0;
}

static int parse_dopt(gp_ctx *c, dopt *o, int i)
{
    const char *a = c->argv[i];
    if (!strcmp(a, "--raw")) o->raw = 1;
    else if (!strcmp(a, "--numstat")) o->numstat = 1;
    else if (!strcmp(a, "--name-only")) o->name_only = 1;
    else if (!strcmp(a, "--name-status")) o->name_status = 1;
    else if (!strcmp(a, "-p") || !strcmp(a, "-u") || !strcmp(a, "--patch")) o->patch = 1;
    else if (!strcmp(a, "--patch-with-raw")) o->patch = o->raw = 1;
    else if (!strcmp(a, "--check")) o->check = 1;
    else if (!strcmp(a, "-z")) o->z = 1;
    else if (!strcmp(a, "--stat")) o->stat = 1;
    else if (!strcmp(a, "--quiet")) o->quiet = o->exit_code = 1;
    else if (!strcmp(a, "--exit-code")) o->exit_code = 1;
    else if (!strncmp(a, "-M", 2) || !strncmp(a, "--find-renames", 14)) o->renames = 1;
    else if (!strncmp(a, "-C", 2) || !strncmp(a, "--find-copies", 13)) o->copies = o->renames = 1;
    else if (!strcmp(a, "--no-renames")) o->renames = o->copies = -1;
    else if (!strcmp(a, "-w") || !strcmp(a, "--ignore-all-space")) o->ignore_ws = 1;
    else if (!strcmp(a, "--cached") || !strcmp(a, "--staged")) o->cached = 1;
    else if (!strcmp(a, "--merge-base")) o->merge_base = 1;
    else if (!strcmp(a, "--no-index")) o->no_index = 1;
    else if (!strncmp(a, "--unified=", 10)) o->unified = atoi(a + 10);
    else if (!strncmp(a, "-U", 2) && a[2]) o->unified = atoi(a + 2);
    else return 0;
    return 1;
}

static git_tree *tree_of(gp_ctx *c, const char *spec, int *bad)
{
    git_object *o = NULL, *t = NULL;
    if (gp_revparse(c, spec, &o) || git_object_peel(&t, o, GIT_OBJECT_TREE)) {
        git_object_free(o);
        git_error_clear();
        *bad = 1;
        return NULL;
    }
    git_object_free(o);
    return (git_tree *)t;
}

/* --no-index: two files outside any repository (Desktop: /dev/null and a new file) */
static int diff_no_index(gp_ctx *c, dopt *o, const char *a, const char *b)
{
    char *da = NULL, *db = NULL; size_t la = 0, lb = 0;
    char pa[2048], pb[2048];
    int dev_a = !strcmp(a, "/dev/null"), dev_b = !strcmp(b, "/dev/null");
    if (!dev_a) {
        char abs[2048]; snprintf(abs, sizeof abs, "%s%s%s", a[0] == '/' ? "" : c->cwd, a[0] == '/' ? "" : "/", a);
        if (path_to_native(abs, pa, sizeof pa) || plat_read_file(pa, &da, &la, 0)) return gp_fatal(c, "Could not access '%s'", a);
    }
    if (!dev_b) {
        char abs[2048]; snprintf(abs, sizeof abs, "%s%s%s", b[0] == '/' ? "" : c->cwd, b[0] == '/' ? "" : "/", b);
        if (path_to_native(abs, pb, sizeof pb) || plat_read_file(pb, &db, &lb, 0)) { free(da); return gp_fatal(c, "Could not access '%s'", b); }
    }
    if ((!dev_a && !dev_b && la == lb && !memcmp(da, db, la)) || (dev_a && dev_b)) { free(da); free(db); return 0; }
    git_diff_options d = GIT_DIFF_OPTIONS_INIT;
    diff_options(o, &d, NULL, 0);
    git_patch *p = NULL;
    const char *na = dev_a ? b : a, *nb = dev_b ? a : b;
    if (git_patch_from_buffers(&p, dev_a ? NULL : da, la, na, dev_b ? NULL : db, lb, nb, &d)) {
        free(da); free(db);
        return gp_lg2(c, "diff");
    }
    buf_t out; buf_init(&out);
    const git_diff_delta *dl = git_patch_get_delta(p);
    if (o->raw) {
        unsigned m1 = dev_a ? 0 : 0100644, m2 = dev_b ? 0 : 0100644;
        buf_printf(&out, ":%06o %06o 0000000 0000000 %c", m1, m2, dev_a ? 'A' : dev_b ? 'D' : 'M');
        if (o->z) { buf_addc(&out, 0); put_path(&out, dev_a ? b : a, 1); }
        else { buf_addc(&out, '\t'); put_path(&out, dev_a ? b : a, 0); }
    }
    if (o->numstat) {
        size_t cx, ad, de;
        if (dl->flags & GIT_DIFF_FLAG_BINARY) buf_adds(&out, "-\t-\t");
        else { git_patch_line_stats(&cx, &ad, &de, p); buf_printf(&out, "%lu\t%lu\t", (unsigned long)ad, (unsigned long)de); }
        put_path(&out, dev_a ? b : a, o->z);
    }
    if (o->patch) {
        if (o->raw) buf_addc(&out, o->z ? 0 : '\n');
        git_buf pb2 = GIT_BUF_INIT;
        if (!git_patch_to_buf(&pb2, p)) buf_add(&out, pb2.ptr, pb2.size);
        git_buf_dispose(&pb2);
    }
    gp_write(c, out.p, out.n);
    buf_free(&out);
    git_patch_free(p);
    free(da); free(db);
    return 1;     /* --no-index exits 1 when the files differ */
}

int gp_cmd_diff(gp_ctx *c)
{
    dopt o;
    memset(&o, 0, sizeof o);
    o.unified = -1;
    int dd = gp_dashdash(c);
    const char *revs[2] = { NULL, NULL };
    int nrev = 0, eoo = 0;
    for (int i = 1; i < dd; i++) {
        const char *a = c->argv[i];
        if (!eoo && a[0] == '-' && a[1]) {
            if (!strcmp(a, "--end-of-options")) eoo = 1;
            else parse_dopt(c, &o, i);      /* --no-ext-diff, --no-color, --no-textconv, --format=: ignored */
            continue;
        }
        if (nrev < 2) revs[nrev++] = a;
    }
    if (!o.raw && !o.numstat && !o.name_only && !o.name_status && !o.check && !o.quiet) o.patch = 1;
    if (o.no_index) {
        const char *a = dd + 1 < c->argc ? c->argv[dd + 1] : revs[0];
        const char *b = dd + 2 < c->argc ? c->argv[dd + 2] : revs[1];
        if (!a || !b) return gp_fatal(c, "usage: git diff --no-index <path> <path>");
        return diff_no_index(c, &o, a, b);
    }
    if (gp_repo(c)) return 128;
    char **paths = NULL; size_t np = 0;
    if (dd < c->argc) {
        paths = calloc((size_t)(c->argc - dd), sizeof *paths);
        for (int i = dd + 1; i < c->argc; i++) paths[np++] = gp_rel_path(c, c->argv[i]);
    }
    /* "A..B" and "A...B" as one argument */
    char ra[512] = "", rb[512] = "";
    if (nrev == 1 && strstr(revs[0], "..")) {
        const char *dots = strstr(revs[0], "...");
        int three = dots != NULL;
        if (!dots) dots = strstr(revs[0], "..");
        snprintf(ra, sizeof ra, "%.*s", (int)(dots - revs[0]), revs[0]);
        snprintf(rb, sizeof rb, "%s", dots + (three ? 3 : 2));
        revs[0] = ra[0] ? ra : "HEAD"; revs[1] = rb[0] ? rb : "HEAD"; nrev = 2;
        if (three) o.merge_base = 1;
    }
    git_diff_options d = GIT_DIFF_OPTIONS_INIT;
    diff_options(&o, &d, paths, np);
    /* git diff finds renames by default (diff.renames) */
    if (!o.renames) o.renames = gp_repo_cfg_bool(c, "diff.renames", 1);
    if (o.renames < 0) o.renames = o.copies = 0;
    git_diff *diff = NULL;
    int bad = 0, r = 0;
    git_index *idx = NULL;
    git_repository_index(&idx, c->repo);
    if (nrev == 0) {
        if (o.cached) {
            git_tree *h = tree_of(c, "HEAD", &bad);
            r = git_diff_tree_to_index(&diff, c->repo, h, idx, &d);
            git_tree_free(h);
            bad = 0;
        } else {
            d.flags |= GIT_DIFF_SHOW_UNTRACKED_CONTENT;
            r = git_diff_index_to_workdir(&diff, c->repo, idx, &d);
        }
    } else if (nrev == 1) {
        git_tree *t = tree_of(c, revs[0], &bad);
        /* with unmerged entries the index has no content to compare: git takes the worktree file */
        if (!bad) r = o.cached ? git_diff_tree_to_index(&diff, c->repo, t, idx, &d)
                    : (idx && git_index_has_conflicts(idx)) ? git_diff_tree_to_workdir(&diff, c->repo, t, &d)
                    : git_diff_tree_to_workdir_with_index(&diff, c->repo, t, &d);
        git_tree_free(t);
    } else {
        const char *a = revs[0];
        char mb[GIT_OID_MAX_HEXSIZE + 1];
        if (o.merge_base) {
            git_object *oa = NULL, *ob = NULL;
            git_oid base;
            if (!gp_revparse(c, revs[0], &oa) && !gp_revparse(c, revs[1], &ob)) {
                git_object *ca = NULL, *cb = NULL;
                git_object_peel(&ca, oa, GIT_OBJECT_COMMIT); git_object_peel(&cb, ob, GIT_OBJECT_COMMIT);
                if (ca && cb && !git_merge_base(&base, c->repo, git_object_id(ca), git_object_id(cb))) { gp_oid_str(&base, mb); a = mb; }
                else bad = 1;
                git_object_free(ca); git_object_free(cb);
            } else bad = 1;
            git_object_free(oa); git_object_free(ob);
            git_error_clear();
        }
        git_tree *ta = bad ? NULL : tree_of(c, a, &bad), *tb = bad ? NULL : tree_of(c, revs[1], &bad);
        if (!bad) r = git_diff_tree_to_tree(&diff, c->repo, ta, tb, &d);
        git_tree_free(ta); git_tree_free(tb);
        if (bad) {
            /* which one is bad: git names the argument */
            git_object *x = NULL;
            const char *which = gp_revparse(c, revs[0], &x) ? revs[0] : revs[1];
            git_object_free(x);
            revs[0] = which;
        }
    }
    git_index_free(idx);
    int code = 0;
    if (bad) code = gp_fatal(c, "bad revision '%s'", revs[0]);
    else if (r) code = gp_lg2(c, "diff");
    else {
        find_similar(diff, &o);
        int any = o.quiet ? git_diff_num_deltas(diff) > 0 : gp_emit_diff(c, diff, &o);
        if (o.check) code = any ? 2 : 0;
        else if (o.exit_code) code = git_diff_num_deltas(diff) > 0;
        git_diff_free(diff);
    }
    for (size_t i = 0; i < np; i++) free(paths[i]);
    free(paths);
    return code;
}

/* diff-index --cached --name-status --no-renames -z <tree-ish> -- */
int gp_cmd_diff_index(gp_ctx *c)
{
    dopt o;
    memset(&o, 0, sizeof o);
    o.unified = -1;
    const char *rev = NULL;
    int dd = gp_dashdash(c);
    for (int i = 1; i < dd; i++) {
        if (c->argv[i][0] == '-') parse_dopt(c, &o, i);
        else if (!rev) rev = c->argv[i];
    }
    if (!rev) return gp_fatal(c, "usage: git diff-index [<options>] <tree-ish> [<path>...]");
    if (gp_repo(c)) return 128;
    if (!o.raw && !o.name_only && !o.name_status && !o.numstat && !o.patch) o.raw = 1;
    int bad = 0;
    git_tree *t = tree_of(c, rev, &bad);
    if (bad) return gp_fatal(c, "bad revision '%s'", rev);
    char **paths = NULL; size_t np = 0;
    if (dd < c->argc) {
        paths = calloc((size_t)(c->argc - dd), sizeof *paths);
        for (int i = dd + 1; i < c->argc; i++) paths[np++] = gp_rel_path(c, c->argv[i]);
    }
    git_diff_options d = GIT_DIFF_OPTIONS_INIT;
    diff_options(&o, &d, paths, np);
    git_diff *diff = NULL;
    git_index *idx = NULL;
    git_repository_index(&idx, c->repo);
    int r = o.cached ? git_diff_tree_to_index(&diff, c->repo, t, idx, &d) : git_diff_tree_to_workdir_with_index(&diff, c->repo, t, &d);
    int code = 0;
    if (r) code = gp_lg2(c, "diff-index");
    else {
        if (o.renames > 0) find_similar(diff, &o);
        gp_emit_diff(c, diff, &o);
        git_diff_free(diff);
    }
    git_index_free(idx);
    git_tree_free(t);
    for (size_t i = 0; i < np; i++) free(paths[i]);
    free(paths);
    return code;
}

int gp_cmd_diff_tree(gp_ctx *c)
{
    /* diff-tree <a> <b> or <commit>: as diff of the two trees */
    return gp_cmd_diff(c);
}

/* show <rev>:<path> (a blob, raw bytes), show <commit> (header and patch) */
int gp_cmd_show(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int dd = gp_dashdash(c), eoo = 0;
    const char *spec = NULL;
    for (int i = 1; i < dd; i++) {
        const char *a = c->argv[i];
        if (!eoo && a[0] == '-' && a[1]) { if (!strcmp(a, "--end-of-options")) eoo = 1; continue; }
        if (!spec) spec = a;
    }
    if (!spec) spec = "HEAD";
    git_object *o = NULL;
    if (spec[0] == ':' && spec[1] >= '0' && spec[1] <= '3' && spec[2] == ':') {
        /* :<stage>:<path> from the index */
        git_index *idx = NULL;
        const git_index_entry *e = NULL;
        if (!git_repository_index(&idx, c->repo)) e = git_index_get_bypath(idx, spec + 3, spec[1] - '0');
        int ok = e && !git_object_lookup(&o, c->repo, &e->id, GIT_OBJECT_BLOB);
        git_index_free(idx);
        git_error_clear();
        if (!ok) return gp_fatal(c, "path '%s' is in the index, but not at stage %c", spec + 3, spec[1]);
    } else if (gp_revparse(c, spec, &o)) {
        /* git's messages for <rev>:<path> that Desktop matches (PathExistsButNotInRef) */
        const char *colon = strchr(spec, ':');
        if (colon && colon != spec) {
            char rev[512];
            snprintf(rev, sizeof rev, "%.*s", (int)(colon - spec), spec);
            const char *path = colon + 1;
            char abs[2048], nat[2100];
            fstat_t st;
            snprintf(abs, sizeof abs, "%s%s", git_repository_workdir(c->repo) ? git_repository_workdir(c->repo) : "", path);
            if (!path_to_native(abs, nat, sizeof nat) && !plat_stat(nat, &st))
                return gp_fatal(c, "path '%s' exists on disk, but not in '%s'", path, rev);
            return gp_fatal(c, "path '%s' does not exist in '%s'", path, rev);
        }
        if (colon == spec) {
            const char *p = spec + 1;
            if (p[0] >= '0' && p[0] <= '3' && p[1] == ':') p += 2;
            return gp_fatal(c, "path '%s' does not exist (neither on disk nor in the index)", p);
        }
        return gp_fatal(c, "ambiguous argument '%s': unknown revision or path not in the working tree.", spec);
    }
    int code = 0;
    if (git_object_type(o) == GIT_OBJECT_BLOB) {
        const git_blob *b = (const git_blob *)o;
        gp_write(c, git_blob_rawcontent(b), (size_t)git_blob_rawsize(b));
    } else if (git_object_type(o) == GIT_OBJECT_COMMIT) {
        git_commit *cm = (git_commit *)o;
        char hex[GIT_OID_MAX_HEXSIZE + 1];
        gp_oid_str(git_commit_id(cm), hex);
        const git_signature *a = git_commit_author(cm);
        gp_printf(c, "commit %s\nAuthor: %s <%s>\n\n", hex, a->name, a->email);
        const char *msg = git_commit_message(cm);
        for (const char *p = msg; *p; ) {
            const char *e = strchr(p, '\n');
            size_t l = e ? (size_t)(e - p) : strlen(p);
            gp_puts(c, "    "); gp_write(c, p, l); gp_puts(c, "\n");
            p = e ? e + 1 : p + l;
        }
        gp_puts(c, "\n");
        gp_print_commit_diff(c, cm, 0, 0, 0, 0, 0, 1, 0, 1, 0, NULL, 0, 0);
    } else if (git_object_type(o) == GIT_OBJECT_TREE) {
        const git_tree *t = (const git_tree *)o;
        gp_printf(c, "tree %s\n\n", spec);
        for (size_t i = 0; i < git_tree_entrycount(t); i++) {
            const git_tree_entry *e = git_tree_entry_byindex(t, i);
            gp_printf(c, "%s%s\n", git_tree_entry_name(e), git_tree_entry_type(e) == GIT_OBJECT_TREE ? "/" : "");
        }
    } else if (git_object_type(o) == GIT_OBJECT_TAG) {
        const git_tag *t = (const git_tag *)o;
        gp_printf(c, "tag %s\n\n%s\n", git_tag_name(t), git_tag_message(t) ? git_tag_message(t) : "");
    }
    git_object_free(o);
    return code;
}
