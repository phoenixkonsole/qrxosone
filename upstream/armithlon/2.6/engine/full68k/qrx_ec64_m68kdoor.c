/* QRX OS One 64: the 68k code of QRXOS3 (classic AmigaOS programs) runs on the host (board
 * service 19).
 *
 * The guest's QRXOS3 hands its 68k registers over in a request block (tools/qrxppc/qrx_m68k_door.h);
 * the host runs the 68100EC64 interpreter in its 32-bit mode (the 68040's integer instructions),
 * the same code the guest would run, natively on the program's 32-bit memory in the EC64's RAM,
 * and gives the registers back when the program needs the guest. Each call has its own core
 * state, so the cores of the EC64 can use the door at the same time.
 * QRX_EC64_M68KDOOR=0 turns it off (the guest then interprets as before). */
#include "qrx68100ec64.h"
#include <time.h>
#include "qrx_ec64_m68kdoor.h"
#include "qrx_m68k_door.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static inline uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline void wr32(uint8_t *p, uint32_t x) { uint32_t v = __builtin_bswap32(x); memcpy(p, &v, 4); }

static _Atomic uint64_t door_calls, door_insns;

bool qrx_ec64_m68kdoor_available(void)
{
    const char *e = getenv("QRX_EC64_M68KDOOR");
    return !(e && !strcmp(e, "0"));
}

void qrx_ec64_m68kdoor_stats(uint64_t *calls, uint64_t *insns)
{
    *calls = door_calls;
    *insns = door_insns;
}

/* the guest's beam time at the call, and the host's clock then: the beam moves on with the host's */
static __thread uint64_t door_beam_t, door_beam_host;
static uint64_t host_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}
static uint64_t door_beam(qec64_cpu *c)
{
    (void)c;
    return door_beam_t + (host_us() - door_beam_host);
}

void qrx_ec64_m68kdoor_call(uint8_t *ram, uint64_t ram_size, uint8_t *q)
{
    qec64_cpu c;
    uint64_t base = (uint64_t)rd32(q + QRX_M68KD_MEM) << 32 | rd32(q + QRX_M68KD_MEM + 4);
    uint32_t size = rd32(q + QRX_M68KD_MEMSIZE), i;
    enum qec64_status st;
    wr32(q + QRX_M68KD_STATUS, 0xFFFFFFFFu);
    if (rd32(q + QRX_M68KD_OP) != QRX_M68K_DOOR_OP_RUN || !size || base >= ram_size || ram_size - base < size)
        return;
    qec64_init(&c, ram + base, size, 0);
    c.m64 = false;                       /* 32-bit addresses: the program's memory starts at 0 */
    for (i = 0; i < 8; i++) {
        c.d[i] = rd32(q + QRX_M68KD_D + 4 * i);
        c.a[i] = rd32(q + QRX_M68KD_A + 4 * i);
    }
    c.pc = rd32(q + QRX_M68KD_PC);
    c.ccr = (uint8_t)rd32(q + QRX_M68KD_CCR);
    c.amiga_chips = rd32(q + QRX_M68KD_CHIPS) == 1;   /* blitter, palette and beam (QRXOS3) */
    if (c.amiga_chips) {
        door_beam_t = (uint64_t)rd32(q + QRX_M68KD_BEAMT) << 32 | rd32(q + QRX_M68KD_BEAMT + 4);
        door_beam_host = host_us();
        c.amiga_clock = door_beam;
    }
    if (rd32(q + QRX_M68KD_FPU) == 1) {          /* the 68881 of QRXOS3 (newer guests) */
        c.fpu68881 = true;
        for (i = 0; i < 8; i++) {
            uint64_t b = (uint64_t)rd32(q + QRX_M68KD_FP + 8 * i) << 32 | rd32(q + QRX_M68KD_FP + 8 * i + 4);
            memcpy(&c.fp[i], &b, 8);
        }
        c.fpcr = rd32(q + QRX_M68KD_FPCR);
        c.fpsr = rd32(q + QRX_M68KD_FPSR);
        c.fpiar = rd32(q + QRX_M68KD_FPIAR);
    }
    if (rd32(q + QRX_M68KD_AMMX) == 1) {          /* the 68080's AMMX (Vampire programs) */
        c.ac68080 = true;
        for (i = 0; i < 8; i++) {
            c.dhi[i] = rd32(q + QRX_M68KD_DHI + 4 * i);
            c.b[i] = rd32(q + QRX_M68KD_B + 4 * i);
        }
        for (i = 0; i < 24; i++)
            c.e[i] = (uint64_t)rd32(q + QRX_M68KD_E + 8 * i) << 32 | rd32(q + QRX_M68KD_E + 8 * i + 4);
    }
    c.open_bus = rd32(q + QRX_M68KD_OPENBUS) == QRX_M68KD_OPENBUS_ON;   /* unmapped reads give 0 */
    st = qec64_run(&c, rd32(q + QRX_M68KD_MAX));
    if (c.open_bus) {
        wr32(q + QRX_M68KD_OBREADS, (uint32_t)(c.open_bus_reads > 0xFFFFFFFFu ? 0xFFFFFFFFu : c.open_bus_reads));
        wr32(q + QRX_M68KD_OBFIRST, (uint32_t)c.open_bus_first);
    }
    if (c.ac68080) {
        for (i = 0; i < 8; i++) {
            wr32(q + QRX_M68KD_DHI + 4 * i, c.dhi[i]);
            wr32(q + QRX_M68KD_B + 4 * i, c.b[i]);
        }
        for (i = 0; i < 24; i++) {
            wr32(q + QRX_M68KD_E + 8 * i, (uint32_t)(c.e[i] >> 32));
            wr32(q + QRX_M68KD_E + 8 * i + 4, (uint32_t)c.e[i]);
        }
    }
    if (c.fpu68881) {
        for (i = 0; i < 8; i++) {
            uint64_t b;
            memcpy(&b, &c.fp[i], 8);
            wr32(q + QRX_M68KD_FP + 8 * i, (uint32_t)(b >> 32));
            wr32(q + QRX_M68KD_FP + 8 * i + 4, (uint32_t)b);
        }
        wr32(q + QRX_M68KD_FPCR, c.fpcr);
        wr32(q + QRX_M68KD_FPSR, c.fpsr);
        wr32(q + QRX_M68KD_FPIAR, c.fpiar);
    }
    for (i = 0; i < 8; i++) {
        wr32(q + QRX_M68KD_D + 4 * i, (uint32_t)c.d[i]);
        wr32(q + QRX_M68KD_A + 4 * i, (uint32_t)c.a[i]);
    }
    wr32(q + QRX_M68KD_PC, (uint32_t)c.pc);
    wr32(q + QRX_M68KD_CCR, c.ccr);
    wr32(q + QRX_M68KD_EXECUTED, (uint32_t)c.instructions);
    wr32(q + QRX_M68KD_FAULT, (uint32_t)c.fault_addr);
    wr32(q + QRX_M68KD_FAULTPC, (uint32_t)c.fault_pc);
    wr32(q + QRX_M68KD_TRAPNO, c.trap_number);
    door_calls++;
    door_insns += c.instructions;
    wr32(q + QRX_M68KD_STATUS, (uint32_t)st);
}
