/* iconv for QRX OS One 64 (AROS has none). Converts between UTF-8, UTF-16, UTF-32/UCS-4
 * (big and little endian, with or without byte order mark), UCS-2, ASCII, ISO-8859-1,
 * ISO-8859-15 and Windows-1252. "WCHAR_T" is UTF-32 in host order (wchar_t is 4 bytes);
 * "" and "CHAR" are UTF-8. Names are matched without case, '-' and '_'. "//TRANSLIT" puts
 * '?' for characters the target lacks, "//IGNORE" leaves them out; without either, iconv
 * stops with EILSEQ, as POSIX says. */
#include <errno.h>
#include <iconv.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

enum enc { E_UTF8, E_UTF16, E_UTF16BE, E_UTF16LE, E_UTF32, E_UTF32BE, E_UTF32LE, E_UCS2BE, E_UCS2LE,
           E_ASCII, E_LATIN1, E_LATIN9, E_CP1252 };
struct cd { enum enc from, to; int translit, ignore; int in_le, out_bom_done, in_bom_checked; };

static const struct { const char *name; enum enc e; } names[] = {
  {"UTF8", E_UTF8}, {"", E_UTF8}, {"CHAR", E_UTF8},
  {"UTF16", E_UTF16}, {"UTF16BE", E_UTF16BE}, {"UTF16LE", E_UTF16LE},
  {"UTF32", E_UTF32}, {"UCS4", E_UTF32BE}, {"UCS4BE", E_UTF32BE}, {"UCS4LE", E_UTF32LE},
  {"UTF32BE", E_UTF32BE}, {"UTF32LE", E_UTF32LE}, {"WCHART", E_UTF32BE}, {"UCS4INTERNAL", E_UTF32BE},
  {"UCS2", E_UCS2BE}, {"UCS2BE", E_UCS2BE}, {"UCS2LE", E_UCS2LE},
  {"ASCII", E_ASCII}, {"USASCII", E_ASCII}, {"ANSIX3.41968", E_ASCII}, {"646", E_ASCII},
  {"ISO88591", E_LATIN1}, {"LATIN1", E_LATIN1}, {"L1", E_LATIN1}, {"ISO885911987", E_LATIN1}, {"CP819", E_LATIN1},
  {"ISO885915", E_LATIN9}, {"LATIN9", E_LATIN9}, {"LATIN0", E_LATIN9},
  {"CP1252", E_CP1252}, {"WINDOWS1252", E_CP1252}, {"MSANSI", E_CP1252},
};

/* Windows-1252 0x80..0x9F; 0 = undefined */
static const uint16_t cp1252[32] = {
  0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
  0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178 };
/* ISO-8859-15 differs from Latin-1 at these 8 positions */
static const struct { uint8_t c; uint16_t u; } latin9[8] = {
  {0xA4, 0x20AC}, {0xA6, 0x0160}, {0xA8, 0x0161}, {0xB4, 0x017D}, {0xB8, 0x017E}, {0xBC, 0x0152}, {0xBD, 0x0153}, {0xBE, 0x0178} };

static int parse(const char *code, enum enc *e, int *translit, int *ignore)
{
  char n[64]; size_t k = 0;
  const char *sl = strstr(code, "//");
  if (sl) {
    if (strstr(sl, "TRANSLIT") || strstr(sl, "translit")) *translit = 1;
    if (strstr(sl, "IGNORE") || strstr(sl, "ignore")) *ignore = 1;
  }
  for (const char *p = code; *p && p != sl && k < sizeof n - 1; p++)
    if (*p != '-' && *p != '_') n[k++] = (char)toupper((unsigned char)*p);
  n[k] = 0;
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
    if (!strcmp(n, names[i].name)) { *e = names[i].e; return 0; }
  return -1;
}

iconv_t iconv_open(const char *to, const char *from)
{
  struct cd c = {0};
  int dummy = 0;
  if (parse(to, &c.to, &c.translit, &c.ignore) || parse(from, &c.from, &dummy, &dummy)) {
    errno = EINVAL; return (iconv_t)-1;
  }
  struct cd *p = malloc(sizeof *p);
  if (!p) { errno = ENOMEM; return (iconv_t)-1; }
  *p = c;
  return p;
}

int iconv_close(iconv_t cd)
{
  if (cd == (iconv_t)-1 || !cd) { errno = EBADF; return -1; }
  free(cd);
  return 0;
}

