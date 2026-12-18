/* QRX OS One 64: Executor's PowerPC code on the host, through board service 18 (the PowerPC door).
 *
 * Without it, Executor interprets PowerPC code with PowerCore inside the guest, which the 68100EC64
 * in turn emulates: two layers. The door hands the registers to QRXPPC on the host, which runs the
 * code with its JIT (x86-64, AArch64) or its interpreter directly on the Mac memory in the board's
 * RAM, and comes back at
 *   - sc: Executor's library calls (builtinlibs: every built-in import ends in an sc stub); they run
 *     here in the guest as with PowerCore, then the door goes on;
 *   - the end of the instruction budget: Executor's timer interrupts are served between runs;
 *   - a fault: an access outside the Mac memory the door sees (region 0), an instruction QRXPPC does
 *     not have, or the return to 0xFFFFFFFC, Executor's end of a PowerPC call. Anything but the end
 *     runs one block on PowerCore, then the door goes on.
 * PowerCore's registers stay the machine state between runs, so nested calls (PowerPC -> sc -> 68k
 * -> PowerPC) and Executor's interrupt code work as before.
 * EXECUTOR_NO_PPCDOOR=1 keeps PowerCore; EXECUTOR_PPCDOOR_STATS=1 prints counts at exit. */
#include <PowerCore.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__AROS__)
#include <base/common.h>
#include "qrx_ppc_door.h"
#endif

namespace Executor
{
uint32_t qrx_ppc_code_generation = 1;     /* bumped when PowerPC code was loaded or changed */
void qrx_ppc_code_changed() { qrx_ppc_code_generation++; }
bool qrx_ppcdoor_execute(PowerCore &cpu);
}

#if !defined(__AROS__)

bool Executor::qrx_ppcdoor_execute(PowerCore &) { return false; }

#else

namespace
{
using namespace Executor;

constexpr uint64_t kBoard = 0xFFFFFFFF00000000ull;
constexpr uint32_t kHostCall = 0x400, kHostFeatures = 0x408;
constexpr uint32_t kBudget = 400000;     /* instructions per run: timers every few ms */
constexpr uint32_t kExit = 0xFFFFFFFC;
enum { kOK = 0, kTrap = 1, kHalt = 2, kFault = 3, kIllegal = 4 };

int doorState = 0;                       /* 0 not tried, 1 on, -1 off */
unsigned long long runs, libCalls, fallbacks, insns;

void (*realHandler)(PowerCore &) = nullptr;
struct StopBlock {};
int stage = 0;

void put(uint8_t *q, unsigned off, uint32_t v) { std::memcpy(q + off, &v, 4); }   /* big-endian guest */
uint32_t get(const uint8_t *q, unsigned off) { uint32_t v; std::memcpy(&v, q + off, 4); return v; }

void stopAfterOneBlock(PowerCore &cpu)
{
    if(stage++ == 0)
        cpu.requestInterrupt();          /* the check before the first block: run it */
    else
        throw StopBlock{};               /* the check before the next one */
}

/* one block (from CIA to its branch) on PowerCore */
void powerCoreBlock(PowerCore &cpu)
{
    fallbacks++;
    void (*saved)(PowerCore &) = cpu.handleInterrupt;
    int savedStage = stage;
    stage = 0;
    cpu.handleInterrupt = stopAfterOneBlock;
    cpu.requestInterrupt();
    try
    {
        cpu.execute();
    }
    catch(StopBlock &)
    {
    }
    cpu.handleInterrupt = saved;
    stage = savedStage;
}

void report()
{
    std::fprintf(stderr, "ppcdoor: %llu runs, %llu instructions on the host, %llu library calls, %llu PowerCore blocks\n",
                 runs, insns, libCalls, fallbacks);
}

bool available()
{
    if(doorState == 0)
    {
        doorState = -1;
        if(!std::getenv("EXECUTOR_NO_PPCDOOR")
           && (*(volatile uint32_t *)(kBoard + kHostFeatures) & QRX_PPC_DOOR_FEATURE))
        {
            doorState = 1;
            if(std::getenv("EXECUTOR_PPCDOOR_STATS"))
                std::atexit(report);
        }
    }
    return doorState > 0;
}
}

