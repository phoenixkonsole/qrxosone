/*
 * QRXOS3 - classic AmigaOS 3.x 68k programs in QRX OS One 64 (see qrx_os3.h, docs/QRXOS3.md).
 */
#include "qrx_os3.h"
#include "qrx68100ec64.h"
#include "qrx_m68k_door.h"
#include "qrx_amiga_chips.h"
#include "qrx_os3_math.h"

#ifdef __AROS__
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dosextens.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <strings.h>
#include <time.h>

/* HUNK block types (dos/doshunks.h) */
#define HUNK_UNIT 0x3E7u
#define HUNK_NAME 0x3E8u
#define HUNK_CODE 0x3E9u
#define HUNK_DATA 0x3EAu
#define HUNK_BSS 0x3EBu
#define HUNK_RELOC32 0x3ECu
#define HUNK_RELOC16 0x3EDu
#define HUNK_RELOC8 0x3EEu
#define HUNK_EXT 0x3EFu
#define HUNK_SYMBOL 0x3F0u
#define HUNK_DEBUG 0x3F1u
#define HUNK_END 0x3F2u
#define HUNK_HEADER 0x3F3u
#define HUNK_OVERLAY 0x3F5u
#define HUNK_BREAK 0x3F6u
#define HUNK_DREL32 0x3F7u
#define HUNK_RELOC32SHORT 0x3FCu
#define HUNK_RELRELOC32 0x3FDu

#define MAX_HUNKS 256u

typedef struct {
    qec64_cpu cpu;
    uint64_t insns;
    /* Supervisor() and traps on the one stack: the frames they built, and in the core's USP (MOVE USP)
     * the stack the RTE at that frame returns to (ixemul's longjmp sets USP there and RTEs) */
    uint32_t super_frame[8];
    unsigned super_n;
    unsigned hle_streak;        /* library calls returned one after another (run68) */
    uint32_t ctl[13];   /* MOVEC: SFC, DFC, CACR, CAAR, MSP (ISP is A7 here), and with the 68080 (a 68040
                         * for MOVEC) TC, ITT0, ITT1, DTT0, DTT1, MMUSR, URP, SRP */
    /* the 68080's AMMX registers of each task slot (the PPC state has no room for them): the core
     * holds those of ammx_cur; run68 swaps when another task runs */
    struct { uint32_t dhi[8], b[8]; uint64_t e[24]; uint32_t process; } ammx[QRX_MOS_MAX_TASKS];
    int ammx_cur;
    /* the chip registers (CIA, custom, SAGA): RAM the heap keeps free, see chipset_tick */
    int chipset;
    uint64_t chip_t0, chip_last, present_us;
    uint64_t start_us;          /* when the program started (--seconds) */
    /* AddIntServer(INTB_VERTB): the program's vertical blank servers, run 50 times a second */
    uint32_t vbl[16];
    unsigned nvbl;
    uint32_t vec6c_sys, l3stub;  /* the level 3 autovector as the system left it; the stub that calls a program's own */
    uint32_t vec68_sys;          /* the level 2 one (CIA-A: the keyboard) */
    uint64_t key_last;           /* when the keyboard last sent a key */
    uint64_t vertb_last;         /* when VERTB was last raised in INTREQR */
    uint8_t mouse_x, mouse_y;    /* JOY0DAT's counters (the mouse in port 1) */
    unsigned buttons_last;       /* the mouse buttons as input.device's handlers last heard */
    uint32_t tod_last[2], tod_off[2];   /* the CIAs' TOD counters as last written here; a program's own setting */
    int tod_set[2];
    uint32_t intvec[16];       /* SetIntVector's handlers (the audio ones run: qrx_os3_audio_irq) */
    int in_vbl;
    uint64_t vbl_last;
    uint64_t cia_next[2][2];   /* when the CIA timers (A, B of CIA-A, CIA-B) fire next, in us */
    uint8_t cia_mark[2][2][2]; /* a stopped one-shot timer's latch bytes as left (lo, hi), see cia_run */
    uint8_t cia_marked[2][2];
} os3_t;

/* QRX_OS3_BREAK=off[,off...] (hex, from the program's first hunk; "=addr" an absolute address, for
 * the code of a library, armed again when the library is loaded over it): a debugging aid; at each such
 * place the registers and the top of the stack go into the log, and the program goes on */
static uint32_t os3_hunk0;
#define OS3_BP_TRAP 0xEFFFFF00u
#define OS3_BP_MAX 8
static uint32_t os3_bp[OS3_BP_MAX], os3_bp_n = (uint32_t)-1, os3_bp_hits[OS3_BP_MAX];
static uint8_t os3_bp_code[OS3_BP_MAX][6];
static int os3_bp_armed[OS3_BP_MAX];
static int os3_bp_abs[OS3_BP_MAX];   /* "=addr": an absolute address (code of a library) */

static uint32_t os3_bp_addr(uint32_t k)
{
    return os3_bp_abs[k] ? os3_bp[k] : os3_hunk0 + os3_bp[k];
}

static void os3_bp_arm(qrx_mos_t *m, uint32_t pc)
{
    uint32_t k;
    if (os3_bp_n == (uint32_t)-1) {
        const char *e = getenv("QRX_OS3_BREAK");
        os3_bp_n = 0;
        while (e && *e && os3_bp_n < OS3_BP_MAX) {
            char *end;
            os3_bp_abs[os3_bp_n] = *e == '=';
            if (*e == '=')
                e++;
            os3_bp[os3_bp_n++] = (uint32_t)strtoul(e, &end, 16);
            e = *end ? end + 1 : end;
        }
    }
    if (!os3_hunk0)
        return;
    for (k = 0; k < os3_bp_n; k++) {
        uint32_t a = os3_bp_addr(k), i;
        /* a library's code loaded over the patch later: arm again on the code now there */
        if (os3_bp_armed[k] && os3_bp_abs[k] && (qrx_mos_rd16(m, a) != 0x4EF9u ||
                                                 qrx_mos_rd32(m, a + 2u) != OS3_BP_TRAP + 2u * k))
            os3_bp_armed[k] = 0;
        if (os3_bp_armed[k] || (pc >= a && pc < a + 6u) || os3_bp_hits[k] >= 20u)
            continue;
        for (i = 0; i < 6; i++)
            os3_bp_code[k][i] = qrx_mos_rd8(m, a + i);
        qrx_mos_wr16(m, a, 0x4EF9u);                     /* jmp OS3_BP_TRAP+k.l */
        qrx_mos_wr32(m, a + 2u, OS3_BP_TRAP + 2u * k);
        os3_bp_armed[k] = 1;
        if (os3_bp_abs[k] && m->trace)
            qrx_mos_log(m, "break =%x armed (code %02x%02x%02x%02x)", a, os3_bp_code[k][0], os3_bp_code[k][1],
                        os3_bp_code[k][2], os3_bp_code[k][3]);
    }
}

/* 1 when the fault was one of the breakpoints: then the program goes on there */
static int os3_bp_hit(qrx_mos_t *m, qec64_cpu *c)
{
    uint32_t k = ((uint32_t)c->fault_addr - OS3_BP_TRAP) / 2u, a, i;
    if ((uint32_t)c->fault_addr < OS3_BP_TRAP || k >= os3_bp_n || !os3_bp_armed[k])
        return 0;
    a = os3_bp_addr(k);
    for (i = 0; i < 6; i++)
        qrx_mos_wr8(m, a + i, os3_bp_code[k][i]);
    os3_bp_armed[k] = 0;
    os3_bp_hits[k]++;
    qrx_mos_log(m, "break +%x (task %d): d0-7 %08x %08x %08x %08x %08x %08x %08x %08x", os3_bp[k], m->cur,
                (uint32_t)c->d[0], (uint32_t)c->d[1], (uint32_t)c->d[2], (uint32_t)c->d[3], (uint32_t)c->d[4],
                (uint32_t)c->d[5], (uint32_t)c->d[6], (uint32_t)c->d[7]);
    qrx_mos_log(m, "break +%x: a0-7 %08x %08x %08x %08x %08x %08x %08x %08x; sp %08x %08x %08x %08x", os3_bp[k],
                (uint32_t)c->a[0], (uint32_t)c->a[1], (uint32_t)c->a[2], (uint32_t)c->a[3], (uint32_t)c->a[4],
                (uint32_t)c->a[5], (uint32_t)c->a[6], (uint32_t)c->a[7], qrx_mos_rd32(m, (uint32_t)c->a[7]),
                qrx_mos_rd32(m, (uint32_t)c->a[7] + 4u), qrx_mos_rd32(m, (uint32_t)c->a[7] + 8u),
                qrx_mos_rd32(m, (uint32_t)c->a[7] + 12u));
    {   /* deeper: the callers' return addresses and arguments */
        char t[16 * 9 + 1];
        for (i = 0; i < 16; i++)
            snprintf(t + 9 * i, 10, "%08x ", qrx_mos_rd32(m, (uint32_t)c->a[7] + 16u + 4u * i));
        qrx_mos_log(m, "break +%x: sp+16 %s", os3_bp[k], t);
    }
    c->pc = a;
    return 1;
}

static char os3_lastlib[160];   /* the last OpenLibrary that failed, for the message of a call through it */

/* OpenLibrary("mui/NList.mcc") and the like: programs check that a MUI class is installed before
 * they create its objects. The objects come from Zune (MUI_NewObject on the host), so when Zune
 * has the class (SYS:Classes/Zune) the program gets a small 68k library with that class's version
 * and revision: Open gives the base, every other vector (MCC_Query too) returns 0. */
static uint32_t mcc_probe(qrx_mos_t *m, const char *name, uint32_t version)
{
#ifdef __AROS__
    static struct { qrx_mos_t *m; char file[64]; uint32_t base; } probes[32];
    const char *file = strrchr(name, '/') ? strrchr(name, '/') + 1 :
                       strrchr(name, ':') ? strrchr(name, ':') + 1 : name;
    size_t n = strlen(file);
    char zune[96];
    struct Library *l;
    uint32_t base, code, k;
    UWORD ver, rev;
    if (n < 5 || n >= 64 || (strcasecmp(file + n - 4, ".mcc") && strcasecmp(file + n - 4, ".mui")))
        return 0;
    for (k = 0; k < 32; k++)
        if (probes[k].m == m && !strcmp(probes[k].file, file))
            return qrx_mos_rd16(m, probes[k].base + 20u) >= version ? probes[k].base : 0;
    snprintf(zune, sizeof(zune), "Zune/%s", file);
    l = OpenLibrary((CONST_STRPTR)zune, 0);
    if (!l)
        return 0;
    ver = l->lib_Version;
    rev = l->lib_Revision;
    CloseLibrary(l);
    /* 8 vectors (Open, Close, Expunge, Reserved, MCC_Query...), a 34-byte base, the name, code */
    base = qrx_mos_perm(m, 48u + 34u + 64u + 8u, 4);
    if (!base)
        return 0;
    base += 48u;
    code = base + 34u + 64u;
    qrx_mos_wr32(m, code, 0x200E4E75u);          /* move.l a6,d0; rts */
    qrx_mos_wr32(m, code + 4u, 0x70004E75u);     /* moveq #0,d0; rts */
    for (k = 1; k <= 8; k++) {
        qrx_mos_wr16(m, base - 6u * k, 0x4EF9u);
        qrx_mos_wr32(m, base - 6u * k + 2u, k == 1 ? code : code + 4u);
    }
    for (k = 0; k < n; k++)
        qrx_mos_wr8(m, base + 34u + k, (uint8_t)file[k]);
    qrx_mos_wr8(m, base + 8u, 9);                /* NT_LIBRARY */
    qrx_mos_wr32(m, base + 10u, base + 34u);     /* ln_Name */
    qrx_mos_wr16(m, base + 16u, 48u);            /* lib_NegSize */
    qrx_mos_wr16(m, base + 18u, 34u);            /* lib_PosSize */
    qrx_mos_wr16(m, base + 20u, ver);
    qrx_mos_wr16(m, base + 22u, rev);
    qrx_mos_wr16(m, base + 32u, 1);              /* lib_OpenCnt */
    for (k = 0; k < 32; k++)
        if (!probes[k].m) {
            probes[k].m = m;
            snprintf(probes[k].file, sizeof(probes[k].file), "%s", file);
            probes[k].base = base;
            break;
        }
    return ver >= version ? base : 0;
#else
    (void)m; (void)name; (void)version;
    return 0;
#endif
}

/* ---- the chip registers of a (Vampire) Amiga
 * $BF0000-$DFFFFF stays out of the heap, so that programs that touch the chips directly write
 * into memory of their own and read sensible values back: CIA-A's port A ($BFE001) with the
 * mouse and fire buttons up, POTGOR ($DFF016) with the right button up, the beam position
 * (VPOSR/VHPOSR, $DFF004) and SAGA's 80 MHz clock counter ($DE0008) running with the host's
 * clock; and the frame buffer address SAGA takes at $DFF1EC (with its mode at $DFF1F4) shown
 * on the program's screen 50 times a second (qrx_mos_gui_saga). */
