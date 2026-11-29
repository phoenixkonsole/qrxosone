/*
 * git log / git rev-list: revision ranges, history walking, pretty formats (lib/git/log.ts,
 * rev-list.ts, git-delimiter-parser.ts).
 *
 * Revisions: A, ^A, A..B, A...B, --not, --all, --branches, --remotes, --tags, --end-of-options.
 * Walk: --max-count/-n/-N, --skip, --first-parent, --topo-order, --date-order, --reverse,
 * --merges, --no-merges, paths after "--" (commits that change them, compared with the first parent).
 * Output: --format/--pretty (format:, tformat:, oneline, raw placeholders below), -z, --date=raw/iso/
 * iso-strict/unix/short, --raw, --numstat, --name-only, --name-status, -m, -M, -C (diff per commit).
 * rev-list: --count, --left-right --count A...B, --parents, plain ids.
 */
#include "gp.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    git_revwalk *walk;
    int max_count, skip, first_parent, merges, no_merges, reverse;
    char **paths; size_t npaths;
    /* A...B for --left-right */
    git_oid left, right; int symmetric;
    int no_walk, reflog;
    git_oid *given; size_t ngiven, cgiven;     /* commits named on the command line (--no-walk) */
    char reflog_ref[256];
} revs_t;

static void given_add(revs_t *r, const git_oid *id)
{
    for (size_t i = 0; i < r->ngiven; i++) if (git_oid_equal(&r->given[i], id)) return;   /* git shows each once */
    if (r->ngiven == r->cgiven) { r->cgiven = r->cgiven ? r->cgiven * 2 : 16; r->given = realloc(r->given, r->cgiven * sizeof *r->given); }
    git_oid_cpy(&r->given[r->ngiven++], id);
}

/* ---------------------------------------------------------------- ref decorations --------- */
/* the reflog walk of -g: the entry being printed, for %gd/%gD/%gs */
static __thread const char *g_sel, *g_subj;

typedef struct deco { git_oid id; char *name; struct deco *next; } deco;
typedef struct { deco *list; char *head_branch; git_oid head; int head_ok; } decos_t;

static int deco_cb(git_reference *ref, void *payload)
{
    decos_t *d = payload;
    git_object *o = NULL;
    const char *n = git_reference_name(ref);
    if (git_reference_type(ref) == GIT_REFERENCE_SYMBOLIC) {
        /* refs/remotes/origin/HEAD: decorates what it points to, shown as origin/HEAD */
        git_reference *res = NULL;
        if (git_reference_resolve(&res, ref)) { git_error_clear(); git_reference_free(ref); return 0; }
        git_reference_free(ref);
        ref = res;
    }
    if (git_reference_peel(&o, ref, GIT_OBJECT_COMMIT)) { git_error_clear(); git_reference_free(ref); return 0; }
    deco *e = malloc(sizeof *e);
    git_oid_cpy(&e->id, git_object_id(o));
    if (!strncmp(n, "refs/heads/", 11)) e->name = strdup(n + 11);
    else if (!strncmp(n, "refs/remotes/", 13)) e->name = strdup(n + 13);
    else if (!strncmp(n, "refs/tags/", 10)) { e->name = malloc(strlen(n) + 1); sprintf(e->name, "tag: %s", n + 10); }
    else e->name = strdup(n);
    /* git prepends each decoration: the list ends up in reverse ref order */
    e->next = d->list; d->list = e;
    git_object_free(o);
    git_reference_free(ref);
    return 0;
}

static void decos_load(gp_ctx *c, decos_t *d)
{
    memset(d, 0, sizeof *d);
    git_reference_foreach(c->repo, deco_cb, d);
    git_error_clear();
    git_reference *h = NULL;
    if (!git_repository_head(&h, c->repo)) {
        git_oid_cpy(&d->head, git_reference_target(h));
        d->head_ok = 1;
        if (!git_repository_head_detached(c->repo)) d->head_branch = strdup(git_reference_shorthand(h));
        git_reference_free(h);
    }
    git_error_clear();
}

static void decos_free(decos_t *d)
{
    for (deco *e = d->list, *n; e; e = n) { n = e->next; free(e->name); free(e); }
    free(d->head_branch);
}

static void decos_print(buf_t *b, decos_t *d, const git_oid *id, int parens)
{
    int first = 1;
    if (parens) {
        int any = d->head_ok && git_oid_equal(&d->head, id);
        for (deco *e = d->list; e && !any; e = e->next) if (git_oid_equal(&e->id, id)) any = 1;
        if (!any) return;
        buf_adds(b, " (");
    }
    int head_here = d->head_ok && git_oid_equal(&d->head, id);
    const char *skip = NULL;
    if (head_here) {
        if (d->head_branch) {
            /* "HEAD -> main" when the current branch is one of the decorations */
            int has = 0;
            for (deco *e = d->list; e; e = e->next) if (git_oid_equal(&e->id, id) && !strcmp(e->name, d->head_branch)) has = 1;
            if (has) { buf_printf(b, "HEAD -> %s", d->head_branch); skip = d->head_branch; }
            else buf_adds(b, "HEAD");
        } else buf_adds(b, "HEAD");
        first = 0;
    }
    for (deco *e = d->list; e; e = e->next) {
        if (!git_oid_equal(&e->id, id)) continue;
        if (skip && !strcmp(e->name, skip)) { skip = NULL; continue; }
        if (!first) buf_adds(b, ", ");
        buf_adds(b, e->name);
        first = 0;
    }
    if (parens) buf_addc(b, ')');
}

