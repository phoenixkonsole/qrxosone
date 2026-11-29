/*
 * Remotes: fetch, push, pull, clone, ls-remote, submodule (lib/git/fetch.ts, push.ts, pull.ts,
 * clone.ts, remote.ts, submodule.ts, lib/progress).
 *
 * Progress goes to stderr in git's own words, because Desktop's progress parsers match the titles
 * ("Receiving objects:  45% (450/1000)", "Resolving deltas", "Writing objects", "Checking out files").
 * Credentials: the token the UI stored for the host (cred.c), the job of Desktop's credential
 * trampoline; error texts match dugite's regexes (Authentication failed, repository not found,
 * could not resolve host, non-fast-forward).
 */
#include "gp.h"
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

typedef struct {
    gp_ctx *c;
    int progress, attempts, no_cred, auth_failed;
    char url[1024];
    /* last printed percentages, so that only changes are printed */
    int last_recv, last_delta, last_write, last_checkout, last_compress;
    int recv_done, delta_done;
    int rejected;
    char rej_ref[512], rej_why[256];
} rstate;

static __thread rstate *g_rs;

static int pct(size_t a, size_t b) { return b ? (int)((a * 100) / b) : 100; }

static int cb_sideband(const char *str, int len, void *payload)
{
    rstate *s = payload;
    if (!s->progress) return 0;
    /* each line of the remote's progress with "remote: " in front, \r and \n kept */
    const char *p = str, *end = str + len;
    while (p < end) {
        const char *e = p;
        while (e < end && *e != '\n' && *e != '\r') e++;
        if (e < end) e++;
        gp_err(s->c, "remote: %.*s", (int)(e - p), p);
        p = e;
    }
    return gp_cancelled(s->c) ? -1 : 0;
}

static int cb_transfer(const git_indexer_progress *st, void *payload)
{
    rstate *s = payload;
    if (s->progress) {
        int p = pct(st->received_objects, st->total_objects);
        if (st->total_objects && !s->recv_done && (p != s->last_recv || st->received_objects == st->total_objects)) {
            s->last_recv = p;
            if (st->received_objects == st->total_objects) {
                gp_err(s->c, "Receiving objects: %3d%% (%u/%u), %.2f KiB, done.\n", p, st->received_objects, st->total_objects,
                       st->received_bytes / 1024.0);
                s->recv_done = 1;
            } else gp_err(s->c, "Receiving objects: %3d%% (%u/%u)\r", p, st->received_objects, st->total_objects);
        }
        if (st->total_deltas && !s->delta_done) {
            int d = pct(st->indexed_deltas, st->total_deltas);
            if (d != s->last_delta || st->indexed_deltas == st->total_deltas) {
                s->last_delta = d;
                if (st->indexed_deltas == st->total_deltas) { gp_err(s->c, "Resolving deltas: %3d%% (%u/%u), done.\n", d, st->indexed_deltas, st->total_deltas); s->delta_done = 1; }
                else gp_err(s->c, "Resolving deltas: %3d%% (%u/%u)\r", d, st->indexed_deltas, st->total_deltas);
            }
        }
    }
    return gp_cancelled(s->c) ? -1 : 0;
}

static int cb_pack(int stage, uint32_t cur, uint32_t total, void *payload)
{
    rstate *s = payload;
    if (!s->progress || stage != GIT_PACKBUILDER_DELTAFICATION || !total) return 0;
    int p = pct(cur, total);
    if (p == s->last_compress && cur != total) return 0;
    s->last_compress = p;
    if (cur == total) gp_err(s->c, "Compressing objects: 100%% (%u/%u), done.\n", cur, total);
    else gp_err(s->c, "Compressing objects: %3d%% (%u/%u)\r", p, cur, total);
    return 0;
}

static int cb_push_transfer(unsigned int cur, unsigned int total, size_t bytes, void *payload)
{
    rstate *s = payload;
    if (!s->progress || !total) return 0;
    int p = pct(cur, total);
    if (p == s->last_write && cur != total) return 0;
    s->last_write = p;
    if (cur == total) gp_err(s->c, "Writing objects: 100%% (%u/%u), %.2f KiB, done.\n", cur, total, bytes / 1024.0);
    else gp_err(s->c, "Writing objects: %3d%% (%u/%u)\r", p, cur, total);
    return gp_cancelled(s->c) ? -1 : 0;
}