#define CHIP_LO 0x00BF0000u
#define CHIP_HI 0x00E00000u
static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}
/* the chips' beam time for VPOSR/VHPOSR reads (the CPU is the first member of os3_t) */
static uint64_t beam_clock(qec64_cpu *c)
{
    return now_us() - ((os3_t *)(void *)c)->chip_t0;
}
static void chipset_init(qrx_mos_t *m, os3_t *o)
{
    if (m->mem_size < CHIP_HI || getenv("QRX_OS3_NOCHIPS") ||
        qrx_mos_alloc_abs(m, CHIP_LO, CHIP_HI - CHIP_LO) != CHIP_LO)
        return;
    o->chipset = 1;
    o->cpu.amiga_chips = !getenv("QRX_OS3_NOBLITTER");   /* blitter, AGA palette, beam: qrx_amiga_chips.h */
    /* unmapped addresses read 0 as on an Amiga, where a stray pointer read gives garbage, not a
     * crash (EFFECT's Nix Miz Mee #14/#15 compare argv strings from registers their loader left) */
    o->cpu.open_bus = !getenv("QRX_OS3_NOOPENBUS");
    o->cpu.amiga_clock = beam_clock;
    qrx_mos_wr8(m, 0xBFE001u, 0xFFu);       /* CIA-A PRA: /FIR1 /FIR0 up, no disk change */
    qrx_mos_wr8(m, QRX_AMIGA_CIAA_PINS, 0xFFu);     /* its pins and last write (qrx_amiga_ciaa_port) */
    qrx_mos_wr8(m, QRX_AMIGA_CIAA_LATCH, 0xFFu);
    qrx_mos_wr16(m, 0xDFF016u, 0xFF00u);    /* POTGOR: right buttons up */
    qrx_mos_wr16(m, 0xDFD400u, 0x03F0u);    /* DMACON as the writes leave it, from the system's: DMAEN, bitplanes, copper, blitter, sprites (qrx_amiga_chips.h) */
    qrx_mos_wr16(m, 0xDFF01Cu, qrx_os3_intena());   /* INTENAR as the system leaves it (qrx_os3_audio.c) */
    qrx_mos_wr16(m, 0xDFF07Cu, 0x00F8u);    /* DENISEID: Lisa, the AGA display chip (programs check it for AGA) */
    if (o->cpu.ac68080)                     /* VAMPIRE VERSION: a V4 Standalone (Arne, Maggie), x12 */
        qrx_mos_wr16(m, 0xDFF3FCu, 0x050Cu);
    o->chip_t0 = now_us();
    {
        /* the interrupt autovectors (levels 1-7) the system leaves: an RTE, so that a program's
         * own handler that ends by jumping to the old one returns from its interrupt (Maldita
         * Castilla's keyboard handler: jmp old level 2 vector) */
        uint32_t rte = qrx_mos_perm(m, 4, 4), v;
        if (rte) {
            qrx_mos_wr16(m, rte, 0x4E73u);
            for (v = 0x64u; v <= 0x7Cu; v += 4u)
                if (!qrx_mos_rd32(m, v))
                    qrx_mos_wr32(m, v, rte);
        }
    }
    o->vec6c_sys = qrx_mos_rd32(m, 0x6Cu);
    o->vec68_sys = qrx_mos_rd32(m, 0x68u);
    o->l3stub = qrx_mos_perm(m, 32, 4);
}
/* one interrupt server (struct Interrupt) as exec calls it: A1 is_Data, A5 is_Code, A6 SysBase */
static void call_server_d1(qrx_mos_t *m, uint32_t is, uint32_t d1)
{
    os3_t *o = (os3_t *)m->cpu68;
    uint32_t regs[15] = { 0 };
    regs[1] = d1;
    regs[8] = 0xDFF000u;
    regs[9] = qrx_mos_rd32(m, is + 14u);
    regs[13] = qrx_mos_rd32(m, is + 18u);
    regs[14] = m->sysbase;
    if (d1 && o->chipset)                   /* INTREQR as the handler reads it: its request set */
        qrx_mos_wr16(m, 0xDFF01Eu, (uint16_t)(qrx_mos_rd16(m, 0xDFF01Eu) | d1));
    if (regs[13])
        qrx_mos_call_68k(m, regs[13], regs);
    if (o->chipset)
        qrx_os3_audio_regs(m);              /* what the handler did to the audio DMA */
}
static void call_server(qrx_mos_t *m, uint32_t is)
{
    call_server_d1(m, is, 0);
}

/* The CIA timers with an interrupt (ciaa/ciab.resource AddICRVector): each fires every latch
 * E-clock ticks (709379 Hz, PAL) once its control register's START bit is set; a one-shot timer
 * (RUNMODE) clears START when it fires. The registers are in the chip area: CIA-A at the odd
 * addresses from $BFE001, CIA-B at the even ones from $BFD000, 256 bytes apart. */
unsigned long qrx_os3_cia_calls;   /* (QRX_OS3_AUDIODEBUG) */
static void cia_run(qrx_mos_t *m, os3_t *o, uint64_t t)
{
    unsigned c, k, n;
    for (c = 0; c < 2; c++)
        for (k = 0; k < 2; k++) {
            uint32_t base = c ? 0xBFD000u : 0xBFE001u, cr = base + (k ? 0xF00u : 0xE00u);
            uint32_t is = m->cia_vec[c][k], latch, period;
            uint8_t crv = qrx_mos_rd8(m, cr);
            uint32_t lo_a = base + (k ? 0x600u : 0x400u), hi_a = base + (k ? 0x700u : 0x500u);
            if (is && (m->cia_able[c] & (1u << k)) && !(crv & 1u) && (crv & 8u) && o->cia_marked[c][k] &&
                (qrx_mos_rd8(m, lo_a) != o->cia_mark[c][k][0] || qrx_mos_rd8(m, hi_a) != o->cia_mark[c][k][1])) {
                /* the 8520: in one-shot mode a write to the latch starts the stopped timer (P61 restarts
                 * its timer so). The latch bytes were left marked when the timer stopped: changed now. */
                qrx_mos_wr8(m, cr, (uint8_t)(crv | 1u));
                crv |= 1u;
                o->cia_marked[c][k] = 0;
                o->cia_next[c][k] = 0;
            }
            if (!is || !(m->cia_able[c] & (1u << k)) || !(crv & 1u)) {
                o->cia_next[c][k] = 0;
                continue;
            }
            latch = (uint32_t)qrx_mos_rd8(m, base + (k ? 0x600u : 0x400u)) |
                    (uint32_t)qrx_mos_rd8(m, base + (k ? 0x700u : 0x500u)) << 8;
            period = (uint32_t)((uint64_t)(latch ? latch : 65536u) * 1000000u / 709379u);
            if (period < 100u)
                period = 100u;
            if (!o->cia_next[c][k]) {
                o->cia_next[c][k] = t + period;
                continue;
            }
            /* the program's slices are long: every tick that fell due since runs now (music keeps
             * its tempo), up to a second's worth */
            if (t > o->cia_next[c][k] + 1000000u)
                o->cia_next[c][k] = t - 1000000u;
            for (n = 0; t >= o->cia_next[c][k] && n < 256 && !m->exited; n++) {
                int oneshot = (qrx_mos_rd8(m, cr) & 8u) != 0;
                o->cia_next[c][k] += period;
                qrx_os3_cia_calls++;
                /* a one-shot timer stops when it runs out, before its handler (which may start it
                 * again: P61 alternates its tempo and its DMA wait so) */
                if (oneshot) {
                    uint8_t lo = qrx_mos_rd8(m, lo_a), hi = qrx_mos_rd8(m, hi_a);
                    qrx_mos_wr8(m, cr, (uint8_t)(qrx_mos_rd8(m, cr) & ~1u));
                    /* mark the latch bytes, to see the handler (or anyone) write them */
                    o->cia_mark[c][k][0] = (uint8_t)~lo;
                    o->cia_mark[c][k][1] = (uint8_t)~hi;
                    o->cia_marked[c][k] = 1;
                    qrx_mos_wr8(m, lo_a, (uint8_t)~lo);
                    qrx_mos_wr8(m, hi_a, (uint8_t)~hi);
                }
                /* the ICR reads what happened (IR and the timer's bit), as handlers check it */
                qrx_mos_wr8(m, base + 0xD00u, (uint8_t)(0x80u | (1u << k)));
                call_server(m, is);
                if (oneshot) {
                    uint8_t now_cr = qrx_mos_rd8(m, cr);
                    if (o->cia_marked[c][k] && (qrx_mos_rd8(m, lo_a) != o->cia_mark[c][k][0] ||
                                                qrx_mos_rd8(m, hi_a) != o->cia_mark[c][k][1])) {
                        now_cr |= 1u;                 /* the handler wrote the latch: started again */
                        qrx_mos_wr8(m, cr, now_cr);
                    }
                    if (now_cr & 1u)
                        o->cia_marked[c][k] = 0;
                    if (now_cr & 1u) {                /* started again: from now, with its new latch */
                        uint32_t l2 = (uint32_t)qrx_mos_rd8(m, base + (k ? 0x600u : 0x400u)) |
                                      (uint32_t)qrx_mos_rd8(m, base + (k ? 0x700u : 0x500u)) << 8;
                        uint32_t p2 = (uint32_t)((uint64_t)(l2 ? l2 : 65536u) * 1000000u / 709379u);
                        o->cia_next[c][k] = o->cia_next[c][k] - period + (p2 < 100u ? 100u : p2);
                        period = p2 < 100u ? 100u : p2;
                    } else {
                        o->cia_next[c][k] = 0;
                        break;
                    }
                }
            }
        }
}

/* the vertical blank servers (struct Interrupt: is_Data 14, is_Code 18), called as exec does:
 * A0 the custom chips, A1 is_Data, A5 is_Code, A6 SysBase. Between two slices of the running
 * task, on its stack, never nested; the AMMX registers are the task's again afterwards. */
uint32_t qrx_os3_seconds;
/* --seconds: the program's time is up */
/* the --seconds limit is reached (for HLE calls that wait for the user) */
static int os3_time_over(qrx_mos_t *m)
{
    os3_t *o = (os3_t *)m->cpu68;
    return qrx_os3_seconds && o && now_us() - o->start_us >= (uint64_t)qrx_os3_seconds * 1000000u;
}

static int time_up(qrx_mos_t *m, os3_t *o)
{
    if (!qrx_os3_seconds || m->exited)
        return 0;
    if (now_us() - o->start_us < (uint64_t)qrx_os3_seconds * 1000000u)
        return 0;
    if (m->trace || getenv("QRX_OS3_FAULTDUMP"))
    {
        uint32_t pc = (uint32_t)m->ppc.cpu.pc, i;
        char hex[3 * 128 + 1];
        qrx_mos_log(m, "time limit at 68k pc 0x%08x", pc);
        if (pc >= QRX_MOS_MAGIC_BASE) {   /* blocked in an HLE call: the caller's code and registers */
            uint32_t sp = (uint32_t)m->ppc.cpu.gpr[QRX_M68_A(7)];
            qrx_mos_log(m, "time limit: in an HLE call, D0 %08x D1 %08x A0 %08x A1 %08x A6 %08x, "
                        "return to 0x%08x, stack 0x%08x", (uint32_t)m->ppc.cpu.gpr[QRX_M68_D(0)],
                        (uint32_t)m->ppc.cpu.gpr[QRX_M68_D(1)], (uint32_t)m->ppc.cpu.gpr[QRX_M68_A(0)],
                        (uint32_t)m->ppc.cpu.gpr[QRX_M68_A(1)], (uint32_t)m->ppc.cpu.gpr[QRX_M68_A(6)],
                        (uint32_t)m->ppc.cpu.lr, sp);
            pc = (uint32_t)m->ppc.cpu.lr;
        }
        for (i = 0; getenv("QRX_OS3_FAULTDUMP") && i < 128; i++)
            snprintf(hex + 3 * i, 4, "%02x ", qrx_mos_rd8(m, pc - 64u + i));
        if (getenv("QRX_OS3_FAULTDUMP"))
            qrx_mos_log(m, "time limit: code at 0x%08x: %s", pc - 64u, hex);
    }
    qrx_mos_stop(m, "time limit (--seconds %u)", qrx_os3_seconds);
    return 1;
}

/* a program's own handler in the vector table at VBR + off, as the CPU calls it: move.w #off,-(sp);
 * pea ret(pc); move.w #$2300,-(sp); jmp handler; ret: rts (its RTE takes the frame, the RTS ends
 * the call) */
static void call_vector(qrx_mos_t *m, os3_t *o, uint32_t handler, uint16_t off)
{
    const uint16_t stub[] = { 0x3F3C, off, 0x487A, 0x000C, 0x3F3C, 0x2300, 0x4EF9 };
    uint32_t regs[15] = { 0 }, k;
    static unsigned logged;
    if ((logged < 8u || off != 0x6Cu) && qrx_mos_env_on("QRX_OS3_VECLOG") && ++logged)
        qrx_mos_log(m, "os3: vector $%02x: handler at 0x%08x (hunk offset 0x%x)", off, handler,
                    handler - os3_hunk0);
    for (k = 0; k < 7; k++)
        qrx_mos_wr16(m, o->l3stub + 2u * k, stub[k]);
    qrx_mos_wr32(m, o->l3stub + 14u, handler);
    qrx_mos_wr16(m, o->l3stub + 18u, 0x4E75u);
    qrx_mos_call_68k(m, o->l3stub, regs);
}

/* input.device's handlers (BlockQuest's keyboard and mouse): a key (IECLASS_RAWKEY) and the
 * mouse's movement and buttons (IECLASS_RAWMOUSE, relative) as a chain of InputEvents, through each
 * handler in priority order (A0 the events, A1 is_Data; D0 the events it passes on) */
static void input_events(qrx_mos_t *m, os3_t *o, int key, int dx, int dy, unsigned buttons, unsigned changed)
{
    static uint32_t buf;
    uint32_t ev[4], n = 0, k, chain, qual = 0;
    struct timeval tv;
    static const uint8_t qk[8] = { 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67 };
    static const uint16_t qb[8] = { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 };
    if (!m->n_in_handlers || (key < 0 && !dx && !dy && !changed))
        return;
    if (!buf && !(buf = qrx_mos_perm(m, 4u * 24u, 4)))
        return;
    for (k = 0; k < 8; k++)
        if (m->keys[qk[k]])
            qual |= qb[k];
    if (buttons & 1u) qual |= 0x4000u;      /* IEQUALIFIER_LEFTBUTTON */
    if (buttons & 2u) qual |= 0x2000u;      /* IEQUALIFIER_RBUTTON */
    gettimeofday(&tv, NULL);
#define EV(cls, code, q, x, y) do {                                             \
        uint32_t e_ = buf + 24u * n;                                           \
        memset(m->mem + e_, 0, 24);                                            \
        qrx_mos_wr8(m, e_ + 4, (cls));                                         \
        qrx_mos_wr16(m, e_ + 6, (uint16_t)(code));                             \
        qrx_mos_wr16(m, e_ + 8, (uint16_t)(q));                                \
        qrx_mos_wr16(m, e_ + 10, (uint16_t)(x));                               \
        qrx_mos_wr16(m, e_ + 12, (uint16_t)(y));                               \
        qrx_mos_wr32(m, e_ + 14, (uint32_t)tv.tv_sec - 252460800u);            \
        qrx_mos_wr32(m, e_ + 18, (uint32_t)tv.tv_usec);                        \
        ev[n++] = e_;                                                          \
    } while (0)
    if (key >= 0)
        EV(1u, key, qual, 0, 0);                                    /* IECLASS_RAWKEY */
    if (changed & 1u)
        EV(2u, (buttons & 1u) ? 0x68u : 0xE8u, qual | 0x8000u, 0, 0);   /* IECODE_LBUTTON, RELATIVEMOUSE */
    if (changed & 2u)
        EV(2u, (buttons & 2u) ? 0x69u : 0xE9u, qual | 0x8000u, 0, 0);   /* IECODE_RBUTTON */
    if (dx || dy)
        EV(2u, 0xFFu, qual | 0x8000u, dx, dy);                      /* IECODE_NOBUTTON: a move */
#undef EV
    for (k = 0; k + 1 < n; k++)
        qrx_mos_wr32(m, ev[k], ev[k + 1]);
    chain = ev[0];
    if (m->trace)
        qrx_mos_log(m, "input.device: %u event(s) (key %d, mouse %+d %+d, buttons %u) to %u handler(s)", n, key, dx, dy,
                    buttons, m->n_in_handlers);
    for (k = 0; k < m->n_in_handlers && chain && !m->exited; k++) {
        uint32_t is = m->in_handler[k], regs[15] = { 0 }, code = qrx_mos_rd32(m, is + 18u);
        if (!code)
            continue;
        regs[8] = chain;
        regs[9] = qrx_mos_rd32(m, is + 14u);
        regs[14] = m->sysbase;
        chain = qrx_mos_call_68k(m, code, regs);
    }
    (void)o;
}

