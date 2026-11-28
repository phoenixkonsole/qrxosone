/* mmap emulation, see qrx/include/sys/mman.h */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>

struct map { struct map *next; void *addr; size_t len; int fd; off_t off; int writeback; };
static struct map *maps;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
  (void)addr;
  if (!len || (flags & MAP_FIXED)) { errno = EINVAL; return MAP_FAILED; }
  void *p = NULL;
  if (posix_memalign(&p, 4096, len)) { errno = ENOMEM; return MAP_FAILED; }
  memset(p, 0, len);
  struct map *m = calloc(1, sizeof *m);
  if (!m) { free(p); errno = ENOMEM; return MAP_FAILED; }
  m->addr = p; m->len = len; m->fd = -1; m->off = off;
  if (!(flags & MAP_ANONYMOUS)) {
    off_t old = lseek(fd, 0, SEEK_CUR);
    if (lseek(fd, off, SEEK_SET) < 0) { free(p); free(m); return MAP_FAILED; }
    size_t got = 0;
    while (got < len) {
      ssize_t r = read(fd, (char *)p + got, len - got);
      if (r < 0) { int e = errno; lseek(fd, old, SEEK_SET); free(p); free(m); errno = e; return MAP_FAILED; }
      if (!r) break;
      got += (size_t)r;
    }
    lseek(fd, old, SEEK_SET);
    if ((flags & MAP_SHARED) && (prot & PROT_WRITE)) {
      m->fd = dup(fd);
      m->writeback = m->fd >= 0;
    }
  }
  pthread_mutex_lock(&lock);
  m->next = maps; maps = m;
  pthread_mutex_unlock(&lock);
  return p;
}

static int write_back(struct map *m)
{
  if (!m->writeback) return 0;
  off_t old = lseek(m->fd, 0, SEEK_CUR);
  if (lseek(m->fd, m->off, SEEK_SET) < 0) return -1;
  size_t put = 0;
  while (put < m->len) {
    ssize_t r = write(m->fd, (char *)m->addr + put, m->len - put);
    if (r <= 0) { lseek(m->fd, old, SEEK_SET); return -1; }
    put += (size_t)r;
  }
  lseek(m->fd, old, SEEK_SET);
  return 0;
}

int munmap(void *addr, size_t len)
{
  (void)len;
  pthread_mutex_lock(&lock);
  for (struct map **pp = &maps; *pp; pp = &(*pp)->next) {
    struct map *m = *pp;
    if (m->addr == addr) {
      *pp = m->next;
      pthread_mutex_unlock(&lock);
      int r = write_back(m);
      if (m->fd >= 0) close(m->fd);
      free(m->addr); free(m);
      return r;
    }
  }
  pthread_mutex_unlock(&lock);
  errno = EINVAL;
  return -1;
}

int msync(void *addr, size_t len, int flags)
{
  (void)len; (void)flags;
  int r = 0;
  pthread_mutex_lock(&lock);
  for (struct map *m = maps; m; m = m->next)
    if ((char *)addr >= (char *)m->addr && (char *)addr < (char *)m->addr + m->len) { r = write_back(m); break; }
  pthread_mutex_unlock(&lock);
  return r;
}

int mprotect(void *addr, size_t len, int prot) { (void)addr; (void)len; (void)prot; return 0; }
int madvise(void *addr, size_t len, int advice) { (void)addr; (void)len; (void)advice; return 0; }
int posix_madvise(void *addr, size_t len, int advice) { (void)addr; (void)len; (void)advice; return 0; }
