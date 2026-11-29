/* A way around a deadlock in AROS's pthread library (compiler/pthread, AROS 5b5fd4c), for the scanner
 * threads of ARES AV.
 *
 * When a thread ends, AROS runs the TLS destructors while it holds its key semaphore (tls_sem) in
 * shared mode (pthread_create.c, StarterFunc). A destructor that creates a key (pthread_key_create
 * takes tls_sem exclusively) then waits for itself forever. Rust's standard library does exactly that
 * on targets without native TLS (m68k64-unknown-aros): std::sys::thread_local::os::destroy_value
 * calls guard::enable(), which creates its CLEANUP key the first time. So the first scanner thread
 * that had used a Rust thread-local (libclamav_rust: HashMap's RandomState keys) never ended, and
 * neither did ARES AV (AROS waits for all threads at exit).
 *
 * Here: ares_tls_init() creates a pool of keys at start, in the main thread, each with a trampoline
 * destructor. The program is linked with --wrap=pthread_key_create,--wrap=pthread_key_delete: keys
 * are handed out from the pool without touching tls_sem, and the trampoline calls the destructor
 * given for its key. The real fix belongs into AROS (release tls_sem around each destructor call);
 * see tools/aresav/README.md. */
#include <errno.h>
#include <pthread.h>
#include <proto/exec.h>

int __real_pthread_key_create(pthread_key_t *k, void (*d)(void *));
int __real_pthread_key_delete(pthread_key_t k);

#define POOL 24
static pthread_key_t key_of[POOL];
static void (*volatile dtor_of[POOL])(void *);
static volatile int used[POOL];
static int ready;

#define T(n) static void tramp##n(void *v) { void (*d)(void *) = dtor_of[n]; if (d) d(v); }
T(0) T(1) T(2) T(3) T(4) T(5) T(6) T(7) T(8) T(9) T(10) T(11)
T(12) T(13) T(14) T(15) T(16) T(17) T(18) T(19) T(20) T(21) T(22) T(23)
static void (*const tramps[POOL])(void *) = {
    tramp0, tramp1, tramp2, tramp3, tramp4, tramp5, tramp6, tramp7, tramp8, tramp9, tramp10, tramp11,
    tramp12, tramp13, tramp14, tramp15, tramp16, tramp17, tramp18, tramp19, tramp20, tramp21, tramp22, tramp23,
};

void ares_tls_init(void)
{
    if (ready) return;
    for (int i = 0; i < POOL; i++)
        if (__real_pthread_key_create(&key_of[i], tramps[i])) { used[i] = 2; }   /* 2: not available */
    ready = 1;
}

int __wrap_pthread_key_create(pthread_key_t *k, void (*d)(void *))
{
    if (!k) return EINVAL;
    if (ready) {
        /* Forbid: a short critical section that never waits (callable inside a TLS destructor) */
        Forbid();
        for (int i = 0; i < POOL; i++)
            if (!used[i]) {
                used[i] = 1;
                dtor_of[i] = d;
                Permit();
                *k = key_of[i];
                return 0;
            }
        Permit();
    }
    return __real_pthread_key_create(k, d);
}

int __wrap_pthread_key_delete(pthread_key_t k)
{
    for (int i = 0; ready && i < POOL; i++)
        if (key_of[i] == k && used[i] == 1) {
            Forbid();
            dtor_of[i] = 0;
            used[i] = 0;
            Permit();
            return 0;
        }
    return __real_pthread_key_delete(k);
}