/* The keyboard, mouse buttons and a joystick for a program that reads the chips (QRXOS3 shows its
 * picture on a screen of its own, qrx_mos_gui_chip_key): a key goes to CIA-A's serial register
 * ($BFEC01, as the keyboard sends it: inverted, rotated left, bit 0 the key up) with SP in the ICR
 * and PORTS in INTREQ, to the program's own level 2 handler (VBR + $68) or ciaa.resource's SP
 * interrupt; one key a frame, the time a handler takes for its handshake. The left mouse button
 * is /FIR0 in CIA-A's PRA, the right one POTGOR's bit 10, its movement JOY0DAT's counters. The
 * cursor keys are a joystick in port 2 (JOY1DAT) and either Alt key its fire button (/FIR1), as
 * emulators lay it out. input.device's handlers (IND_ADDHANDLER) get the keys and the mouse as
 * InputEvents (input_events). */
static void keyboard_run(qrx_mos_t *m, os3_t *o, uint64_t t)
{
    static uint8_t held[128];               /* the keys as delivered: a short press holds a frame */
    unsigned buttons = 0;
    int take = t - o->key_last >= 20000u, key = qrx_mos_gui_chip_key(m, &buttons, take);
    uint32_t joy = 0, pra = 0xFFu;      /* CIA-A's port A pins (qrx_amiga_ciaa_port) */
    int up, dn, rt, lt;
    {   /* QRX_OS3_KEYS="seconds:rawkey,...": keys at those times since the start (tests without a screen) */
        static const char *env;
        static int read;
        if (!read) {
            read = 1;
            env = getenv("QRX_OS3_KEYS");
        }
        while (key < 0 && take && env && *env) {
            char *e;
            double at = strtod(env, &e);
            if (*e != ':' || (uint64_t)(at * 1e6) > t - o->chip_t0)
                break;
            key = (int)strtoul(e + 1, &e, 0) & 0xFF;
            env = *e == ',' ? e + 1 : e;
        }
    }
    if (key >= 0)
        held[key & 0x7F] = !(key & 0x80);
    up = held[0x4C], dn = held[0x4D], rt = held[0x4E], lt = held[0x4F];
    if (rt) joy |= 2u;
    if (lt) joy |= 0x200u;
    if (rt ^ dn) joy |= 1u;
    if (lt ^ up) joy |= 0x100u;
    qrx_mos_wr16(m, 0xDFF00Cu, (uint16_t)joy);
    {   /* the mouse's counters in JOY0DAT: they count its movement, and wrap */
        int dx, dy;
        qrx_mos_gui_chip_mouse(&dx, &dy);
        {   /* QRX_OS3_MOUSE="seconds:dx:dy:buttons,...": the mouse in tests without a screen */
            static const char *env;
            static int read;
            static unsigned held_b;
            if (!read) {
                read = 1;
                env = getenv("QRX_OS3_MOUSE");
            }
            while (env && *env) {
                char *e;
                double at = strtod(env, &e);
                if (*e != ':' || (uint64_t)(at * 1e6) > t - o->chip_t0)
                    break;
                dx += (int)strtol(e + 1, &e, 0);
                dy += (int)strtol(e + 1, &e, 0);
                held_b = (unsigned)strtoul(e + 1, &e, 0);
                env = *e == ',' ? e + 1 : e;
            }
            buttons |= held_b;
        }
        o->mouse_x = (uint8_t)(o->mouse_x + dx);
        o->mouse_y = (uint8_t)(o->mouse_y + dy);
        qrx_mos_wr16(m, 0xDFF00Au, (uint16_t)(o->mouse_y << 8 | o->mouse_x));
        input_events(m, o, key, dx, dy, buttons, buttons ^ o->buttons_last);
        o->buttons_last = buttons;
    }
    if (buttons & 1u) pra &= ~0x40u;
    if (held[0x64] || held[0x65]) pra &= ~0x80u;
    qrx_mos_wr8(m, QRX_AMIGA_CIAA_PINS, (uint8_t)pra);
    qrx_amiga_ciaa_port(m->mem, m->mem_size);
    qrx_mos_wr16(m, 0xDFF016u, (uint16_t)((qrx_mos_rd16(m, 0xDFF016u) | 0x0400u) & ~((buttons & 2u) ? 0x0400u : 0u)));
    if (key < 0)
        return;
    o->key_last = t;
    qrx_mos_wr8(m, 0xBFEC01u, (uint8_t)~((unsigned)key << 1 | (unsigned)key >> 7));
    qrx_mos_wr8(m, 0xBFED01u, 0x88u);           /* ICR: IR, SP */
    qrx_os3_intreq(m, 0x0008u);                 /* PORTS */
    {
        uint32_t v = qrx_mos_rd32(m, (uint32_t)o->cpu.vbr + 0x68u);
        if (o->l3stub && v && v != o->vec68_sys && v < m->mem_size && (qrx_os3_intena() & 0x4008u) == 0x4008u)
            call_vector(m, o, v, 0x0068u);
        else if (m->cia_vec[0][3] && (m->cia_able[0] & 8u))
            call_server(m, m->cia_vec[0][3]);
    }
}

static void vbl_run(qrx_mos_t *m, os3_t *o)
{
    uint64_t t;
    uint32_t dhi[8], b[8];
    uint64_t e[24];
    unsigned i;
    int vbl;
    unsigned aud;
    uint32_t l3 = 0;
    if (o->in_vbl || m->depth)
        return;
    /* the audio interrupts (a channel took its buffer) of the handlers SetIntVector installed */
    aud = o->chipset && (o->intvec[7] | o->intvec[8] | o->intvec[9] | o->intvec[10]) ? qrx_os3_audio_irq() : 0u;
    /* a program that took the machine over and put its own level 3 handler into the vector table
     * (VBR + $6C) with the vertical blank enabled in INTENA: it runs as the interrupt */
    if (o->chipset && o->l3stub) {
        uint32_t v = qrx_mos_rd32(m, (uint32_t)o->cpu.vbr + 0x6Cu);
        if (v && v != o->vec6c_sys && v < m->mem_size && (qrx_os3_intena() & 0x4020u) == 0x4020u)
            l3 = v;
    }
    if (!o->nvbl && !(m->cia_able[0] | m->cia_able[1]) && !aud && !l3 && !o->chipset)
        return;
    t = now_us();
    if (o->chipset && !l3 && t - o->vertb_last >= 20000u) {
        /* the vertical blank in INTREQR every frame, for programs that poll it (La noche
         * mascorta's frame wait); a program's own level 3 handler gets it with its call below */
        o->vertb_last = t;
        qrx_os3_intreq(m, 0x0020u);
    }
    vbl = (o->nvbl || l3) && t - o->vbl_last >= 20000u;
    if (vbl)
        o->vbl_last = t;
    o->in_vbl = 1;
    memcpy(dhi, o->cpu.dhi, sizeof dhi);
    memcpy(b, o->cpu.b, sizeof b);
    memcpy(e, o->cpu.e, sizeof e);
    for (i = 0; vbl && i < o->nvbl && !m->exited; i++)
        call_server(m, o->vbl[i]);
    if (vbl && l3 && !m->exited) {
        qrx_os3_intreq(m, 0x0020u);                 /* VERTB */
        call_vector(m, o, l3, 0x006Cu);
    }
    if (o->chipset && !m->exited)
        keyboard_run(m, o, t);
    for (i = 0; aud && i < 4 && !m->exited; i++)
        /* as exec's dispatcher: a request a handler before cleared is not served again */
        if ((qrx_os3_audio_irq() & (1u << i)) && o->intvec[7 + i])
            call_server_d1(m, o->intvec[7 + i], 1u << (7 + i));   /* D1: INTENAR & INTREQR */
    if (o->chipset)
        cia_run(m, o, t);
    memcpy(o->cpu.dhi, dhi, sizeof dhi);
    memcpy(o->cpu.b, b, sizeof b);
    memcpy(o->cpu.e, e, sizeof e);
    o->in_vbl = 0;
}

/* the scheduler's idle loop (every 20 ms while all tasks wait): the interrupts are due then too,
 * and their servers' Signal() is what the waiting tasks wait for (Dawson's Monster Smash waits
 * for its lowlevel.library VBlank interrupt) */
static int os3_idle(qrx_mos_t *m)
{
    os3_t *o = (os3_t *)m->cpu68;
    uint64_t before = o->vbl_last;
    if (time_up(m, o))
        return 1;
    if (qrx_os3_handler_poll(m))
        return 1;                           /* a DOS packet for the handler (--mount) */
    vbl_run(m, o);
    if (o->chipset)
        qrx_os3_audio_tick(m);              /* the chips play on while the program waits */
    return o->vbl_last != before;
}

/* The CIAs' TOD counters: CIA-A's counts the vertical blanks (50 a second), CIA-B's the lines
 * (15625 a second), from $BFE801/$BFE901/$BFEA01 and $BFD800/$BFD900/$BFDA00 (low, middle, high).
 * A value the program wrote (with CRB's ALARM bit clear: not the alarm) counts on from there. */
static void tod_tick(qrx_mos_t *m, os3_t *o, uint64_t t)
{
    unsigned c;
    for (c = 0; c < 2; c++) {
        uint32_t base = c ? 0xBFD800u : 0xBFE801u, ticks = (uint32_t)(c ? t * 15625u / 1000000u : t / 20000u);
        uint32_t cur = (uint32_t)qrx_mos_rd8(m, base + 0x200u) << 16 | (uint32_t)qrx_mos_rd8(m, base + 0x100u) << 8 |
                       qrx_mos_rd8(m, base), v;
        int alarm = (qrx_mos_rd8(m, c ? 0xBFDF00u : 0xBFEF01u) & 0x80u) != 0;
        if (o->tod_set[c] && cur != o->tod_last[c] && !alarm)
            o->tod_off[c] = cur - ticks;
        v = (ticks + o->tod_off[c]) & 0xFFFFFFu;
        qrx_mos_wr8(m, base + 0x200u, (uint8_t)(v >> 16));
        qrx_mos_wr8(m, base + 0x100u, (uint8_t)(v >> 8));
        qrx_mos_wr8(m, base, (uint8_t)v);
        o->tod_last[c] = v;
        o->tod_set[c] = 1;
    }
}

static void chipset_tick(qrx_mos_t *m, os3_t *o)
{
    uint64_t t = now_us() - o->chip_t0;
    uint32_t fb;
    if (!o->chipset)
        return;
    /* VPOSR (V8 in bit 0, LOF) and VHPOSR (V7-V0, H8-H1) */
    {
        uint8_t b[4];
        qrx_amiga_beam(t, b);
        memcpy(m->mem + 0xDFF004u, b, 4);
    }
    tod_tick(m, o, t);
    qrx_mos_wr32(m, 0xDE0008u, (uint32_t)(t * 80u));
    /* $DFF204: a counter that runs up through the frame and starts again at the vertical blank
     * (Zelda ROTH's SDL waits for the next frame by watching it fall) */
    qrx_mos_wr32(m, 0xDFF204u, (uint32_t)(t % 20000u) * 80u);
    qrx_os3_audio_regs(m);                  /* a channel latches its sample when its DMA starts */
    if (o->in_vbl)
        return;                             /* inside an interrupt handler: the counters only */
    qrx_os3_audio_tick(m);
    /* the picture at most 50 times a second, and only as often as leaves the program two thirds of
     * the time: converting and scaling a frame is a lot of work for QRX OS One 64 */
    if (t - o->chip_last < (o->present_us * 3u > 20000u ? o->present_us * 3u : 20000u))
        return;
    o->chip_last = t;
    /* SAGA's write-only registers read back at $DFE000 (programs save GFXMODE and the pointer so) */
    memcpy(m->mem + 0xDFE000u, m->mem + 0xDFF000u, 0x200u);
    {   /* the program's own copper list and bitplanes (qrx_os3_ocs.c) */
        const uint8_t *pb;
        uint32_t pw, ph;
        if (qrx_os3_ocs_frame(m, &pb, &pw, &ph)) {
            qrx_mos_gui_argb(m, pb, pw, ph);
            o->present_us = now_us() - o->chip_t0 - t;
            return;
        }
    }
    qrx_mos_gui_planar(m);
    fb = qrx_mos_rd32(m, 0xDFF1ECu);
    if (fb) {
        qrx_mos_gui_saga(m, fb, qrx_mos_rd16(m, 0xDFF1F4u), (int16_t)qrx_mos_rd16(m, 0xDFF1E6u));
        o->present_us = now_us() - o->chip_t0 - t;
    }
}



static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static qrx_mos_status_t fail(qrx_mos_t *m, qrx_mos_status_t st, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->error, sizeof(m->error), fmt, ap);
    va_end(ap);
    return st;
}

/* ------------------------------------------------------------- HUNK loader */

static uint32_t ovl_pending;   /* an overlay file's first hunk, until qrx_os3_overlay */
static uint32_t ovl_pos;       /* where LoadSeg stopped reading: after the overlay table */

/* the overlay file just loaded stays open: its handle into the overlay supervisor's words */
void qrx_os3_overlay(qrx_mos_t *m, const char *host_path)
{
    uint32_t fh;
    if (!ovl_pending)
        return;
    fh = qrx_mos_dos_open_host(m, host_path, ovl_pos);
    qrx_mos_wr32(m, ovl_pending + 8u, fh);
    ovl_pending = 0;
}

