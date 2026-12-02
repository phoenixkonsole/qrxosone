/* QRX OS One - qrx-win64: ShellExecuteW / ShellExecuteExW for URLs, included by qrx_win64.c.
 *
 * A URL (http:, https:, mailto:, or any scheme://) goes to the host's browser: the command in
 * QRX_WIN_OPEN_URL (default xdg-open) runs with the URL as its one argument, directly, without a
 * shell. QRX_WIN_OPEN_URL=0 opens nothing. Programs log in this way (Spotify's "Log in" opens
 * accounts.spotify.com and is called back on a loopback port the program listens on, which the
 * host's browser reaches through the host sockets). Other files keep the old answer ("started",
 * nothing runs). On QRX OS One 64 (AROS) the command runs with Run; there is no default there. */
#ifndef __AROS__
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif
static int url_like(const char *s)
{
    const char *p = s;
    if (!strncasecmp(s, "mailto:", 7)) return 1;
    while (isalnum((unsigned char)*p) || *p == '+' || *p == '-' || *p == '.') p++;
    return p > s + 1 && p[0] == ':' && p[1] == '/' && p[2] == '/';
}
/* 33 ("started") or 31 (SE_ERR_NOASSOC). On AROS (QRX OS One 64) the command runs through the shell
 * with Run, the URL in quotes (quotes in it are dropped); without QRX_WIN_OPEN_URL nothing opens there. */
static uint32_t open_url(qwin *w, const char *url)
{
    const char *cmd = getenv("QRX_WIN_OPEN_URL");
#ifdef __AROS__
    char line[2400], *o = line;
    const char *p;
    qw_log(w, "ShellExecute: open %s with %s", url, cmd && *cmd ? cmd : "(nothing: QRX_WIN_OPEN_URL is not set)");
    if (!cmd || !*cmd || !strcmp(cmd, "0")) return 31;
    o += snprintf(line, sizeof line - 8, "Run >NIL: %s \"", cmd);
    for (p = url; *p && o < line + sizeof line - 4; p++) if (*p != '"' && *p != '*' && *p != '\n') *o++ = *p;
    *o++ = '"'; *o = 0;
    return system(line) == 0 ? 33 : 31;
#else
    char *argv[3];
    pid_t pid;
    if (!cmd || !*cmd) cmd = "xdg-open";
    qw_log(w, "ShellExecute: open %s with %s", url, cmd);
    if (!strcmp(cmd, "0")) return 31;
    argv[0] = (char *)cmd; argv[1] = (char *)url; argv[2] = NULL;
    if (posix_spawnp(&pid, cmd, NULL, NULL, argv, environ)) { qw_log(w, "ShellExecute: %s did not start", cmd); return 31; }
    {   int st; (void)waitpid(pid, &st, WNOHANG); }                   /* xdg-open returns soon; reaped later if not */
    return 33;
#endif
}
/* ShellExecuteW(hwnd, verb, file, params, dir, show) */
static uint64_t sh_ShellExecuteW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 t[2048]; char f[2048];
    if (!A(2)) return 2;
    rdwstr(A(2), t, 2048); w2a(f, t, 2048);
    if (url_like(f)) return open_url(w, f);
    if (w->verbose) qw_log(w, "ShellExecute(%s): not run", f);
    return 33;
}
/* ShellExecuteExW(SHELLEXECUTEINFOW*): cbSize, fMask, hwnd @8, lpVerb @16, lpFile @24, ..., hInstApp @56, hProcess @104 */
static uint64_t sh_ShellExecuteExW(qwin *w, x64cpu *c, uint64_t *a)
{
    wchar16 t[2048]; char f[2048];
    uint32_t r;
    if (!A(0) || !rd64(A(0) + 24)) { w->last_error = 87; return 0; }
    rdwstr(rd64(A(0) + 24), t, 2048); w2a(f, t, 2048);
    if (url_like(f)) r = open_url(w, f);
    else { if (w->verbose) qw_log(w, "ShellExecuteEx(%s): not run", f); r = 33; }
    wr64(A(0) + 56, r);
    if (rd32(A(0)) >= 112) wr64(A(0) + 104, 0);                       /* no process handle */
    if (r <= 32) { w->last_error = 1155; return 0; }                   /* ERROR_NO_ASSOCIATION */
    return 1;
}
