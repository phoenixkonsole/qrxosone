/*
 * merge, pull, cherry-pick, revert, rebase (lib/git/merge.ts, pull.ts, cherry-pick.ts, revert.ts,
 * rebase.ts, squash.ts, reorder.ts).
 *
 * Conflicts leave the repository as git does (conflict entries in the index, markers in the
 * files, MERGE_HEAD/MERGE_MSG, CHERRY_PICK_HEAD, .git/rebase-merge, .git/sequencer), and the
 * messages are git's, because Desktop recognizes conflicts by them (dugite MergeConflicts,
 * RebaseConflicts, ConflictModifyDeletedInBranch, UnresolvedConflicts).
 */
#include "gp.h"
#include <stdio.h>
#include <stdlib.h>

int gp_commit_index(gp_ctx *c, const char *message, int amend, int allow_empty, const git_oid *const *extra_parents, size_t nextra,
                    const git_signature *author_override, git_oid *out);
int gp_checkout_safe(gp_ctx *c, git_object *tree_ish, int progress, const char *what);
int gp_fetch_remote(gp_ctx *c, git_remote *remote, const char *const *refspecs, int nref, int prune, int progress, int tags);

/* ---------------------------------------------------------------- files in .git ----------- */
static int git_file_write(gp_ctx *c, const char *name, const char *data)
{
    char abs[2048], nat[2100];
    snprintf(abs, sizeof abs, "%s%s", git_repository_path(c->repo), name);
    if (path_to_native(abs, nat, sizeof nat)) return -1;
    /* parent directory (rebase-merge/, sequencer/) */
    char *sl = strrchr(nat, '/');
    if (sl && strchr(name, '/')) { *sl = 0; plat_mkdir(nat); *sl = '/'; }
    return plat_write_file(nat, data, strlen(data));
}

static char *git_file_read(gp_ctx *c, const char *name)
{
    char abs[2048], nat[2100], *d = NULL; size_t n;
    snprintf(abs, sizeof abs, "%s%s", git_repository_path(c->repo), name);
    if (path_to_native(abs, nat, sizeof nat) || plat_read_file(nat, &d, &n, 0)) return NULL;
    return d;
}

static void git_file_rm(gp_ctx *c, const char *name, int rec)
{
    char abs[2048], nat[2100];
    snprintf(abs, sizeof abs, "%s%s", git_repository_path(c->repo), name);
    if (!path_to_native(abs, nat, sizeof nat)) plat_remove(nat, rec);
}

/* "CONFLICT (content): Merge conflict in x" lines for the conflicted entries of the index */
static int print_conflicts(gp_ctx *c, git_index *idx, const char *ours_name, const char *theirs_name)
{
    git_index_conflict_iterator *it = NULL;
    const git_index_entry *a, *o, *t;
    int n = 0;
    if (git_index_conflict_iterator_new(&it, idx)) return 0;
    while (!git_index_conflict_next(&a, &o, &t, it)) {
        const char *p = o ? o->path : t ? t->path : a->path;
        if (o && t) gp_printf(c, "Auto-merging %s\nCONFLICT (%s): Merge conflict in %s\n", p, a ? "content" : "add/add", p);
        else if (o && !t) gp_printf(c, "CONFLICT (modify/delete): %s deleted in %s and modified in %s.  Version %s of %s left in tree.\n", p, theirs_name, ours_name, ours_name, p);
        else if (!o && t) gp_printf(c, "CONFLICT (modify/delete): %s deleted in %s and modified in %s.  Version %s of %s left in tree.\n", p, ours_name, theirs_name, theirs_name, p);
        n++;
    }
    git_index_conflict_iterator_free(it);
    return n;
}