qrx_mos_status_t qrx_os3_load(qrx_mos_t *m, const uint8_t *d, uint32_t size, uint32_t *seglist)
{
    uint32_t pos = 0, n, first, last, nh, i, cur = 0, filled = 0;
    uint32_t base[MAX_HUNKS] = { 0 }, len[MAX_HUNKS] = { 0 };
#define NEED(k) do { if (pos + (k) > size) return fail(m, QRX_MOS_ERR_FORMAT, "HUNK file ends early at %u", pos); } while (0)
#define LONG() (pos += 4, be32(d + pos - 4))

    NEED(8);
    if (LONG() != HUNK_HEADER)
        return fail(m, QRX_MOS_ERR_FORMAT, "not an AmigaOS executable (no HUNK_HEADER)");
    while ((n = LONG()) != 0) {            /* resident library names */
        NEED(n * 4u + 4u);
        pos += n * 4u;
    }
    NEED(12);
    (void)LONG();                          /* table size */
    first = LONG();
    last = LONG();
    if (last < first || last - first + 1u > MAX_HUNKS)
        return fail(m, QRX_MOS_ERR_FORMAT, "%u hunks", last - first + 1u);
    nh = last - first + 1u;
    for (i = 0; i < nh; i++) {
        uint32_t s, longs, blk;
        NEED(4);
        s = LONG();
        if ((s & 0xC0000000u) == 0xC0000000u) {   /* an extra word with the memory flags */
            NEED(4);
            pos += 4;
        }
        longs = s & 0x3FFFFFFFu;
        len[i] = longs * 4u;
        /* a segment: its allocation size, the next segment's BPTR, then the hunk */
        blk = qrx_mos_alloc(m, len[i] + 8u, 1u << 16);    /* MEMF_CLEAR (BSS) */
        if (!blk)
            return fail(m, QRX_MOS_ERR_MEMORY, "no memory for hunk %u (%u bytes)", i, len[i]);
        qrx_mos_wr32(m, blk, len[i] + 8u);
        base[i] = blk + 8u;
        if (!i && !os3_hunk0)
            os3_hunk0 = base[0];              /* QRX_OS3_BREAK's offsets count from here */
        if (i)
            qrx_mos_wr32(m, base[i - 1] - 4u, (base[i] - 4u) >> 2);
    }
    while (pos + 4u <= size && cur < nh) {
        uint32_t type = LONG() & 0x3FFFFFFFu;
        switch (type) {
        case HUNK_CODE:
        case HUNK_DATA:
            /* a second content block without HUNK_END in between starts the next hunk
             * (as AmigaDOS' LoadSeg reads it; RedPillEditor's linker leaves the END out) */
            if (filled && ++cur >= nh)
                return fail(m, QRX_MOS_ERR_FORMAT, "more hunks than the header's %u", nh);
            filled = 1;
            NEED(4);
            n = LONG() & 0x3FFFFFFFu;
            NEED(n * 4u);
            if (n * 4u > len[cur])
                return fail(m, QRX_MOS_ERR_FORMAT, "hunk %u: %u bytes in %u", cur, n * 4u, len[cur]);
            qrx_mos_put(m, base[cur], d + pos, n * 4u);
            pos += n * 4u;
            break;
        case HUNK_BSS:
            if (filled && ++cur >= nh)
                return fail(m, QRX_MOS_ERR_FORMAT, "more hunks than the header's %u", nh);
            filled = 1;
            NEED(4);
            (void)LONG();
            break;
        case HUNK_RELOC32:
        case HUNK_RELRELOC32:
            for (;;) {
                uint32_t cnt, h;
                NEED(4);
                cnt = LONG();
                if (!cnt)
                    break;
                NEED(4 + cnt * 4u);
                h = LONG();
                if (h >= nh)
                    return fail(m, QRX_MOS_ERR_RELOC, "relocation to hunk %u of %u", h, nh);
                while (cnt--) {
                    uint32_t off = LONG(), a = base[cur] + off;
                    if (off + 4u > len[cur])
                        return fail(m, QRX_MOS_ERR_RELOC, "relocation at %u outside hunk %u", off, cur);
                    if (type == HUNK_RELOC32)
                        qrx_mos_wr32(m, a, qrx_mos_rd32(m, a) + base[h]);
                    else
                        qrx_mos_wr32(m, a, qrx_mos_rd32(m, a) + base[h] - a);
                }
            }
            break;
        case HUNK_RELOC32SHORT:
        case HUNK_DREL32: {                /* (as V37+ LoadSeg reads it in executables) */
            uint32_t words = 0;
            for (;;) {
                uint32_t cnt, h;
                NEED(2);
                cnt = (uint32_t)d[pos] << 8 | d[pos + 1];
                pos += 2;
                words++;
                if (!cnt)
                    break;
                NEED(2 + cnt * 2u);
                h = (uint32_t)d[pos] << 8 | d[pos + 1];
                pos += 2;
                words++;
                if (h >= nh)
                    return fail(m, QRX_MOS_ERR_RELOC, "relocation to hunk %u of %u", h, nh);
                while (cnt--) {
                    uint32_t off = (uint32_t)d[pos] << 8 | d[pos + 1], a = base[cur] + off;
                    pos += 2;
                    words++;
                    if (off + 4u > len[cur])
                        return fail(m, QRX_MOS_ERR_RELOC, "relocation at %u outside hunk %u", off, cur);
                    qrx_mos_wr32(m, a, qrx_mos_rd32(m, a) + base[h]);
                }
            }
            if (words & 1u)
                pos += 2;                  /* padded to a long */
            break;
        }
        case HUNK_SYMBOL:
            for (;;) {
                NEED(4);
                n = LONG();
                if (!n)
                    break;
                NEED(n * 4u + 4u);
                pos += n * 4u + 4u;
            }
            break;
        case HUNK_DEBUG:
        case HUNK_NAME:
            NEED(4);
            n = LONG();
            NEED(n * 4u);
            pos += n * 4u;
            break;
        case HUNK_END:
            cur++;
            filled = 0;
            break;
        case HUNK_BREAK:
            cur = nh;
            break;
        default:
            return fail(m, QRX_MOS_ERR_FORMAT, "HUNK block 0x%x at %u is not supported", type, pos - 4u);
        }
    }
    /* an overlay file (HUNK_OVERLAY after the root hunks): the root's first hunk starts with
     * BRA, $ABCD, then the overlay supervisor's words that LoadSeg fills: +8 the open file
     * (qrx_os3_overlay sets it), +12 the overlay table, +16 the hunk table's BPTR (each hunk's
     * BPTR, then 0; as AROS' LoadSeg). The program reads the rest of its file itself. */
    ovl_pending = 0;
    if (pos + 8u <= size && (be32(d + pos) & 0x3FFFFFFFu) == HUNK_OVERLAY && len[0] >= 20u &&
        qrx_mos_rd32(m, base[0] + 4u) == 0xABCDu) {
        uint32_t tsize, tab, ht;
        pos += 4;
        tsize = LONG() + 1u;
        NEED(tsize * 4u);
        tab = qrx_mos_alloc(m, tsize * 4u, 0);
        ht = qrx_mos_alloc(m, (nh + 1u) * 4u, 0);
        if (!tab || !ht)
            return fail(m, QRX_MOS_ERR_MEMORY, "no memory for the overlay tables");
        qrx_mos_put(m, tab, d + pos, tsize * 4u);
        for (i = 0; i < nh; i++)
            qrx_mos_wr32(m, ht + 4u * i, (base[i] - 4u) >> 2);
        qrx_mos_wr32(m, ht + 4u * nh, 0);
        qrx_mos_wr32(m, base[0] + 12u, tab);
        qrx_mos_wr32(m, base[0] + 16u, ht >> 2);
        ovl_pending = base[0];
        ovl_pos = pos + tsize * 4u;
    }
    m->entry = base[0];
    m->nsec = 0;
    for (i = 0; i < nh && i < QRX_MOS_MAX_SECTIONS; i++) {
        m->sec[i].base = base[i];
        m->sec[i].size = len[i];
        snprintf(m->sec[i].name, sizeof(m->sec[i].name), "hunk %u", i);
        m->nsec++;
    }
    m->has_abox = 1;
    if (seglist)
        *seglist = (base[0] - 4u) >> 2;
    if (os3_bp_n && os3_hunk0)      /* "=addr" breakpoints in what was just loaded (a library) */
        os3_bp_arm(m, 0);
    return QRX_MOS_OK;
#undef NEED
#undef LONG
}

/* -------------------------------------------------------------- the CPU */

#if defined(__AROS__) && defined(__m68k64__)
/* QRX OS One 64: board service 19 runs the 68k code on the host (qrx_m68k_door.h) */
#define BOARD_Q(off) (*(volatile uint64_t *)(0xFFFFFFFF00000000UL + (off)))
#define BOARD_L(off) (*(volatile uint32_t *)(0xFFFFFFFF00000000UL + (off)))
#define BOARD_MAGIC 0x5152584543363442ULL      /* "QRXEC64B" at the board's offset 0 */
#define HOST_CALL 0x0400u
#define HOST_FEATURES 0x0408u

static int door_state;                          /* 0 not asked, 1 there, -1 not there */

static int door_there(void)
{
    if (!door_state)
        door_state = !getenv("QRX_OS3_NODOOR") && BOARD_Q(0) == BOARD_MAGIC &&
                     (BOARD_L(HOST_FEATURES) & QRX_M68K_DOOR_FEATURE) ? 1 : -1;
    return door_state > 0;
}

/* qec64_run through the door; returns -1 when the host refused (then here) */
static int door_run(qrx_mos_t *m, qec64_cpu *c, uint64_t max)
{
    static uint8_t req[QRX_M68KD_SIZE] __attribute__((aligned(8)));
    uint64_t mem = (uint64_t)(uintptr_t)m->mem;
    unsigned i;
#define W(off) (*(volatile uint32_t *)(req + (off)))
    W(QRX_M68KD_SERVICE) = QRX_M68K_DOOR_SERVICE;
    W(QRX_M68KD_OP) = QRX_M68K_DOOR_OP_RUN;
    W(QRX_M68KD_MEM) = (uint32_t)(mem >> 32);
    W(QRX_M68KD_MEM + 4) = (uint32_t)mem;
    W(QRX_M68KD_MEMSIZE) = m->mem_size;
    W(QRX_M68KD_MAX) = (uint32_t)max;
    W(QRX_M68KD_CCR) = c->ccr;
    W(QRX_M68KD_PC) = (uint32_t)c->pc;
    W(QRX_M68KD_FPU) = c->fpu68881 ? 1u : 0u;
    W(QRX_M68KD_AMMX) = c->ac68080 ? 1u : 0u;
    W(QRX_M68KD_CHIPS) = c->amiga_chips ? 1u : 0u;
    W(QRX_M68KD_OPENBUS) = c->open_bus ? QRX_M68KD_OPENBUS_ON : 0u;
    if (c->amiga_chips && c->amiga_clock) {
        uint64_t bt = c->amiga_clock(c);
        W(QRX_M68KD_BEAMT) = (uint32_t)(bt >> 32);
        W(QRX_M68KD_BEAMT + 4) = (uint32_t)bt;
    }
    if (c->ac68080) {
        for (i = 0; i < 8; i++) {
            W(QRX_M68KD_DHI + 4 * i) = c->dhi[i];
            W(QRX_M68KD_B + 4 * i) = c->b[i];
        }
        for (i = 0; i < 24; i++) {
            W(QRX_M68KD_E + 8 * i) = (uint32_t)(c->e[i] >> 32);
            W(QRX_M68KD_E + 8 * i + 4) = (uint32_t)c->e[i];
        }
    }
    if (c->fpu68881) {
        for (i = 0; i < 8; i++) {
            uint64_t b;
            memcpy(&b, &c->fp[i], 8);
            W(QRX_M68KD_FP + 8 * i) = (uint32_t)(b >> 32);
            W(QRX_M68KD_FP + 8 * i + 4) = (uint32_t)b;
        }
        W(QRX_M68KD_FPCR) = c->fpcr;
        W(QRX_M68KD_FPSR) = c->fpsr;
        W(QRX_M68KD_FPIAR) = c->fpiar;
    }
    for (i = 0; i < 8; i++) {
        W(QRX_M68KD_D + 4 * i) = (uint32_t)c->d[i];
        W(QRX_M68KD_A + 4 * i) = (uint32_t)c->a[i];
    }
    __asm__ volatile("" ::: "memory");
    BOARD_Q(HOST_CALL) = (uint64_t)(uintptr_t)req;
    __asm__ volatile("" ::: "memory");
    if (W(QRX_M68KD_STATUS) == 0xFFFFFFFFu) {
        door_state = -1;
        return -1;
    }
    for (i = 0; i < 8; i++) {
        c->d[i] = W(QRX_M68KD_D + 4 * i);
        c->a[i] = W(QRX_M68KD_A + 4 * i);
    }
    c->pc = W(QRX_M68KD_PC);
    c->ccr = (uint8_t)W(QRX_M68KD_CCR);
    if (c->fpu68881) {
        for (i = 0; i < 8; i++) {
            uint64_t b = (uint64_t)W(QRX_M68KD_FP + 8 * i) << 32 | W(QRX_M68KD_FP + 8 * i + 4);
            memcpy(&c->fp[i], &b, 8);
        }
        c->fpcr = W(QRX_M68KD_FPCR);
        c->fpsr = W(QRX_M68KD_FPSR);
        c->fpiar = W(QRX_M68KD_FPIAR);
    }
    if (c->ac68080) {
        for (i = 0; i < 8; i++) {
            c->dhi[i] = W(QRX_M68KD_DHI + 4 * i);
            c->b[i] = W(QRX_M68KD_B + 4 * i);
        }
        for (i = 0; i < 24; i++)
            c->e[i] = (uint64_t)W(QRX_M68KD_E + 8 * i) << 32 | W(QRX_M68KD_E + 8 * i + 4);
    }
    c->instructions += W(QRX_M68KD_EXECUTED);
    c->fault_addr = W(QRX_M68KD_FAULT);
    c->fault_pc = W(QRX_M68KD_FAULTPC);
    c->trap_number = W(QRX_M68KD_TRAPNO);
    if (c->open_bus && W(QRX_M68KD_OBREADS)) {
        if (!c->open_bus_reads)
            c->open_bus_first = W(QRX_M68KD_OBFIRST);
        c->open_bus_reads += W(QRX_M68KD_OBREADS);
    }
    c->status = (enum qec64_status)W(QRX_M68KD_STATUS);
    return (int)c->status;
#undef W
}

static enum qec64_status cpu_run(qrx_mos_t *m, qec64_cpu *c, uint64_t max)
{
    /* inside a Supervisor() or a trap the core here runs: the door carries no USP (MOVE USP) */
    if (door_there() && !((os3_t *)m->cpu68)->super_n) {
        int st = door_run(m, c, max);
        if (st >= 0)
            return (enum qec64_status)st;
    }
    return qec64_run(c, max);
}
#else
static enum qec64_status cpu_run(qrx_mos_t *m, qec64_cpu *c, uint64_t max)
{
    (void)m;
    return qec64_run(c, max);
}
#endif

/* the registers of a library call into the EmulHandle, where QRXMorphOS' functions read them */
static void regs_to_emul(qrx_mos_t *m)
{
    uint32_t i;
    for (i = 0; i < 16; i++)
        qrx_mos_wr32(m, m->emul + i * 4u, m->ppc.cpu.gpr[QRX_M68_D(0) + i]);
}

/* the 68k code reached a library vector or a service in the magic window */
static void reached_magic(qrx_mos_t *m, uint32_t pc)
{
    qrx_ppc_state_t *s = &m->ppc.cpu;
    s->pc = pc;
    m->ppc.fault_addr = pc;
    if (pc >= QRX_MOS_MAGIC_SVC) {
        s->gpr[3] = s->gpr[QRX_M68_D(0)];           /* the result of a task or a callback */
        return;
    }
    if (!s->gpr[QRX_M68_PENDING]) {
        /* JSR -LVO(A6) left its return address on the stack */
        s->lr = qrx_mos_rd32(m, s->gpr[QRX_M68_A(7)]);
        s->gpr[QRX_M68_A(7)] += 4u;
        s->gpr[QRX_M68_PENDING] = 1;
    }
    regs_to_emul(m);
}

/* entering supervisor mode (a trap, Supervisor()): the frame's address for its RTE; USP is the
 * user stack only when the CPU came from user mode (a trap inside a supervisor section keeps it) */
static void super_enter(qrx_mos_t *m, uint32_t frame, uint32_t usp)
{
    os3_t *o = (os3_t *)m->cpu68;
    if (!o)
        return;
    if (o->super_n == 8u) {           /* frames that never saw their RTE: forget the oldest */
        memmove(o->super_frame, o->super_frame + 1, 7u * sizeof(o->super_frame[0]));
        o->super_n = 7u;
    }
    if (!o->super_n)
        o->cpu.other_sp = usp;
    o->super_frame[o->super_n++] = frame;
    if (m->trace)
        qrx_mos_log(m, "supervisor: frame %08x, USP %08x (%u open)", frame, usp, o->super_n);
}

