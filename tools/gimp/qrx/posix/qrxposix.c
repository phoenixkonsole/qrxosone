/* POSIX functions for the GIMP port to QRX OS One 64 that neither AROS's C library nor
 * libqrxaroscompat has. */
#include <errno.h>
#include <netdb.h>
#include <resolv.h>
#include <string.h>


int res_init(void) { return 0; }

int res_query(const char *dname, int klass, int type, unsigned char *answer, int anslen)
{
  (void)dname; (void)klass; (void)type; (void)answer; (void)anslen;
  h_errno = 3;   /* NO_RECOVERY: there is no DNS client for record lookups */
  errno = ENOSYS;
  return -1;
}

int dn_expand(const unsigned char *msg, const unsigned char *eom, const unsigned char *src, char *dst, int dstsiz)
{
  /* expands a compressed domain name; returns the bytes used at src, or -1 */
  const unsigned char *p = src; int used = -1, n = 0, jumps = 0;
  while (p < eom) {
    unsigned len = *p;
    if ((len & 0xC0) == 0xC0) {
      if (p + 1 >= eom || ++jumps > 32) return -1;
      if (used < 0) used = (int)(p + 2 - src);
      p = msg + ((len & 0x3F) << 8 | p[1]);
      continue;
    }
    p++;
    if (!len) { if (used < 0) used = (int)(p - src); if (n == 0) { if (dstsiz < 1) return -1; dst[n++] = 0; } else dst[n - 1] = 0; return used; }
    if (p + len > eom || n + (int)len + 1 > dstsiz) return -1;
    memcpy(dst + n, p, len); n += len; dst[n++] = '.'; p += len;
  }
  return -1;
}

/* inet_aton (libqrxaroscompat has inet_pton) */
#include <arpa/inet.h>
int inet_aton(const char *cp, struct in_addr *inp) { return inet_pton(AF_INET, cp, inp) == 1; }