/* ---------------------------------------------------------------- merge ------------------- */
static int merge_into_head(gp_ctx *c, git_annotated_commit *their, const char *their_name, int squash, int ff_only, int no_ff,
                           const char *msg_override)
{
    git_merge_analysis_t an; git_merge_preference_t pref;
    const git_annotated_commit *heads[1] = { their };
    if (git_merge_analysis(&an, &pref, c->repo, heads, 1)) return gp_lg2(c, "merge");
    if (an & GIT_MERGE_ANALYSIS_UP_TO_DATE) { gp_puts(c, "Already up to date.\n"); return 0; }
    git_commit *tc = NULL;
    git_commit_lookup(&tc, c->repo, git_annotated_commit_id(their));
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    if ((an & (GIT_MERGE_ANALYSIS_FASTFORWARD | GIT_MERGE_ANALYSIS_UNBORN)) && !no_ff && !squash) {
        /* fast-forward: the tree, then the branch */
        git_object *ho = NULL;
        char from[16] = "";
        if (!gp_revparse(c, "HEAD", &ho)) { gp_oid_str(git_object_id(ho), hex); snprintf(from, sizeof from, "%.7s", hex); }
        git_object_free(ho);
        int code = gp_checkout_safe(c, (git_object *)tc, 0, "merge");
        if (!code) {
            git_reference *h = NULL, *nr = NULL;
            char msg[600];
            snprintf(msg, sizeof msg, "%s: Fast-forward", gp_getenv(c, "GIT_REFLOG_ACTION") ? gp_getenv(c, "GIT_REFLOG_ACTION") : "merge");
            if (!git_reference_lookup(&h, c->repo, "HEAD")) {
                const char *target = git_reference_type(h) == GIT_REFERENCE_SYMBOLIC ? git_reference_symbolic_target(h) : "HEAD";
                if (git_reference_create(&nr, c->repo, target, git_commit_id(tc), 1, msg)) code = gp_lg2(c, "merge");
            }
            git_reference_free(h); git_reference_free(nr);
            gp_oid_str(git_commit_id(tc), hex);
            if (!code) gp_printf(c, "Updating %s..%.7s\nFast-forward\n", from, hex);
        }
        git_commit_free(tc);
        return code;
    }
    if (ff_only) { git_commit_free(tc); return gp_fatal(c, "Not possible to fast-forward, aborting."); }
    git_merge_options mo = GIT_MERGE_OPTIONS_INIT;
    git_checkout_options co = GIT_CHECKOUT_OPTIONS_INIT;
    co.checkout_strategy = GIT_CHECKOUT_SAFE | GIT_CHECKOUT_ALLOW_CONFLICTS | GIT_CHECKOUT_CONFLICT_STYLE_MERGE;
    if (git_merge(c->repo, heads, 1, &mo, &co)) {
        git_commit_free(tc);
        const git_error *e = git_error_last();
        if (e && e->klass == GIT_ERROR_CHECKOUT)
            gp_err(c, "error: Your local changes to the following files would be overwritten by merge:\nPlease commit your changes or stash them before you merge.\nAborting\n");
        else gp_lg2(c, "merge");
        return 1;
    }
    git_index *idx = NULL;
    git_repository_index(&idx, c->repo);
    char ours[256] = "HEAD";
    int code = 0;
    if (git_index_has_conflicts(idx)) {
        print_conflicts(c, idx, ours, their_name);
        gp_puts(c, squash ? "Squash commit -- not updating HEAD\nAutomatic merge failed; fix conflicts and then commit the result.\n"
                          : "Automatic merge failed; fix conflicts and then commit the result.\n");
        code = 1;
        if (squash) git_file_rm(c, "MERGE_HEAD", 0);
    } else if (squash) {
        /* --squash: the result staged, MERGE_HEAD away, SQUASH_MSG for the commit */
        git_file_rm(c, "MERGE_HEAD", 0);
        git_file_rm(c, "MERGE_MODE", 0);
        char *mm = git_file_read(c, "MERGE_MSG");
        buf_t sm; buf_init(&sm);
        buf_printf(&sm, "Squashed commit of the following:\n\n");
        if (mm) free(mm);
        git_file_write(c, "SQUASH_MSG", sm.p);
        buf_free(&sm);
        gp_puts(c, "Squash commit -- not updating HEAD\n");
    } else {
        char *mm = msg_override ? strdup(msg_override) : git_file_read(c, "MERGE_MSG");
        char msgbuf[1024];
        if (!mm) { snprintf(msgbuf, sizeof msgbuf, "Merge branch '%s'\n", their_name); mm = strdup(msgbuf); }
        const git_oid *ep[1] = { git_annotated_commit_id(their) };
        gp_puts(c, "Merge made by the 'ort' strategy.\n");
        code = gp_commit_index(c, mm, 0, 1, ep, 1, NULL, NULL);
        free(mm);
        if (!code) git_repository_state_cleanup(c->repo);
    }
    git_index_free(idx);
    git_commit_free(tc);
    return code;
}

int gp_cmd_merge(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    if (gp_has(c, "--abort")) {
        if (git_repository_state(c->repo) != GIT_REPOSITORY_STATE_MERGE) return gp_fatal(c, "There is no merge to abort (MERGE_HEAD missing).");
        git_object *h = NULL;
        if (gp_revparse(c, "HEAD", &h)) return gp_lg2(c, "merge --abort");
        int e = git_reset(c->repo, h, GIT_RESET_HARD, NULL);
        git_object_free(h);
        git_repository_state_cleanup(c->repo);
        return e ? gp_lg2(c, "merge --abort") : 0;
    }
    int squash = gp_has(c, "--squash"), ffo = gp_has(c, "--ff-only"), noff = gp_has(c, "--no-ff");
    const char *name = NULL;
    for (int i = 1; i < c->argc; i++) if (c->argv[i][0] != '-') { name = c->argv[i]; break; }
    if (!name) return gp_fatal(c, "No remote for the current branch.");
    git_annotated_commit *ac = NULL;
    git_reference *ref = NULL;
    int e = !git_reference_dwim(&ref, c->repo, name) ? git_annotated_commit_from_ref(&ac, c->repo, ref) : -1;
    if (e) {
        git_object *o = NULL;
        git_error_clear();
        if (gp_revparse(c, name, &o)) { git_reference_free(ref); return gp_fatal(c, "merge: %s - not something we can merge", name); }
        git_annotated_commit_lookup(&ac, c->repo, git_object_id(o));
        git_object_free(o);
    }
    git_reference_free(ref);
    /* unrelated histories */
    git_object *h = NULL;
    if (!gp_revparse(c, "HEAD", &h)) {
        git_oid base;
        if (git_merge_base(&base, c->repo, git_object_id(h), git_annotated_commit_id(ac)) == GIT_ENOTFOUND) {
            git_object_free(h); git_annotated_commit_free(ac);
            git_error_clear();
            return gp_fatal(c, "refusing to merge unrelated histories");
        }
        git_object_free(h);
    }
    git_error_clear();
    int code = merge_into_head(c, ac, name, squash, ffo, noff, NULL);
    git_annotated_commit_free(ac);
    return code;
}