bool Executor::qrx_ppcdoor_execute(PowerCore &cpu)
{
    if(!available())
        return false;
    if(cpu.handleInterrupt != stopAfterOneBlock && cpu.handleInterrupt)
        realHandler = cpu.handleInterrupt;

    alignas(8) uint8_t q[QRX_PPCD_SIZE];
    for(;;)
    {
        if(cpu.CIA == kExit)
            return true;
        /* Executor's timer asked for an interrupt (PowerCore checks before each block) */
        if(!cpu.interruptFlag.test_and_set() && realHandler)
            realHandler(cpu);

        std::memset(q, 0, sizeof q);
        put(q, QRX_PPCD_SERVICE, QRX_PPC_DOOR_SERVICE);
        put(q, QRX_PPCD_OP, QRX_PPC_DOOR_OP_RUN);
        uint64_t mem = (uint64_t)ROMlib_offsets[0];          /* Mac address 0 in the guest */
        put(q, QRX_PPCD_MEM, (uint32_t)(mem >> 32));
        put(q, QRX_PPCD_MEM + 4, (uint32_t)mem);
        put(q, QRX_PPCD_MEMSIZE, (uint32_t)ROMlib_sizes[0]);
        put(q, QRX_PPCD_FLOOR, 0);
        put(q, QRX_PPCD_MAX, kBudget);
        put(q, QRX_PPCD_FLUSH, qrx_ppc_code_generation);
        for(int i = 0; i < 32; i++)
        {
            put(q, QRX_PPCD_GPR + 4 * i, cpu.r[i]);
            std::memcpy(q + QRX_PPCD_FPR + 8 * i, &cpu.f[i], 8);   /* raw bits, high word first */
        }
        put(q, QRX_PPCD_PC, cpu.CIA);
        put(q, QRX_PPCD_LR, cpu.lr);
        put(q, QRX_PPCD_CTR, cpu.ctr);
        put(q, QRX_PPCD_CR, cpu.cr);
        put(q, QRX_PPCD_XER, cpu.getXER());

        __asm__ volatile("" ::: "memory");
        *(volatile uint64_t *)(kBoard + kHostCall) = (uint64_t)(uintptr_t)q;
        __asm__ volatile("" ::: "memory");

        uint32_t st = get(q, QRX_PPCD_STATUS);
        if(st == 0xFFFFFFFFu)
        {
            std::fprintf(stderr, "ppcdoor: refused (Mac memory %llx+%x), PowerCore from here\n",
                         (unsigned long long)mem, (unsigned)ROMlib_sizes[0]);
            doorState = -1;
            cpu.execute();
            return true;
        }
        runs++;
        insns += get(q, QRX_PPCD_EXECUTED);
        for(int i = 0; i < 32; i++)
        {
            cpu.r[i] = get(q, QRX_PPCD_GPR + 4 * i);
            std::memcpy(&cpu.f[i], q + QRX_PPCD_FPR + 8 * i, 8);
        }
        cpu.CIA = get(q, QRX_PPCD_PC);
        cpu.lr = get(q, QRX_PPCD_LR);
        cpu.ctr = get(q, QRX_PPCD_CTR);
        cpu.cr = get(q, QRX_PPCD_CR);
        cpu.setXER(get(q, QRX_PPCD_XER));

        if(st == kOK)
            continue;
        if(st == kTrap)
        {
            uint32_t at = get(q, QRX_PPCD_SRR0);
            uint32_t insn = 0;
            if(at + 4 <= ROMlib_sizes[0])
                std::memcpy(&insn, (uint8_t *)ROMlib_offsets[0] + at, 4);
            if(insn == 0x44000002)                           /* sc: one of Executor's library calls */
            {
                libCalls++;
                cpu.CIA = at;
                cpu.CIA = cpu.syscall(cpu);
                continue;
            }
            cpu.CIA = at;                                    /* tw/twi: PowerCore's business */
        }
        if(cpu.CIA == kExit)
            return true;
        powerCoreBlock(cpu);
    }
}

#endif