/* An exception for the task's tc_TrapCode (Task+50), as exec delivers it on a 68020/030: a format 0
 * frame (SR, the PC, the vector offset) with the vector number as a long on top. 0: no trap code. */
static int trap_code(qrx_mos_t *m, uint32_t vector, uint32_t pc)
{
    qrx_ppc_state_t *s = &m->ppc.cpu;
    uint32_t tc = qrx_mos_rd32(m, m->process + 50u), sp = s->gpr[QRX_M68_A(7)];
    if (!tc || tc >= m->mem_size)
        return 0;
    sp -= 8u;
    qrx_mos_wr16(m, sp, (uint16_t)(0x2000u | (s->cr & 0x1Fu)));
    qrx_mos_wr32(m, sp + 2u, pc);
    qrx_mos_wr16(m, sp + 6u, (uint16_t)(vector * 4u));
    super_enter(m, sp, sp + 8u);
    sp -= 4u;
    qrx_mos_wr32(m, sp, vector);
    s->gpr[QRX_M68_A(7)] = sp;
    s->pc = tc;
    return 1;
}

/* MOVEC Rc,Rn / Rn,Rc with the 68000's control registers (the core itself has USP and VBR): the CPU
 * detection of programs and MMU tools. SFC, DFC, CACR, CAAR, MSP keep what is written (CACR reads 0:
 * no caches to switch), ISP is A7. With the 68080 (AttnFlags 68040 and 68080) the 68040's MMU
 * registers (TC, ITT0/1, DTT0/1, MMUSR, URP, SRP) keep what is written too (TC 0: the MMU is off);
 * without it (QRX_OS3_NO68080=1, a 68030) they are an illegal instruction. BUSCR and PCR (68060) are
 * always one: the task's trap code gets it (probing code catches it there); without one they read
 * 0 and writes are ignored. */
static int movec68(qrx_mos_t *m, os3_t *o, uint32_t pc)
{
    qrx_ppc_state_t *s = &m->ppc.cpu;
    uint16_t op = qrx_mos_rd16(m, pc), e = qrx_mos_rd16(m, pc + 2u);
    unsigned rn = (e >> 12) & 15u, cr = e & 0xFFFu, slot;
    uint32_t *rp = &s->gpr[rn < 8 ? QRX_M68_D(rn) : QRX_M68_A(rn - 8)];
    int to_cr = op & 1;
    switch (cr) {
    case 0x000: slot = 0; break;     /* SFC */
    case 0x001: slot = 1; break;     /* DFC */
    case 0x002: slot = 2; break;     /* CACR */
    case 0x802: slot = 3; break;     /* CAAR */
    case 0x803: slot = 4; break;     /* MSP */
    case 0x804:                      /* ISP: the one stack */
        if (to_cr)
            s->gpr[QRX_M68_A(7)] = *rp;
        else
            *rp = s->gpr[QRX_M68_A(7)];
        s->pc = pc + 4u;
        return 1;
    case 0x003: case 0x004: case 0x005: case 0x006: case 0x007:
    case 0x805: case 0x806: case 0x807:
        if (o->cpu.ac68080) {        /* AttnFlags say 68040: its MMU registers (TC 0: the MMU is off) */
            slot = cr < 0x800 ? 5u + (cr - 3u) : 10u + (cr - 0x805u);
            break;
        }
        /* fall through: not on a 68030 */
    case 0x008: case 0x808:          /* BUSCR, PCR: 68060 only */
        if (trap_code(m, 4u, pc))    /* illegal instruction, at the MOVEC */
            return 1;
        if (!to_cr)
            *rp = 0;
        s->pc = pc + 4u;
        return 1;
    default:
        return 0;
    }
    if (to_cr)
        o->ctl[slot] = slot < 2 ? (*rp & 7u) : *rp;
    else
        *rp = slot == 2 ? 0u : o->ctl[slot];
    s->pc = pc + 4u;
    return 1;
}

static qrx_ppc_status_t run68(qrx_mos_t *m, uint32_t budget)
{
    os3_t *o = (os3_t *)m->cpu68;
    qec64_cpu *c = &o->cpu;
    qrx_ppc_state_t *s = &m->ppc.cpu;
    enum qec64_status st;
    uint64_t before;
    uint32_t i;

    m->ppc.insns = 0;
    if (s->pc >= QRX_MOS_MAGIC_BASE) {    /* a blocked call runs again */
        reached_magic(m, s->pc);
        return QRX_PPC_FAULT;
    }
    if (time_up(m, o))
        return QRX_PPC_OK;                  /* (m->exited: the loop ends with the message) */
    /* the interrupts and the chips' clock, before the task's registers go into the core (nothing
     * it calls may leave the core with another state); between library calls that follow one
     * another closely only every 16th time: run in QRX OS One 64, this took more than the call
     * itself (a C library's malloc, TeX's millions of them) */
    if (!s->gpr[QRX_M68_PENDING] || !(++o->hle_streak & 15u)) {
        vbl_run(m, o);
        chipset_tick(m, o);
    }
    if (s->gpr[QRX_M68_PENDING] && s->gpr[1] == 1u) {
        /* Forbid, Permit, Disable, Enable: every register as it was (Blitz Basic relies on it) */
        s->gpr[QRX_M68_PENDING] = 0;
        s->gpr[1] = 0;
    } else if (s->gpr[QRX_M68_PENDING]) {
        /* a library call returned: D0 is its result; D1, A0 and A1 as the function left them */
        s->gpr[QRX_M68_PENDING] = 0;
        s->gpr[QRX_M68_D(0)] = s->gpr[3];
        s->gpr[QRX_M68_D(1)] = qrx_mos_rd32(m, m->emul + QRX_MOS_EH_D(1));
        s->gpr[QRX_M68_A(0)] = qrx_mos_rd32(m, m->emul + QRX_MOS_EH_A(0));
        s->gpr[QRX_M68_A(1)] = qrx_mos_rd32(m, m->emul + QRX_MOS_EH_A(1));
    }
    for (i = 0; i < 8; i++) {
        c->d[i] = s->gpr[QRX_M68_D(i)];
        c->a[i] = s->gpr[QRX_M68_A(i)];
    }
    c->pc = s->pc;
    c->ccr = (uint8_t)s->cr;
    /* the task's 68881 registers live in its PPC state (each task has its own): fpr[0-7] FP0-FP7,
     * fpr[8] FPCR and FPSR, fpr[9] FPIAR */
    for (i = 0; i < 8; i++) memcpy(&c->fp[i], &s->fpr[i], 8);
    c->fpcr = (uint32_t)(s->fpr[8] >> 32);
    c->fpsr = (uint32_t)s->fpr[8];
    c->fpiar = (uint32_t)s->fpr[9];
    if (c->ac68080 && (o->ammx_cur != m->cur || o->ammx[m->cur].process != m->process)) {
        /* another task: its own AMMX registers (a new task in a slot starts with zeros) */
        int k = o->ammx_cur;
        memcpy(o->ammx[k].dhi, c->dhi, sizeof c->dhi);
        memcpy(o->ammx[k].b, c->b, sizeof c->b);
        memcpy(o->ammx[k].e, c->e, sizeof c->e);
        k = m->cur;
        if (o->ammx[k].process != m->process) {
            memset(&o->ammx[k], 0, sizeof o->ammx[k]);
            o->ammx[k].process = m->process;
        }
        memcpy(c->dhi, o->ammx[k].dhi, sizeof c->dhi);
        memcpy(c->b, o->ammx[k].b, sizeof c->b);
        memcpy(c->e, o->ammx[k].e, sizeof c->e);
        o->ammx_cur = k;
    }
    {   /* QRX_OS3_SAMPLE=1 (also in ENV:): where the program is, every 5 s, into the log */
        static int on = -1;
        static uint64_t next;
        if (on < 0)
            on = qrx_mos_env_on("QRX_OS3_SAMPLE");
        if (on) {
            uint64_t t = now_us();
            if (t >= next) {
                next = t + 5000000u;
                qrx_mos_log(m, "sample: task %d pc %08x a7 %08x d0 %08x d1 %08x a0 %08x a1 %08x insns %llu calls %u "
                            "(INTENA %04x, level 3 vector %08x, supervisor %d)",
                            m->cur, (unsigned)c->pc, (unsigned)c->a[7], (unsigned)c->d[0], (unsigned)c->d[1],
                            (unsigned)c->a[0], (unsigned)c->a[1], (unsigned long long)o->insns, m->lib_calls,
                            (unsigned)qrx_os3_intena(), (unsigned)qrx_mos_rd32(m, (uint32_t)c->vbr + 0x6Cu),
                            (int)c->supervisor);
            }
        }
    }
    before = c->instructions;
    if (os3_bp_n)
        os3_bp_arm(m, (uint32_t)c->pc);
    st = cpu_run(m, c, budget ? budget : 1u);
    if (__builtin_expect(c->open_bus_reads != 0, 0)) {
        static qec64_cpu *told;
        if (told != c) {
            told = c;
            qrx_mos_log(m, "68k: read of unmapped 0x%08x (pc 0x%08x and later): 0, as on an Amiga",
                        (uint32_t)c->open_bus_first, (uint32_t)c->pc);
        }
    }
    if (st == QEC64_BUS_FAULT && os3_bp_n && os3_bp_n != (uint32_t)-1 && os3_bp_hit(m, c))
        st = QEC64_RUNNING;
    for (i = 0; i < 8; i++) {
        s->gpr[QRX_M68_D(i)] = (uint32_t)c->d[i];
        s->gpr[QRX_M68_A(i)] = (uint32_t)c->a[i];
    }
    s->pc = (uint32_t)c->pc;
    s->cr = c->ccr;
    for (i = 0; i < 8; i++) memcpy(&s->fpr[i], &c->fp[i], 8);
    s->fpr[8] = (uint64_t)c->fpcr << 32 | c->fpsr;
    s->fpr[9] = c->fpiar;
    m->ppc.insns = (uint32_t)(c->instructions - before);
    o->insns += m->ppc.insns;
    switch (st) {
    case QEC64_RUNNING:
        return QRX_PPC_OK;
    case QEC64_BUS_FAULT:
        if (c->fault_addr >= 0xFFFF0000u && c->fault_addr <= 0xFFFFFFFFu &&
            (uint32_t)c->fault_pc == (uint32_t)c->fault_addr) {
            /* JSR -n(A6) with A6 0: a library call through the base of an OpenLibrary that failed
             * (the program did not test it). Was "EmulHandle service 0xfff..". */
            qrx_mos_stop(m, "68k: library call LVO %d through a 0 base (A6 %08x), from 0x%08x%s%s%s",
                         (int)(int32_t)(uint32_t)c->fault_addr, (uint32_t)c->a[6],
                         qrx_mos_rd32(m, (uint32_t)c->a[7]), os3_lastlib[0] ? "; the last failed OpenLibrary: \"" : "",
                         os3_lastlib, os3_lastlib[0] ? "\"" : "");
            return QRX_PPC_OK;
        }
        if (c->fault_addr >= QRX_MOS_MAGIC_BASE && c->fault_addr <= 0xFFFFFFFFu &&
            (uint32_t)c->fault_pc == (uint32_t)c->fault_addr) {
            reached_magic(m, (uint32_t)c->fault_addr);
            return QRX_PPC_FAULT;
        }
        if (getenv("QRX_OS3_FAULTDUMP")) {
            /* the registers and the code around pc, for a disassembler */
            uint32_t i, pc = (uint32_t)c->fault_pc;
            char hex[3 * 64 + 1];
            for (i = 0; i < 8; i++)
                qrx_mos_log(m, "68k fault: D%u %08x  A%u %08x", i, (uint32_t)c->d[i], i, (uint32_t)c->a[i]);
            for (i = 0; i < 64; i++)
                snprintf(hex + 3 * i, 4, "%02x ", qrx_mos_rd8(m, pc - 32u + i));
            qrx_mos_log(m, "68k fault: code at 0x%08x: %s", pc - 32u, hex);
            for (i = 0; i < 16; i++)
                snprintf(hex + 9 * i, 10, "%08x ", qrx_mos_rd32(m, (uint32_t)c->a[7] + 4u * i));
            qrx_mos_log(m, "68k fault: stack at 0x%08x: %s", (uint32_t)c->a[7], hex);
            if (strtoul(getenv("QRX_OS3_FAULTDUMP"), NULL, 16) > 1) {
                /* QRX_OS3_FAULTDUMP=address (hex): 64 bytes there too (code decrunched at run time) */
                uint32_t at = (uint32_t)strtoul(getenv("QRX_OS3_FAULTDUMP"), NULL, 16);
                for (i = 0; i < 64; i++)
                    snprintf(hex + 3 * i, 4, "%02x ", qrx_mos_rd8(m, at + i));
                qrx_mos_log(m, "68k fault: memory at 0x%08x: %s", at, hex);
            }
        }
        qrx_mos_stop(m, "68k: bus fault at 0x%08x, pc 0x%08x (D0 %08x A0 %08x A1 %08x A7 %08x)",
                     (uint32_t)c->fault_addr, (uint32_t)c->fault_pc, (uint32_t)c->d[0],
                     (uint32_t)c->a[0], (uint32_t)c->a[1], (uint32_t)c->a[7]);
        return QRX_PPC_OK;
    case QEC64_UNIMPLEMENTED:
        if ((qrx_mos_rd16(m, (uint32_t)c->fault_pc) & 0xFFF0u) == 0xFF00u &&
            qrx_mos_rd32(m, (uint32_t)c->fault_pc + 4u) >= QRX_MOS_MAGIC_BASE) {
            /* a QRXMorphOS gate (struct EmulLibEntry: TRAP_LIB, then the function), e.g. the h_Entry of
             * a Zune class proxy: the 68k code called it like a hook; go on at its function */
            reached_magic(m, qrx_mos_rd32(m, (uint32_t)c->fault_pc + 4u));
            return QRX_PPC_FAULT;
        }
        if (qrx_mos_rd16(m, (uint32_t)c->fault_pc) == 0x4E73u) {
            /* RTE (the 32-bit mode has no exception frames of its own): a 68020 frame that
             * Supervisor() or a trap built, SR, PC and the format word (format 0: 8 bytes,
             * format 2: 12) */
            uint32_t sp = s->gpr[QRX_M68_A(7)], fv = qrx_mos_rd16(m, sp + 6u);
            s->cr = qrx_mos_rd16(m, sp) & 0x1Fu;
            s->pc = qrx_mos_rd32(m, sp + 2u);
            s->gpr[QRX_M68_A(7)] = sp + ((fv >> 12) == 2 ? 12u : 8u);
            if (m->trace)
                qrx_mos_log(m, "RTE at %08x: frame %08x -> pc %08x, USP %08x, %u open (top %08x)",
                            (uint32_t)c->fault_pc, sp, s->pc, (uint32_t)o->cpu.other_sp, o->super_n,
                            o->super_n ? o->super_frame[o->super_n - 1u] : 0u);
            if (o->super_n && o->super_frame[o->super_n - 1u] == sp) {
                /* the frame of a Supervisor() or a trap: back to the user stack, which the code
                 * may have moved with MOVE An,USP (ixemul's longjmp) */
                if (!--o->super_n)
                    s->gpr[QRX_M68_A(7)] = (uint32_t)o->cpu.other_sp;
            }
            return QRX_PPC_OK;
        }
        if ((qrx_mos_rd16(m, (uint32_t)c->fault_pc) & 0xFFFEu) == 0x4E7Au && movec68(m, o, (uint32_t)c->fault_pc))
            return QRX_PPC_OK;
        if (getenv("QRX_OS3_FAULTDUMP")) {
            uint32_t i, pc = (uint32_t)c->fault_pc;
            char hex[3 * 64 + 1];
            for (i = 0; i < 8; i++)
                qrx_mos_log(m, "68k fault: D%u %08x  A%u %08x", i, (uint32_t)c->d[i], i, (uint32_t)c->a[i]);
            for (i = 0; i < 64; i++)
                snprintf(hex + 3 * i, 4, "%02x ", qrx_mos_rd8(m, pc - 32u + i));
            qrx_mos_log(m, "68k fault: code at 0x%08x: %s", pc - 32u, hex);
            for (i = 0; i < 16; i++)
                snprintf(hex + 9 * i, 10, "%08x ", qrx_mos_rd32(m, (uint32_t)c->a[7] + 4u * i));
            qrx_mos_log(m, "68k fault: stack at 0x%08x: %s", (uint32_t)c->a[7], hex);
        }
        qrx_mos_stop(m, "68k: instruction %04x %04x at 0x%08x is not supported",
                     qrx_mos_rd16(m, (uint32_t)c->fault_pc), qrx_mos_rd16(m, (uint32_t)c->fault_pc + 2u),
                     (uint32_t)c->fault_pc);
        return QRX_PPC_OK;
    case QEC64_TRAP: {
        /* exec's way: the task's tc_TrapCode (Task+50) runs in supervisor state on a 68020
         * exception frame (format 0: SR, the PC after the TRAP, vector offset) with the trap
         * number as a long on top; it ends with RTE (emulated above). Blitz Basic programs run
         * their supervisor code this way. */
        if (!trap_code(m, 32u + c->trap_number, s->pc))
            qrx_mos_stop(m, "68k: TRAP #%u at 0x%08x (no tc_TrapCode)", c->trap_number, (uint32_t)c->pc);
        return QRX_PPC_OK;
    }
    case QEC64_DIVIDE_ZERO:
        qrx_mos_stop(m, "68k: division by zero at 0x%08x", (uint32_t)c->pc);
        return QRX_PPC_OK;
    case QEC64_STOPPED:
        qrx_mos_stop(m, "68k: ILLEGAL or STOP at 0x%08x", (uint32_t)c->pc);
        return QRX_PPC_OK;
    default:
        qrx_mos_stop(m, "68k: CPU status %d at 0x%08x", (int)st, (uint32_t)c->pc);
        return QRX_PPC_OK;
    }
}

