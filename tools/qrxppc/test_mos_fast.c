/* qrx_mos_fast.h: the exec calls the host behind the PowerPC door answers itself, checked
 * against what qrx_mos_exec.c does with them (and which calls must go back to the guest). */
#include "qrx_mos_fast.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEM 65536u
#define EXEC 0x1000u
#define EMUL 0x2000u
#define SEM 0x3000u
#define ME 0x4000u
#define OTHER 0x5000u

static uint8_t mem[MEM];
static qrx_ppc_t p;
static qrx_mos_fast_t f;
static int failures, checks;

static void check(const char *what, int ok)
{
    checks++;
    if (!ok) {
        failures++;
        printf("FAIL %s\n", what);
    }
}

/* a call as the PowerPC code makes it: EmulCallDirectOS(lvo) with A6 = ExecBase */
static int call(int32_t lvo, uint32_t a0, uint32_t a1, uint32_t d0)
{
    qrx_mos_fast_wr32(&p, EMUL + 0, d0);
    qrx_mos_fast_wr32(&p, EMUL + 32, a0);
    qrx_mos_fast_wr32(&p, EMUL + 36, a1);
    qrx_mos_fast_wr32(&p, EMUL + 56, EXEC);
    p.cpu.gpr[3] = (uint32_t)lvo;
    p.cpu.pc = p.fault_addr = QRX_MOS_FAST_CALLDIRECTOS;
    p.cpu.lr = 0x8888;
    return qrx_mos_fast_call(&p, &f);
}

static uint16_t nest(void) { return qrx_mos_fast_rd16(&p, SEM + 14); }
static uint32_t owner(void) { return qrx_mos_fast_rd32(&p, SEM + 40); }

