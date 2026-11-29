/*
 * git status --porcelain=2 [--branch] [-z] [--untracked-files=all|normal|no] [--ignored] [-- paths]
 * (lib/git/status.ts, lib/status-parser.ts). Without --porcelain=2 a short "--porcelain" (v1)
 * output is printed, which Desktop uses nowhere but scripts might.
 */
#include "gp.h"
#include <stdio.h>
#include <stdlib.h>

static char xy_index(git_status_t s)
{
    if (s & GIT_STATUS_INDEX_NEW) return 'A';
    if (s & GIT_STATUS_INDEX_DELETED) return 'D';
    if (s & GIT_STATUS_INDEX_RENAMED) return 'R';
    if (s & GIT_STATUS_INDEX_TYPECHANGE) return 'T';
    if (s & GIT_STATUS_INDEX_MODIFIED) return 'M';
    return '.';
}

static char xy_work(git_status_t s)
{
    if (s & GIT_STATUS_WT_DELETED) return 'D';
    if (s & GIT_STATUS_WT_RENAMED) return 'R';
    if (s & GIT_STATUS_WT_TYPECHANGE) return 'T';
    if (s & GIT_STATUS_WT_MODIFIED) return 'M';
    if (s & GIT_STATUS_WT_NEW) return 'A';      /* intent to add */
    return '.';
}

static void sub_field(gp_ctx *c, const char *path, unsigned mode, char out[5])
{
    strcpy(out, "N...");
    if (mode != GIT_FILEMODE_COMMIT) return;
    unsigned st = 0;
    out[0] = 'S'; out[1] = out[2] = out[3] = '.';
    if (git_submodule_status(&st, c->repo, path, GIT_SUBMODULE_IGNORE_NONE)) { git_error_clear(); return; }
    if (st & (GIT_SUBMODULE_STATUS_WD_MODIFIED | GIT_SUBMODULE_STATUS_INDEX_MODIFIED)) out[1] = 'C';
    if (st & (GIT_SUBMODULE_STATUS_WD_INDEX_MODIFIED | GIT_SUBMODULE_STATUS_WD_WD_MODIFIED)) out[2] = 'M';
    if (st & GIT_SUBMODULE_STATUS_WD_UNTRACKED) out[3] = 'U';
}

static void branch_headers(gp_ctx *c, char eol)
{
    git_reference *head = NULL;
    int r = git_repository_head(&head, c->repo);
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    if (r == GIT_EUNBORNBRANCH || r == GIT_ENOTFOUND) {
        git_error_clear();
        gp_printf(c, "# branch.oid (initial)%c", eol);
        git_reference *sym = NULL;
        if (!git_reference_lookup(&sym, c->repo, "HEAD") && git_reference_type(sym) == GIT_REFERENCE_SYMBOLIC) {
            const char *t = git_reference_symbolic_target(sym);
            gp_printf(c, "# branch.head %s%c", !strncmp(t, "refs/heads/", 11) ? t + 11 : t, eol);
        }
        git_reference_free(sym);
        git_error_clear();
        return;
    }
    if (r) { git_error_clear(); return; }
    gp_oid_str(git_reference_target(head), hex);
    gp_printf(c, "# branch.oid %s%c", hex, eol);
    if (git_repository_head_detached(c->repo) == 1) {
        gp_printf(c, "# branch.head (detached)%c", eol);
    } else {
        gp_printf(c, "# branch.head %s%c", git_reference_shorthand(head), eol);
        git_reference *up = NULL;
        if (!git_branch_upstream(&up, head)) {
            const char *un = git_reference_name(up);
            gp_printf(c, "# branch.upstream %s%c", !strncmp(un, "refs/remotes/", 13) ? un + 13 : un, eol);
            size_t ahead = 0, behind = 0;
            if (!git_graph_ahead_behind(&ahead, &behind, c->repo, git_reference_target(head), git_reference_target(up)))
                gp_printf(c, "# branch.ab +%lu -%lu%c", (unsigned long)ahead, (unsigned long)behind, eol);
            git_reference_free(up);
        } else {
            /* upstream configured but its ref is gone: git prints the name without ab */
            git_buf ub = GIT_BUF_INIT;
            if (!git_branch_upstream_name(&ub, c->repo, git_reference_name(head))) {
                const char *un = ub.ptr;
                gp_printf(c, "# branch.upstream %s%c", !strncmp(un, "refs/remotes/", 13) ? un + 13 : un, eol);
            }
            git_buf_dispose(&ub);
        }
    }
    git_reference_free(head);
    git_error_clear();
}