/* reads one character: returns bytes used, 0 if incomplete, -1 if invalid */
static int get(struct cd *c, const unsigned char *s, size_t n, uint32_t *u)
{
  switch (c->from) {
  case E_UTF8: {
    unsigned char b = s[0]; int len; uint32_t v, min;
    if (b < 0x80) { *u = b; return 1; }
    if (b < 0xC2) return -1;
    if (b < 0xE0) { len = 2; v = b & 0x1F; min = 0x80; }
    else if (b < 0xF0) { len = 3; v = b & 0x0F; min = 0x800; }
    else if (b < 0xF5) { len = 4; v = b & 0x07; min = 0x10000; }
    else return -1;
    if (n < (size_t)len) {
      for (size_t i = 1; i < n; i++) if ((s[i] & 0xC0) != 0x80) return -1;
      return 0;
    }
    for (int i = 1; i < len; i++) { if ((s[i] & 0xC0) != 0x80) return -1; v = v << 6 | (s[i] & 0x3F); }
    if (v < min || v > 0x10FFFF || (v >= 0xD800 && v < 0xE000)) return -1;
    *u = v; return len;
  }
  case E_UTF16: case E_UTF16BE: case E_UTF16LE: case E_UCS2BE: case E_UCS2LE: {
    int le = c->from == E_UTF16LE || c->from == E_UCS2LE || (c->from == E_UTF16 && c->in_le);
    if (n < 2) return 0;
    uint32_t w = le ? (uint32_t)(s[0] | s[1] << 8) : (uint32_t)(s[0] << 8 | s[1]);
    if (c->from == E_UCS2BE || c->from == E_UCS2LE) { if (w >= 0xD800 && w < 0xE000) return -1; *u = w; return 2; }
    if (w >= 0xDC00 && w < 0xE000) return -1;
    if (w >= 0xD800 && w < 0xDC00) {
      if (n < 4) return 0;
      uint32_t w2 = le ? (uint32_t)(s[2] | s[3] << 8) : (uint32_t)(s[2] << 8 | s[3]);
      if (w2 < 0xDC00 || w2 >= 0xE000) return -1;
      *u = 0x10000 + ((w - 0xD800) << 10) + (w2 - 0xDC00); return 4;
    }
    *u = w; return 2;
  }
  case E_UTF32: case E_UTF32BE: case E_UTF32LE: {
    int le = c->from == E_UTF32LE || (c->from == E_UTF32 && c->in_le);
    if (n < 4) return 0;
    uint32_t v = le ? (uint32_t)s[0] | (uint32_t)s[1] << 8 | (uint32_t)s[2] << 16 | (uint32_t)s[3] << 24
                    : (uint32_t)s[0] << 24 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 8 | s[3];
    if (v > 0x10FFFF || (v >= 0xD800 && v < 0xE000)) return -1;
    *u = v; return 4;
  }
  case E_ASCII: if (s[0] >= 0x80) return -1; *u = s[0]; return 1;
  case E_LATIN1: *u = s[0]; return 1;
  case E_LATIN9:
    *u = s[0];
    for (int i = 0; i < 8; i++) if (latin9[i].c == s[0]) *u = latin9[i].u;
    return 1;
  case E_CP1252:
    if (s[0] >= 0x80 && s[0] < 0xA0) { if (!cp1252[s[0] - 0x80]) return -1; *u = cp1252[s[0] - 0x80]; }
    else *u = s[0];
    return 1;
  }
  return -1;
}

