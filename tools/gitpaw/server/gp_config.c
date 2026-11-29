/*
 * git config (lib/git/config.ts, remote.ts getRemotes, get-repo-hooks.ts):
 *   config [-z|--null] [--global|--local|--system] [--type T|--bool|--int|--path] <name>      (get, last value)
 *   config --get <name> / --get-all <name> [value] [--fixed-value] / --get-regexp <re> / --list [--includes]
 *   config [--global] --replace-all <name> <value> / --add <name> <value> / --unset[-all] <name> / <name> <value>
 *   config --edit --global with GIT_EDITOR='printf %s': prints the global file's path
 * Exit codes as git: 1 key missing (get), 5 key missing (unset).
 */
#include "gp.h"
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <ctype.h>

typedef struct { int z, scope_global, scope_local, type_bool, type_int, fixed, all; buf_t *b; const char *value_re; } cfgo;

static void put_kv(cfgo *o, const char *name, const char *value, int with_name)
{
    if (with_name) {
        buf_adds(o->b, name);
        buf_addc(o->b, o->z ? '\n' : ' ');
    }
    const char *v = value ? value : "";
    if (o->type_bool) {
        int b = 0;
        if (!value) b = 1; else if (git_config_parse_bool(&b, value)) { git_error_clear(); b = 1; }
        v = b ? "true" : "false";
    } else if (o->type_int) {
        int64_t n = 0;
        if (!git_config_parse_int64(&n, v)) { char t[32]; snprintf(t, sizeof t, "%lld", (long long)n); buf_adds(o->b, t); buf_addc(o->b, o->z ? 0 : '\n'); return; }
        git_error_clear();
    }
    buf_adds(o->b, v);
    buf_addc(o->b, o->z ? 0 : '\n');
}

/* git's canonical key: section and variable lower case, subsection as written */
static void canon(const char *in, char *out, size_t cap)
{
    snprintf(out, cap, "%s", in);
    char *first = strchr(out, '.'), *last = strrchr(out, '.');
    if (!first) return;
    for (char *p = out; p < first; p++) *p = (char)tolower((unsigned char)*p);
    for (char *p = last + 1; *p; p++) *p = (char)tolower((unsigned char)*p);
}

static int open_cfg(gp_ctx *c, cfgo *o, git_config **cfg, int write)
{
    const char *home = gp_getenv(c, "HOME");
    if (o->scope_global) {
        git_buf p = GIT_BUF_INIT;
        if (git_config_find_global(&p) || !p.size) {
            /* no file yet: ~/.gitconfig in GitPaw's home */
            git_buf_dispose(&p);
            git_config *def = NULL;
            git_config_new(&def);
            char path[2048];
            const char *h = NULL;
            (void)home;
            git_libgit2_opts(GIT_OPT_GET_SEARCH_PATH, GIT_CONFIG_LEVEL_GLOBAL, &p);
            h = p.size ? p.ptr : "/tmp";
            snprintf(path, sizeof path, "%s/.gitconfig", h);
            git_buf_dispose(&p);
            git_config_free(def);
            if (!write) { *cfg = NULL; return 1; }
            return git_config_open_ondisk(cfg, path) ? gp_lg2(c, "config") : 0;
        }
        int e = git_config_open_ondisk(cfg, p.ptr);
        git_buf_dispose(&p);
        return e ? gp_lg2(c, "config") : 0;
    }
    if (gp_repo(c)) {
        if (o->scope_local || write) return 128;
        git_error_clear();
        /* outside a repository: the global configuration */
        if (git_config_open_default(cfg)) return gp_lg2(c, "config");
        return 0;
    }
    git_config *rc = NULL;
    if (git_repository_config(&rc, c->repo)) return gp_lg2(c, "config");
    if (o->scope_local || write) {
        int e = git_config_open_level(cfg, rc, GIT_CONFIG_LEVEL_LOCAL);
        git_config_free(rc);
        return e ? gp_lg2(c, "config") : 0;
    }
    *cfg = rc;
    return 0;
}