static void host_of(const char *url, char *host, size_t cap)
{
    host[0] = 0;
    const char *p = strstr(url, "://");
    if (!p) return;
    p += 3;
    const char *at = strchr(p, '@'), *sl = strchr(p, '/');
    if (at && (!sl || at < sl)) p = at + 1;
    size_t l = strcspn(p, "/:");
    if (l >= cap) l = cap - 1;
    memcpy(host, p, l); host[l] = 0;
}

static int cb_cred(git_credential **out, const char *url, const char *user_from_url, unsigned int allowed, void *payload)
{
    rstate *s = payload;
    snprintf(s->url, sizeof s->url, "%s", url);
    if (!(allowed & GIT_CREDENTIAL_USERPASS_PLAINTEXT)) { s->no_cred = 1; return GIT_PASSTHROUGH; }
    if (s->attempts++ >= 1) { s->auth_failed = 1; return GIT_EUSER; }      /* the stored token was refused */
    char host[256];
    host_of(url, host, sizeof host);
    buf_t u, p; buf_init(&u); buf_init(&p);
    int ok = cred_for_host(host, &u, &p);
    int r;
    if (ok) r = git_credential_userpass_plaintext_new(out, user_from_url && *user_from_url ? user_from_url : u.p, p.p);
    else { s->no_cred = 1; r = GIT_EUSER; }
    buf_free(&u); buf_free(&p);
    return r;
}

void gp_remote_callbacks(gp_ctx *c, git_remote_callbacks *cb)
{
    if (!g_rs) {
        static __thread rstate st;
        memset(&st, 0, sizeof st);
        st.c = c;
        g_rs = &st;
    }
    g_rs->c = c;
    cb->sideband_progress = cb_sideband;
    cb->transfer_progress = cb_transfer;
    cb->pack_progress = cb_pack;
    cb->push_transfer_progress = cb_push_transfer;
    cb->credentials = cb_cred;
    cb->payload = g_rs;
}

static void rs_begin(gp_ctx *c, rstate *s, int progress)
{
    memset(s, 0, sizeof *s);
    s->c = c;
    s->progress = progress;
    s->last_recv = s->last_delta = s->last_write = s->last_checkout = s->last_compress = -1;
    g_rs = s;
}

/* git's messages for network failures (dugite's regexes) */
static int net_error(gp_ctx *c, rstate *s, const char *url, int cloning, const char *dir)
{
    const git_error *e = git_error_last();
    const char *m = e && e->message ? e->message : "unknown error";
    char host[256];
    host_of(url, host, sizeof host);
    if (cloning) gp_err(c, "Cloning into '%s'...\n", dir);
    if (s->auth_failed) return gp_fatal(c, "Authentication failed for '%s'", url);
    if (s->no_cred || strstr(m, "authentication required") || strstr(m, "too many redirects or authentication replays"))
        return gp_fatal(c, "could not read Username for 'https://%s': terminal prompts disabled", host);
    if (strstr(m, "404") || strstr(m, "not found") || strstr(m, "Repository not found"))
        return gp_fatal(c, "repository '%s' not found", url);
    if (strstr(m, "403")) { gp_err(c, "remote: Permission denied.\n"); return gp_fatal(c, "unable to access '%s': The requested URL returned error: 403", url); }
    if (strstr(m, "failed to resolve address") || strstr(m, "resolve"))
        return gp_fatal(c, "unable to access '%s': Could not resolve host: %s", url, host);
    if (strstr(m, "certificate") || strstr(m, "TLS") || strstr(m, "SSL"))
        return gp_fatal(c, "unable to access '%s': SSL certificate problem: %s", url, m);
    if (strstr(m, "connect")) return gp_fatal(c, "unable to access '%s': Failed to connect to %s: %s", url, host, m);
    return gp_fatal(c, "unable to access '%s': %s", url, m);
}