/* the conflict of one path: "u XY sub m1 m2 m3 mW h1 h2 h3 path" */
static void unmerged(gp_ctx *c, git_index *idx, const char *path, char eol)
{
    const git_index_entry *a = NULL, *o = NULL, *t = NULL;
    if (git_index_conflict_get(&a, &o, &t, idx, path)) { git_error_clear(); return; }
    const char *xy = a ? (o ? (t ? "UU" : "UD") : (t ? "DU" : "DD")) : (o ? (t ? "AA" : "AU") : "UA");
    char h1[GIT_OID_MAX_HEXSIZE + 1] = "", h2[GIT_OID_MAX_HEXSIZE + 1] = "", h3[GIT_OID_MAX_HEXSIZE + 1] = "";
    git_oid z; memset(&z, 0, sizeof z);
#ifdef GIT_EXPERIMENTAL_SHA256
    z.type = GIT_OID_SHA1;
#endif
    gp_oid_str(a ? &a->id : &z, h1); gp_oid_str(o ? &o->id : &z, h2); gp_oid_str(t ? &t->id : &z, h3);
    /* the worktree mode */
    unsigned mw = 0;
    char abs[2048];
    snprintf(abs, sizeof abs, "%s%s", git_repository_workdir(c->repo), path);
    fstat_t st;
    char nat[2100];
    if (!path_to_native(abs, nat, sizeof nat) && !plat_stat(nat, &st)) mw = st.type & FT_DIR ? 040000 : 0100644;
    gp_printf(c, "u %s N... %06o %06o %06o %06o %s %s %s %s%c", xy, a ? a->mode : 0, o ? o->mode : 0, t ? t->mode : 0,
              mw, h1, h2, h3, path, eol);
}

