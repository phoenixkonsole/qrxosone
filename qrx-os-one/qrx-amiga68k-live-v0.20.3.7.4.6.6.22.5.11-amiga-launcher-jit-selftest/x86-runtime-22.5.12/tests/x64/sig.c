#define _GNU_SOURCE
#include <signal.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <sys/wait.h>
#include <sys/time.h>
static volatile sig_atomic_t got, chld, alrm;
static sigjmp_buf jb;
static volatile double fpres;
static void h_usr(int s, siginfo_t *si, void *uc) { (void)uc; got = s * 100 + (si->si_signo == s); }
static void h_segv(int s, siginfo_t *si, void *uc) { (void)uc; (void)s; got = (si->si_addr == (void *)0x1234) ? 11 : -11; siglongjmp(jb, 1); }
static void h_fpe(int s) { got = s; siglongjmp(jb, 2); }
static void h_chld(int s) { chld += s == SIGCHLD; }
static void h_alrm(int s) { alrm++; (void)s; }
static void h_stack(int s) { char x; got = (x != 0 || 1) ? 77 : 0; (void)s; }
static int shared = 1;
static void *thr(void *a) { (void)a; sleep(5); return NULL; }
int main(void) {
  struct sigaction sa; memset(&sa, 0, sizeof sa);
  setvbuf(stdout, NULL, _IONBF, 0);
  sa.sa_sigaction = h_usr; sa.sa_flags = SA_SIGINFO; sigaction(SIGUSR1, &sa, NULL);
  raise(SIGUSR1); printf("1 raise+SA_SIGINFO: %d\n", got);
  /* blocked, pending, delivered on unblock */
  sigset_t m, old; sigemptyset(&m); sigaddset(&m, SIGUSR1); sigprocmask(SIG_BLOCK, &m, &old);
  got = 0; kill(getpid(), SIGUSR1); sigset_t pend; sigpending(&pend);
  printf("2 blocked: got=%d pending=%d\n", got, sigismember(&pend, SIGUSR1));
  sigprocmask(SIG_SETMASK, &old, NULL); printf("3 unblocked: got=%d\n", got);
  /* SIGSEGV handler with siglongjmp, si_addr */
  sa.sa_sigaction = h_segv; sa.sa_flags = SA_SIGINFO | SA_NODEFER; sigaction(SIGSEGV, &sa, NULL);
  if (!sigsetjmp(jb, 1)) { *(volatile int *)0x1234 = 5; printf("no fault?\n"); }
  printf("4 segv handler: %d\n", got);
  signal(SIGFPE, h_fpe);
  if (!sigsetjmp(jb, 1)) { volatile int z = 0; volatile int r = 7 / z; (void)r; }
  printf("5 sigfpe: %d\n", got);
  /* sigaltstack */
  stack_t ss; ss.ss_sp = malloc(65536); ss.ss_size = 65536; ss.ss_flags = 0; sigaltstack(&ss, NULL);
  memset(&sa, 0, sizeof sa); sa.sa_handler = h_stack; sa.sa_flags = SA_ONSTACK; sigaction(SIGUSR2, &sa, NULL);
  got = 0; raise(SIGUSR2); printf("6 altstack handler: %d\n", got);
  /* EINTR vs SA_RESTART on a pipe read, from alarm */
  int pp[2]; pipe(pp); char c;
  memset(&sa, 0, sizeof sa); sa.sa_handler = h_alrm; sigaction(SIGALRM, &sa, NULL);
  alarm(1); ssize_t r = read(pp[0], &c, 1); printf("7 read interrupted: r=%zd errno=EINTR:%d alrm=%d\n", r, errno == EINTR, alrm);
  struct itimerval it = { {0, 0}, {0, 200000} }; setitimer(ITIMER_REAL, &it, NULL);
  sigemptyset(&m); sigsuspend(&m); printf("8 sigsuspend woke by itimer: alrm=%d\n", alrm);
  /* fork: separate memory, exit status, kill status, SIGCHLD */
  signal(SIGCHLD, h_chld);
  pid_t pid = fork();
  if (pid == 0) { shared = 99; _exit(42); }
  int st; waitpid(pid, &st, 0);
  printf("9 fork: child exit=%d parent shared=%d chld=%d\n", WEXITSTATUS(st), shared, chld);
  pid = fork(); if (pid == 0) { pause(); _exit(0); }
  usleep(100000); kill(pid, SIGTERM); waitpid(pid, &st, 0);
  printf("10 killed child: signaled=%d sig=%d\n", WIFSIGNALED(st), WTERMSIG(st));
  pid = fork(); if (pid == 0) abort();
  waitpid(pid, &st, 0); printf("11 abort: sig=%d\n", WTERMSIG(st));
  pid = fork(); if (pid == 0) { int q[2]; pipe(q); close(q[0]); write(q[1], "x", 1); _exit(0); }
  waitpid(pid, &st, 0); printf("12 sigpipe default: sig=%d\n", WTERMSIG(st));
  /* parent/child talk over pipes */
  int a[2], b[2]; pipe(a); pipe(b);
  if ((pid = fork()) == 0) { char buf[64]; ssize_t n = read(a[0], buf, sizeof buf); for (ssize_t i = 0; i < n; i++) buf[i] ^= 0x20; write(b[1], buf, n); _exit(0); }
  write(a[1], "ping", 4); char buf[8] = {0}; read(b[0], buf, 4); waitpid(pid, &st, 0);
  printf("13 pipes between processes: %s\n", buf);
  /* a signal to another thread */
  pthread_t t; pthread_create(&t, NULL, thr, NULL);
  memset(&sa, 0, sizeof sa); sa.sa_sigaction = h_usr; sa.sa_flags = SA_SIGINFO; sigaction(SIGUSR1, &sa, NULL);
  got = 0; pthread_kill(t, SIGUSR1); usleep(100000); printf("14 pthread_kill: %d\n", got);
  printf("15 vfork+exec: "); fflush(stdout);
  if ((pid = vfork()) == 0) { execl("/bin/echo", "echo", "from-exec", NULL); _exit(127); }
  waitpid(pid, &st, 0);
  return 0;
}
