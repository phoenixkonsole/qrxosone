/* What llama.cpp, ggml and Aura need from QRX OS One 64 beyond AROS 64's C library
 * (libqrxllama.a, linked by cross/m68k64-aros-cc). */
#include <errno.h>
#include <stdlib.h>
#include <stdint.h>
#include <proto/exec.h>
#include <exec/memory.h>

#define QRX_BOARD 0xFFFFFFFF00000000UL
#define QRX_BOARD_MAGIC 0x5152584543363442UL      /* "QRXEC64B" */
static int on_board(void) { return *(volatile uint64_t *)QRX_BOARD == QRX_BOARD_MAGIC; }

/* RAM in bytes for ggml's CPU device and Aura's model check: exec's total and free memory */
unsigned long qrx_mem_total(void) { return (unsigned long)AvailMem(MEMF_ANY | MEMF_TOTAL); }
unsigned long qrx_mem_free(void) { return (unsigned long)AvailMem(MEMF_ANY); }

/* Cores the threads of this program can run on. The board reports its cores at $31C; AROS runs a
 * new task on every core only when the machine spreads tasks ($3C0 reads 1: the default once the
 * kernel has written 2 there, with the global Forbid). Otherwise all threads would share the core
 * that made them, and one thread is fastest. QRX_THREADS overrides (measurements). */
int qrx_usable_cores(void)
{
    static int n;
    const char *e = getenv("QRX_THREADS");
    if (e && atoi(e) > 0) return atoi(e);
    if (n) return n;
    n = 1;
    if (on_board()) {
        uint32_t cores = *(volatile uint32_t *)(QRX_BOARD + 0x31C);
        uint32_t spread = *(volatile uint32_t *)(QRX_BOARD + 0x3C0);
        if (spread == 1 && cores > 1 && cores <= 64) n = (int)cores;
    }
    return n;
}

/* microseconds of the board's monotonic clock ($300): one memory read, and finer than AROS's own
 * time (50 Hz); 0 off the board */
uint64_t qrx_now_us(void) { return on_board() ? *(volatile uint64_t *)(QRX_BOARD + 0x300) : 0; }

/* libqrxaroscompat's dlopen looks for modules linked into the program in this table (weak there);
 * collect-aros refuses a weak symbol nobody defines. llama.cpp links no modules: an empty table. */
struct qrx_static_symbol { const char *module; const char *symbol; void *address; };
const struct qrx_static_symbol qrx_static_symbols[] = { { 0, 0, 0 } };
