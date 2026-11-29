/* QRX OS One 64: swscanf() and vswscanf(), which AROS 64 declares in <wchar.h> but does not have
 * (wxWidgets' wxSscanf and wxrc, PrusaSlicer through wxString). The input and the format are
 * converted to UTF-8 and read with vsscanf(). Numbers, %[...] of ASCII and narrow %s/%c work as in
 * C; wide conversions (%ls, %lc, %l[) would store narrow characters and are refused (EOF, EINVAL),
 * as wxWidgets' own fallback does. */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static char *to_utf8(const wchar_t *ws)
{
    size_t n = wcstombs(NULL, ws, 0);
    char *s;
    if (n == (size_t)-1) return NULL;
    s = malloc(n + 1);
    if (s) wcstombs(s, ws, n + 1);
    return s;
}

static int has_wide_conversion(const wchar_t *f)
{
    for (; *f; f++) {
        if (*f != L'%') continue;
        if (f[1] == L'%') { f++; continue; }
        while (f[1] && wcschr(L"*0123456789hjztL", f[1])) f++;
        if (f[1] == L'l' && (f[2] == L's' || f[2] == L'c' || f[2] == L'[')) return 1;
        if (f[1] == L'S' || f[1] == L'C') return 1;
    }
    return 0;
}

int vswscanf(const wchar_t *restrict ws, const wchar_t *restrict format, va_list ap)
{
    char *s, *f;
    int r = EOF;
    if (has_wide_conversion(format)) { errno = EINVAL; return EOF; }
    s = to_utf8(ws); f = to_utf8(format);
    if (s && f) r = vsscanf(s, f, ap);
    else errno = EILSEQ;
    free(s); free(f);
    return r;
}

int swscanf(const wchar_t *restrict ws, const wchar_t *restrict format, ...)
{
    va_list ap;
    int r;
    va_start(ap, format);
    r = vswscanf(ws, format, ap);
    va_end(ap);
    return r;
}