int main(void)
{
    p.mem.data = mem;
    p.mem.size = MEM;
    f.execbase = EXEC;
    f.emul = EMUL;
    f.process = ME;

    check("FindTask(NULL)", call(-294, 0, 0, 0) && p.cpu.gpr[3] == ME && p.cpu.pc == 0x8888 &&
                            qrx_mos_fast_rd32(&p, EMUL) == ME);
    check("FindTask(name) goes to the guest", !call(-294, 0, 0x100, 0) && p.cpu.pc == QRX_MOS_FAST_CALLDIRECTOS);
    check("Forbid", call(-132, 0, 0, 0) && f.forbid == 1);
    check("Permit", call(-138, 0, 0, 0) && f.forbid == 0);
    check("Permit at 0 stays 0", call(-138, 0, 0, 0) && f.forbid == 0);

    memcpy(mem + 0x6000, "abcdefgh", 8);
    check("CopyMem", call(-624, 0x6000, 0x6100, 8) && !memcmp(mem + 0x6100, "abcdefgh", 8));
    check("CopyMem overlapping", call(-624, 0x6000, 0x6002, 6) && !memcmp(mem + 0x6000, "ababcdef", 8));
    check("CopyMem outside: nothing, answered", call(-624, MEM - 4, 0x6100, 8) && mem[0x6100] == 'a');

    check("ObtainSemaphore free", call(-564, SEM, 0, 0) && nest() == 1 && owner() == ME);
    check("ObtainSemaphoreShared nested", call(-678, SEM, 0, 0) && nest() == 2 && owner() == ME &&
                                         qrx_mos_fast_rd16(&p, SEM + 44) == 2);
    check("ReleaseSemaphore to 1", call(-570, SEM, 0, 0) && nest() == 1 && owner() == ME);
    f.semwait = 1;
    check("ReleaseSemaphore to 0 with waiters goes to the guest", !call(-570, SEM, 0, 0) && nest() == 1);
    f.semwait = 0;
    check("ReleaseSemaphore to 0", call(-570, SEM, 0, 0) && nest() == 0 && owner() == 0);
    check("ReleaseSemaphore of a free one", call(-570, SEM, 0, 0) && nest() == 0);
    qrx_mos_fast_wr16(&p, SEM + 14, 1);
    qrx_mos_fast_wr32(&p, SEM + 40, OTHER);
    check("ObtainSemaphore held by another task goes to the guest", !call(-564, SEM, 0, 0) && nest() == 1 &&
                                                                     owner() == OTHER);
    check("semaphore outside memory goes to the guest", !call(-564, MEM - 8, 0, 0));

    check("other functions go to the guest", !call(-198, 0, 0, 0));   /* AllocMem */
    qrx_mos_fast_wr32(&p, EMUL + 56, 0x7777);
    p.cpu.gpr[3] = (uint32_t)-294;
    p.cpu.pc = p.fault_addr = QRX_MOS_FAST_CALLDIRECTOS;
    check("other libraries go to the guest", !qrx_mos_fast_call(&p, &f));
    p.cpu.pc = 0x1234;
    check("not a call: nothing", !qrx_mos_fast_call(&p, &f));
    check("answered calls counted", f.calls == 12);

    /* QRXOS4's newlib.library: slots of a made-up interface window, arguments from r3 */
    {
        static const char *const names[QRX_MOS_FAST_NL] = QRX_MOS_FAST_NL_NAMES;
        unsigned k;
        double d;
        f.nl_pc = 0xF8030000u;
        for (k = 0; k < QRX_MOS_FAST_NL; k++)
            f.nl_slot[k] = (uint16_t)(30 + k);
        check("16 names", !strcmp(names[QRX_MOS_FAST_NL_CEILF], "ceilf"));
#define NL(fn, a, b, c) (p.cpu.gpr[3] = (a), p.cpu.gpr[4] = (b), p.cpu.gpr[5] = (c), p.cpu.lr = 0x9999, \
                         p.cpu.pc = p.fault_addr = f.nl_pc + 4u * (30u + (fn)), qrx_mos_fast_call(&p, &f))
        memcpy(mem + 0x7000, "hello\0world\0", 12);
        check("memcpy", NL(QRX_MOS_FAST_NL_MEMCPY, 0x7100, 0x7000, 6) && p.cpu.gpr[3] == 0x7100 &&
                        !strcmp((char *)mem + 0x7100, "hello") && p.cpu.pc == 0x9999);
        check("memcpy outside goes to the guest", !NL(QRX_MOS_FAST_NL_MEMCPY, MEM - 2, 0x7000, 6));
        check("memset", NL(QRX_MOS_FAST_NL_MEMSET, 0x7200, 'x', 3) && !memcmp(mem + 0x7200, "xxx", 3));
        check("strlen", NL(QRX_MOS_FAST_NL_STRLEN, 0x7006, 0, 0) && p.cpu.gpr[3] == 5);
        memset(mem + MEM - 4, 'z', 4);
        check("strlen without an end goes to the guest", !NL(QRX_MOS_FAST_NL_STRLEN, MEM - 4, 0, 0));
        check("strcmp", NL(QRX_MOS_FAST_NL_STRCMP, 0x7000, 0x7100, 0) && p.cpu.gpr[3] == 0);
        check("strcmp less", NL(QRX_MOS_FAST_NL_STRCMP, 0x7000, 0x7006, 0) && (int32_t)p.cpu.gpr[3] < 0);
        check("strchr", NL(QRX_MOS_FAST_NL_STRCHR, 0x7000, 'l', 0) && p.cpu.gpr[3] == 0x7002);
        check("strrchr", NL(QRX_MOS_FAST_NL_STRRCHR, 0x7000, 'l', 0) && p.cpu.gpr[3] == 0x7003);
        check("strchr none", NL(QRX_MOS_FAST_NL_STRCHR, 0x7000, 'q', 0) && p.cpu.gpr[3] == 0);
        check("strcpy", NL(QRX_MOS_FAST_NL_STRCPY, 0x7300, 0x7006, 0) && !strcmp((char *)mem + 0x7300, "world"));
        d = 2.25;
        memcpy(&p.cpu.fpr[1], &d, 8);
        check("sqrt", NL(QRX_MOS_FAST_NL_SQRT, 0, 0, 0) && (memcpy(&d, &p.cpu.fpr[1], 8), d == 1.5) &&
                      p.cpu.gpr[3] == 0);
        d = -1.5;
        memcpy(&p.cpu.fpr[1], &d, 8);
        check("floorf", NL(QRX_MOS_FAST_NL_FLOORF, 0, 0, 0) && (memcpy(&d, &p.cpu.fpr[1], 8), d == -2.0));
        check("other newlib functions go to the guest", !(p.cpu.gpr[3] = 0, p.cpu.lr = 0x9999,
                                                          p.cpu.pc = p.fault_addr = f.nl_pc + 4u * 200u,
                                                          qrx_mos_fast_call(&p, &f)));
        f.nl_pc = 0;
    }

    /* QRXOS4's exec interface: FindTask(NULL) and the semaphores (Self in r3, the argument in r4) */
    {
        f.ex_pc = 0xF8050000u;
        f.ex_slot[QRX_MOS_FAST_EX_FINDTASK] = 50;
        f.ex_slot[QRX_MOS_FAST_EX_OBTAIN] = 77;
        f.ex_slot[QRX_MOS_FAST_EX_OBTAINSHARED] = 79;
        f.ex_slot[QRX_MOS_FAST_EX_RELEASE] = 81;
        f.semwait = 0;
#define EX(slot, arg) (p.cpu.gpr[4] = (arg), p.cpu.lr = 0x9999, p.cpu.pc = p.fault_addr = f.ex_pc + 4u * (slot), \
                       qrx_mos_fast_call(&p, &f))
        memset(mem + SEM, 0, 46);
        check("OS4 FindTask(NULL)", EX(50, 0) && p.cpu.gpr[3] == ME && p.cpu.pc == 0x9999);
        check("OS4 FindTask(name) goes to the guest", !EX(50, 0x100));
        check("OS4 ObtainSemaphore", EX(77, SEM) && nest() == 1 && owner() == ME);
        check("OS4 ObtainSemaphoreShared nested", EX(79, SEM) && nest() == 2);
        check("OS4 ReleaseSemaphore", EX(81, SEM) && nest() == 1 && EX(81, SEM) && nest() == 0 && owner() == 0);
        qrx_mos_fast_wr16(&p, SEM + 14, 1);
        qrx_mos_fast_wr32(&p, SEM + 40, OTHER);
        check("OS4 ObtainSemaphore held elsewhere goes to the guest", !EX(77, SEM));
        check("OS4 other exec slots go to the guest", !EX(51, 0));
        f.ex_pc = 0;
    }

    /* QRXOS4's mesa.library: the GL stream in "the guest's RAM" (here the same array) */
    {
        uint8_t *tab = mem + 0x8000;
        uint64_t cur = 0x9000, lim = 0x9000 + 64;
        float x;
        double d;
        f.ram = mem;
        f.ram_size = MEM;
        f.gl_pc = 0xF8040000u;
        f.gl_n = 4;
        f.gl_tab = 0x8000;
        f.gl_cur = 0x8800;
        f.gl_lim = 0x8808;
        memset(tab, 0, 32);
        /* slot 1: id 26, 1 word, 1 argument (unsigned char); slot 2: id 1130, 3 words: float, double */
        qrx_mos_fast_wr32(&p, 0x8008, 26u << 20 | 1u << 8 | 1u);
        qrx_mos_fast_wr32(&p, 0x800C, 2u);
        qrx_mos_fast_wr32(&p, 0x8010, 1130u << 20 | 3u << 8 | 2u);
        qrx_mos_fast_wr32(&p, 0x8014, 6u | 7u << 3);
        qrx_mos_fast_wr32(&p, 0x8800, 0);
        qrx_mos_fast_wr32(&p, 0x8804, (uint32_t)cur);
        qrx_mos_fast_wr32(&p, 0x8808, 0);
        qrx_mos_fast_wr32(&p, 0x880C, (uint32_t)lim);
#define GL(slot) (p.cpu.lr = 0x9999, p.cpu.pc = p.fault_addr = f.gl_pc + 4u * (slot), qrx_mos_fast_call(&p, &f))
        p.cpu.gpr[4] = 0x1FF;
        check("GL unsigned char", GL(1) && qrx_mos_fast_rd32(&p, 0x9000) == (26u << 20 | 1u) &&
                                  qrx_mos_fast_rd32(&p, 0x9004) == 0xFF && qrx_mos_fast_rd32(&p, 0x8804) == 0x9008 &&
                                  p.cpu.pc == 0x9999);
        d = 0.5;
        memcpy(&p.cpu.fpr[1], &d, 8);
        d = -2.0;
        memcpy(&p.cpu.fpr[2], &d, 8);
        check("GL float and double", GL(2) && qrx_mos_fast_rd32(&p, 0x9008) == (1130u << 20 | 3u) &&
                                     (x = 0.5f, qrx_mos_fast_rd32(&p, 0x900C) == *(uint32_t *)&x) &&
                                     qrx_mos_fast_rd32(&p, 0x9010) == 0xC0000000u &&
                                     qrx_mos_fast_rd32(&p, 0x9014) == 0 && qrx_mos_fast_rd32(&p, 0x8804) == 0x9018);
        check("GL slot without a description goes to the guest", !GL(0));
        check("GL slot beyond the table goes to the guest", !GL(9));
        qrx_mos_fast_wr32(&p, 0x880C, 0x901C);    /* one word left */
        check("GL stream full goes to the guest", !GL(2) && qrx_mos_fast_rd32(&p, 0x8804) == 0x9018);
    }

    printf("test_mos_fast: %d checks, %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
