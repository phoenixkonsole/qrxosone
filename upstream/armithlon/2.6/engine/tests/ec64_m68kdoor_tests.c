/* Board service 19 (the 68k door of QRXOS3): a 32-bit 68k program in a window of the EC64's RAM
 * runs on the host until it jumps into QRXOS3's magic window, and its registers come back. */
#include "qrx68100ec64.h"
#include "qrx_ec64_m68kdoor.h"
#include "qrx_m68k_door.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void wr32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

int main(void)
{
    const uint64_t ram_size = 4u << 20, win = 1u << 20, win_size = 1u << 20;
    uint8_t *ram = calloc(1, ram_size), *q = ram + 0x1000, *w = ram + win;
    /* at 0x400 of the window: moveq #5,d0; move.l #$12345678,d1; mulu.l #3,d2:d1 (64-bit);
     * lea 8(a7),a0; jmp $F0010006 (a library vector of QRXMorphOS' magic window) */
    static const uint8_t code[] = { 0x70, 0x05, 0x22, 0x3C, 0x12, 0x34, 0x56, 0x78, 0x4C, 0x3C, 0x14, 0x02,
                                    0x00, 0x00, 0x00, 0x03, 0x41, 0xEF, 0x00, 0x08, 0x4E, 0xF9, 0xF0, 0x01, 0x00, 0x06 };
    assert(ram);
    memcpy(w + 0x400, code, sizeof code);
    wr32(q + QRX_M68KD_SERVICE, QRX_M68K_DOOR_SERVICE);
    wr32(q + QRX_M68KD_OP, QRX_M68K_DOOR_OP_RUN);
    wr32(q + QRX_M68KD_MEM, 0);
    wr32(q + QRX_M68KD_MEM + 4, (uint32_t)win);
    wr32(q + QRX_M68KD_MEMSIZE, (uint32_t)win_size);
    wr32(q + QRX_M68KD_MAX, 1000);
    wr32(q + QRX_M68KD_PC, 0x400);
    wr32(q + QRX_M68KD_A + 7 * 4, 0x8000);
    qrx_ec64_m68kdoor_call(ram, ram_size, q);
    assert(rd32(q + QRX_M68KD_STATUS) == QEC64_BUS_FAULT);
    assert(rd32(q + QRX_M68KD_FAULT) == 0xF0010006u);
    assert(rd32(q + QRX_M68KD_FAULTPC) == 0xF0010006u);
    assert(rd32(q + QRX_M68KD_D + 0) == 5);
    assert(rd32(q + QRX_M68KD_D + 4) == (uint32_t)(0x12345678ull * 3));
    assert(rd32(q + QRX_M68KD_D + 8) == (uint32_t)((0x12345678ull * 3) >> 32));
    assert(rd32(q + QRX_M68KD_A + 0) == 0x8008);
    /* five instructions, and the fetch at the vector, which the interpreter counts as one */
    assert(rd32(q + QRX_M68KD_EXECUTED) == 6);
    /* memory outside RAM is refused */
    wr32(q + QRX_M68KD_MEM + 4, (uint32_t)(ram_size - 4096));
    qrx_ec64_m68kdoor_call(ram, ram_size, q);
    assert(rd32(q + QRX_M68KD_STATUS) == 0xFFFFFFFFu);
    puts("68k door: all checks passed");
    free(ram);
    return 0;
}