/* ------------------------------------------------- calls whose 68k meaning differs */

#define LIB_EXEC 0u
#define LIB_DOS 1u

/* ------------------------------------------------------------------ the DOS list */

/* LockDosList hands out a list of AmigaOS DosList entries in the 68k memory, made again at every
 * lock: on AROS from the system's own list (devices, volumes, assigns), on the host from the assigns
 * and the volumes (the drawers of the root). Dateimanager (LittleFile, DOpus) show their drives
 * from it. An entry: dol_Next (BPTR, 0), dol_Type (4), dol_Task (8, a port nothing reads, for
 * devices and volumes: "mounted"), dol_Lock (12), the type's fields (16-39), dol_Name (40, BSTR).
 * Each handler has a port of its own, a volume the one of the device it is in (on AROS: the same
 * handler port): programs name a volume by its device that way (DefBrowser: "DH0:", not "Work:"). */
#define DL_MAX 64
#define DL_SIZE 80u                    /* the entry (44) and its name (BSTR, up to 35 letters) */
#define DLT_DEVICE_ 0u
#define DLT_DIRECTORY_ 1u
#define DLT_VOLUME_ 2u
#define DLT_LATE_ 3u
#define DLT_NONBINDING_ 4u

static uint32_t dl_block, dl_port;
/* --trace, or --tracelib with dos.library: the DOS list calls too */
#define DL_TRACE(m) ((m)->trace || strstr((m)->tracelib, "dos.library"))
#define DL_PORTS 32
static struct {
    const void *key;
    uint32_t port;
} dl_ports[DL_PORTS];

/* the port for a handler (key: AROS' dol_Task; NULL: one of its own) */
static uint32_t dl_port_for(qrx_mos_t *m, const void *key)
{
    unsigned i;
    for (i = 0; i < DL_PORTS && dl_ports[i].port; i++)
        if (key && dl_ports[i].key == key)
            return dl_ports[i].port;
    if (i == DL_PORTS)
        return dl_port;
    dl_ports[i].port = qrx_mos_perm(m, 40, 4);
    if (!dl_ports[i].port)
        return dl_port;
    dl_ports[i].key = key ? key : (const void *)&dl_ports[i];
    qrx_mos_wr8(m, dl_ports[i].port + 8, 4);           /* NT_MSGPORT */
    qrx_mos_wr8(m, dl_ports[i].port + 14, 2);          /* PA_IGNORE */
    qrx_mos_wr32(m, dl_ports[i].port + 20, dl_ports[i].port + 24);
    qrx_mos_wr32(m, dl_ports[i].port + 28, dl_ports[i].port + 20);
    return dl_ports[i].port;
}

static void dl_add_(qrx_mos_t *m, uint32_t *n, uint32_t type, const char *name, uint32_t port);
static void dl_add(qrx_mos_t *m, uint32_t *n, uint32_t type, const char *name)
{
    dl_add_(m, n, type, name, dl_port);
}

static void dl_add_(qrx_mos_t *m, uint32_t *n, uint32_t type, const char *name, uint32_t port)
{
    uint32_t e, len = (uint32_t)strlen(name), i;
    if (*n >= DL_MAX || !len)
        return;
    for (i = 0; i < *n; i++) {           /* once per type and name */
        uint32_t o = dl_block + DL_SIZE * (i + 1u);
        if (qrx_mos_rd32(m, o + 4u) == type && qrx_mos_rd8(m, o + 44u) == (len > 35u ? 35u : len) &&
            !strncasecmp(name, (const char *)m->mem + o + 45u, len > 35u ? 35u : len))
            return;
    }
    if (len > 35u)
        len = 35u;
    e = dl_block + DL_SIZE * (*n + 1u);
    memset(m->mem + e, 0, DL_SIZE);
    qrx_mos_wr32(m, e + 4u, type);
    if (type == DLT_DEVICE_ || type == DLT_VOLUME_)
        qrx_mos_wr32(m, e + 8u, port);
    if (type == DLT_VOLUME_)
        qrx_mos_wr32(m, e + 32u, 0x444F5301u);          /* dl_DiskType: DOS\1 */
    qrx_mos_wr32(m, e + 40u, (e + 44u) >> 2);           /* dol_Name */
    qrx_mos_wr8(m, e + 44u, (uint8_t)len);
    memcpy(m->mem + e + 45u, name, len);
    /* the previous entry (or the head) links to this one */
    qrx_mos_wr32(m, dl_block + (*n ? DL_SIZE * *n : 0u), e >> 2);
    (*n)++;
}

/* DOSBase->dl_Root (34): a RootNode whose rn_Info (24, BPTR) is a DosInfo; its di_DevInfo (4,
 * BPTR) the first entry of the list below. PocketLauncher walks the list from there in Forbid. */
static uint32_t dl_dosinfo;
static void dl_root(qrx_mos_t *m)
{
    uint32_t dos = qrx_mos_find_lib(m, "dos.library", 0), root;
    if (!dos || dl_dosinfo || qrx_mos_rd32(m, dos + 34u))
        return;
    root = qrx_mos_perm(m, 56, 4);
    dl_dosinfo = qrx_mos_perm(m, 160, 4);
    if (!root || !dl_dosinfo)
        return;
    qrx_mos_wr32(m, root + 24u, dl_dosinfo >> 2);
    qrx_mos_wr32(m, dos + 34u, root);
}

static uint32_t dl_build(qrx_mos_t *m)
{
    uint32_t n = 0, i;
    if (!dl_block) {
        dl_block = qrx_mos_perm(m, DL_SIZE * (DL_MAX + 1u), 4);
        dl_port = qrx_mos_perm(m, 40, 4);
        if (!dl_block || !dl_port)
            return 0;
        qrx_mos_wr8(m, dl_port + 8, 4);                 /* NT_MSGPORT */
        qrx_mos_wr8(m, dl_port + 14, 2);                /* PA_IGNORE */
        qrx_mos_wr32(m, dl_port + 20, dl_port + 24);
        qrx_mos_wr32(m, dl_port + 28, dl_port + 20);
    }
    memset(m->mem + dl_block, 0, DL_SIZE);
#ifdef __AROS__
    {
        /* RAM: gets its volume ("Ram Disk") on first use; file managers list a device only
         * with a volume of the same handler, so RAM: was missing (LittleFile) */
        BPTR ram = Lock((CONST_STRPTR)"RAM:", SHARED_LOCK);
        struct DosList *dl;
        if (ram)
            UnLock(ram);
        dl = LockDosList(LDF_DEVICES | LDF_VOLUMES | LDF_ASSIGNS | LDF_READ);
        struct DosList *d = dl;
        while ((d = NextDosEntry(d, LDF_DEVICES | LDF_VOLUMES | LDF_ASSIGNS)) != NULL) {
            const char *name = (const char *)AROS_BSTR_ADDR(d->dol_Name);
            uint32_t t = d->dol_Type == DLT_DEVICE ? DLT_DEVICE_ : d->dol_Type == DLT_VOLUME ? DLT_VOLUME_ :
                         d->dol_Type == DLT_LATE ? DLT_LATE_ : d->dol_Type == DLT_NONBINDING ? DLT_NONBINDING_ :
                         DLT_DIRECTORY_;
            /* a device and its volume: the port of their handler (DoPkt on it reaches it) */
            if (name) {
                uint32_t port = dl_port;
                if ((t == DLT_DEVICE_ || t == DLT_VOLUME_) && d->dol_Task &&
                    !(port = qrx_os3_handler_proxy(m, d->dol_Task)))
                    port = dl_port_for(m, d->dol_Task);
                dl_add_(m, &n, t, name, port);
            }
        }
        UnLockDosList(LDF_DEVICES | LDF_VOLUMES | LDF_ASSIGNS | LDF_READ);
    }
#else
    if (m->root[0]) {
        DIR *dir = opendir(m->root);
        struct dirent *de;
        uintptr_t k = 0;
        while (dir && (de = readdir(dir)) != NULL) {
            char path[QRX_MOS_PATH + 300];
            struct stat st;
            if (de->d_name[0] == '.')
                continue;
            snprintf(path, sizeof(path), "%s/%s", m->root, de->d_name);
            if (!stat(path, &st) && S_ISDIR(st.st_mode))
                dl_add_(m, &n, DLT_VOLUME_, de->d_name, dl_port_for(m, (const void *)++k));
        }
        if (dir)
            closedir(dir);
    }
#endif
    for (i = 0; i < m->nassigns; i++)
        dl_add(m, &n, DLT_DIRECTORY_, m->assigns[i].name);
    dl_add(m, &n, DLT_DIRECTORY_, "PROGDIR");
    if (m->hb_devnode) {
        /* --mount: the handler's own DeviceNode in its device's place (NG-nfs-handler looks
         * for it and ends when it is gone) */
        uint32_t prev = dl_block, e, k, hn = qrx_mos_rd32(m, m->hb_devnode + 40u) << 2;
        for (k = 0; k < DL_MAX + 1u && (e = qrx_mos_rd32(m, prev) << 2) != 0; k++, prev = e) {
            uint32_t en = qrx_mos_rd32(m, e + 40u) << 2, len;
            if (qrx_mos_rd32(m, e + 4u) != DLT_DEVICE_ || !en || !hn ||
                (len = qrx_mos_rd8(m, en)) != qrx_mos_rd8(m, hn) ||
                strncasecmp((const char *)m->mem + en + 1, (const char *)m->mem + hn + 1, len))
                continue;
            qrx_mos_wr32(m, m->hb_devnode, qrx_mos_rd32(m, e));
            qrx_mos_wr32(m, prev, m->hb_devnode >> 2);
            break;
        }
    }
    dl_root(m);
    if (dl_dosinfo)
        qrx_mos_wr32(m, dl_dosinfo + 4u, qrx_mos_rd32(m, dl_block));
    return dl_block;
}

/* NextDosEntry(dlist, flags) and FindDosEntry(dlist, name, flags): LDF_DEVICES 4, LDF_VOLUMES 8,
 * LDF_ASSIGNS 16 */
static int dl_wanted(uint32_t type, uint32_t flags)
{
    return (type == DLT_DEVICE_ && (flags & 4u)) || (type == DLT_VOLUME_ && (flags & 8u)) ||
           ((type == DLT_DIRECTORY_ || type == DLT_LATE_ || type == DLT_NONBINDING_) && (flags & 16u));
}

static uint32_t dl_next(qrx_mos_t *m, uint32_t dl, uint32_t flags, const char *name)
{
    uint32_t guard = 0;
    if (!dl)
        return 0;
    while ((dl = qrx_mos_rd32(m, dl) << 2) != 0 && guard++ < DL_MAX + 1u) {
        uint32_t len = qrx_mos_rd8(m, dl + 44u);
        if (!dl_wanted(qrx_mos_rd32(m, dl + 4u), flags))
            continue;
        if (!name || (strlen(name) == len && !strncasecmp(name, (const char *)m->mem + dl + 45u, len)))
            return dl;
    }
    return 0;
}