/* ---------------------------------------------------------------- rebase ------------------ */
static int rebase_run(gp_ctx *c, git_rebase *rb, const char *head_name, int total)
{
    git_rebase_operation *op;
    git_signature *me = NULL;
    int code = gp_signature(c, &me, 1);
    if (code) return code;
    int e;
    while (!(e = git_rebase_next(&op, rb))) {
        size_t cur = git_rebase_operation_current(rb);
        gp_err(c, "Rebasing (%lu/%d)\r", (unsigned long)cur + 1, total);
        git_index *idx = NULL;
        git_repository_index(&idx, c->repo);
        int conflicts = idx && git_index_has_conflicts(idx);
        if (conflicts) {
            git_commit *cm = NULL;
            git_commit_lookup(&cm, c->repo, &op->id);
            print_conflicts(c, idx, "HEAD", "commit");
            char hex[GIT_OID_MAX_HEXSIZE + 1];
            gp_oid_str(&op->id, hex);
            gp_err(c, "error: could not apply %.7s... %s\nhint: Resolve all conflicts manually, mark them as resolved with\n"
                      "hint: \"git add/rm <conflicted_files>\", then run \"git rebase --continue\".\n"
                      "hint: You can instead skip this commit: run \"git rebase --skip\".\n"
                      "hint: To abort and get back to the state before \"git rebase\", run \"git rebase --abort\".\n"
                      "Could not apply %.7s... %s\n", hex, cm ? git_commit_summary(cm) : "", hex, cm ? git_commit_summary(cm) : "");
            /* Desktop reads REBASE_HEAD */
            buf_t rh; buf_init(&rh); buf_printf(&rh, "%s\n", hex);
            git_file_write(c, "REBASE_HEAD", rh.p);
            buf_free(&rh);
            git_commit_free(cm);
            git_index_free(idx);
            git_signature_free(me);
            return 1;
        }
        git_index_free(idx);
        git_oid nid;
        int ce = git_rebase_commit(&nid, rb, NULL, me, NULL, NULL);
        if (ce && ce != GIT_EAPPLIED) { git_signature_free(me); return gp_lg2(c, "rebase"); }
        git_error_clear();
    }
    if (e != GIT_ITEROVER) { git_signature_free(me); return gp_lg2(c, "rebase"); }
    if (git_rebase_finish(rb, me)) { git_signature_free(me); return gp_lg2(c, "rebase"); }
    git_signature_free(me);
    git_file_rm(c, "REBASE_HEAD", 0);
    gp_err(c, "Successfully rebased and updated %s.\n", head_name);
    return 0;
}

/* interactive rebase as Desktop uses it (squash, reorder): the todo file comes from
 * -c sequence.editor='cat "<todo>" >', the squash message from GIT_EDITOR='cat "<file>" >' */
static int quoted_path(const char *ed, char *out, size_t cap)
{
    if (!ed) return -1;
    const char *q = strchr(ed, '"');
    if (!q) return -1;
    const char *e = strchr(q + 1, '"');
    if (!e) return -1;
    snprintf(out, cap, "%.*s", (int)(e - q - 1), q + 1);
    return 0;
}

static char *read_abs(const char *p)
{
    char nat[2100], *d = NULL; size_t n;
    if (path_to_native(p, nat, sizeof nat) || plat_read_file(nat, &d, &n, 0)) return NULL;
    return d;
}

