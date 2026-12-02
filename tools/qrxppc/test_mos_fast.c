/* qrx_mos_fast.h: the exec calls the host behind the PowerPC door answers itself, checked
 * against what qrx_mos_exec.c does with them (and which calls must go back to the guest). */
#include "qrx_mos_fast.h"

#include <stdio.h>
#include <stdlib.h>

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

    printf("test_mos_fast: %d checks, %d failure(s)\n", checks, failures);
    return failures ? 1 : 0;
}