static int lib_override(qrx_mos_t *m, uint32_t libi, int32_t lvo, uint32_t *r)
{
    qrx_ppc_state_t *s = &m->ppc.cpu;
    if (qrx_os3_bridge_call(m, libi, lvo, r))
        return 1;
    /* AROS' DOS devices: FindDosEntry of a device (its handler's port), DoPkt; the rest of the
     * DOS list (NextDosEntry, FindDosEntry of a volume or an assign) is the list below */
    if ((lvo == -684 || lvo == -240) && !strcmp(m->libs[libi].def->name, "dos.library") &&
        qrx_os3_handler_call(m, lvo, r) && (lvo == -240 || *r))
        return 1;
    if (lvo == -756 && !strcmp(m->libs[libi].def->name, "dos.library")) {
        *r = qrx_os3_internalloadseg(m, s->gpr[QRX_M68_D(0)], s->gpr[QRX_M68_A(1)], m->libs[libi].base);
        if (m->trace)
            qrx_mos_log(m, "InternalLoadSeg(%08x) -> %08x", s->gpr[QRX_M68_D(0)], *r);
        return 1;
    }
    if ((lvo == -150 || lvo == -156 || lvo == -762 || lvo == -768) && !strcmp(m->libs[libi].def->name, "dos.library")) {
        /* LoadSeg(D1 name), NewLoadSeg(D1 name, D2 tags): a HUNK file as a 68k seglist;
         * UnLoadSeg(D1 seglist): the memory stays (a detached process unloads the code it runs) */
        char name[QRX_MOS_PATH];
        if (lvo == -156 || lvo == -762) {     /* (InternalUnLoadSeg: D1 seglist, A1 free func) */
            *r = 0xFFFFFFFFu;
            return 1;
        }
        qrx_mos_str(m, s->gpr[QRX_M68_D(1)], name, sizeof(name));
        *r = qrx_os3_loadseg(m, name);
        if (m->trace)
            qrx_mos_log(m, "LoadSeg(\"%s\") -> %08x", name, *r);
        return 1;
    }
    if ((lvo == -108 || lvo == -114) && !strcmp(m->libs[libi].def->name, "lowlevel.library")) {
        /* AddVBlankInt(A0 routine, A1 data): the routine runs with the vertical blank servers
         * (A1 = data), its handle an Interrupt structure; RemVBlankInt(A1 handle) */
        os3_t *o = (os3_t *)m->cpu68;
        unsigned i;
        if (lvo == -108) {
            uint32_t is = o->nvbl < 16u ? qrx_mos_alloc(m, 22, 1u << 16) : 0;
            if (is) {
                qrx_mos_wr32(m, is + 14u, s->gpr[QRX_M68_A(1)]);
                qrx_mos_wr32(m, is + 18u, s->gpr[QRX_M68_A(0)]);
                o->vbl[o->nvbl++] = is;
            }
            *r = is;
        } else {
            uint32_t is = s->gpr[QRX_M68_A(1)];
            for (i = 0; i < o->nvbl; i++)
                if (o->vbl[i] == is) {
                    o->vbl[i] = o->vbl[--o->nvbl];
                    qrx_mos_dealloc(m, is);
                    break;
                }
            *r = 0;
        }
        return 1;
    }
    if ((lvo == -228 || lvo == -456 || lvo == -462) && !strcmp(m->libs[libi].def->name, "graphics.library")) {
        /* WaitBlit, OwnBlitter, DisownBlitter keep all registers in the ROM: AMOS' blitter
         * routines keep BLTSIZE in D0 across a WaitBlit (Timebomb, else a blit of 64x1024 words) */
        s->gpr[1] = 1u;
        return 0;
    }
    if (libi == LIB_EXEC) {
        switch (lvo) {
        case -120:     /* Disable */
        case -126:     /* Enable */
        case -132:     /* Forbid */
        case -138:     /* Permit: they keep all registers on AmigaOS; QRXMorphOS does the work */
            s->gpr[1] = 1u;
            return 0;
        case -732: {   /* StackSwap(A0 struct StackSwapStruct): Lower, Upper, Pointer */
            uint32_t sss = s->gpr[QRX_M68_A(0)], task = m->process;
            uint32_t lower = qrx_mos_rd32(m, sss), upper = qrx_mos_rd32(m, sss + 4u),
                     sp = qrx_mos_rd32(m, sss + 8u);
            qrx_mos_wr32(m, sss, qrx_mos_rd32(m, task + 58u));
            qrx_mos_wr32(m, sss + 4u, qrx_mos_rd32(m, task + 62u));
            qrx_mos_wr32(m, sss + 8u, s->gpr[QRX_M68_A(7)]);
            qrx_mos_wr32(m, task + 58u, lower);
            qrx_mos_wr32(m, task + 62u, upper);
            s->gpr[QRX_M68_A(7)] = sp;
            *r = 0;
            return 1;
        }
        case -30: {    /* Supervisor(A5 userFunction): it runs to an RTE, here on the same stack */
            uint32_t sp = s->gpr[QRX_M68_A(7)] - 8u;
            qrx_mos_wr16(m, sp, (uint16_t)(0x2000u | (s->cr & 0x1Fu)));   /* SR, supervisor */
            qrx_mos_wr32(m, sp + 2u, s->lr);                               /* back to the caller */
            qrx_mos_wr16(m, sp + 6u, 0x0020u);                             /* format 0, vector 8 */
            super_enter(m, sp, sp + 8u);                                   /* USP: the caller's stack */
            s->gpr[QRX_M68_A(7)] = sp;
            s->gpr[QRX_M68_PENDING] = 0;          /* the registers stay as the function leaves them */
            s->pc = s->gpr[QRX_M68_A(5)];
            m->jumped = 1;
            *r = 0;
            return 1;
        }
        case -180: {   /* Cause(A1 interrupt): the software interrupt runs now (A1 is_Data, A5 is_Code);
                        * players' CIA interrupts start their music routine so (PTPlay's
                        * PRO-Soft-Interrupt in VampireDemo2D) */
            uint32_t is = s->gpr[QRX_M68_A(1)];
            if (is)
                call_server(m, is);
            *r = 0;
            return 1;
        }
        case -162: {   /* SetIntVector(D0 intNumber, A1 interrupt): the old one back; the audio
                        * interrupts' handlers run (vbl_run) */
            os3_t *o = (os3_t *)m->cpu68;
            uint32_t num = s->gpr[QRX_M68_D(0)];
            *r = 0;
            if (num < 16u) {
                *r = o->intvec[num];
                o->intvec[num] = s->gpr[QRX_M68_A(1)];
            }
            return 1;
        }
        case -168:     /* AddIntServer(D0 intNumber, A1 interrupt): the vertical blank ones run */
        case -174: {   /* RemIntServer */
            os3_t *o = (os3_t *)m->cpu68;
            uint32_t num = s->gpr[QRX_M68_D(0)], is = s->gpr[QRX_M68_A(1)];
            unsigned i;
            if (num == 5u) {
                for (i = 0; i < o->nvbl && o->vbl[i] != is; i++)
                    ;
                if (lvo == -168 && i == o->nvbl && o->nvbl < 16u)
                    o->vbl[o->nvbl++] = is;
                else if (lvo == -174 && i < o->nvbl)
                    o->vbl[i] = o->vbl[--o->nvbl];
            }
            *r = 0;
            return 1;
        }
        case -108: {   /* Alert(D7): a dead-end alert ends the program, a recoverable one is reported */
            uint32_t num = s->gpr[QRX_M68_D(7)];
            qrx_mos_log(m, "Alert(0x%08x)%s", num, (num & 0x80000000u) ? ": dead-end, the program stops" : "");
            if (num & 0x80000000u)
                qrx_mos_stop(m, "dead-end Alert 0x%08x", num);
            *r = 0;
            return 1;
        }
        case -78:      /* InitStruct(A1 initTable, A2 memory, D0 size) */
            qrx_os3_initstruct(m, s->gpr[QRX_M68_A(1)], s->gpr[QRX_M68_A(2)], s->gpr[QRX_M68_D(0)]);
            *r = 0;
            return 1;
        case -90:      /* MakeFunctions(A0 target, A1 functionArray, A2 funcDispBase) */
            *r = qrx_os3_makefunctions(m, s->gpr[QRX_M68_A(0)], s->gpr[QRX_M68_A(1)], s->gpr[QRX_M68_A(2)]);
            return 1;
        case -396:     /* AddLibrary(A1 library): a library the program built itself */
            qrx_os3_addlibrary(m, s->gpr[QRX_M68_A(1)]);
            *r = 0;
            return 1;
        case -84:      /* MakeLibrary(A0 vectors, A1 structure, A2 init, D0 dataSize, D1 segList) */
            *r = qrx_os3_makelibrary(m, s->gpr[QRX_M68_A(0)], s->gpr[QRX_M68_A(1)], s->gpr[QRX_M68_A(2)],
                                     s->gpr[QRX_M68_D(0)], s->gpr[QRX_M68_D(1)]);
            return 1;
        case -552:     /* OpenLibrary(A1 name, D0 version) */
        case -408: {   /* OldOpenLibrary(A1 name) */
            char name[128];
            uint32_t ver = lvo == -552 ? s->gpr[QRX_M68_D(0)] : 0, b = 0;
            qrx_mos_str(m, s->gpr[QRX_M68_A(1)], name, sizeof(name));
            if (qrx_mos_find_lib(m, name, ver) && !(qrx_mos_lib_is_stub(m, name) &&
                                                    (b = qrx_os3_open68(m, name, ver)) != 0))
                return 0;                     /* the HLE's own (a placeholder yields to a 68k file) */
            b = b ? b : qrx_os3_open68(m, name, ver);
            if (!b)
                b = mcc_probe(m, name, ver);
            if (!b) {
                /* (QRXMorphOS reports it missing; a later call through its 0 base names it) */
                snprintf(os3_lastlib, sizeof(os3_lastlib), "%s %u", name, ver);
                return 0;
            }
            *r = b;
            return 1;
        }
        case -414:     /* CloseLibrary(A1) */
            if (qrx_os3_is68(m, s->gpr[QRX_M68_A(1)])) {
                qrx_os3_close68(m, s->gpr[QRX_M68_A(1)]);
                *r = 0;
                return 1;
            }
            return 0;
        case -150:     /* SuperState: the old supervisor stack (none here) */
        case -156:     /* UserState */
            *r = 0;
            return 1;
        case -114:     /* Debug */
        case -636:     /* CacheClearU */
        case -642:     /* CacheClearE */
            *r = 0;
            return 1;
        case -528: {   /* GetCC: the CCR in D0 */
            *r = s->cr & 0x1Fu;
            return 1;
        }
        case -144: {   /* SetSR(D0 new, D1 mask): only the CCR exists here */
            uint32_t old = s->cr & 0x1Fu, nw = s->gpr[QRX_M68_D(0)], mask = s->gpr[QRX_M68_D(1)] & 0x1Fu;
            s->cr = (old & ~mask) | (nw & mask);
            *r = old;
            return 1;
        }
        default:
            break;
        }
    }
    if (lvo == -426 && !strcmp(m->libs[libi].def->name, "intuition.library")) {
        /* GetScreenData(buffer A0, size D0, type D1, screen A1): a copy of the Workbench's struct
         * Screen (QRXMorphOS' mirror of it) */
        uint32_t buf = s->gpr[QRX_M68_A(0)], size = s->gpr[QRX_M68_D(0)], scr, i, save[16];
        for (i = 0; i < 16; i++)
            save[i] = qrx_mos_reg(m, i * 4u);
        qrx_mos_setreg(m, QRX_MOS_EH_A(0), 0);
        scr = qrx_mos_lib_call(m, libi, -510);              /* LockPubScreen(NULL) */
        if (scr && buf && size && qrx_mos_valid(m, buf, size)) {
            qrx_mos_copy(m->mem + buf, m->mem + scr, size < 346u ? size : 346u);
            qrx_mos_setreg(m, QRX_MOS_EH_A(0), 0);
            qrx_mos_setreg(m, QRX_MOS_EH_A(1), scr);
            qrx_mos_lib_call(m, libi, -516);                /* UnlockPubScreen */
        }
        for (i = 0; i < 16; i++)
            qrx_mos_setreg(m, i * 4u, save[i]);
        *r = scr ? 1u : 0u;
        return 1;
    }
    if (libi == LIB_DOS) {
        /* the DOS list: programs that list volumes and assigns see an empty one (a list header
         * to lock, no entries) instead of failing on the missing functions */
        switch (lvo) {
        case -654:     /* LockDosList(D1 flags) */
        case -666:     /* AttemptLockDosList */
            *r = dl_build(m);
            if (DL_TRACE(m)) {
                uint32_t e = *r, k = 0;
                qrx_mos_log(m, "LockDosList(%x)", s->gpr[QRX_M68_D(1)]);
                while (e && (e = qrx_mos_rd32(m, e) << 2) != 0 && k++ < DL_MAX)
                    qrx_mos_log(m, "  type %u task %08x \"%.*s\"", qrx_mos_rd32(m, e + 4u), qrx_mos_rd32(m, e + 8u),
                                (int)qrx_mos_rd8(m, e + 44u), (const char *)m->mem + e + 45u);
            }
            return 1;
        case -660:     /* UnLockDosList */
            *r = 0;
            return 1;
        case -624: {   /* AssignPath(D1 name, D2 path): an assign to a directory, as QRXMorphOS keeps them */
            char name[64], path[512], host[1024];
            size_t n;
            qrx_mos_str(m, s->gpr[QRX_M68_D(1)], name, sizeof(name));
            qrx_mos_str(m, s->gpr[QRX_M68_D(2)], path, sizeof(path));
            n = strlen(name);
            if (n && name[n - 1] == ':')
                name[n - 1] = 0;
            *r = name[0] && qrx_mos_host_path(m, path, host, sizeof(host)) && qrx_mos_assign(m, name, host) ? 0xFFFFFFFFu : 0;
            return 1;
        }
        case -510:     /* GetConsoleTask: the process' pr_ConsoleTask */
        case -522:     /* GetFileSysTask: pr_FileSystemTask */
            *r = qrx_mos_rd32(m, m->process + (lvo == -510 ? 164u : 168u));
            return 1;
        case -516:     /* SetConsoleTask(D1 port): the old one (ZodiTV) */
        case -528: {   /* SetFileSysTask(D1 port) */
            uint32_t at = m->process + (lvo == -516 ? 164u : 168u);
            *r = qrx_mos_rd32(m, at);
            qrx_mos_wr32(m, at, s->gpr[QRX_M68_D(1)]);
            return 1;
        }
        case -888:     /* StartNotify(D1 notifyrequest): accepted, no notification arrives */
            *r = 0xFFFFFFFFu;
            return 1;
        case -894:     /* EndNotify */
            *r = 0;
            return 1;
        case -684: {   /* FindDosEntry(D1 dlist, D2 name, D3 flags) */
            char name[64];
            size_t k;
            qrx_mos_str(m, s->gpr[QRX_M68_D(2)], name, sizeof(name));
            k = strlen(name);
            if (k && name[k - 1] == ':')
                name[k - 1] = 0;
            *r = dl_next(m, s->gpr[QRX_M68_D(1)], s->gpr[QRX_M68_D(3)], name);
            if (DL_TRACE(m))
                qrx_mos_log(m, "FindDosEntry(\"%s\", %x) -> %x", name, s->gpr[QRX_M68_D(3)], *r);
            return 1;
        }
        case -690:     /* NextDosEntry(D1 dlist, D2 flags) */
            *r = dl_next(m, s->gpr[QRX_M68_D(1)], s->gpr[QRX_M68_D(2)], NULL);
            if (DL_TRACE(m) && *r)
                qrx_mos_log(m, "NextDosEntry(%x) -> type %u \"%.*s\"", s->gpr[QRX_M68_D(2)], qrx_mos_rd32(m, *r + 4u),
                            (int)qrx_mos_rd8(m, *r + 44u), (const char *)m->mem + *r + 45u);
            return 1;
        default:
            break;
        }
    }
#ifdef __AROS__
    if (libi == LIB_DOS) {
        /* AmigaOS programs keep their settings in ENV:/ENVARC: (Velox/Window, Velox/Home...):
         * the system's own variables, not QRXMorphOS' host environment */
        uint32_t name = s->gpr[QRX_M68_D(1)], buf = s->gpr[QRX_M68_D(2)], size = s->gpr[QRX_M68_D(3)];
        uint32_t flags = s->gpr[QRX_M68_D(4)];
        if ((lvo == -906 || lvo == -900) && qrx_mos_valid(m, name, 1) && (!size || qrx_mos_valid(m, buf, size))) {
            LONG res;
            if (lvo == -906)          /* GetVar(name, buffer, size, flags) */
                res = GetVar((CONST_STRPTR)(m->mem + name), size ? (STRPTR)(m->mem + buf) : NULL, (LONG)size, flags);
            else                      /* SetVar(name, buffer, size, flags) */
                res = SetVar((CONST_STRPTR)(m->mem + name), buf ? (CONST_STRPTR)(m->mem + buf) : NULL, (LONG)size, flags);
            if (lvo == -906 ? res < 0 : !res)
                m->io_err = (uint32_t)IoErr();
            *r = (uint32_t)res;
            return 1;
        }
    }
#endif
    return 0;
}