static int rebase_interactive(gp_ctx *c, const char *upstream)
{
    char todo_path[1024], msg_path[1024];
    if (quoted_path(gp_cfg(c, "sequence.editor"), todo_path, sizeof todo_path)) return gp_fatal(c, "GitPaw needs a todo list for 'rebase -i'");
    char *todo = read_abs(todo_path);
    if (!todo) return gp_fatal(c, "could not read '%s'", todo_path);
    char *squash_msg = !quoted_path(gp_getenv(c, "GIT_EDITOR"), msg_path, sizeof msg_path) ? read_abs(msg_path) : NULL;
    /* start: detached at upstream (or nothing for --root) */
    git_reference *head = NULL;
    if (git_repository_head(&head, c->repo)) { free(todo); free(squash_msg); return gp_lg2(c, "rebase"); }
    char head_name[512];
    snprintf(head_name, sizeof head_name, "%s", git_reference_name(head));
    git_oid orig; git_oid_cpy(&orig, git_reference_target(head));
    git_commit *base = NULL;
    int root = !strcmp(upstream, "--root");
    if (!root && gp_resolve_commit(c, upstream, &base)) { git_reference_free(head); free(todo); free(squash_msg); return gp_fatal(c, "invalid upstream '%s'", upstream); }
    git_oid tip;
    int have_tip = !root;
    if (have_tip) git_oid_cpy(&tip, git_commit_id(base));
    git_signature *me = NULL;
    int code = gp_signature(c, &me, 1);
    int n = 0, total = 0;
    for (char *l = todo; *l; l++) if (*l == '\n') total++;
    for (char *line = strtok(todo, "\n"); line && !code; line = strtok(NULL, "\n")) {
        while (*line == ' ') line++;
        if (!*line || *line == '#') continue;
        char act[16], hex[GIT_OID_MAX_HEXSIZE + 1];
        if (sscanf(line, "%15s %40s", act, hex) != 2) continue;
        git_commit *pick = NULL;
        git_oid pid;
        if (git_oid_fromstr(&pid, hex) || git_commit_lookup(&pick, c->repo, &pid)) { code = gp_fatal(c, "invalid commit in todo: %s", hex); break; }
        n++;
        gp_err(c, "Rebasing (%d/%d)\r", n, total);
        git_commit *onto = NULL;
        if (have_tip) git_commit_lookup(&onto, c->repo, &tip);
        git_index *idx = NULL;
        git_cherrypick_options cpo = GIT_CHERRYPICK_OPTIONS_INIT;
        int squash = !strcmp(act, "squash") || !strcmp(act, "s") || !strcmp(act, "fixup") || !strcmp(act, "f");
        if (onto) {
            if (git_cherrypick_commit(&idx, c->repo, pick, onto, git_commit_parentcount(pick) > 1 ? 1 : 0, &cpo.merge_opts)) code = gp_lg2(c, "rebase");
        } else {
            /* --root: the first commit's own tree */
            git_tree *t = NULL; git_commit_tree(&t, pick);
            git_index_new(&idx);
            git_index_read_tree(idx, t);
            git_tree_free(t);
        }
        if (!code && git_index_has_conflicts(idx)) {
            code = 1;
            gp_err(c, "error: could not apply %.7s... %s\nResolve all conflicts manually, mark them as resolved with\n"
                      "\"git add/rm <conflicted_files>\", then run \"git rebase --continue\".\n", hex, git_commit_summary(pick));
        }
        git_oid tree_id, nid;
        if (!code && git_index_write_tree_to(&tree_id, idx, c->repo)) code = gp_lg2(c, "rebase");
        if (!code) {
            git_tree *tree = NULL; git_tree_lookup(&tree, c->repo, &tree_id);
            if (squash && onto) {
                /* fold into the previous commit: its parents, the message from Desktop's file */
                const git_commit *ps[8]; size_t np = 0;
                git_commit *pp[8] = { 0 };
                for (unsigned i = 0; i < git_commit_parentcount(onto) && np < 8; i++) { git_commit_parent(&pp[np], onto, i); ps[np] = pp[np]; np++; }
                buf_t m; buf_init(&m);
                if (squash_msg) buf_adds(&m, squash_msg);
                else { buf_adds(&m, git_commit_message(onto)); if (act[0] == 's') { buf_adds(&m, "\n"); buf_adds(&m, git_commit_message(pick)); } }
                git_buf clean = GIT_BUF_INIT;
                git_message_prettify(&clean, m.p ? m.p : "", 1, '#');
                if (git_commit_create(&nid, c->repo, NULL, git_commit_author(onto), me, NULL, clean.ptr, tree, np, ps)) code = gp_lg2(c, "rebase");
                git_buf_dispose(&clean);
                buf_free(&m);
                for (size_t i = 0; i < np; i++) git_commit_free(pp[i]);
            } else {
                const git_commit *ps[1] = { onto };
                if (git_commit_create(&nid, c->repo, NULL, git_commit_author(pick), me, NULL, git_commit_message(pick), tree, onto ? 1 : 0, ps)) code = gp_lg2(c, "rebase");
            }
            git_tree_free(tree);
            if (!code) { git_oid_cpy(&tip, &nid); have_tip = 1; }
        }
        git_index_free(idx);
        git_commit_free(onto);
        git_commit_free(pick);
    }
    if (!code && have_tip) {
        /* the branch to the new tip, the working tree to its tree */
        git_commit *t = NULL;
        git_commit_lookup(&t, c->repo, &tip);
        git_checkout_options co = GIT_CHECKOUT_OPTIONS_INIT;
        co.checkout_strategy = GIT_CHECKOUT_SAFE;
        if (git_checkout_tree(c->repo, (git_object *)t, &co)) code = gp_lg2(c, "rebase");
        else {
            git_reference *nr = NULL;
            char msg[1200];
            snprintf(msg, sizeof msg, "rebase (finish): %s onto %.40s", head_name, upstream);
            if (git_reference_create(&nr, c->repo, head_name, &tip, 1, msg)) code = gp_lg2(c, "rebase");
            git_reference_free(nr);
            if (!code) gp_err(c, "Successfully rebased and updated %s.\n", head_name);
        }
        git_commit_free(t);
    }
    git_signature_free(me);
    git_commit_free(base);
    git_reference_free(head);
    free(todo); free(squash_msg);
    (void)orig;
    return code;
}