/* ---------------------------------------------------------------- fetch ------------------- */
int gp_fetch_remote(gp_ctx *c, git_remote *remote, const char *const *refspecs, int nref, int prune, int progress, int tags)
{
    rstate s;
    rs_begin(c, &s, progress);
    git_fetch_options fo = GIT_FETCH_OPTIONS_INIT;
    gp_remote_callbacks(c, &fo.callbacks);
    fo.prune = prune ? GIT_FETCH_PRUNE : GIT_FETCH_PRUNE_UNSPECIFIED;
    fo.download_tags = tags;
    git_strarray rs = { (char **)refspecs, (size_t)nref };
    const char *url = git_remote_url(remote) ? git_remote_url(remote) : "";
    if (git_remote_fetch(remote, nref ? &rs : NULL, &fo, "fetch")) return net_error(c, &s, url, 0, NULL);
    if (progress) gp_err(c, "From %s\n", url);
    return 0;
}

/* fetch . --stdin with "<src>:<dst>" lines: fast-forward local refs (Desktop's fastForwardBranches) */
static int fetch_local_ff(gp_ctx *c)
{
    int code = 0;
    for (const char *p = c->in; p && p < c->in + c->inlen; ) {
        const char *e = memchr(p, '\n', (size_t)(c->in + c->inlen - p));
        size_t l = e ? (size_t)(e - p) : (size_t)(c->in + c->inlen - p);
        char line[1024];
        if (l && l < sizeof line) {
            memcpy(line, p, l); line[l] = 0;
            char *colon = strchr(line, ':');
            if (colon) {
                *colon = 0;
                const char *src = line[0] == '+' ? line + 1 : line, *dst = colon + 1;
                git_object *so = NULL;
                git_reference *dr = NULL;
                if (!gp_revparse(c, src, &so) && !git_reference_lookup(&dr, c->repo, dst)) {
                    const git_oid *cur = git_reference_target(dr);
                    if (cur && (git_oid_equal(cur, git_object_id(so)) || git_graph_descendant_of(c->repo, git_object_id(so), cur) == 1)) {
                        git_reference *nr = NULL;
                        const char *act = gp_getenv(c, "GIT_REFLOG_ACTION");
                        char msg[1200];
                        snprintf(msg, sizeof msg, "%s: fast-forward", act ? act : "fetch");
                        if (!git_oid_equal(cur, git_object_id(so))) git_reference_set_target(&nr, dr, git_object_id(so), msg);
                        git_reference_free(nr);
                    } else {
                        gp_err(c, " ! [rejected]        %s -> %s  (non-fast-forward)\n", src, dst);
                        code = 1;
                    }
                }
                git_object_free(so);
                git_reference_free(dr);
                git_error_clear();
            }
        }
        p = e ? e + 1 : c->in + c->inlen;
    }
    return code;
}

static int lookup_remote(gp_ctx *c, const char *name, git_remote **out)
{
    if (!git_remote_lookup(out, c->repo, name)) return 0;
    git_error_clear();
    /* a URL instead of a name */
    if (strstr(name, "://") && !git_remote_create_anonymous(out, c->repo, name)) return 0;
    gp_err(c, "fatal: '%s' does not appear to be a git repository\nfatal: Could not read from remote repository.\n\n"
              "Please make sure you have the correct access rights\nand the repository exists.\n", name);
    return 128;
}

int gp_cmd_fetch(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int progress = gp_has(c, "--progress"), prune = gp_has(c, "--prune") || gp_has(c, "-p"), in = gp_has(c, "--stdin");
    int tags = gp_has(c, "--tags") ? GIT_REMOTE_DOWNLOAD_TAGS_ALL : gp_has(c, "--no-tags") ? GIT_REMOTE_DOWNLOAD_TAGS_NONE : GIT_REMOTE_DOWNLOAD_TAGS_AUTO;
    const char *pos[64]; int np = 0;
    for (int i = 1; i < c->argc; i++) if (strcmp(c->argv[i], "--") && c->argv[i][0] != '-' && np < 64) pos[np++] = c->argv[i];
    if (np && !strcmp(pos[0], ".") && in) return fetch_local_ff(c);
    const char *name = np ? pos[0] : "origin";
    git_remote *r = NULL;
    int code = lookup_remote(c, name, &r);
    if (code) return code;
    code = gp_fetch_remote(c, r, np > 1 ? pos + 1 : NULL, np > 1 ? np - 1 : 0, prune, progress, tags);
    git_remote_free(r);
    return code;
}

