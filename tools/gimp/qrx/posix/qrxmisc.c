/* Small POSIX functions AROS 64's C library lacks (see the headers in qrx/include). */
#include <errno.h>
#include <fnmatch.h>
#include <langinfo.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <syslog.h>

/* the program's environment: AROS keeps variables in ENV: and the shell, not in an array */
static char *no_env[1] = { NULL };
char **environ = no_env;

pid_t fork(void) { errno = ENOSYS; return -1; }
unsigned int alarm(unsigned int s) { (void)s; return 0; }
void tzset(void) { }
int pthread_sigmask(int how, const sigset_t *set, sigset_t *old) { (void)how; (void)set; if (old) memset(old, 0, sizeof *old); return 0; }
DIR *fdopendir(int fd) { (void)fd; errno = ENOSYS; return NULL; }
int getrusage(int who, struct rusage *u) { (void)who; memset(u, 0, sizeof *u); return 0; }

time_t timegm(struct tm *tm)
{
  static const int cum[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
  long long y = tm->tm_year + 1900LL, m = tm->tm_mon;
  y += m / 12; m %= 12; if (m < 0) { m += 12; y--; }
  long long days = (y - 1970) * 365 + ((y - 1969) / 4) - ((y - 1901) / 100) + ((y - 1601) / 400) + cum[m] + tm->tm_mday - 1;
  if (m > 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) days++;
  return (time_t)(((days * 24 + tm->tm_hour) * 60 + tm->tm_min) * 60 + tm->tm_sec);
}

void *memmem(const void *h, size_t hl, const void *n, size_t nl)
{
  const unsigned char *a = h, *b = n;
  if (!nl) return (void *)h;
  for (size_t i = 0; i + nl <= hl; i++) if (a[i] == b[0] && !memcmp(a + i, b, nl)) return (void *)(a + i);
  return NULL;
}

char *strsignal(int sig)
{
  static char b[32];
  switch (sig) {
  case SIGINT: return "Interrupt"; case SIGTERM: return "Terminated"; case SIGSEGV: return "Segmentation fault";
  case SIGABRT: return "Aborted"; case SIGFPE: return "Floating point exception"; case SIGILL: return "Illegal instruction";
  }
  snprintf(b, sizeof b, "Signal %d", sig);
  return b;
}

ssize_t getdelim(char **line, size_t *n, int delim, FILE *f)
{
  size_t k = 0; int c;
  if (!line || !n) { errno = EINVAL; return -1; }
  if (!*line || !*n) { *n = 128; if (!(*line = malloc(*n))) return -1; }
  while ((c = fgetc(f)) != EOF) {
    if (k + 2 > *n) { size_t m = *n * 2; char *p = realloc(*line, m); if (!p) return -1; *line = p; *n = m; }
    (*line)[k++] = (char)c;
    if (c == delim) break;
  }
  if (!k && c == EOF) return -1;
  (*line)[k] = 0;
  return (ssize_t)k;
}
ssize_t getline(char **line, size_t *n, FILE *f) { return getdelim(line, n, '\n', f); }

char *mkdtemp(char *t)
{
  size_t l = strlen(t);
  if (l < 6 || strcmp(t + l - 6, "XXXXXX")) { errno = EINVAL; return NULL; }
  static const char cs[] = "abcdefghijklmnopqrstuvwxyz0123456789";
  for (int tries = 0; tries < 100; tries++) {
    unsigned char r[6];
    arc4random_buf(r, sizeof r);
    for (int i = 0; i < 6; i++) t[l - 6 + i] = cs[r[i] % 36];
    if (!mkdir(t, 0700)) return t;
    if (errno != EEXIST) return NULL;
  }
  errno = EEXIST; return NULL;
}

/* qsort_r: a merge-free heap sort, so it needs no extra memory */
static void swap_(char *a, char *b, size_t s) { while (s--) { char t = *a; *a++ = *b; *b++ = t; } }
static void sift(char *base, size_t start, size_t end, size_t s, int (*cmp)(const void *, const void *, void *), void *arg)
{
  size_t root = start;
  while (2 * root + 1 < end) {
    size_t child = 2 * root + 1, sw = root;
    if (cmp(base + sw * s, base + child * s, arg) < 0) sw = child;
    if (child + 1 < end && cmp(base + sw * s, base + (child + 1) * s, arg) < 0) sw = child + 1;
    if (sw == root) return;
    swap_(base + root * s, base + sw * s, s); root = sw;
  }
}
void qsort_r(void *b, size_t n, size_t s, int (*cmp)(const void *, const void *, void *), void *arg)
{
  char *base = b;
  if (n < 2) return;
  for (size_t i = n / 2; i-- > 0; ) sift(base, i, n, s, cmp, arg);
  for (size_t e = n - 1; e > 0; e--) { swap_(base, base + e * s, s); sift(base, 0, e, s, cmp, arg); }
}

int getpwnam_r(const char *name, struct passwd *pwd, char *buf, size_t n, struct passwd **result)
{
  (void)buf; (void)n;
  struct passwd *p = getpwnam(name);
  if (!p) { *result = NULL; return 0; }
  *pwd = *p; *result = pwd; return 0;
}
int getpwuid_r(uid_t uid, struct passwd *pwd, char *buf, size_t n, struct passwd **result)
{
  (void)buf; (void)n;
  struct passwd *p = getpwuid(uid);
  if (!p) { *result = NULL; return 0; }
  *pwd = *p; *result = pwd; return 0;
}

char *nl_langinfo(nl_item item)
{
  static const char *days[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
  static const char *mons[] = { "January", "February", "March", "April", "May", "June", "July", "August",
                                "September", "October", "November", "December" };
  static char ab[4];
  switch (item) {
  case CODESET: return "UTF-8";
  case D_T_FMT: return "%a %b %e %H:%M:%S %Y";
  case D_FMT: return "%m/%d/%y";
  case T_FMT: return "%H:%M:%S";
  case T_FMT_AMPM: return "%I:%M:%S %p";
  case AM_STR: return "AM";
  case PM_STR: return "PM";
  case RADIXCHAR: return ".";
  case THOUSEP: return "";
  case YESEXPR: return "^[yY]";
  case NOEXPR: return "^[nN]";
  default: break;
  }
  if (item >= DAY_1 && item <= DAY_7) return (char *)days[item - DAY_1];
  if (item >= MON_1 && item <= MON_12) return (char *)mons[item - MON_1];
  if (item >= ABDAY_1 && item <= ABDAY_7) { memcpy(ab, days[item - ABDAY_1], 3); ab[3] = 0; return ab; }
  if (item >= ABMON_1 && item <= ABMON_12) { memcpy(ab, mons[item - ABMON_1], 3); ab[3] = 0; return ab; }
  return "";
}

static const char *log_ident = "";
void openlog(const char *ident, int option, int facility) { (void)option; (void)facility; log_ident = ident ? ident : ""; }
void closelog(void) { }
void syslog(int pri, const char *fmt, ...)
{
  va_list ap; (void)pri;
  va_start(ap, fmt);
  if (*log_ident) fprintf(stderr, "%s: ", log_ident);
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
}

int statvfs(const char *path, struct statvfs *v)
{
  struct statfs s;
  if (statfs(path, &s)) return -1;
  memset(v, 0, sizeof *v);
  v->f_bsize = v->f_frsize = (unsigned long)s.f_bsize;
  v->f_blocks = (unsigned long)s.f_blocks; v->f_bfree = (unsigned long)s.f_bfree; v->f_bavail = (unsigned long)s.f_bavail;
  v->f_files = (unsigned long)s.f_files; v->f_ffree = v->f_favail = (unsigned long)s.f_ffree;
  v->f_namemax = 107;
  return 0;
}
int fstatvfs(int fd, struct statvfs *v) { (void)fd; (void)v; errno = ENOSYS; return -1; }

/* select over poll(): only descriptors below FD_SETSIZE */
int select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
  struct pollfd p[64]; int map[64], n = 0;
  for (int fd = 0; fd < nfds && n < 64; fd++) {
    short ev = 0;
    if (r && FD_ISSET(fd, r)) ev |= POLLIN;
    if (w && FD_ISSET(fd, w)) ev |= POLLOUT;
    if (e && FD_ISSET(fd, e)) ev |= POLLPRI;
    if (ev) { p[n].fd = fd; p[n].events = ev; p[n].revents = 0; map[n++] = fd; }
  }
  int t = tv ? (int)(tv->tv_sec * 1000 + tv->tv_usec / 1000) : -1;
  int k = poll(p, (nfds_t)n, t);
  if (k < 0) return -1;
  if (r) FD_ZERO(r);
  if (w) FD_ZERO(w);
  if (e) FD_ZERO(e);
  int c = 0;
  for (int i = 0; i < n; i++) {
    if (r && p[i].revents & (POLLIN | POLLHUP | POLLERR)) { FD_SET(map[i], r); c++; }
    if (w && p[i].revents & POLLOUT) { FD_SET(map[i], w); c++; }
    if (e && p[i].revents & POLLPRI) { FD_SET(map[i], e); c++; }
  }
  return c;
}

/* fnmatch: *, ?, [...] with ranges and !/^, backslash escapes; FNM_PATHNAME, FNM_PERIOD,
 * FNM_CASEFOLD, FNM_LEADING_DIR */
static int fold(int c, int f) { return f & FNM_CASEFOLD ? tolower(c) : c; }
static int match(const char *p, const char *s, const char *start, int f)
{
  for (;;) {
    int c = (unsigned char)*p++;
    if (!c) return *s && (f & FNM_LEADING_DIR) && *s == '/' ? 0 : *s ? FNM_NOMATCH : 0;
    if ((f & FNM_PERIOD) && *s == '.' && (s == start || ((f & FNM_PATHNAME) && s[-1] == '/')) && c != '.')
      if (c == '*' || c == '?' || c == '[') return FNM_NOMATCH;
    switch (c) {
    case '?':
      if (!*s || ((f & FNM_PATHNAME) && *s == '/')) return FNM_NOMATCH;
      s++; break;
    case '*':
      while (*p == '*') p++;
      if (!*p) return (f & FNM_PATHNAME) && strchr(s, '/') && !(f & FNM_LEADING_DIR) ? FNM_NOMATCH : 0;
      for (; *s; s++) {
        if (!match(p, s, start, f & ~FNM_PERIOD)) return 0;
        if ((f & FNM_PATHNAME) && *s == '/') return FNM_NOMATCH;
      }
      return match(p, s, start, f & ~FNM_PERIOD);
    case '[': {
      if (!*s || ((f & FNM_PATHNAME) && *s == '/')) return FNM_NOMATCH;
      int neg = *p == '!' || *p == '^', ok = 0, sc = fold((unsigned char)*s, f);
      if (neg) p++;
      const char *q = p;
      do {
        int lo = (unsigned char)*q++;
        if (!lo) return FNM_NOMATCH;
        if (lo == '\\' && !(f & FNM_NOESCAPE) && *q) lo = (unsigned char)*q++;
        int hi = lo;
        if (*q == '-' && q[1] && q[1] != ']') { q++; hi = (unsigned char)*q++; if (hi == '\\' && *q) hi = (unsigned char)*q++; }
        if (sc >= fold(lo, f) && sc <= fold(hi, f)) ok = 1;
      } while (*q != ']');
      p = q + 1;
      if (ok == neg) return FNM_NOMATCH;
      s++; break;
    }
    case '\\':
      if (!(f & FNM_NOESCAPE) && *p) c = (unsigned char)*p++;
      /* fall through */
    default:
      if (fold(c, f) != fold((unsigned char)*s, f)) return FNM_NOMATCH;
      s++;
    }
  }
}
int fnmatch(const char *pattern, const char *string, int flags) { return match(pattern, string, string, flags); }

struct servent *getservbyname(const char *name, const char *proto) { (void)name; (void)proto; return NULL; }

/* declared by AROS's pthread.h but not in libpthread: threads always take the creator's
 * scheduling */
#include <pthread.h>
int pthread_attr_setinheritsched(pthread_attr_t *attr, int inheritsched) { (void)attr; (void)inheritsched; return 0; }

/* writev/readv, declared by AROS's sys/uio.h: one write/read per buffer */
#include <sys/uio.h>
ssize_t writev(int fd, const struct iovec *v, int n)
{
  ssize_t t = 0;
  for (int i = 0; i < n; i++) {
    if (!v[i].iov_len) continue;
    ssize_t r = write(fd, v[i].iov_base, v[i].iov_len);
    if (r < 0) return t ? t : -1;
    t += r;
    if ((size_t)r < v[i].iov_len) break;
  }
  return t;
}
ssize_t readv(int fd, const struct iovec *v, int n)
{
  ssize_t t = 0;
  for (int i = 0; i < n; i++) {
    if (!v[i].iov_len) continue;
    ssize_t r = read(fd, v[i].iov_base, v[i].iov_len);
    if (r < 0) return t ? t : -1;
    t += r;
    if ((size_t)r < v[i].iov_len) break;
  }
  return t;
}

/* Cores that threads of this program can use. The 68100EC64 board reports its cores at $31C;
 * AROS keeps a new task on the core that creates it unless the machine spreads tasks over all
 * cores ($3C0 = 1, QRX_EC64_SMP_SPREAD=1, with the global Forbid). Without spreading, more
 * threads than one would only share core 0. Without the board (other machines) 1. */
#include <stdint.h>
#define QRX_BOARD 0xFFFFFFFF00000000UL
#define QRX_BOARD_MAGIC 0x5152584543363442UL
int qrx_usable_cores(void)
{
  static int n;
  if (n) return n;
  n = 1;
  if (*(volatile uint64_t *)QRX_BOARD == QRX_BOARD_MAGIC) {
    uint32_t cores = *(volatile uint32_t *)(QRX_BOARD + 0x31C);
    uint32_t spread = *(volatile uint32_t *)(QRX_BOARD + 0x3C0);
    if (spread == 1 && cores > 1 && cores <= 64) n = (int)cores;
  }
  const char *e = getenv("QRX_THREADS");      /* for measurements: force a number */
  if (e && atoi(e) > 0) n = atoi(e);
  return n;
}

/* memory sizes for caches (GEGL's tile cache): exec's total and free memory in bytes */
#include <proto/exec.h>
#include <exec/memory.h>
unsigned long qrx_mem_total(void) { return (unsigned long)AvailMem(MEMF_ANY | MEMF_TOTAL); }
unsigned long qrx_mem_free(void) { return (unsigned long)AvailMem(MEMF_ANY); }