int gp_cmd_rebase(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    git_rebase_options ro = GIT_REBASE_OPTIONS_INIT;
    git_rebase *rb = NULL;
    if (gp_has(c, "--abort")) {
        if (git_rebase_open(&rb, c->repo, &ro)) { git_error_clear(); return gp_fatal(c, "No rebase in progress?"); }
        int e = git_rebase_abort(rb);
        git_rebase_free(rb);
        git_file_rm(c, "REBASE_HEAD", 0);
        return e ? gp_lg2(c, "rebase --abort") : 0;
    }
    if (gp_has(c, "--continue") || gp_has(c, "--skip")) {
        if (git_rebase_open(&rb, c->repo, &ro)) { git_error_clear(); return gp_fatal(c, "No rebase in progress?"); }
        git_index *idx = NULL;
        git_repository_index(&idx, c->repo);
        if (gp_has(c, "--continue") && git_index_has_conflicts(idx)) {
            git_index_free(idx); git_rebase_free(rb);
            gp_err(c, "error: you must edit all merge conflicts and then\nmark them as resolved using git add\n");
            return 1;
        }
        git_index_free(idx);
        git_signature *me = NULL;
        int code = gp_signature(c, &me, 1);
        if (!code && gp_has(c, "--continue")) {
            git_oid nid;
            int e = git_rebase_commit(&nid, rb, NULL, me, NULL, NULL);
            if (e && e != GIT_EAPPLIED) code = gp_lg2(c, "rebase --continue");
            git_error_clear();
        } else if (!code) {
            /* --skip: the current commit's changes away */
            git_object *h = NULL;
            if (!gp_revparse(c, "HEAD", &h)) { git_reset(c->repo, h, GIT_RESET_HARD, NULL); git_object_free(h); }
        }
        git_signature_free(me);
        git_file_rm(c, "REBASE_HEAD", 0);
        char *hn = git_file_read(c, "rebase-merge/head-name");
        char head_name[512] = "HEAD";
        if (hn) { snprintf(head_name, sizeof head_name, "%s", hn); char *nl = strchr(head_name, '\n'); if (nl) *nl = 0; free(hn); }
        if (!code) code = rebase_run(c, rb, head_name, (int)git_rebase_operation_entrycount(rb));
        git_rebase_free(rb);
        return code;
    }
    if (gp_has(c, "-i") || gp_has(c, "--interactive")) {
        const char *up = NULL;
        for (int i = 1; i < c->argc; i++) if (!strcmp(c->argv[i], "--root") || c->argv[i][0] != '-') up = c->argv[i];
        if (!up) return gp_fatal(c, "rebase -i needs an upstream");
        return rebase_interactive(c, up);
    }
    const char *pos[2]; int np = 0;
    for (int i = 1; i < c->argc; i++) if (strcmp(c->argv[i], "--") && c->argv[i][0] != '-' && np < 2) pos[np++] = c->argv[i];
    if (!np) return gp_fatal(c, "no upstream given");
    git_annotated_commit *up = NULL, *br = NULL;
    git_reference *ur = NULL, *brr = NULL;
    if (!git_reference_dwim(&ur, c->repo, pos[0])) git_annotated_commit_from_ref(&up, c->repo, ur);
    else { git_object *o = NULL; git_error_clear(); if (!gp_revparse(c, pos[0], &o)) { git_annotated_commit_lookup(&up, c->repo, git_object_id(o)); git_object_free(o); } }
    if (!up) { git_reference_free(ur); return gp_fatal(c, "invalid upstream '%s'", pos[0]); }
    if (np > 1) {
        /* rebase <base> <branch>: first switch to the branch */
        char lname[600]; snprintf(lname, sizeof lname, "refs/heads/%s", pos[1]);
        if (!git_reference_lookup(&brr, c->repo, lname)) {
            git_annotated_commit_from_ref(&br, c->repo, brr);
            git_object *t = NULL; git_reference_peel(&t, brr, GIT_OBJECT_COMMIT);
            int code = t ? gp_checkout_safe(c, t, 0, "checkout") : 1;
            git_object_free(t);
            if (code) { git_annotated_commit_free(up); git_annotated_commit_free(br); git_reference_free(brr); git_reference_free(ur); return code; }
            git_reference *hr = NULL;
            git_reference_symbolic_create(&hr, c->repo, "HEAD", lname, 1, "rebase (start): checkout");
            git_reference_free(hr);
        }
        git_error_clear();
    }
    /* up to date when the upstream is already an ancestor of the branch */
    git_object *h = NULL;
    if (!gp_revparse(c, "HEAD", &h)) {
        const git_oid *u = git_annotated_commit_id(up);
        if (git_oid_equal(u, git_object_id(h)) || git_graph_descendant_of(c->repo, git_object_id(h), u) == 1) {
            git_reference *hr = NULL;
            const char *bn = "HEAD";
            if (!git_repository_head(&hr, c->repo)) bn = git_reference_shorthand(hr);
            gp_printf(c, "Current branch %s is up to date.\n", bn);
            git_reference_free(hr);
            git_object_free(h);
            git_annotated_commit_free(up); git_annotated_commit_free(br); git_reference_free(brr); git_reference_free(ur);
            return 0;
        }
        git_object_free(h);
    }
    ro.inmemory = 0;
    int code;
    if (git_rebase_init(&rb, c->repo, br, up, NULL, &ro)) {
        const git_error *e = git_error_last();
        if (e && e->klass == GIT_ERROR_REBASE && strstr(e->message, "uncommitted"))
            { gp_err(c, "error: cannot rebase: You have unstaged changes.\nerror: Please commit or stash them.\n"); code = 1; }
        else code = gp_lg2(c, "rebase");
    } else {
        git_reference *hr = NULL;
        char hn[512] = "HEAD";
        if (!git_repository_head(&hr, c->repo)) snprintf(hn, sizeof hn, "%s", git_reference_name(hr));
        git_reference_free(hr);
        char *f = git_file_read(c, "rebase-merge/head-name");
        if (f) { snprintf(hn, sizeof hn, "%s", f); char *nl = strchr(hn, '\n'); if (nl) *nl = 0; free(f); }
        code = rebase_run(c, rb, hn, (int)git_rebase_operation_entrycount(rb));
        git_rebase_free(rb);
    }
    git_annotated_commit_free(up); git_annotated_commit_free(br);
    git_reference_free(brr); git_reference_free(ur);
    return code;
}

