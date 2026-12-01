/* Is malloc of AROS 64's C library safe with several pthreads at once? Four threads allocate,
 * fill, check, reallocate and free blocks of varying size at the same time; a block whose content
 * changed or a crash means the heap is not protected. LibreOffice runs several threads during
 * startup. Build: m68k64-aros-cc -O2 mallocthreads.c -o MallocThreads; prints PASS or FAIL. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define THREADS 4
#define ROUNDS 20000
#define SLOTS 64

static int bad[THREADS];

static void* worker(void* arg)
{
    int t = (int)(long)arg;
    unsigned char* slot[SLOTS] = {0};
    size_t len[SLOTS] = {0};
    unsigned seed = 12345u + t * 7919u;
    for (int r = 0; r < ROUNDS; r++)
    {
        seed = seed * 1103515245u + 12345u;
        int i = (seed >> 8) % SLOTS;
        if (slot[i])
        {
            for (size_t k = 0; k < len[i]; k++)
                if (slot[i][k] != (unsigned char)(t * 31 + i))
                {
                    bad[t]++;
                    break;
                }
            if (seed & 0x10000)
            {
                size_t n = 1 + (seed >> 20) % 2000;
                unsigned char* p = realloc(slot[i], n);
                if (!p) { bad[t]++; continue; }
                if (n > len[i]) memset(p + len[i], t * 31 + i, n - len[i]);
                slot[i] = p; len[i] = n;
                continue;
            }
            free(slot[i]);
            slot[i] = NULL;
        }
        else
        {
            size_t n = 1 + (seed >> 20) % 2000;
            slot[i] = malloc(n);
            if (!slot[i]) { bad[t]++; continue; }
            memset(slot[i], t * 31 + i, n);
            len[i] = n;
        }
    }
    for (int i = 0; i < SLOTS; i++)
        free(slot[i]);
    return NULL;
}

int main(void)
{
    pthread_t th[THREADS];
    int total = 0;
    for (int t = 0; t < THREADS; t++)
        pthread_create(&th[t], NULL, worker, (void*)(long)t);
    for (int t = 0; t < THREADS; t++)
        pthread_join(th[t], NULL);
    for (int t = 0; t < THREADS; t++)
    {
        printf("thread %d: %d bad\n", t, bad[t]);
        total += bad[t];
    }
    printf("%s\n", total ? "FAIL" : "PASS");
    return total ? 1 : 0;
}