/* ---------------------------------------------------------------- pretty formats ---------- */
static void fmt_date(buf_t *b, const git_time *t, const char *mode)
{
    time_t s = (time_t)t->time + (time_t)t->offset * 60;
    struct tm tm;
    gmtime_r(&s, &tm);
    int off = t->offset, ao = off < 0 ? -off : off;
    char sign = off < 0 ? '-' : '+';
    static const char *wd[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *mo[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    if (!mode || !strcmp(mode, "default"))
        buf_printf(b, "%s %s %d %02d:%02d:%02d %d %c%02d%02d", wd[tm.tm_wday], mo[tm.tm_mon], tm.tm_mday, tm.tm_hour,
                   tm.tm_min, tm.tm_sec, tm.tm_year + 1900, sign, ao / 60, ao % 60);
    else if (!strcmp(mode, "raw")) buf_printf(b, "%lld %c%02d%02d", (long long)t->time, sign, ao / 60, ao % 60);
    else if (!strcmp(mode, "unix")) buf_printf(b, "%lld", (long long)t->time);
    else if (!strcmp(mode, "short")) buf_printf(b, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    else if (!strcmp(mode, "iso") || !strcmp(mode, "iso8601"))
        buf_printf(b, "%04d-%02d-%02d %02d:%02d:%02d %c%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                   tm.tm_min, tm.tm_sec, sign, ao / 60, ao % 60);
    else if (!strcmp(mode, "iso-strict") || !strcmp(mode, "iso8601-strict"))
        buf_printf(b, "%04d-%02d-%02dT%02d:%02d:%02d%c%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                   tm.tm_min, tm.tm_sec, sign, ao / 60, ao % 60);
    else if (!strcmp(mode, "rfc") || !strcmp(mode, "rfc2822"))
        buf_printf(b, "%s, %d %s %d %02d:%02d:%02d %c%02d%02d", wd[tm.tm_wday], tm.tm_mday, mo[tm.tm_mon], tm.tm_year + 1900,
                   tm.tm_hour, tm.tm_min, tm.tm_sec, sign, ao / 60, ao % 60);
    else buf_printf(b, "%lld %c%02d%02d", (long long)t->time, sign, ao / 60, ao % 60);
}

/* git's split of a message: the subject paragraph (lines joined by spaces) and the body after it */
static void msg_split(const char *msg, buf_t *subj, const char **body)
{
    const char *p = msg;
    while (*p == '\n') p++;
    int first = 1;
    while (*p && *p != '\n') {
        const char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        /* lines that are only whitespace end the paragraph */
        size_t k = 0; while (k < l && (p[k] == ' ' || p[k] == '\t' || p[k] == '\r')) k++;
        if (k == l) break;
        while (l && (p[l - 1] == ' ' || p[l - 1] == '\t' || p[l - 1] == '\r')) l--;
        if (subj) { if (!first) buf_addc(subj, ' '); buf_add(subj, p, l); }
        first = 0;
        p = e ? e + 1 : p + strlen(p);
        if (!e) break;
    }
    /* skip the blank lines after the subject */
    for (;;) {
        const char *q = p;
        while (*q == ' ' || *q == '\t' || *q == '\r') q++;
        if (*q == '\n') p = q + 1; else break;
    }
    *body = p;
}

/* %(trailers:unfold,only[,key=..][,valueonly][,separator=..]): the trailer block of the message */
static void trailers(buf_t *b, const char *msg, const char *opts)
{
    int unfold = opts && strstr(opts, "unfold") != NULL;
    git_message_trailer_array arr;
    memset(&arr, 0, sizeof arr);
    if (git_message_trailers(&arr, msg)) { git_error_clear(); return; }
    for (size_t i = 0; i < arr.count; i++) {
        buf_printf(b, "%s: ", arr.trailers[i].key);
        const char *v = arr.trailers[i].value;
        if (unfold) {
            /* continuation lines become one line */
            for (const char *s = v; *s; s++) {
                if (*s == '\n') { while (s[1] == ' ' || s[1] == '\t') s++; buf_addc(b, ' '); }
                else buf_addc(b, *s);
            }
        } else buf_adds(b, v);
        buf_addc(b, '\n');
    }
    git_message_trailer_array_free(&arr);
}

static int hexval(char ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1; }

void gp_format_commit(gp_ctx *c, buf_t *b, git_commit *cm, const char *fmt, const char *datemode, decos_t *d);

void gp_format_commit(gp_ctx *c, buf_t *b, git_commit *cm, const char *fmt, const char *datemode, decos_t *d)
{
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    const char *msg = git_commit_message_raw(cm);
    while (*msg == '\n') msg++;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { buf_addc(b, *p); continue; }
        p++;
        if (!*p) break;
        const git_signature *who = NULL;
        switch (*p) {
        case '%': buf_addc(b, '%'); continue;
        case 'n': buf_addc(b, '\n'); continue;
        case 'H': gp_oid_str(git_commit_id(cm), hex); buf_adds(b, hex); continue;
        case 'T': gp_oid_str(git_commit_tree_id(cm), hex); buf_adds(b, hex); continue;
        case 'h': case 't': {
            git_buf sb = GIT_BUF_INIT;
            git_object *o = NULL;
            if (*p == 'h') git_object_lookup(&o, c->repo, git_commit_id(cm), GIT_OBJECT_COMMIT);
            else git_object_lookup(&o, c->repo, git_commit_tree_id(cm), GIT_OBJECT_TREE);
            if (o && !git_object_short_id(&sb, o)) buf_adds(b, sb.ptr);
            git_buf_dispose(&sb);
            git_object_free(o);
            continue;
        }
        case 'P': case 'p':
            for (unsigned i = 0; i < git_commit_parentcount(cm); i++) {
                if (i) buf_addc(b, ' ');
                if (*p == 'P') { gp_oid_str(git_commit_parent_id(cm, i), hex); buf_adds(b, hex); }
                else {
                    git_buf sb = GIT_BUF_INIT; git_object *o = NULL;
                    git_object_lookup(&o, c->repo, git_commit_parent_id(cm, i), GIT_OBJECT_COMMIT);
                    if (o && !git_object_short_id(&sb, o)) buf_adds(b, sb.ptr);
                    git_buf_dispose(&sb); git_object_free(o);
                }
            }
            continue;
        case 's': { buf_t s; buf_init(&s); const char *body; msg_split(msg, &s, &body); if (s.n) buf_add(b, s.p, s.n); buf_free(&s); continue; }
        case 'b': { const char *body; msg_split(msg, NULL, &body); buf_adds(b, body); continue; }
        case 'B': buf_adds(b, msg); continue;
        case 'e': continue;                       /* encoding: none (UTF-8) */
        case 'N': continue;                       /* notes: none */
        case 'D': if (d) decos_print(b, d, git_commit_id(cm), 0); continue;
        case 'd': if (d) decos_print(b, d, git_commit_id(cm), 1); continue;
        case 'x': {
            int h1 = hexval(p[1]), h2 = h1 >= 0 ? hexval(p[2]) : -1;
            if (h2 >= 0) { buf_addc(b, (char)(h1 * 16 + h2)); p += 2; }
            continue;
        }
        case 'G': if (p[1]) p++; if (*p == '?') buf_addc(b, 'N'); continue;   /* no signature checks */
        case 'g':
            if (!p[1]) continue;
            p++;
            if ((*p == 'd' || *p == 'D') && g_sel) buf_adds(b, g_sel);
            else if (*p == 's' && g_subj) buf_adds(b, g_subj);
            continue;
        case '(': {
            const char *e = strchr(p, ')');
            if (!e) continue;
            char name[256];
            size_t l = (size_t)(e - p - 1);
            if (l >= sizeof name) l = sizeof name - 1;
            memcpy(name, p + 1, l); name[l] = 0;
            if (!strncmp(name, "trailers", 8)) trailers(b, msg, name[8] == ':' ? name + 9 : NULL);
            p = e;
            continue;
        }
        case 'a': who = git_commit_author(cm); break;
        case 'c': who = git_commit_committer(cm); break;
        default: buf_addc(b, '%'); buf_addc(b, *p); continue;
        }
        /* %a? / %c? */
        p++;
        if (!*p) break;
        switch (*p) {
        case 'n': case 'N': buf_adds(b, who->name); break;
        case 'e': case 'E': case 'l': case 'L': {
            if (*p == 'l' || *p == 'L') { const char *at = strchr(who->email, '@'); buf_add(b, who->email, at ? (size_t)(at - who->email) : strlen(who->email)); }
            else buf_adds(b, who->email);
            break;
        }
        case 'd': fmt_date(b, &who->when, datemode); break;
        case 'D': fmt_date(b, &who->when, "rfc"); break;
        case 't': buf_printf(b, "%lld", (long long)who->when.time); break;
        case 'i': fmt_date(b, &who->when, "iso"); break;
        case 'I': fmt_date(b, &who->when, "iso-strict"); break;
        case 's': fmt_date(b, &who->when, "short"); break;
        case 'r': fmt_date(b, &who->when, "default"); break;
        default: buf_addc(b, '%'); buf_addc(b, p[-1]); buf_addc(b, *p);
        }
    }
}

/* ---------------------------------------------------------------- revisions --------------- */
static int push_glob(git_revwalk *w, const char *glob, int hide)
{
    return hide ? git_revwalk_hide_glob(w, glob) : git_revwalk_push_glob(w, glob);
}

static int push_rev(gp_ctx *c, revs_t *r, const char *spec, int hide)
{
    if (spec[0] == '^') { spec++; hide = !hide; }
    const char *dots = strstr(spec, "...");
    if (dots) {
        char a[512], bb[512];
        snprintf(a, sizeof a, "%.*s", (int)(dots - spec), spec);
        snprintf(bb, sizeof bb, "%s", dots + 3);
        git_object *oa = NULL, *ob = NULL;
        if (gp_revparse(c, a[0] ? a : "HEAD", &oa) || gp_revparse(c, bb[0] ? bb : "HEAD", &ob)) {
            git_object_free(oa);
            return -1;
        }
        git_object *ca = NULL, *cb = NULL;
        git_object_peel(&ca, oa, GIT_OBJECT_COMMIT); git_object_peel(&cb, ob, GIT_OBJECT_COMMIT);
        git_object_free(oa); git_object_free(ob);
        if (!ca || !cb) { git_object_free(ca); git_object_free(cb); git_error_clear(); return -1; }
        git_oid_cpy(&r->left, git_object_id(ca)); git_oid_cpy(&r->right, git_object_id(cb));
        r->symmetric = 1;
        git_revwalk_push(r->walk, &r->left); git_revwalk_push(r->walk, &r->right);
        git_oidarray bases = { 0 };
        if (!git_merge_bases(&bases, c->repo, &r->left, &r->right)) {
            for (size_t i = 0; i < bases.count; i++) git_revwalk_hide(r->walk, &bases.ids[i]);
            git_oidarray_dispose(&bases);
        }
        git_error_clear();
        git_object_free(ca); git_object_free(cb);
        return 0;
    }
    const char *dd = strstr(spec, "..");
    if (dd) {
        char a[512], bb[512];
        snprintf(a, sizeof a, "%.*s", (int)(dd - spec), spec);
        snprintf(bb, sizeof bb, "%s", dd + 2);
        if (push_rev(c, r, a[0] ? a : "HEAD", !hide)) return -1;
        return push_rev(c, r, bb[0] ? bb : "HEAD", hide);
    }
    git_object *o = NULL, *cm = NULL;
    if (gp_revparse(c, spec, &o)) return -1;
    int e = git_object_peel(&cm, o, GIT_OBJECT_COMMIT);
    git_object_free(o);
    if (e) { git_error_clear(); return -1; }
    if (!hide) given_add(r, git_object_id(cm));
    e = hide ? git_revwalk_hide(r->walk, git_object_id(cm)) : git_revwalk_push(r->walk, git_object_id(cm));
    git_object_free(cm);
    return e ? -1 : 0;
}

/* parses revision and walk options; leftover options are left to the caller (returns 0, or an
 * exit code after printing git's message) */
static int revs_setup(gp_ctx *c, revs_t *r, int (*opt)(gp_ctx *, int *, void *), void *ud)
{
    memset(r, 0, sizeof *r);
    r->max_count = -1;
    if (gp_repo(c)) return 128;
    if (git_revwalk_new(&r->walk, c->repo)) return gp_lg2(c, "revwalk");
    unsigned sort = GIT_SORT_NONE;     /* git's default order (date, ties in walk order) */
    int dd = gp_dashdash(c), hide = 0, pushed = 0, eoo = 0;
    for (int i = 1; i < dd; i++) {
        const char *a = c->argv[i];
        if (!eoo && a[0] == '-' && a[1]) {
            if (!strcmp(a, "--end-of-options")) eoo = 1;
            else if (!strncmp(a, "--max-count=", 12)) r->max_count = atoi(a + 12);
            else if (!strcmp(a, "-n") && i + 1 < dd) r->max_count = atoi(c->argv[++i]);
            else if (a[1] >= '0' && a[1] <= '9') r->max_count = atoi(a + 1);
            else if (!strncmp(a, "--skip=", 7)) r->skip = atoi(a + 7);
            else if (!strcmp(a, "--first-parent")) { r->first_parent = 1; git_revwalk_simplify_first_parent(r->walk); }
            else if (!strcmp(a, "--topo-order")) sort = GIT_SORT_TOPOLOGICAL;
            else if (!strcmp(a, "--date-order")) sort = GIT_SORT_TOPOLOGICAL | GIT_SORT_TIME;
            else if (!strcmp(a, "--reverse")) r->reverse = 1;
            else if (!strcmp(a, "--merges")) r->merges = 1;
            else if (!strcmp(a, "--no-merges")) r->no_merges = 1;
            else if (!strcmp(a, "--not")) hide = !hide;
            else if (!strncmp(a, "--no-walk", 9)) r->no_walk = 1;
            else if (!strcmp(a, "-g") || !strcmp(a, "--walk-reflogs")) r->reflog = 1;
            else if (!strcmp(a, "--stdin")) {
                /* revisions from stdin, one per line */
                for (const char *p = c->in; p && p < c->in + c->inlen; ) {
                    const char *e = memchr(p, '\n', (size_t)(c->in + c->inlen - p));
                    size_t l = e ? (size_t)(e - p) : (size_t)(c->in + c->inlen - p);
                    char rev[512];
                    if (l && l < sizeof rev) {
                        memcpy(rev, p, l); rev[l] = 0;
                        if (push_rev(c, r, rev, hide)) { gp_err(c, "fatal: bad revision '%s'\n", rev); return 128; }
                        pushed = 1;
                    }
                    p = e ? e + 1 : c->in + c->inlen;
                }
            }
            else if (!strcmp(a, "--all")) { push_glob(r->walk, "refs/*", hide); git_revwalk_push_head(r->walk); pushed = 1; }
            else if (!strncmp(a, "--branches", 10)) { push_glob(r->walk, a[10] == '=' ? a + 11 : "refs/heads/*", hide); pushed = 1; }
            else if (!strncmp(a, "--remotes", 9)) { push_glob(r->walk, a[9] == '=' ? a + 10 : "refs/remotes/*", hide); pushed = 1; }
            else if (!strncmp(a, "--tags", 6)) { push_glob(r->walk, a[6] == '=' ? a + 7 : "refs/tags/*", hide); pushed = 1; }
            else if (!strncmp(a, "--glob=", 7)) { push_glob(r->walk, a + 7, hide); pushed = 1; }
            else if (!opt || opt(c, &i, ud)) {}    /* the command's own option (or ignored) */
            git_error_clear();
            continue;
        }
        if (r->reflog) { snprintf(r->reflog_ref, sizeof r->reflog_ref, "%s", a); pushed = 1; continue; }
        if (push_rev(c, r, a, hide)) {
            git_revwalk_free(r->walk); r->walk = NULL;
            gp_err(c, "fatal: bad revision '%s'\n", a);
            return 128;
        }
        pushed = 1;
    }
    if (r->reflog) {
        if (!r->reflog_ref[0]) snprintf(r->reflog_ref, sizeof r->reflog_ref, "HEAD");
        pushed = 1;
    }
    if (!pushed) {
        if (git_revwalk_push_head(r->walk)) {
            git_error_clear();
            git_revwalk_free(r->walk); r->walk = NULL;
            /* unborn branch: git prints this and exits 128 */
            git_reference *h = NULL;
            const char *bn = "HEAD";
            if (!git_reference_lookup(&h, c->repo, "HEAD") && git_reference_type(h) == GIT_REFERENCE_SYMBOLIC) {
                bn = git_reference_symbolic_target(h);
                if (!strncmp(bn, "refs/heads/", 11)) bn += 11;
            }
            int code = gp_fatal(c, "your current branch '%s' does not have any commits yet", bn);
            git_reference_free(h);
            return code;
        }
    }
    git_revwalk_sorting(r->walk, sort);
    if (dd < c->argc) {
        r->paths = calloc((size_t)(c->argc - dd), sizeof *r->paths);
        for (int i = dd + 1; i < c->argc; i++) r->paths[r->npaths++] = gp_rel_path(c, c->argv[i]);
    }
    return 0;
}

static void revs_free(revs_t *r)
{
    if (r->walk) git_revwalk_free(r->walk);
    for (size_t i = 0; i < r->npaths; i++) free(r->paths[i]);
    free(r->paths);
    free(r->given);
}



/* does the commit change one of the paths (compared with its first parent)? */
static int touches(gp_ctx *c, revs_t *r, git_commit *cm)
{
    if (!r->npaths) return 1;
    git_tree *t = NULL, *pt = NULL;
    git_commit *p = NULL;
    git_commit_tree(&t, cm);
    unsigned np = git_commit_parentcount(cm);
    int hit = 0;
    git_diff_options o = GIT_DIFF_OPTIONS_INIT;
    o.pathspec.strings = r->paths; o.pathspec.count = r->npaths;
    if (np == 0) {
        git_diff *d = NULL;
        if (!git_diff_tree_to_tree(&d, c->repo, NULL, t, &o)) { hit = git_diff_num_deltas(d) > 0; git_diff_free(d); }
    } else {
        /* a merge counts when it differs from every parent (git's default simplification) */
        hit = 1;
        for (unsigned i = 0; i < (r->first_parent ? 1 : np) && hit; i++) {
            if (git_commit_parent(&p, cm, i)) break;
            git_commit_tree(&pt, p);
            git_diff *d = NULL;
            if (!git_diff_tree_to_tree(&d, c->repo, pt, t, &o)) { if (!git_diff_num_deltas(d)) hit = 0; git_diff_free(d); }
            git_tree_free(pt); pt = NULL;
            git_commit_free(p); p = NULL;
        }
    }
    git_tree_free(t);
    git_error_clear();
    return hit;
}

typedef int (*commit_fn)(gp_ctx *c, git_commit *cm, void *ud);

static int walk_reflog(gp_ctx *c, revs_t *r, commit_fn fn, void *ud)
{
    char name[300];
    const char *ref = r->reflog_ref;
    git_reference *res = NULL;
    /* "main" -> refs/heads/main; "refs/stash" stays */
    if (strcmp(ref, "HEAD") && !git_reference_dwim(&res, c->repo, ref)) { snprintf(name, sizeof name, "%s", git_reference_name(res)); git_reference_free(res); }
    else snprintf(name, sizeof name, "%s", ref);
    git_error_clear();
    git_reflog *log = NULL;
    if (git_reflog_read(&log, c->repo, name)) return gp_lg2(c, "reflog");
    size_t n = git_reflog_entrycount(log);
    if (!n) {
        git_reflog_free(log);
        git_reference *x = NULL;
        if (git_reference_lookup(&x, c->repo, name)) { git_error_clear(); return gp_fatal(c, "ambiguous argument '%s': unknown revision or path not in the working tree.", ref); }
        git_reference_free(x);
        return 0;
    }
    const char *shortn = !strcmp(name, "refs/stash") ? "stash" : !strncmp(name, "refs/heads/", 11) ? name + 11 : name;
    int shown = 0;
    for (size_t i = 0; i < n && !gp_cancelled(c); i++) {
        if (r->max_count >= 0 && shown >= r->max_count) break;
        const git_reflog_entry *e = git_reflog_entry_byindex(log, i);
        git_commit *cm = NULL;
        if (git_commit_lookup(&cm, c->repo, git_reflog_entry_id_new(e))) { git_error_clear(); continue; }
        char sel[320];
        snprintf(sel, sizeof sel, "%s@{%lu}", shortn, (unsigned long)i);
        const char *m = git_reflog_entry_message(e);
        g_sel = sel; g_subj = m ? m : "";
        int rc = fn(c, cm, ud);
        g_sel = g_subj = NULL;
        git_commit_free(cm);
        shown++;
        if (rc) { git_reflog_free(log); return rc; }
    }
    git_reflog_free(log);
    return 0;
}

static int walk(gp_ctx *c, revs_t *r, commit_fn fn, void *ud)
{
    if (r->reflog) return walk_reflog(c, r, fn, ud);
    if (r->no_walk) {
        for (size_t i = 0; i < r->ngiven && !gp_cancelled(c); i++) {
            if (r->max_count >= 0 && (int)i >= r->max_count) break;
            git_commit *cm = NULL;
            if (git_commit_lookup(&cm, c->repo, &r->given[i])) continue;
            int e = fn(c, cm, ud);
            git_commit_free(cm);
            if (e) return e;
        }
        return 0;
    }
    git_oid id;
    int n = 0, skipped = 0;
    git_oid *ids = NULL; size_t nid = 0, cap = 0;
    while (!gp_cancelled(c) && !git_revwalk_next(&id, r->walk)) {
        if (!r->reverse && r->max_count >= 0 && n >= r->max_count) break;
        git_commit *cm = NULL;
        if (git_commit_lookup(&cm, c->repo, &id)) continue;
        unsigned pc = git_commit_parentcount(cm);
        int ok = (!r->merges || pc > 1) && (!r->no_merges || pc <= 1) && touches(c, r, cm);
        if (ok && skipped < r->skip) { skipped++; ok = 0; }
        if (ok) {
            if (r->reverse) {
                if (r->max_count >= 0 && (int)nid >= r->max_count) { git_commit_free(cm); break; }
                if (nid == cap) { cap = cap ? cap * 2 : 256; ids = realloc(ids, cap * sizeof *ids); }
                git_oid_cpy(&ids[nid++], &id);
            } else {
                int e = fn(c, cm, ud);
                n++;
                if (e) { git_commit_free(cm); free(ids); return e; }
            }
        }
        git_commit_free(cm);
    }
    git_error_clear();
    for (size_t i = nid; i-- > 0 && !gp_cancelled(c); ) {
        git_commit *cm = NULL;
        if (git_commit_lookup(&cm, c->repo, &ids[i])) continue;
        int e = fn(c, cm, ud);
        git_commit_free(cm);
        if (e) { free(ids); return e; }
    }
    free(ids);
    return 0;
}

/* ---------------------------------------------------------------- git log ---------------- */
typedef struct {
    const char *fmt;              /* format string (NULL: medium) */
    int terminator;               /* tformat: after each; format: between */
    int oneline, z, raw, numstat, name_only, name_status, patch, m, renames, copies, nofmt, count;
    const char *datemode;
    revs_t *revs;
    decos_t deco; int deco_loaded;
    buf_t out;
} logopt;

int gp_print_commit_diff(gp_ctx *c, git_commit *cm, int parent, int raw, int numstat, int name_only, int name_status,
                         int patch, int z, int renames, int copies, const char *const *paths, size_t npaths, int first);

static int log_opt(gp_ctx *c, int *i, void *ud)
{
    logopt *o = ud;
    const char *a = c->argv[*i];
    if (!strncmp(a, "--format=", 9) || !strncmp(a, "--pretty=", 9)) {
        const char *f = a + 9;
        if (!strncmp(f, "format:", 7)) { o->fmt = f + 7; o->terminator = 0; }
        else if (!strncmp(f, "tformat:", 8)) { o->fmt = f + 8; o->terminator = 1; }
        else if (!strcmp(f, "oneline")) { o->fmt = "%H %s"; o->terminator = 1; o->oneline = 1; }
        else if (!strcmp(f, "raw") || !strcmp(f, "medium") || !strcmp(f, "full") || !strcmp(f, "fuller")) o->fmt = NULL;
        else { o->fmt = f; o->terminator = 1; }
        o->nofmt = 0;
    } else if (!strcmp(a, "--oneline")) { o->fmt = "%h %s"; o->terminator = 1; o->oneline = 2; }
    else if (!strcmp(a, "-z")) o->z = 1;
    else if (!strncmp(a, "--date=", 7)) o->datemode = a + 7;
    else if (!strcmp(a, "--raw")) o->raw = 1;
    else if (!strcmp(a, "--numstat")) o->numstat = 1;
    else if (!strcmp(a, "--name-only")) o->name_only = 1;
    else if (!strcmp(a, "--name-status")) o->name_status = 1;
    else if (!strcmp(a, "-p") || !strcmp(a, "--patch") || !strcmp(a, "-u")) o->patch = 1;
    else if (!strcmp(a, "--patch-with-raw")) o->patch = o->raw = 1;
    else if (!strcmp(a, "-m")) o->m = 1;
    else if (!strcmp(a, "-M") || !strncmp(a, "-M", 2) || !strncmp(a, "--find-renames", 14)) o->renames = 1;
    else if (!strcmp(a, "-C") || !strncmp(a, "--find-copies", 13)) o->copies = 1;
    return 0;
}

static int log_one(gp_ctx *c, git_commit *cm, void *ud)
{
    logopt *o = ud;
    buf_t *b = &o->out;
    b->n = 0;
    int has_diff = o->raw || o->numstat || o->name_only || o->name_status || o->patch;
    int empty = o->fmt && !o->fmt[0];      /* --format= : no header, no separator */
    if (o->count++ && !o->terminator && !empty) buf_addc(b, o->z ? 0 : '\n');
    if (empty) {}
    else if (o->fmt) {
        if (!o->deco_loaded && (strstr(o->fmt, "%D") || strstr(o->fmt, "%d"))) { decos_load(c, &o->deco); o->deco_loaded = 1; }
        const char *f = o->fmt;
        if (o->oneline && g_sel) f = o->oneline == 1 ? "%H %gd: %gs" : "%h %gd: %gs";
        else if (o->oneline == 2 && gp_has(c, "--decorate")) {
            if (!o->deco_loaded) { decos_load(c, &o->deco); o->deco_loaded = 1; }
            f = "%h%d %s";
        }
        gp_format_commit(c, b, cm, f, o->datemode, o->deco_loaded ? &o->deco : NULL);
        if (o->terminator) buf_addc(b, o->z ? 0 : '\n');
    } else {
        char hex[GIT_OID_MAX_HEXSIZE + 1];
        gp_oid_str(git_commit_id(cm), hex);
        if (o->count > 1) buf_addc(b, '\n');
        buf_printf(b, "commit %s\n", hex);
        if (git_commit_parentcount(cm) > 1) {
            buf_adds(b, "Merge:");
            for (unsigned i = 0; i < git_commit_parentcount(cm); i++) {
                git_buf sb = GIT_BUF_INIT; git_object *ob = NULL;
                git_object_lookup(&ob, c->repo, git_commit_parent_id(cm, i), GIT_OBJECT_COMMIT);
                if (ob && !git_object_short_id(&sb, ob)) buf_printf(b, " %s", sb.ptr);
                git_buf_dispose(&sb); git_object_free(ob);
            }
            buf_addc(b, '\n');
        }
        gp_format_commit(c, b, cm, "Author: %an <%ae>\nDate:   %ad\n\n", o->datemode, NULL);
        const char *msg = git_commit_message_raw(cm);
        while (*msg == '\n') msg++;
        for (const char *p = msg; *p; ) {
            const char *e = strchr(p, '\n');
            size_t l = e ? (size_t)(e - p) : strlen(p);
            buf_adds(b, "    "); buf_add(b, p, l); buf_addc(b, '\n');
            p = e ? e + 1 : p + l;
        }
        if (!o->z) { if (has_diff) buf_addc(b, '\n'); } else buf_addc(b, 0);
    }
    gp_write(c, b->p, b->n);
    if (has_diff) {
        unsigned np = git_commit_parentcount(cm);
        if (np <= 1 || o->m) {
            for (unsigned p = 0; p < (np ? np : 1); p++) {
                gp_print_commit_diff(c, cm, (int)p, o->raw, o->numstat, o->name_only, o->name_status, o->patch, o->z,
                                     o->renames, o->copies, (const char *const *)o->revs->paths, o->revs->npaths, empty);
                /* with --first-parent only the first parent's diff (Desktop's getChangedFiles) */
                if (gp_has(c, "--first-parent")) break;
            }
        }
    }
    return 0;
}

int gp_cmd_log(gp_ctx *c)
{
    logopt o;
    memset(&o, 0, sizeof o);
    o.terminator = 1;
    o.datemode = "default";
    buf_init(&o.out);
    revs_t r;
    int code = revs_setup(c, &r, log_opt, &o);
    if (code) { buf_free(&o.out); return code; }
    o.revs = &r;
    code = walk(c, &r, log_one, &o);
    if (o.deco_loaded) decos_free(&o.deco);
    buf_free(&o.out);
    revs_free(&r);
    return code;
}

/* ---------------------------------------------------------------- git rev-list ----------- */
typedef struct { int count, left_right, parents, nleft, nright, n, oneline, noabbrev; revs_t *r; const char *fmt; } rlopt;

static int rl_opt(gp_ctx *c, int *i, void *ud)
{
    rlopt *o = ud;
    const char *a = c->argv[*i];
    if (!strcmp(a, "--count")) o->count = 1;
    else if (!strcmp(a, "--left-right")) o->left_right = 1;
    else if (!strcmp(a, "--parents")) o->parents = 1;
    else if (!strncmp(a, "--format=", 9)) o->fmt = a + 9;
    else if (!strcmp(a, "--oneline")) o->oneline = 1;
    else if (!strcmp(a, "--no-abbrev-commit")) o->noabbrev = 1;
    return 0;
}

static int rl_one(gp_ctx *c, git_commit *cm, void *ud)
{
    rlopt *o = ud;
    o->n++;
    if (o->count && o->left_right) {
        /* reachable from left (and not right) or from right */
        if (git_graph_descendant_of(c->repo, &o->r->left, git_commit_id(cm)) == 1 || git_oid_equal(&o->r->left, git_commit_id(cm))) o->nleft++;
        else o->nright++;
        return 0;
    }
    if (o->count) return 0;
    char hex[GIT_OID_MAX_HEXSIZE + 1];
    gp_oid_str(git_commit_id(cm), hex);
    buf_t b; buf_init(&b);
    if (o->fmt) {
        buf_printf(&b, "commit %s\n", hex);
        gp_format_commit(c, &b, cm, !strncmp(o->fmt, "format:", 7) ? o->fmt + 7 : o->fmt, "default", NULL);
        buf_addc(&b, '\n');
    } else if (o->oneline) {
        gp_format_commit(c, &b, cm, o->noabbrev ? "%H %s" : "%h %s", "default", NULL);
        buf_addc(&b, '\n');
    } else {
        buf_adds(&b, hex);
        if (o->parents)
            for (unsigned i = 0; i < git_commit_parentcount(cm); i++) { gp_oid_str(git_commit_parent_id(cm, i), hex); buf_printf(&b, " %s", hex); }
        buf_addc(&b, '\n');
    }
    gp_write(c, b.p, b.n);
    buf_free(&b);
    return 0;
}

int gp_cmd_rev_list(gp_ctx *c)
{
    rlopt o;
    memset(&o, 0, sizeof o);
    revs_t r;
    int code = revs_setup(c, &r, rl_opt, &o);
    if (code) return code;
    o.r = &r;
    if (o.count && o.left_right && r.symmetric) {
        /* ahead/behind: one graph computation instead of a walk */
        size_t ahead = 0, behind = 0;
        if (git_graph_ahead_behind(&ahead, &behind, c->repo, &r.left, &r.right)) { revs_free(&r); return gp_lg2(c, "rev-list"); }
        gp_printf(c, "%lu\t%lu\n", (unsigned long)ahead, (unsigned long)behind);
        revs_free(&r);
        return 0;
    }
    code = walk(c, &r, rl_one, &o);
    if (!code && o.count) {
        if (o.left_right) gp_printf(c, "%d\t%d\n", o.nleft, o.nright);
        else gp_printf(c, "%d\n", o.n);
    }
    revs_free(&r);
    return code;
}