int gp_cmd_config(gp_ctx *c)
{
    cfgo o;
    memset(&o, 0, sizeof o);
    buf_t b; buf_init(&b);
    o.b = &b;
    enum { GET, GET_ALL, GET_REGEXP, LIST, SET, REPLACE_ALL, ADD, UNSET, UNSET_ALL, EDIT } act = GET;
    int explicit_get = 0;
    const char *args[4]; int na = 0;
    for (int i = 1; i < c->argc; i++) {
        const char *a = c->argv[i];
        if (!strcmp(a, "-z") || !strcmp(a, "--null")) o.z = 1;
        else if (!strcmp(a, "--global")) o.scope_global = 1;
        else if (!strcmp(a, "--local")) o.scope_local = 1;
        else if (!strcmp(a, "--system")) o.scope_global = 1;
        else if (!strcmp(a, "--bool") || (!strcmp(a, "--type") && i + 1 < c->argc && !strcmp(c->argv[i + 1], "bool")) || !strcmp(a, "--type=bool")) { o.type_bool = 1; if (!strcmp(a, "--type")) i++; }
        else if (!strcmp(a, "--int") || !strcmp(a, "--type=int")) o.type_int = 1;
        else if (!strcmp(a, "--type") && i + 1 < c->argc) i++;
        else if (!strncmp(a, "--type=", 7) || !strcmp(a, "--path") || !strcmp(a, "--includes") || !strcmp(a, "--no-includes")) {}
        else if (!strcmp(a, "--fixed-value")) o.fixed = 1;
        else if (!strcmp(a, "--get")) { act = GET; explicit_get = 1; }
        else if (!strcmp(a, "--get-all")) act = GET_ALL;
        else if (!strcmp(a, "--get-regexp")) act = GET_REGEXP;
        else if (!strcmp(a, "--list") || !strcmp(a, "-l")) act = LIST;
        else if (!strcmp(a, "--replace-all")) act = REPLACE_ALL;
        else if (!strcmp(a, "--add")) act = ADD;
        else if (!strcmp(a, "--unset")) act = UNSET;
        else if (!strcmp(a, "--unset-all")) act = UNSET_ALL;
        else if (!strcmp(a, "--edit") || !strcmp(a, "-e")) act = EDIT;
        else if (na < 4) args[na++] = a;
    }
    (void)explicit_get;
    if (act == GET && na >= 2) act = SET;
    git_config *cfg = NULL;
    int code = 0;
    if (act == EDIT) {
        /* Desktop's trick to learn the global file: GIT_EDITOR='printf %s' prints the path */
        git_buf p = GIT_BUF_INIT;
        char path[2048];
        if (!git_config_find_global(&p) && p.size) snprintf(path, sizeof path, "%s", p.ptr);
        else {
            git_buf_dispose(&p);
            git_libgit2_opts(GIT_OPT_GET_SEARCH_PATH, GIT_CONFIG_LEVEL_GLOBAL, &p);
            snprintf(path, sizeof path, "%s/.gitconfig", p.size ? p.ptr : "/tmp");
        }
        git_buf_dispose(&p);
        const char *ed = gp_getenv(c, "GIT_EDITOR");
        if (ed && !strncmp(ed, "printf", 6)) gp_puts(c, path);
        git_error_clear();
        return 0;
    }
    int write = act == SET || act == REPLACE_ALL || act == ADD || act == UNSET || act == UNSET_ALL;
    int r = open_cfg(c, &o, &cfg, write);
    if (r == 1) { buf_free(&b); return act == LIST ? 0 : 1; }      /* no global file: nothing set */
    if (r) { buf_free(&b); return r; }
    char key[512];
    if (na) canon(args[0], key, sizeof key); else key[0] = 0;
    switch (act) {
    case GET: case GET_ALL: {
        if (!na) { code = gp_fatal(c, "error: key does not contain a section"); break; }
        /* the values of the key; GET prints the last one */
        git_config_iterator *it = NULL;
        git_config_entry *e;
        char re[600];
        /* an exact, case-insensitive match of the name */
        buf_t rx; buf_init(&rx);
        buf_adds(&rx, "^");
        for (const char *p = key; *p; p++) { if (strchr(".^$*+?()[]{}|\\", *p)) buf_addc(&rx, '\\'); buf_addc(&rx, *p); }
        buf_adds(&rx, "$");
        snprintf(re, sizeof re, "%s", rx.p);
        buf_free(&rx);
        int found = 0;
        buf_t last; buf_init(&last);
        int last_null = 0;
        if (!git_config_iterator_glob_new(&it, cfg, re)) {
            while (!git_config_next(&e, it)) {
                if (act == GET_ALL && na >= 2) {
                    if (o.fixed ? strcmp(e->value ? e->value : "", args[1]) : 0) continue;
                }
                if (act == GET_ALL) put_kv(&o, e->name, e->value, 0);
                else { last.n = 0; buf_adds(&last, e->value ? e->value : ""); last_null = !e->value; }
                found = 1;
            }
            git_config_iterator_free(it);
        }
        if (act == GET && found) put_kv(&o, key, last_null ? NULL : (last.p ? last.p : ""), 0);
        buf_free(&last);
        code = found ? 0 : 1;
        break;
    }
    case GET_REGEXP: case LIST: {
        git_config_iterator *it = NULL;
        git_config_entry *e;
        int found = 0;
        int ok = act == LIST ? git_config_iterator_new(&it, cfg) : git_config_iterator_glob_new(&it, cfg, na ? args[0] : ".*");
        if (!ok) {
            while (!git_config_next(&e, it)) {
                if (act == LIST) {
                    buf_adds(&b, e->name);
                    buf_addc(&b, '=');
                    buf_adds(&b, e->value ? e->value : "");
                    buf_addc(&b, o.z ? 0 : '\n');
                } else put_kv(&o, e->name, e->value, 1);
                found = 1;
            }
            git_config_iterator_free(it);
        }
        git_error_clear();
        code = act == LIST || found ? 0 : 1;
        break;
    }
    case SET: case REPLACE_ALL:
        if (na < 2) { code = gp_fatal(c, "wrong number of arguments"); break; }
        if (act == REPLACE_ALL) { git_config_delete_multivar(cfg, key, ".*"); git_error_clear(); }
        if (git_config_set_string(cfg, key, args[1])) code = gp_lg2(c, "config");
        break;
    case ADD:
        if (na < 2) { code = gp_fatal(c, "wrong number of arguments"); break; }
        /* a regexp that matches nothing: a new value next to the existing ones */
        if (git_config_set_multivar(cfg, key, "^$^", args[1])) code = gp_lg2(c, "config");
        break;
    case UNSET: case UNSET_ALL: {
        int e = act == UNSET_ALL ? git_config_delete_multivar(cfg, key, ".*") : git_config_delete_entry(cfg, key);
        if (e == GIT_ENOTFOUND) code = 5;
        else if (e) code = gp_lg2(c, "config");
        git_error_clear();
        break;
    }
    default: break;
    }
    gp_write(c, b.p, b.n);
    buf_free(&b);
    git_config_free(cfg);
    return code;
}