int gp_cmd_status(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    if (git_repository_is_bare(c->repo)) return gp_fatal(c, "this operation must be run in a work tree");
    int v2 = gp_has(c, "--porcelain=2") || gp_has(c, "--porcelain=v2");
    char eol = gp_has(c, "-z") ? 0 : '\n';
    const char *uf = gp_optval(c, "--untracked-files=");
    if (!uf) uf = gp_optval(c, "-u");
    git_status_options so = GIT_STATUS_OPTIONS_INIT;
    so.show = GIT_STATUS_SHOW_INDEX_AND_WORKDIR;
    so.flags = GIT_STATUS_OPT_RENAMES_HEAD_TO_INDEX | GIT_STATUS_OPT_SORT_CASE_SENSITIVELY |
               GIT_STATUS_OPT_UPDATE_INDEX | GIT_STATUS_OPT_INCLUDE_UNREADABLE_AS_UNTRACKED;
    if (!uf || strcmp(uf, "no")) {
        so.flags |= GIT_STATUS_OPT_INCLUDE_UNTRACKED;
        if (uf && (!strcmp(uf, "all") || !*uf)) so.flags |= GIT_STATUS_OPT_RECURSE_UNTRACKED_DIRS;
    }
    if (gp_has(c, "--ignored")) so.flags |= GIT_STATUS_OPT_INCLUDE_IGNORED;
    int dd = gp_dashdash(c);
    char **specs = NULL;
    if (dd < c->argc) {
        specs = calloc((size_t)(c->argc - dd), sizeof *specs);
        for (int i = dd + 1; i < c->argc; i++) specs[so.pathspec.count++] = gp_rel_path(c, c->argv[i]);
        so.pathspec.strings = specs;
    }
    git_status_list *list = NULL;
    int r = git_status_list_new(&list, c->repo, &so);
    if (r) {
        int code = gp_lg2(c, "status");
        for (size_t i = 0; i < so.pathspec.count; i++) free(specs[i]);
        free(specs);
        return code;
    }
    if (gp_has(c, "--branch") || gp_has(c, "-b")) {
        if (v2) branch_headers(c, eol);
    }
    git_index *idx = NULL;
    git_repository_index(&idx, c->repo);
    size_t n = git_status_list_entrycount(list);
    char hh[GIT_OID_MAX_HEXSIZE + 1], hi[GIT_OID_MAX_HEXSIZE + 1];
    /* as git: changed entries, then unmerged, then untracked, then ignored (each in path order) */
    for (int pass = 0; pass < 4; pass++)
    for (size_t i = 0; i < n && !gp_cancelled(c); i++) {
        const git_status_entry *e = git_status_byindex(list, i);
        git_status_t s = e->status;
        int kind = (s & GIT_STATUS_CONFLICTED) ? 1 : s == GIT_STATUS_WT_NEW ? 2 : (s & GIT_STATUS_IGNORED) ? 3 : 0;
        if (kind != pass) continue;
        const git_diff_delta *hd = e->head_to_index, *wd = e->index_to_workdir;
        const char *path = wd ? wd->new_file.path : hd ? hd->new_file.path : NULL;
        if (!path) continue;
        if (s & GIT_STATUS_CONFLICTED) {
            if (v2) unmerged(c, idx, wd ? wd->old_file.path : hd->old_file.path, eol);
            else gp_printf(c, "UU %s%c", path, eol);
            continue;
        }
        if (s == GIT_STATUS_WT_NEW) {
            gp_printf(c, v2 ? "? %s%c" : "?? %s%c", path, eol);
            continue;
        }
        if (s & GIT_STATUS_IGNORED) {
            gp_printf(c, v2 ? "! %s%c" : "!! %s%c", path, eol);
            continue;
        }
        char x = xy_index(s), y = xy_work(s);
        if (!v2) {
            if (hd && (s & GIT_STATUS_INDEX_RENAMED)) gp_printf(c, "%c%c %s%c%s%c", x, y, hd->new_file.path, eol, hd->old_file.path, eol);
            else gp_printf(c, "%c%c %s%c", x, y, path, eol);
            continue;
        }
        unsigned mh = hd ? hd->old_file.mode : (wd ? wd->old_file.mode : 0);
        unsigned mi = hd ? hd->new_file.mode : (wd ? wd->old_file.mode : 0);
        unsigned mw = wd ? wd->new_file.mode : mi;
        if (s & GIT_STATUS_WT_DELETED) mw = 0;
        if (s & GIT_STATUS_INDEX_DELETED) { mi = 0; mw = 0; }
        if (s & GIT_STATUS_INDEX_NEW) mh = 0;
        git_oid z; memset(&z, 0, sizeof z);
#ifdef GIT_EXPERIMENTAL_SHA256
        z.type = GIT_OID_SHA1;
#endif
        gp_oid_str(hd ? &hd->old_file.id : (wd ? &wd->old_file.id : &z), hh);
        gp_oid_str(hd ? &hd->new_file.id : (wd ? &wd->old_file.id : &z), hi);
        if (s & GIT_STATUS_INDEX_NEW) gp_oid_str(&z, hh);
        if (s & GIT_STATUS_INDEX_DELETED) gp_oid_str(&z, hi);
        char sub[5];
        sub_field(c, path, mi ? mi : mh, sub);
        if (hd && (s & GIT_STATUS_INDEX_RENAMED)) {
            gp_printf(c, "2 %c%c %s %06o %06o %06o %s %s R%d %s%c%s%c", x, y, sub, mh, mi, mw, hh, hi,
                      hd->similarity, hd->new_file.path, eol ? '\t' : 0, hd->old_file.path, eol);
        } else {
            gp_printf(c, "1 %c%c %s %06o %06o %06o %s %s %s%c", x, y, sub, mh, mi, mw, hh, hi, path, eol);
        }
    }
    git_index_free(idx);
    git_status_list_free(list);
    for (size_t i = 0; i < so.pathspec.count; i++) free(specs[i]);
    free(specs);
    return 0;
}
