/* Small POSIX functions AROS 64's C library lacks (see the headers in qrx/include). */
#include <errno.h>
#include <fnmatch.h>
#include <langinfo.h>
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
#include <sys/stat.h>
#include <sys/time.h>

/* the program's environment: AROS keeps variables in ENV: and the shell, not in an array */
static char *no_env[1] = { NULL };
char **environ = no_env;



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


/* declared by AROS's pthread.h but not in libpthread: threads always take the creator's
 * scheduling */
#include <pthread.h>
int pthread_attr_setinheritsched(pthread_attr_t *attr, int inheritsched) { (void)attr; (void)inheritsched; return 0; }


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

/* No hard links for ported programs: AROS's FFS handler (afs) corrupts its own memory with them
 * (fontconfig's cache lock, link() of a lock file, crashed it), and HOST: has none. Programs fall
 * back as on file systems without hard links (fontconfig: a lock directory). This definition
 * comes before the C library's. */
int link(const char *from, const char *to) { (void)from; (void)to; errno = EPERM; return -1; }

/* "PIPE:<name>" of a pipe descriptor (newly allocated), or NULL: a child process opens the pipe
 * again by that name (GIMP's plug-ins). qrx_pipe_name is libqrxaroscompat's. */
#include <dos/dos.h>
int __get_default_file(int fd, long *fh);
int qrx_pipe_name(BPTR fh, char *buf, size_t n);
char *qrx_fd_pipe_path(int fd)
{
  long fh = 0;
  char name[120];
  if (__get_default_file(fd, &fh) || !fh || qrx_pipe_name((BPTR)fh, name + 5, sizeof name - 5)) return NULL;
  memcpy(name, "PIPE:", 5);
  return strdup(name);
}

/* AROS has no directory descriptors */
DIR *fdopendir(int fd) { (void)fd; errno = ENOSYS; return NULL; }