/* ---------------------------------------------------------------- pull -------------------- */
int gp_cmd_pull(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int progress = gp_has(c, "--progress");
    const char *pos[2]; int np = 0;
    for (int i = 1; i < c->argc; i++) if (strcmp(c->argv[i], "--") && c->argv[i][0] != '-' && np < 2) pos[np++] = c->argv[i];
    git_reference *head = NULL;
    if (git_repository_head(&head, c->repo)) return gp_lg2(c, "pull");
    const char *bname = git_reference_shorthand(head);
    char bn[512]; snprintf(bn, sizeof bn, "%s", bname);
    /* branch.<b>.remote / .merge */
    git_buf rbuf = GIT_BUF_INIT, mbuf = GIT_BUF_INIT;
    char remote_name[256], merge_ref[512];
    if (np) snprintf(remote_name, sizeof remote_name, "%s", pos[0]);
    else if (!git_branch_upstream_remote(&rbuf, c->repo, git_reference_name(head))) snprintf(remote_name, sizeof remote_name, "%s", rbuf.ptr);
    else snprintf(remote_name, sizeof remote_name, "origin");
    if (!git_branch_upstream_merge(&mbuf, c->repo, git_reference_name(head))) snprintf(merge_ref, sizeof merge_ref, "%s", mbuf.ptr);
    else merge_ref[0] = 0;
    git_buf_dispose(&rbuf); git_buf_dispose(&mbuf);
    git_error_clear();
    if (np > 1) snprintf(merge_ref, sizeof merge_ref, "refs/heads/%s", pos[1]);
    git_remote *r = NULL;
    if (git_remote_lookup(&r, c->repo, remote_name)) { git_reference_free(head); return gp_fatal(c, "'%s' does not appear to be a git repository", remote_name); }
    int code = gp_fetch_remote(c, r, NULL, 0, 0, progress, GIT_REMOTE_DOWNLOAD_TAGS_AUTO);
    const char *url = git_remote_url(r);
    char urlc[1024]; snprintf(urlc, sizeof urlc, "%s", url ? url : remote_name);
    git_remote_free(r);
    if (code) { git_reference_free(head); return code; }
    if (!merge_ref[0]) {
        git_reference_free(head);
        gp_err(c, "Your configuration specifies to merge with the ref '%s'\nfrom the remote, but no such ref was fetched.\n", bn);
        return 1;
    }
    char tracking[800];
    snprintf(tracking, sizeof tracking, "refs/remotes/%s/%s", remote_name, merge_ref + (strncmp(merge_ref, "refs/heads/", 11) ? 0 : 11));
    git_reference *tr = NULL;
    if (git_reference_lookup(&tr, c->repo, tracking)) {
        git_error_clear();
        git_reference_free(head);
        gp_err(c, "Your configuration specifies to merge with the ref '%s'\nfrom the remote, but no such ref was fetched.\n", merge_ref);
        return 1;
    }
    /* pull.rebase / branch.<b>.rebase, pull.ff */
    char key[600];
    snprintf(key, sizeof key, "branch.%s.rebase", bn);
    int rebase = gp_repo_cfg_bool(c, key, gp_repo_cfg_bool(c, "pull.rebase", 0));
    if (gp_has(c, "--rebase")) rebase = 1;
    if (gp_has(c, "--no-rebase")) rebase = 0;
    git_annotated_commit *ac = NULL;
    git_annotated_commit_from_ref(&ac, c->repo, tr);
    if (rebase) {
        git_object *h = NULL;
        int uptodate = 0;
        if (!gp_revparse(c, "HEAD", &h)) {
            const git_oid *u = git_annotated_commit_id(ac);
            uptodate = git_oid_equal(u, git_object_id(h)) || git_graph_descendant_of(c->repo, git_object_id(h), u) == 1;
            git_object_free(h);
        }
        if (uptodate) gp_puts(c, "Current branch is up to date.\n");
        else {
            git_rebase_options ro = GIT_REBASE_OPTIONS_INIT;
            git_rebase *rb = NULL;
            if (git_rebase_init(&rb, c->repo, NULL, ac, NULL, &ro)) code = gp_lg2(c, "pull");
            else { code = rebase_run(c, rb, git_reference_name(head), (int)git_rebase_operation_entrycount(rb)); git_rebase_free(rb); }
        }
    } else {
        char msg[1600];
        snprintf(msg, sizeof msg, "Merge branch '%s' of %s\n", merge_ref + (strncmp(merge_ref, "refs/heads/", 11) ? 0 : 11), urlc);
        const char *ff = gp_cfg(c, "pull.ff");
        code = merge_into_head(c, ac, tracking + 13, 0, ff && !strcmp(ff, "only"), ff && !strcmp(ff, "false"), msg);
    }
    git_annotated_commit_free(ac);
    git_reference_free(tr);
    git_reference_free(head);
    return code;
}