int gp_cmd_ls_remote(gp_ctx *c)
{
    const char *pos[8]; int np = 0;
    for (int i = 1; i < c->argc; i++) if (strcmp(c->argv[i], "--") && c->argv[i][0] != '-' && np < 8) pos[np++] = c->argv[i];
    gp_repo(c);
    git_error_clear();
    if (gp_has(c, "--get-url")) {
        const char *name = np ? pos[0] : "origin";
        git_remote *r = NULL;
        if (c->repo && !git_remote_lookup(&r, c->repo, name)) { gp_printf(c, "%s\n", git_remote_url(r)); git_remote_free(r); }
        else { git_error_clear(); gp_printf(c, "%s\n", name); }
        return 0;
    }
    if (!np) return gp_fatal(c, "No remote configured to list refs from.");
    git_remote *r = NULL;
    int e = c->repo ? git_remote_lookup(&r, c->repo, pos[0]) : -1;
    if (e) { git_error_clear(); if (git_remote_create_detached(&r, pos[0])) return gp_lg2(c, "ls-remote"); }
    rstate s;
    rs_begin(c, &s, 0);
    git_remote_callbacks cb = GIT_REMOTE_CALLBACKS_INIT;
    gp_remote_callbacks(c, &cb);
    const char *url = git_remote_url(r);
    if (git_remote_connect(r, GIT_DIRECTION_FETCH, &cb, NULL, NULL)) { int code = net_error(c, &s, url, 0, NULL); git_remote_free(r); return code; }
    const git_remote_head **heads; size_t n;
    if (!git_remote_ls(&heads, &n, r)) {
        char hex[GIT_OID_MAX_HEXSIZE + 1];
        for (size_t i = 0; i < n; i++) {
            if (np > 1 && !strstr(heads[i]->name, pos[1])) continue;
            gp_oid_str(&heads[i]->oid, hex);
            gp_printf(c, "%s\t%s\n", hex, heads[i]->name);
        }
    }
    git_remote_disconnect(r);
    git_remote_free(r);
    return 0;
}

/* ---------------------------------------------------------------- push -------------------- */
static int cb_push_ref(const char *refname, const char *status, void *data)
{
    rstate *s = data;
    if (status) {
        s->rejected = 1;
        snprintf(s->rej_ref, sizeof s->rej_ref, "%s", !strncmp(refname, "refs/heads/", 11) ? refname + 11 : refname);
        snprintf(s->rej_why, sizeof s->rej_why, "%s", status);
    }
    return 0;
}

