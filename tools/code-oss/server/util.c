/* Byte buffers, JSON strings and logging for qrxcode-server. */
#include "qrxcode.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_verbose;

void buf_init(buf_t *b) { b->p = NULL; b->n = b->cap = 0; }
void buf_free(buf_t *b) { free(b->p); buf_init(b); }

int buf_reserve(buf_t *b, size_t extra)
{
    if (b->n + extra + 1 <= b->cap) return 0;
    size_t c = b->cap ? b->cap : 256;
    while (c < b->n + extra + 1) c *= 2;
    char *p = realloc(b->p, c);
    if (!p) return -1;
    b->p = p; b->cap = c;
    return 0;
}

int buf_add(buf_t *b, const void *d, size_t n)
{
    if (buf_reserve(b, n)) return -1;
    memcpy(b->p + b->n, d, n);
    b->n += n;
    b->p[b->n] = 0;
    return 0;
}

int buf_adds(buf_t *b, const char *s) { return buf_add(b, s, strlen(s)); }
int buf_addc(buf_t *b, char c) { return buf_add(b, &c, 1); }

int buf_printf(buf_t *b, const char *fmt, ...)
{
    va_list ap;
    char tmp[256];
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if ((size_t)n < sizeof tmp) return buf_add(b, tmp, (size_t)n);
    if (buf_reserve(b, (size_t)n)) return -1;
    va_start(ap, fmt);
    vsnprintf(b->p + b->n, (size_t)n + 1, fmt, ap);
    va_end(ap);
    b->n += (size_t)n;
    return 0;
}

/* JSON string: escapes quotes, backslashes and control characters; invalid UTF-8 bytes become
 * U+FFFD so that the browser's JSON.parse never fails on a file's text */
int buf_json_str(buf_t *b, const char *s, size_t n)
{
    static const char hex[] = "0123456789abcdef";
    if (buf_reserve(b, n + 2)) return -1;
    b->p[b->n++] = '"';
    const unsigned char *u = (const unsigned char *)s, *e = u + n;
    while (u < e) {
        const unsigned char *run = u;
        while (u < e && *u >= 0x20 && *u < 0x80 && *u != '"' && *u != '\\') u++;
        if (u > run && buf_add(b, run, (size_t)(u - run))) return -1;
        if (u >= e) break;
        unsigned c = *u;
        if (c == '"' || c == '\\') { char t[2] = { '\\', (char)c }; buf_add(b, t, 2); u++; }
        else if (c < 0x20) {
            char t[6] = { '\\', 'u', '0', '0', hex[c >> 4], hex[c & 15] };
            if (c == '\n') buf_add(b, "\\n", 2);
            else if (c == '\t') buf_add(b, "\\t", 2);
            else if (c == '\r') buf_add(b, "\\r", 2);
            else buf_add(b, t, 6);
            u++;
        } else {
            /* validate one UTF-8 sequence */
            int len = c >= 0xf0 && c < 0xf5 ? 4 : c >= 0xe0 ? 3 : c >= 0xc2 && c < 0xe0 ? 2 : 0;
            if (c >= 0xf5) len = 0;
            int ok = len && u + len <= e;
            for (int i = 1; ok && i < len; i++) ok = (u[i] & 0xc0) == 0x80;
            if (ok && len == 3 && c == 0xe0 && u[1] < 0xa0) ok = 0;
            if (ok && len == 3 && c == 0xed && u[1] >= 0xa0) ok = 0;
            if (ok && len == 4 && c == 0xf0 && u[1] < 0x90) ok = 0;
            if (ok && len == 4 && c == 0xf4 && u[1] >= 0x90) ok = 0;
            if (ok) { buf_add(b, u, (size_t)len); u += len; }
            else { buf_add(b, "\xef\xbf\xbd", 3); u++; }
        }
    }
    return buf_addc(b, '"');
}

void logf_(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("qrxcode: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}