/* ---------------------------------------------------------------- cherry-pick / revert ---- */
static int write_sequencer(gp_ctx *c, char **todo, int ntodo, const git_oid *abort_head)
{
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    gp_oid_str(abort_head, hex);
    buf_t b; buf_init(&b);
    buf_printf(&b, "%s\n", hex);
    git_file_write(c, "sequencer/head", b.p);
    git_file_write(c, "sequencer/abort-safety", b.p);
    b.n = 0;
    for (int i = 0; i < ntodo; i++) {
        git_oid id; git_commit *cm = NULL;
        if (!git_oid_fromstr(&id, todo[i]) && !git_commit_lookup(&cm, c->repo, &id)) {
            buf_printf(&b, "pick %s %s\n", todo[i], git_commit_summary(cm));
            git_commit_free(cm);
        }
    }
    git_file_write(c, "sequencer/todo", b.p ? b.p : "");
    buf_free(&b);
    return 0;
}

static int pick_one(gp_ctx *c, const git_oid *id, int mainline, int revert, int keep_empty)
{
    git_commit *cm = NULL;
    if (git_commit_lookup(&cm, c->repo, id)) return gp_lg2(c, revert ? "revert" : "cherry-pick");
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    gp_oid_str(id, hex);
    /* "-m 1" on a plain commit: git 2.56 (Desktop's) ignores it */
    if (git_commit_parentcount(cm) <= 1) mainline = 0;
    if (git_commit_parentcount(cm) > 1 && !mainline) {
        git_commit_free(cm);
        gp_err(c, "error: commit %s is a merge but no -m option was given.\n", hex);
        return 128;
    }
    int e;
    if (revert) {
        git_revert_options ro = GIT_REVERT_OPTIONS_INIT;
        ro.mainline = (unsigned)mainline;
        e = git_revert(c->repo, cm, &ro);
    } else {
        git_cherrypick_options co = GIT_CHERRYPICK_OPTIONS_INIT;
        co.mainline = (unsigned)mainline;
        e = git_cherrypick(c->repo, cm, &co);
    }
    if (e) {
        git_commit_free(cm);
        const git_error *er = git_error_last();
        if (er && er->klass == GIT_ERROR_CHECKOUT)
            gp_err(c, "error: Your local changes would be overwritten by %s.\nhint: commit your changes or stash them to proceed.\n", revert ? "revert" : "cherry-pick");
        else gp_lg2(c, revert ? "revert" : "cherry-pick");
        return 128;
    }
    git_index *idx = NULL;
    git_repository_index(&idx, c->repo);
    int code = 0;
    if (git_index_has_conflicts(idx)) {
        print_conflicts(c, idx, "HEAD", hex);
        if (revert)
            gp_err(c, "error: could not revert %.7s... %s\nhint: after resolving the conflicts, mark the corrected paths\n"
                      "hint: with 'git add <paths>' or 'git rm <paths>'\nhint: and commit the result with 'git commit'\n", hex, git_commit_summary(cm));
        else
            gp_err(c, "error: could not apply %.7s... %s\nhint: After resolving the conflicts, mark them with\n"
                      "hint: \"git add/rm <pathspec>\", then run\nhint: \"git cherry-pick --continue\".\n", hex, git_commit_summary(cm));
        code = 1;
    } else {
        char *msg = git_file_read(c, "MERGE_MSG");
        code = gp_commit_index(c, msg ? msg : git_commit_message(cm), 0, keep_empty, NULL, 0, revert ? NULL : git_commit_author(cm), NULL);
        free(msg);
        if (code == 1 && keep_empty) code = 0;
        git_repository_state_cleanup(c->repo);
    }
    git_index_free(idx);
    git_commit_free(cm);
    return code;
}