int gp_cmd_push(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    int progress = gp_has(c, "--progress"), setup = gp_has(c, "--set-upstream") || gp_has(c, "-u");
    int force = gp_has(c, "--force") || gp_has(c, "-f"), lease = gp_has(c, "--force-with-lease") || gp_optval(c, "--force-with-lease=") != NULL;
    const char *pos[64]; int np = 0;
    for (int i = 1; i < c->argc; i++) if (strcmp(c->argv[i], "--") && c->argv[i][0] != '-' && np < 64) pos[np++] = c->argv[i];
    const char *name = np ? pos[0] : "origin";
    git_remote *r = NULL;
    int code = lookup_remote(c, name, &r);
    if (code) return code;
    const char *url = git_remote_url(r) ? git_remote_url(r) : name;
    /* refspecs: <local>, <local>:<remote>, :<remote> (delete), tag names */
    char **specs = calloc((size_t)(np > 1 ? np : 2), sizeof *specs);
    int ns = 0;
    char cur[512] = "";
    git_reference *h = NULL;
    if (!git_repository_head(&h, c->repo)) { snprintf(cur, sizeof cur, "%s", git_reference_shorthand(h)); git_reference_free(h); }
    git_error_clear();
    buf_t summary; buf_init(&summary);
    for (int i = 1; i < np || (np <= 1 && i == 1); i++) {
        const char *sp = np > 1 ? pos[i] : cur;
        char full[1100];
        const char *colon = strchr(sp, ':');
        char src[512], dst[512];
        if (colon) { snprintf(src, sizeof src, "%.*s", (int)(colon - sp), sp); snprintf(dst, sizeof dst, "%s", colon + 1); }
        else { snprintf(src, sizeof src, "%s", sp); snprintf(dst, sizeof dst, "%s", sp); }
        const char *kind = "refs/heads/";
        char tagref[600];
        snprintf(tagref, sizeof tagref, "refs/tags/%s", src);
        git_reference *tr = NULL;
        if (src[0] && !git_reference_lookup(&tr, c->repo, tagref)) { kind = "refs/tags/"; git_reference_free(tr); }
        git_error_clear();
        if (!src[0]) snprintf(full, sizeof full, ":refs/heads/%s", dst);
        else snprintf(full, sizeof full, "%s%s%s:%s%s", force || lease ? "+" : "", strncmp(src, "refs/", 5) ? kind : "", src,
                      strncmp(dst, "refs/", 5) ? kind : "", dst);
        specs[ns++] = strdup(full);
        if (!src[0]) buf_printf(&summary, " - [deleted]         %s\n", dst);
        else buf_printf(&summary, "   %s -> %s\n", src, dst);
    }
    if (lease) {
        /* --force-with-lease: the remote ref must still be where our remote-tracking ref says */
        rstate s0; rs_begin(c, &s0, 0);
        git_remote_callbacks cb = GIT_REMOTE_CALLBACKS_INIT;
        gp_remote_callbacks(c, &cb);
        if (!git_remote_connect(r, GIT_DIRECTION_PUSH, &cb, NULL, NULL)) {
            const git_remote_head **heads; size_t n;
            if (!git_remote_ls(&heads, &n, r)) {
                for (int k = 0; k < ns; k++) {
                    const char *dst = strchr(specs[k], ':') + 1;
                    for (size_t i = 0; i < n; i++) {
                        if (strcmp(heads[i]->name, dst)) continue;
                        char tracking[1200];
                        snprintf(tracking, sizeof tracking, "refs/remotes/%s/%s", name, dst + 11);
                        git_oid mine;
                        if (git_reference_name_to_id(&mine, c->repo, tracking) || !git_oid_equal(&mine, &heads[i]->oid)) {
                            git_error_clear();
                            gp_err(c, "To %s\n ! [rejected]        %s -> %s (stale info)\nerror: failed to push some refs to '%s'\n", url, dst + 11, dst + 11, url);
                            git_remote_disconnect(r);
                            for (int j = 0; j < ns; j++) free(specs[j]);
                            free(specs); buf_free(&summary); git_remote_free(r);
                            return 1;
                        }
                    }
                }
            }
            git_remote_disconnect(r);
        }
        git_error_clear();
    }
    rstate s;
    rs_begin(c, &s, progress);
    git_push_options po = GIT_PUSH_OPTIONS_INIT;
    gp_remote_callbacks(c, &po.callbacks);
    po.callbacks.push_update_reference = cb_push_ref;
    git_strarray arr = { specs, (size_t)ns };
    int e = git_remote_push(r, &arr, &po);
    if (!e && s.rejected) {
        /* the server refused a ref: git's lines, which dugite matches */
        if (strstr(s.rej_why, "deletion of the current branch"))
            gp_err(c, "To %s\n ! [remote rejected] %s (deletion of the current branch prohibited)\nerror: failed to push some refs to '%s'\n", url, s.rej_ref, url);
        else gp_err(c, "To %s\n ! [rejected]        %s -> %s (%s)\nerror: failed to push some refs to '%s'\n", url, s.rej_ref, s.rej_ref,
                    strstr(s.rej_why, "fast") || strstr(s.rej_why, "fetch") ? "non-fast-forward" : s.rej_why, url);
        code = 1;
    } else if (e) {
        const git_error *er = git_error_last();
        const char *m = er && er->message ? er->message : "";
        if (strstr(m, "fast-forward") || strstr(m, "rejected") || strstr(m, "cannot push")) {
            gp_err(c, "To %s\n ! [rejected]        %s (fetch first)\nerror: failed to push some refs to '%s'\n", url, cur, url);
            code = 1;
        } else if (strstr(m, "does not exist") || (strstr(m, "unable to delete"))) {
            gp_err(c, "error: unable to delete '%s': remote ref does not exist\nerror: failed to push some refs to '%s'\n", cur, url);
            code = 1;
        } else code = net_error(c, &s, url, 0, NULL);
    } else {
        gp_err(c, "To %s\n%s", url, summary.p ? summary.p : "");
        if (setup && ns) {
            /* branch.<b>.remote/merge */
            const char *colon = strchr(specs[0], ':');
            const char *srcb = specs[0][0] == '+' ? specs[0] + 1 : specs[0];
            char lb[512], rb[600];
            snprintf(lb, sizeof lb, "%.*s", (int)(colon - srcb), srcb);
            if (!strncmp(lb, "refs/heads/", 11)) {
                snprintf(rb, sizeof rb, "%s/%s", name, colon + 1 + 11);
                git_reference *br = NULL;
                if (!git_branch_lookup(&br, c->repo, lb + 11, GIT_BRANCH_LOCAL)) {
                    if (!git_branch_set_upstream(br, rb)) gp_printf(c, "branch '%s' set up to track '%s'.\n", lb + 11, rb);
                    git_reference_free(br);
                }
                git_error_clear();
            }
        }
    }
    for (int j = 0; j < ns; j++) free(specs[j]);
    free(specs);
    buf_free(&summary);
    git_remote_free(r);
    return code;
}

