/* QRXMorphOS heap (qrx_mos.c): random allocations and frees, contents and
 * overlaps checked, and at the end the whole heap must be one free block
 * again (every merge happened).   cc -O2 -I. test_heap.c qrx_mos*.c qrx_ppc*.c -lm */
#include "qrx_mos.h"
#ifndef MEMF_CLEAR
#define MEMF_CLEAR 0x10000u
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N 4096

int main(void)
{
    static qrx_mos_t m;
    static uint32_t addr[N], size[N];
    uint32_t seed = 1, total0, largest0, total, largest, k, ops = 300000, failures = 0;
    if (qrx_mos_init(&m, 256u << 20) != QRX_MOS_OK) { puts("init failed"); return 1; }
    total0 = qrx_mos_heap_avail(&m, &largest0);
    for (k = 0; k < ops; k++) {
        uint32_t i, r;
        seed = seed * 1103515245u + 12345u;
        i = (seed >> 8) % N;
        if (addr[i]) {                                   /* check the pattern, free */
            uint32_t j, bad = 0;
            for (j = 0; j < size[i] && j < 64; j++)
                if (m.mem[addr[i] + j] != (uint8_t)(i + j)) bad = 1;
            if (size[i] && m.mem[addr[i] + size[i] - 1] != (uint8_t)(i + size[i] - 1)) bad = 1;
            if (bad) { printf("FAIL contents of block %u at %08x\n", i, addr[i]); failures++; }
            qrx_mos_dealloc(&m, addr[i]);
            addr[i] = 0;
            continue;
        }
        seed = seed * 1103515245u + 12345u;
        r = seed >> 16;
        size[i] = r % 7 == 0 ? r % 200000 : r % 7 == 1 ? 1 + r % 8 : r % 3000;
        addr[i] = (r & 3) == 3 ? qrx_mos_alloc_aligned(&m, size[i], 0, 64u << (r % 4))
                               : qrx_mos_alloc(&m, size[i], (r & 4) ? MEMF_CLEAR : 0);
        if (!addr[i]) { printf("FAIL alloc of %u\n", size[i]); failures++; continue; }
        if ((r & 4) && (r & 3) != 3) {
            uint32_t j;
            for (j = 0; j < size[i]; j++)
                if (m.mem[addr[i] + j]) { printf("FAIL MEMF_CLEAR at %08x\n", addr[i]); failures++; break; }
        }
        {
            uint32_t j;
            for (j = 0; j < size[i]; j++)
                m.mem[addr[i] + j] = (uint8_t)(i + j);
        }
        if (failures > 10) break;
    }
    /* no two live blocks overlap */
    for (k = 0; k < N && failures < 10; k++) {
        uint32_t j;
        if (!addr[k]) continue;
        for (j = k + 1; j < N; j++)
            if (addr[j] && addr[j] < addr[k] + size[k] && addr[k] < addr[j] + size[j]) {
                printf("FAIL blocks %u and %u overlap\n", k, j); failures++; break;
            }
    }
    for (k = 0; k < N; k++)
        if (addr[k]) qrx_mos_dealloc(&m, addr[k]);
    total = qrx_mos_heap_avail(&m, &largest);
    if (total != total0 || largest != largest0) {
        printf("FAIL after freeing everything: %u free (largest %u), at the start %u (%u)\n", total, largest, total0, largest0);
        failures++;
    }
    printf("test_heap: %u operations, %u failure(s)\n", ops, failures);
    return failures != 0;
}