/* writes one character: returns bytes, 0 if no room, -1 if the target cannot hold it */
static int put(struct cd *c, uint32_t u, unsigned char *d, size_t n)
{
  switch (c->to) {
  case E_UTF8:
    if (u < 0x80) { if (n < 1) return 0; d[0] = (unsigned char)u; return 1; }
    if (u < 0x800) { if (n < 2) return 0; d[0] = 0xC0 | u >> 6; d[1] = 0x80 | (u & 0x3F); return 2; }
    if (u < 0x10000) { if (n < 3) return 0; d[0] = 0xE0 | u >> 12; d[1] = 0x80 | (u >> 6 & 0x3F); d[2] = 0x80 | (u & 0x3F); return 3; }
    if (n < 4) return 0;
    d[0] = 0xF0 | u >> 18; d[1] = 0x80 | (u >> 12 & 0x3F); d[2] = 0x80 | (u >> 6 & 0x3F); d[3] = 0x80 | (u & 0x3F); return 4;
  case E_UTF16: case E_UTF16BE: case E_UTF16LE: case E_UCS2BE: case E_UCS2LE: {
    int le = c->to == E_UTF16LE || c->to == E_UCS2LE;
    uint32_t w[2]; int k = 1;
    if (u >= 0x10000) {
      if (c->to == E_UCS2BE || c->to == E_UCS2LE) return -1;
      w[0] = 0xD800 + ((u - 0x10000) >> 10); w[1] = 0xDC00 + ((u - 0x10000) & 0x3FF); k = 2;
    } else w[0] = u;
    if (n < (size_t)(2 * k)) return 0;
    for (int i = 0; i < k; i++) {
      if (le) { d[2 * i] = w[i] & 0xFF; d[2 * i + 1] = w[i] >> 8; } else { d[2 * i] = w[i] >> 8; d[2 * i + 1] = w[i] & 0xFF; }
    }
    return 2 * k;
  }
  case E_UTF32: case E_UTF32BE: case E_UTF32LE:
    if (n < 4) return 0;
    if (c->to == E_UTF32LE) { d[0] = u & 0xFF; d[1] = u >> 8 & 0xFF; d[2] = u >> 16 & 0xFF; d[3] = u >> 24; }
    else { d[0] = u >> 24; d[1] = u >> 16 & 0xFF; d[2] = u >> 8 & 0xFF; d[3] = u & 0xFF; }
    return 4;
  case E_ASCII: if (u >= 0x80) return -1; if (n < 1) return 0; d[0] = (unsigned char)u; return 1;
  case E_LATIN1: if (u >= 0x100) return -1; if (n < 1) return 0; d[0] = (unsigned char)u; return 1;
  case E_LATIN9:
    for (int i = 0; i < 8; i++) {
      if (latin9[i].u == u) { if (n < 1) return 0; d[0] = latin9[i].c; return 1; }
      if (latin9[i].c == u) return -1;
    }
    if (u >= 0x100) return -1;
    if (n < 1) return 0; d[0] = (unsigned char)u; return 1;
  case E_CP1252:
    if (u < 0x80 || (u >= 0xA0 && u < 0x100)) { if (n < 1) return 0; d[0] = (unsigned char)u; return 1; }
    for (int i = 0; i < 32; i++) if (cp1252[i] && cp1252[i] == u) { if (n < 1) return 0; d[0] = (unsigned char)(0x80 + i); return 1; }
    return -1;
  }
  return -1;
}

size_t iconv(iconv_t cdp, char **inbuf, size_t *inleft, char **outbuf, size_t *outleft)
{
  struct cd *c = cdp;
  size_t irrev = 0;
  if (cdp == (iconv_t)-1 || !cdp) { errno = EBADF; return (size_t)-1; }
  if (!inbuf || !*inbuf) {   /* reset to the initial state */
    c->out_bom_done = 0; c->in_bom_checked = 0; c->in_le = 0;
    return 0;
  }
  unsigned char *s = (unsigned char *)*inbuf, *d = (unsigned char *)*outbuf;
  size_t n = *inleft, m = *outleft;
  size_t r = 0;
  /* UTF-16 and UTF-32 without an order: a byte order mark decides, big endian otherwise */
  if (!c->in_bom_checked && (c->from == E_UTF16 || c->from == E_UTF32)) {
    if (c->from == E_UTF16 && n >= 2) {
      if (s[0] == 0xFF && s[1] == 0xFE) { c->in_le = 1; s += 2; n -= 2; }
      else if (s[0] == 0xFE && s[1] == 0xFF) { s += 2; n -= 2; }
      c->in_bom_checked = 1;
    } else if (c->from == E_UTF32 && n >= 4) {
      if (s[0] == 0xFF && s[1] == 0xFE && !s[2] && !s[3]) { c->in_le = 1; s += 4; n -= 4; }
      else if (!s[0] && !s[1] && s[2] == 0xFE && s[3] == 0xFF) { s += 4; n -= 4; }
      c->in_bom_checked = 1;
    }
  }
  if (!c->out_bom_done && (c->to == E_UTF16 || c->to == E_UTF32) && n) {
    unsigned char bom[4] = { 0, 0, 0xFE, 0xFF };
    size_t k = c->to == E_UTF16 ? 2 : 4;
    if (m < k) { errno = E2BIG; r = (size_t)-1; goto out; }
    memcpy(d, c->to == E_UTF16 ? bom + 2 : bom, k); d += k; m -= k;
    c->out_bom_done = 1;
  }
  while (n) {
    uint32_t u;
    int k = get(c, s, n, &u);
    if (k == 0) { errno = EINVAL; r = (size_t)-1; break; }
    if (k < 0) {
      if (c->ignore) { s++; n--; irrev++; continue; }
      errno = EILSEQ; r = (size_t)-1; break;
    }
    int w = put(c, u, d, m);
    if (w < 0) {
      if (c->ignore) { s += k; n -= k; irrev++; continue; }
      if (c->translit) {
        w = put(c, '?', d, m);
        if (w == 0) { errno = E2BIG; r = (size_t)-1; break; }
        irrev++;
      } else { errno = EILSEQ; r = (size_t)-1; break; }
    }
    if (w == 0) { errno = E2BIG; r = (size_t)-1; break; }
    s += k; n -= k; d += w; m -= w;
  }
out:
  *inbuf = (char *)s; *inleft = n; *outbuf = (char *)d; *outleft = m;
  return r == (size_t)-1 ? r : irrev;
}
