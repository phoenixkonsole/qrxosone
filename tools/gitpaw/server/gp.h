/*
 * GitPaw's git: the command lines GitHub Desktop runs, implemented on libgit2 (internal header).
 * Every command prints what git prints for the same arguments, as far as Desktop's parsers read it.
 */
#ifndef GP_H
#define GP_H

#include "gitpaw.h"
#include <git2.h>
#include <git2/sys/errors.h>
#include <string.h>

typedef struct gp_ctx {
    const char *cwd;
    int argc;
    char **argv;              /* argv[0]: the subcommand */
    const char *in;
    size_t inlen;
    char **env;
    gp_out *out;
    git_repository *repo;     /* opened on demand (gp_repo) */
    char **cfg;               /* -c key=value of the command line, NULL-terminated */
    int ncfg;
    char errbuf[1024];
} gp_ctx;

/* output */
void gp_write(gp_ctx *c, const char *d, size_t n);
void gp_puts(gp_ctx *c, const char *s);
void gp_printf(gp_ctx *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void gp_err(gp_ctx *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int gp_fatal(gp_ctx *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));     /* prints "fatal: ...", returns 128 */
int gp_lg2(gp_ctx *c, const char *what);       /* "fatal: <what>: <libgit2 message>", returns 128 */
void gp_progress(gp_ctx *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));  /* stderr, \r lines */
int gp_cancelled(gp_ctx *c);

/* environment and configuration */
const char *gp_getenv(gp_ctx *c, const char *name);
const char *gp_cfg(gp_ctx *c, const char *key);           /* -c key=value or NULL */
int gp_repo(gp_ctx *c);                                   /* 0, or prints the fatal message and returns 128 */
int gp_repo_cfg_bool(gp_ctx *c, const char *key, int def);
int gp_signature(gp_ctx *c, git_signature **out, int committer);   /* from env, -c, config */

/* argument helpers */
int gp_has(gp_ctx *c, const char *opt);
const char *gp_optval(gp_ctx *c, const char *prefix);     /* "--format=" -> value or NULL */
int gp_is(const char *a, const char *opt);
/* index of the first argument after "--" (argc when there is none) */
int gp_dashdash(gp_ctx *c);

/* object names */
int gp_revparse(gp_ctx *c, const char *spec, git_object **out);
int gp_resolve_commit(gp_ctx *c, const char *spec, git_commit **out);
void gp_oid_str(const git_oid *id, char out[GIT_OID_MAX_HEXSIZE + 1]);

/* pathspecs relative to cwd -> relative to the work tree */
char *gp_rel_path(gp_ctx *c, const char *p);

/* the commands */
typedef int (*gp_fn)(gp_ctx *c);
int gp_cmd_status(gp_ctx *c);
int gp_cmd_log(gp_ctx *c);
int gp_cmd_rev_list(gp_ctx *c);
int gp_cmd_rev_parse(gp_ctx *c);
int gp_cmd_diff(gp_ctx *c);
int gp_cmd_diff_index(gp_ctx *c);
int gp_cmd_diff_tree(gp_ctx *c);
int gp_cmd_show(gp_ctx *c);
int gp_cmd_cat_file(gp_ctx *c);
int gp_cmd_for_each_ref(gp_ctx *c);
int gp_cmd_config(gp_ctx *c);
int gp_cmd_add(gp_ctx *c);
int gp_cmd_update_index(gp_ctx *c);
int gp_cmd_reset(gp_ctx *c);
int gp_cmd_commit(gp_ctx *c);
int gp_cmd_branch(gp_ctx *c);
int gp_cmd_checkout(gp_ctx *c);
int gp_cmd_init(gp_ctx *c);
int gp_cmd_remote(gp_ctx *c);
int gp_cmd_symbolic_ref(gp_ctx *c);
int gp_cmd_update_ref(gp_ctx *c);
int gp_cmd_fetch(gp_ctx *c);
int gp_cmd_push(gp_ctx *c);
int gp_cmd_pull(gp_ctx *c);
int gp_cmd_clone(gp_ctx *c);
int gp_cmd_ls_remote(gp_ctx *c);
int gp_cmd_merge_base(gp_ctx *c);
int gp_cmd_tag(gp_ctx *c);
int gp_cmd_stash(gp_ctx *c);
int gp_cmd_ls_files(gp_ctx *c);
int gp_cmd_ls_tree(gp_ctx *c);
int gp_cmd_check_ignore(gp_ctx *c);
int gp_cmd_check_attr(gp_ctx *c);
int gp_cmd_hash_object(gp_ctx *c);
int gp_cmd_apply(gp_ctx *c);
int gp_cmd_checkout_index(gp_ctx *c);
int gp_cmd_rm(gp_ctx *c);
int gp_cmd_reflog(gp_ctx *c);
int gp_cmd_var(gp_ctx *c);
int gp_cmd_version(gp_ctx *c);
int gp_cmd_merge(gp_ctx *c);
int gp_cmd_cherry_pick(gp_ctx *c);
int gp_cmd_revert(gp_ctx *c);
int gp_cmd_count_objects(gp_ctx *c);
int gp_cmd_describe(gp_ctx *c);
int gp_cmd_name_rev(gp_ctx *c);
int gp_cmd_submodule(gp_ctx *c);
int gp_cmd_worktree(gp_ctx *c);
int gp_cmd_lfs(gp_ctx *c);
int gp_cmd_credential(gp_ctx *c);
int gp_cmd_merge_tree(gp_ctx *c);
int gp_cmd_interpret_trailers(gp_ctx *c);
int gp_cmd_rebase(gp_ctx *c);
int gp_cmd_format_patch(gp_ctx *c);
int gp_cmd_show_ref(gp_ctx *c);
int gp_cmd_commit_tree(gp_ctx *c);
int gp_cmd_hook(gp_ctx *c);
int gp_cmd_ls_files(gp_ctx *c);

/* remote callbacks shared by fetch/push/pull/clone/ls-remote (gp_remote.c) */
void gp_remote_callbacks(gp_ctx *c, git_remote_callbacks *cb);
int gp_fetch_remote(gp_ctx *c, git_remote *remote, const char *const *refspecs, int nref, int prune, int progress, int tags);

#endif