extern qrx_mos_libdef_t qrx_os3_blib_defs[];
extern const unsigned qrx_os3_nblibs;
int qrx_os3_minigl_available(void);

void qrx_os3_prepare(void)
{
    unsigned k;
    qrx_os3_bridge_defs();
    qrx_mos_nextra = 0;
    for (k = 0; k < qrx_os3_nblibs && k < QRX_MOS_MAX_EXTRA - 1; k++)
        qrx_mos_extra_libraries[qrx_mos_nextra++] = &qrx_os3_blib_defs[k];
#ifdef __AROS__
    /* minigl.library on the board's GL door (qrx_os3_minigl.c) */
    if (qrx_os3_minigl_available() && qrx_mos_nextra < QRX_MOS_MAX_EXTRA) {
        extern const qrx_mos_libdef_t qrx_os3_minigl_lib;
        qrx_mos_extra_libraries[qrx_mos_nextra++] = &qrx_os3_minigl_lib;
    }
#endif
}


/* exec's busiest functions in 68k code: every HLE call leaves the door and costs QRX OS One 64
 * about 200 microseconds, and a C library's malloc takes six (ixemul: Forbid, Permit, FindTask,
 * ObtainSemaphore, AllocPooled, ReleaseSemaphore). Forbid/Permit count in ExecBase's TDNestCnt
 * (-1: not forbidden; the scheduler reads it, task switches keep it per task), FindTask(0) reads
 * ThisTask, ObtainSemaphore takes a free one or nests in its own, ReleaseSemaphore counts down a
 * nested hold; anything else jumps on to the HLE. QRX_OS3_NOFASTEXEC=1: all through the HLE. */
static void exec_fast(qrx_mos_t *m)
{
    uint32_t sb = m->sysbase, tt = sb + 276u, nest = sb + 0x127u, blk, at, k;
    static const int lvos[5] = { 132, 138, 294, 564, 570 };
    uint32_t hle[5];
    if (getenv("QRX_OS3_NOFASTEXEC"))
        return;
    for (k = 0; k < 5; k++) {
        uint32_t v = sb - (uint32_t)lvos[k], slot = qrx_mos_rd32(m, v + 2u);
        if (qrx_mos_rd16(m, v) != 0x4EF9u || qrx_mos_rd16(m, slot) != 0x4EF9u ||
            qrx_mos_rd32(m, slot + 2u) < QRX_MOS_MAGIC_BASE)
            return;
        hle[k] = slot;                      /* the stub's JMP <HLE> */
    }
    blk = qrx_mos_perm(m, 128u, 8);
    if (!blk)
        return;
    at = blk;
#define P16(x) (qrx_mos_wr16(m, at, (uint16_t)(x)), at += 2u)
#define P32(x) (qrx_mos_wr32(m, at, (uint32_t)(x)), at += 4u)
#define SETV(i) qrx_mos_wr32(m, sb - (uint32_t)lvos[i] + 2u, at)
    qrx_mos_wr8(m, nest, 0xFFu);
    m->tdnest_at = nest;
    SETV(0); P16(0x5239); P32(nest); P16(0x4E75);                  /* Forbid: addq.b #1,nest.l; rts */
    SETV(1); P16(0x5339); P32(nest); P16(0x4E75);                  /* Permit: subq.b #1,nest.l; rts */
    SETV(2);                                                       /* FindTask */
    P16(0xB2FC); P16(0x0000);                                      /* cmpa.w #0,a1 */
    P16(0x6608);                                                   /* bne.s hle */
    P16(0x2039); P32(tt);                                          /* move.l ThisTask.l,d0 */
    P16(0x4E75);                                                   /* rts */
    P16(0x4EF9); P32(hle[2]);                                      /* hle: jmp */
    SETV(3);                                                       /* ObtainSemaphore(a0) */
    P16(0x4A68); P16(14);                                          /* tst.w SS_NestCount(a0) */
    P16(0x670C);                                                   /* beq.s free */
    P16(0x2028); P16(40);                                          /* move.l SS_Owner(a0),d0 */
    P16(0xB0B9); P32(tt);                                          /* cmp.l ThisTask.l,d0 */
    P16(0x6612);                                                   /* bne.s hle */
    P16(0x5268); P16(14);                                          /* free: addq.w #1,14(a0) */
    P16(0x5268); P16(44);                                          /* addq.w #1,SS_QueueCount(a0) */
    P16(0x2179); P32(tt); P16(40);                                 /* move.l ThisTask.l,40(a0) */
    P16(0x4E75);
    P16(0x4EF9); P32(hle[3]);
    SETV(4);                                                       /* ReleaseSemaphore(a0) */
    P16(0x0C68); P16(1); P16(14);                                  /* cmpi.w #1,14(a0) */
    P16(0x630A);                                                   /* bls.s hle */
    P16(0x5368); P16(14);                                          /* subq.w #1,14(a0) */
    P16(0x5368); P16(44);                                          /* subq.w #1,44(a0) */
    P16(0x4E75);
    P16(0x4EF9); P32(hle[4]);
#undef P16
#undef P32
#undef SETV
}

/* exec's vectors jump to the HLE window above the 68k memory; programs that read the code behind a
 * vector (CopyMemAIO's benchmarks look for their own CopyMem, the 4 bytes in front of it included)
 * would fault there. So exec's vectors go through stubs in RAM: NOP, then the JMP to the HLE. */
static void exec_stubs(qrx_mos_t *m)
{
    uint32_t base = m->sysbase, neg = qrx_mos_rd16(m, base + 16u), lvo, blk, n = 0;
    blk = qrx_mos_perm(m, (neg / 6u + 1u) * 8u, 8);
    if (!blk)
        return;
    for (lvo = 6; lvo + 6u <= neg; lvo += 6) {
        uint32_t v = base - lvo, slot = blk + 8u * n++;
        if (qrx_mos_rd16(m, v) != 0x4EF9u || qrx_mos_rd32(m, v + 2u) < QRX_MOS_MAGIC_BASE)
            continue;
        qrx_mos_wr16(m, slot, 0x4E71);                         /* nop */
        qrx_mos_wr16(m, slot + 2u, 0x4EF9);                    /* jmp <HLE> */
        qrx_mos_wr32(m, slot + 4u, qrx_mos_rd32(m, v + 2u));
        qrx_mos_wr32(m, v + 2u, slot + 2u);
    }
    exec_fast(m);
}

int qrx_os3_init(qrx_mos_t *m)
{
    os3_t *o = (os3_t *)calloc(1, sizeof(*o));
    if (!o)
        return 0;
    qec64_init(&o->cpu, m->mem, m->mem_size, 0);
    o->cpu.m64 = false;                 /* the 68040 integer instruction set, 32-bit addresses */
    o->cpu.fpu68881 = !getenv("QRX_OS3_NOFPU");   /* with a 68881/68882 (QRX_OS3_NOFPU=1: without) */
    o->cpu.ac68080 = !getenv("QRX_OS3_NO68080");  /* with the 68080's AMMX (QRX_OS3_NO68080=1: without) */
    m->cpu68 = o;
    m->cpu68_run = run68;
    m->audio_io = qrx_os3_audio_io;
    m->lib_override = lib_override;
    m->time_over = os3_time_over;
    m->no_jit = 1;
    qrx_os3_bridge_init(m);
    qrx_os3_dt68_init(m);       /* 68k picture datatypes (QRXOS3 only) */
    chipset_init(m, o);
    o->start_us = now_us();
    exec_stubs(m);
    qrx_os3_maggie_reset();
    {   /* DOSBase->dl_TimeReq (58): a timerequest on timer.device; programs take TimerBase from its
         * io_Device (AMPlayer, Amatrix, AmiNeoGeo: libnix' clock()) */
        uint32_t dos = qrx_mos_find_lib(m, "dos.library", 0), tim = qrx_mos_find_lib(m, "timer.device", 0);
        if (dos && tim && !qrx_mos_rd32(m, dos + 58u)) {
            uint32_t tr = qrx_mos_perm(m, 40, 4);
            if (tr) {
                qrx_mos_wr8(m, tr + 8u, 5);         /* NT_MESSAGE */
                qrx_mos_wr16(m, tr + 18u, 40);      /* mn_Length */
                qrx_mos_wr32(m, tr + 20u, tim);     /* io_Device */
                qrx_mos_wr32(m, dos + 58u, tr);
            }
        }
    }
    dl_build(m);     /* (and DOSBase's RootNode, for programs that read the list without a lock) */
    if (!m->idle_pump)
        m->idle_pump = os3_idle;
    qrx_mos_reqtools_init(m);
    qrx_mos_input_devices(m);
    {   /* GfxBase: ChipRevBits0 (236) the AGA chips (as a Vampire, whose SAGA is AGA compatible);
         * DisplayFlags (206) PAL. OpenLara picks its 24-bit palette on AGA, 12-bit colours else. */
        uint32_t gfx = qrx_mos_find_lib(m, "graphics.library", 0);
        if (gfx) {
            qrx_mos_wr8(m, gfx + 236u, 0x0F);   /* GFXF_HR_AGNUS | HR_DENISE | AA_ALICE | AA_LISA */
            qrx_mos_wr16(m, gfx + 206u, 4);     /* PAL */
        }
        /* DefaultFont (154): topaz 8, the system default text font; SNDHPaula takes it for its
         * controls and stops without one */
        if (gfx && !qrx_mos_rd32(m, gfx + 154u)) {
            uint32_t ta = qrx_mos_perm(m, 20, 4), i, f = 0;
            if (ta) {
                qrx_mos_put(m, ta + 8u, "topaz.font", 11);
                qrx_mos_wr32(m, ta, ta + 8u);
                qrx_mos_wr16(m, ta + 4u, 8);
                for (i = 0; i < m->nlibs; i++)
                    if (m->libs[i].base == gfx) {
                        qrx_mos_setreg(m, QRX_MOS_EH_A(6), gfx);
                        qrx_mos_setreg(m, QRX_MOS_EH_A(0), ta);
                        f = qrx_mos_lib_call(m, i, -72);   /* OpenFont */
                    }
                if (f)
                    qrx_mos_wr32(m, gfx + 154u, f);
            }
        }
    }
    {   /* SysBase->MemList (322): a chip and a fast MemHeader over the heap (the first 2 MB count as
         * chip memory, as the board's planar display reads anything). The EFFECT demos (Nix Miz Mee)
         * walk it and stop with "we need at least 512KB chip-memory" on an empty list. */
        uint32_t sb = m->sysbase, list = sb + 322u, chip = qrx_mos_perm(m, 64, 4), fast = qrx_mos_perm(m, 64, 4);
        uint32_t lo = m->heap_lo, mid = m->heap_lo + (2u << 20), hi = m->heap_hi;
        if (chip && fast && hi > mid && qrx_mos_rd32(m, list + 8u) == list) {
            uint32_t h[2] = { chip, fast }, i;
            qrx_mos_put(m, chip + 32u, "chip memory", 12);
            qrx_mos_put(m, fast + 32u, "expansion memory", 17);
            for (i = 0; i < 2; i++) {
                qrx_mos_wr8(m, h[i] + 8u, 10);                               /* NT_MEMORY */
                qrx_mos_wr8(m, h[i] + 9u, (uint8_t)(i ? 0 : 0xF6));          /* chip -10, fast 0 */
                qrx_mos_wr32(m, h[i] + 10u, h[i] + 32u);
                qrx_mos_wr16(m, h[i] + 14u, (uint16_t)(i ? 0x0005u : 0x0003u)); /* PUBLIC|FAST, PUBLIC|CHIP */
                qrx_mos_wr32(m, h[i] + 20u, i ? mid : lo);                    /* mh_Lower */
                qrx_mos_wr32(m, h[i] + 24u, i ? hi : mid);                    /* mh_Upper */
                qrx_mos_wr32(m, h[i] + 28u, i ? hi - mid : mid - lo);         /* mh_Free */
            }
            /* (fast first: AmigaOS keeps the list by priority, fast 0 before chip -10) */
            qrx_mos_wr32(m, fast, chip);
            qrx_mos_wr32(m, fast + 4u, list);
            qrx_mos_wr32(m, chip, list + 4u);
            qrx_mos_wr32(m, chip + 4u, fast);
            qrx_mos_wr32(m, list, fast);
            qrx_mos_wr32(m, list + 8u, chip);
        }
    }
    if (o->cpu.fpu68881 && !getenv("QRX_OS3_HLEMATH"))
        qrx_os3_math_init(m);
    {
        /* IntuitionBase's ActiveScreen (56) and FirstScreen (60): AmigaOS 3 programs (Blitz Basic)
         * read them without LockIBase; LockIBase fills them with the Workbench's mirror */
        uint32_t i;
        for (i = 0; i < m->nlibs; i++)
            if (!strcmp(m->libs[i].def->name, "intuition.library")) {
                qrx_mos_setreg(m, QRX_MOS_EH_A(6), m->libs[i].base);
                qrx_mos_setreg(m, QRX_MOS_EH_D(0), 0);
                qrx_mos_lib_call(m, i, -414);      /* LockIBase */
                qrx_mos_lib_call(m, i, -420);      /* UnlockIBase */
            }
    }
    /* AttnFlags: a 68030 with a 68881/68882 (AFF_68881 | AFF_68882), what most programs check for;
     * without the FPU (QRX_OS3_NOFPU=1) only the integer CPUs; with the 68080 what a Vampire says:
     * AFF_68040 | AFF_FPU40 | AFF_68080 as well (0x47F; Vampire programs and libraries check bit 10,
     * Wazp3D's Warp3D.library AFF_68040) */
    qrx_mos_wr16(m, m->sysbase + 296, (uint16_t)((o->cpu.fpu68881 ? 0x0037u : 0x0007u) | (o->cpu.ac68080 ? 0x0448u : 0u)));
    return 1;
}

void qrx_os3_free(qrx_mos_t *m)
{
    free(m->cpu68);
    m->cpu68 = NULL;
    m->cpu68_run = NULL;
}

uint64_t qrx_os3_insns(qrx_mos_t *m)
{
    return m->cpu68 ? ((os3_t *)m->cpu68)->insns : 0;
}