/* ---------------------------------------------------------------- clone ------------------- */
static void cb_checkout(const char *path, size_t cur, size_t total, void *payload)
{
    rstate *s = payload;
    (void)path;
    if (!s->progress || !total) return;
    int p = pct(cur, total);
    if (p == s->last_checkout && cur != total) return;
    s->last_checkout = p;
    if (cur == total) gp_err(s->c, "Checking out files: 100%% (%lu/%lu), done.\n", (unsigned long)cur, (unsigned long)total);
    else gp_err(s->c, "Checking out files: %3d%% (%lu/%lu)\r", p, (unsigned long)cur, (unsigned long)total);
}

int gp_submodule_update(gp_ctx *c, git_repository *repo, int recursive, int progress);

int gp_cmd_clone(gp_ctx *c)
{
    const char *branch = NULL, *pos[4]; int np = 0;
    int progress = gp_has(c, "--progress"), recursive = gp_has(c, "--recursive") || gp_has(c, "--recurse-submodules"), bare = gp_has(c, "--bare");
    for (int i = 1; i < c->argc; i++) {
        const char *a = c->argv[i];
        if ((!strcmp(a, "-b") || !strcmp(a, "--branch")) && i + 1 < c->argc) branch = c->argv[++i];
        else if (!strcmp(a, "--")) continue;
        else if (a[0] != '-' && np < 4) pos[np++] = a;
    }
    if (!np) return gp_fatal(c, "You must specify a repository to clone.");
    const char *url = pos[0];
    char dir[2048];
    if (np > 1) snprintf(dir, sizeof dir, "%s%s%s", pos[1][0] == '/' ? "" : c->cwd, pos[1][0] == '/' ? "" : "/", pos[1]);
    else {
        const char *b = strrchr(url, '/');
        char nm[512]; snprintf(nm, sizeof nm, "%s", b ? b + 1 : url);
        size_t l = strlen(nm); if (l > 4 && !strcmp(nm + l - 4, ".git")) nm[l - 4] = 0;
        snprintf(dir, sizeof dir, "%s/%s", c->cwd, nm);
    }
    rstate s;
    rs_begin(c, &s, progress);
    git_clone_options co = GIT_CLONE_OPTIONS_INIT;
    gp_remote_callbacks(c, &co.fetch_opts.callbacks);
    co.checkout_opts.progress_cb = cb_checkout;
    co.checkout_opts.progress_payload = &s;
    co.checkout_branch = branch;
    co.bare = bare;
    if (progress) gp_err(c, "Cloning into '%s'...\n", dir);
    git_repository *r = NULL;
    if (git_clone(&r, url, dir, &co)) return net_error(c, &s, url, !progress, dir);
    int code = 0;
    if (recursive && !bare) code = gp_submodule_update(c, r, 1, progress);
    git_repository_free(r);
    return code;
}

/* ---------------------------------------------------------------- submodules -------------- */
typedef struct { gp_ctx *c; git_repository *repo; int recursive, progress, code; } subst;