static int sequence(gp_ctx *c, int revert)
{
    if (gp_repo(c)) return 128;
    if (gp_has(c, "--abort")) {
        char *h = git_file_read(c, "sequencer/head");
        git_oid id;
        int code = 0;
        if (h && !git_oid_fromstrn(&id, h, 40)) {
            git_commit *cm = NULL;
            if (!git_commit_lookup(&cm, c->repo, &id)) { git_reset(c->repo, (git_object *)cm, GIT_RESET_HARD, NULL); git_commit_free(cm); }
        } else {
            git_object *o = NULL;
            if (!gp_revparse(c, "HEAD", &o)) { git_reset(c->repo, o, GIT_RESET_HARD, NULL); git_object_free(o); }
            else code = gp_fatal(c, "no cherry-pick or revert in progress");
        }
        free(h);
        git_file_rm(c, "sequencer", 1);
        git_repository_state_cleanup(c->repo);
        git_error_clear();
        return code;
    }
    int mainline = 0, keep_empty = gp_has(c, "--empty=keep") || gp_has(c, "--keep-redundant-commits") || gp_has(c, "--allow-empty");
    char **todo = calloc((size_t)c->argc + 1, sizeof *todo);
    int ntodo = 0;
    if (gp_has(c, "--continue")) {
        git_index *idx = NULL;
        git_repository_index(&idx, c->repo);
        int conf = git_index_has_conflicts(idx);
        git_index_free(idx);
        if (conf) {
            free(todo);
            gp_err(c, "error: Committing is not possible because you have unmerged files.\nfatal: Exiting because of an unresolved conflict.\n");
            return 128;
        }
        /* the stopped commit first */
        char *pick = git_file_read(c, revert ? "REVERT_HEAD" : "CHERRY_PICK_HEAD");
        if (pick) {
            git_oid id; git_commit *cm = NULL;
            char *msg = git_file_read(c, "MERGE_MSG");
            if (!git_oid_fromstrn(&id, pick, 40) && !git_commit_lookup(&cm, c->repo, &id)) {
                int r = gp_commit_index(c, msg ? msg : git_commit_message(cm), 0, 1, NULL, 0, revert ? NULL : git_commit_author(cm), NULL);
                git_commit_free(cm);
                if (r) { free(msg); free(pick); free(todo); return r; }
            }
            free(msg); free(pick);
            git_repository_state_cleanup(c->repo);
        }
        char *t = git_file_read(c, "sequencer/todo");
        for (char *l = t ? strtok(t, "\n") : NULL; l; l = strtok(NULL, "\n")) {
            char act[16], hex[64];
            if (sscanf(l, "%15s %63s", act, hex) == 2) todo[ntodo++] = strdup(hex);
            if (ntodo >= c->argc) break;
        }
        free(t);
    } else {
        for (int i = 1; i < c->argc; i++) {
            const char *a = c->argv[i];
            /* "-m 1" arrives as one argument (cherry-pick.ts) or as two (revert.ts) */
            if (!strncmp(a, "-m", 2)) { mainline = atoi(a[2] ? a + 2 : (i + 1 < c->argc ? c->argv[++i] : "1")); continue; }
            if (a[0] == '-') continue;
            git_object *o = NULL;
            if (gp_revparse(c, a, &o)) { for (int k = 0; k < ntodo; k++) free(todo[k]); free(todo); return gp_fatal(c, "bad revision '%s'", a); }
            char hex[GIT_OID_MAX_HEXSIZE + 1];
            gp_oid_str(git_object_id(o), hex);
            todo[ntodo++] = strdup(hex);
            git_object_free(o);
        }
    }
    git_object *ho = NULL;
    git_oid head0;
    if (!gp_revparse(c, "HEAD", &ho)) { git_oid_cpy(&head0, git_object_id(ho)); git_object_free(ho); }
    int code = 0;
    for (int i = 0; i < ntodo && !code; i++) {
        git_oid id;
        git_oid_fromstr(&id, todo[i]);
        code = pick_one(c, &id, mainline, revert, keep_empty);
        if (code == 1) {
            /* stopped on a conflict: the rest for --continue */
            char *h = git_file_read(c, "sequencer/head");
            if (!h) write_sequencer(c, todo + i + 1, ntodo - i - 1, &head0);
            else { free(h); write_sequencer(c, todo + i + 1, ntodo - i - 1, &head0); }
        }
    }
    if (!code) git_file_rm(c, "sequencer", 1);
    for (int k = 0; k < ntodo; k++) free(todo[k]);
    free(todo);
    return code;
}

int gp_cmd_cherry_pick(gp_ctx *c) { return sequence(c, 0); }
int gp_cmd_revert(gp_ctx *c) { return sequence(c, 1); }
