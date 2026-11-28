/* inet_pton, inet_ntop, inet_addr, inet_aton, inet_ntoa (IPv4 and IPv6), in6addr_any,
 * in6addr_loopback. */
#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>

const struct in6_addr in6addr_any = IN6ADDR_ANY_INIT;
const struct in6_addr in6addr_loopback = IN6ADDR_LOOPBACK_INIT;

static int pton4(const char *s, unsigned char *d)
{
  unsigned char t[4]; int n = 0;
  while (n < 4) {
    unsigned v = 0, digits = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (unsigned)(*s++ - '0'); if (++digits > 3 || v > 255) return 0; }
    if (!digits) return 0;
    t[n++] = (unsigned char)v;
    if (n < 4) { if (*s++ != '.') return 0; }
  }
  if (*s) return 0;
  memcpy(d, t, 4);
  return 1;
}

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

static int pton6(const char *s, unsigned char *d)
{
  unsigned char t[16] = {0}; int n = 0, gap = -1;
  if (s[0] == ':' && s[1] == ':') { gap = 0; s += 2; if (!*s) { memcpy(d, t, 16); return 1; } }
  else if (*s == ':') return 0;
  while (*s) {
    const char *start = s; unsigned v = 0; int k = 0, h;
    while ((h = hexval(*s)) >= 0) { v = v << 4 | (unsigned)h; s++; if (++k > 4) return 0; }
    if (*s == '.') {   /* trailing IPv4 */
      if (n > 12 || !pton4(start, t + n)) return 0;
      n += 4; break;
    }
    if (!k || n > 14) return 0;
    t[n++] = (unsigned char)(v >> 8); t[n++] = (unsigned char)v;
    if (!*s) break;
    if (*s++ != ':') return 0;
    if (*s == ':') { if (gap >= 0) return 0; gap = n; s++; if (!*s) break; }
    else if (!*s) return 0;
  }
  if (gap >= 0) {
    int tail = n - gap;
    if (n == 16) return 0;
    memmove(t + 16 - tail, t + gap, (size_t)tail); memset(t + gap, 0, (size_t)(16 - tail - gap));
  } else if (n != 16) return 0;
  memcpy(d, t, 16);
  return 1;
}

int inet_pton(int af, const char *src, void *dst)
{
  if (af == AF_INET) return pton4(src, dst);
  if (af == AF_INET6) return pton6(src, dst);
  errno = EAFNOSUPPORT; return -1;
}

const char *inet_ntop(int af, const void *src, char *dst, socklen_t size)
{
  char b[64]; const unsigned char *a = src;
  if (af == AF_INET) snprintf(b, sizeof b, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
  else if (af == AF_INET6) {
    unsigned w[8]; int best = -1, bestlen = 0, i, o = 0;
    for (i = 0; i < 8; i++) w[i] = (unsigned)a[2 * i] << 8 | a[2 * i + 1];
    for (i = 0; i < 8; ) {   /* the longest run of zero words, at least two, becomes "::" */
      if (w[i]) { i++; continue; }
      int j = i; while (j < 8 && !w[j]) j++;
      if (j - i > bestlen && j - i > 1) { best = i; bestlen = j - i; }
      i = j;
    }
    if (best == 0 && (bestlen == 6 || (bestlen == 5 && w[5] == 0xffff))) {
      o = snprintf(b, sizeof b, "::%s%u.%u.%u.%u", bestlen == 5 ? "ffff:" : "", a[12], a[13], a[14], a[15]);
    } else {
      for (i = 0; i < 8; i++) {
        if (i == best) { o += snprintf(b + o, sizeof b - (size_t)o, "::"); i += bestlen - 1; continue; }
        o += snprintf(b + o, sizeof b - (size_t)o, "%s%x", (i && i != best + bestlen) ? ":" : "", w[i]);
      }
    }
  } else { errno = EAFNOSUPPORT; return NULL; }
  if (strlen(b) + 1 > size) { errno = ENOSPC; return NULL; }
  return strcpy(dst, b);
}

int inet_aton(const char *cp, struct in_addr *inp) { return pton4(cp, (unsigned char *)inp); }
in_addr_t inet_addr(const char *cp) { struct in_addr a; return pton4(cp, (unsigned char *)&a) ? a.s_addr : (in_addr_t)0xffffffff; }
char *inet_ntoa(struct in_addr in) { static char b[16]; inet_ntop(AF_INET, &in, b, sizeof b); return b; }