static int sub_update_cb(git_submodule *sm, const char *name, void *payload)
{
    subst *s = payload;
    (void)name;
    git_submodule_update_options uo = GIT_SUBMODULE_UPDATE_OPTIONS_INIT;
    gp_remote_callbacks(s->c, &uo.fetch_opts.callbacks);
    if (s->progress) gp_err(s->c, "Cloning into '%s/%s'...\n", git_repository_workdir(s->repo), git_submodule_path(sm));
    if (git_submodule_update(sm, 1, &uo)) {
        const git_error *e = git_error_last();
        gp_err(s->c, "fatal: clone of '%s' into submodule path '%s' failed: %s\n", git_submodule_url(sm) ? git_submodule_url(sm) : "",
               git_submodule_path(sm), e && e->message ? e->message : "");
        s->code = 128;
        return 0;
    }
    char hex[GIT_OID_MAX_HEXSIZE + 1] = "";
    if (git_submodule_head_id(sm)) gp_oid_str(git_submodule_head_id(sm), hex);
    gp_printf(s->c, "Submodule path '%s': checked out '%s'\n", git_submodule_path(sm), hex);
    if (s->recursive) {
        git_repository *sr = NULL;
        if (!git_submodule_open(&sr, sm)) { int r = gp_submodule_update(s->c, sr, 1, s->progress); if (r) s->code = r; git_repository_free(sr); }
        git_error_clear();
    }
    return 0;
}

int gp_submodule_update(gp_ctx *c, git_repository *repo, int recursive, int progress)
{
    subst s = { c, repo, recursive, progress, 0 };
    git_submodule_foreach(repo, sub_update_cb, &s);
    git_error_clear();
    return s.code;
}

typedef struct { gp_ctx *c; buf_t *b; } substat;

static int sub_status_cb(git_submodule *sm, const char *name, void *payload)
{
    substat *s = payload;
    (void)name;
    unsigned st = 0;
    git_submodule_status(&st, s->c->repo, git_submodule_name(sm), GIT_SUBMODULE_IGNORE_NONE);
    const git_oid *id = git_submodule_wd_id(sm) ? git_submodule_wd_id(sm) : git_submodule_index_id(sm);
    char hex[GIT_OID_MAX_HEXSIZE + 1] = "0000000000000000000000000000000000000000";
    if (id) gp_oid_str(id, hex);
    char flag = !(st & GIT_SUBMODULE_STATUS_IN_WD) || (st & GIT_SUBMODULE_STATUS_WD_UNINITIALIZED) ? '-' :
                (st & GIT_SUBMODULE_STATUS_WD_MODIFIED) ? '+' : ' ';
    buf_printf(s->b, "%c%s %s (%.7s)\n", flag, hex, git_submodule_path(sm), hex);
    return 0;
}

int gp_cmd_submodule(gp_ctx *c)
{
    if (gp_repo(c)) return 128;
    const char *sub = c->argc > 1 ? c->argv[1] : "status";
    if (!strcmp(sub, "update")) return gp_submodule_update(c, c->repo, gp_has(c, "--recursive"), gp_has(c, "--progress"));
    if (!strcmp(sub, "status") || sub[0] == '-') {
        buf_t b; buf_init(&b);
        substat s = { c, &b };
        git_submodule_foreach(c->repo, sub_status_cb, &s);
        git_error_clear();
        gp_write(c, b.p, b.n);
        buf_free(&b);
        return 0;
    }
    if (!strcmp(sub, "init")) return 0;
    return gp_fatal(c, "PawHub supports 'git submodule update' and 'status' only");
}

/* git credential fill/approve/reject: answered from the credential store */
int gp_cmd_credential(gp_ctx *c)
{
    const char *sub = c->argc > 1 ? c->argv[1] : "";
    if (strcmp(sub, "fill")) return 0;
    char host[256] = "", proto[32] = "https";
    for (const char *p = c->in; p && p < c->in + c->inlen; ) {
        const char *e = memchr(p, '\n', (size_t)(c->in + c->inlen - p));
        size_t l = e ? (size_t)(e - p) : (size_t)(c->in + c->inlen - p);
        if (l > 5 && !strncmp(p, "host=", 5)) snprintf(host, sizeof host, "%.*s", (int)(l - 5), p + 5);
        if (l > 9 && !strncmp(p, "protocol=", 9)) snprintf(proto, sizeof proto, "%.*s", (int)(l - 9), p + 9);
        p = e ? e + 1 : c->in + c->inlen;
    }
    buf_t u, pw; buf_init(&u); buf_init(&pw);
    int ok = cred_for_host(host, &u, &pw);
    if (ok) gp_printf(c, "protocol=%s\nhost=%s\nusername=%s\npassword=%s\n", proto, host, u.p, pw.p);
    buf_free(&u); buf_free(&pw);
    if (!ok) return gp_fatal(c, "could not read Username for '%s://%s': terminal prompts disabled", proto, host);
    return 0;
}
