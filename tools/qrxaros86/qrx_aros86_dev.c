/*
 * QRXAROS86: exec's device functions and timer.device.
 *
 * OpenDevice knows timer.device (its base is a library with GetSysTime, AddTime, SubTime, CmpTime,
 * ReadEClock); other devices (clipboard, ahi, ...) fail to open, which programs handle. A
 * TR_ADDREQUEST sent with SendIO waits in a host list until its time; exec's Wait completes it
 * (qa_dev_pending/qa_dev_due), replying it to its port as a device would.
 */
#include "qrx_aros86.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define A(i) qa_arg(q, (i))
#define L (q->L)
#define MAXT 64
#define EPOCH 252460800                 /* 1978-01-01 in Unix time */

static struct { uint64_t io; uint64_t due_us; } pend[MAXT];
static int npend;
static uint64_t timerbase;

uint64_t qa_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)(ts.tv_sec - EPOCH) * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static void reply(qa_ctx *q, uint64_t io)
{
    uint64_t rp = qa_rdptr(q, io + L->IORequest_io_Message + L->Message_mn_ReplyPort);
    qa_wr8(q, io + L->IORequest_io_Message + L->Message_mn_Node + L->Node_ln_Type, 7);   /* NT_REPLYMSG */
    if (rp) {
        qa_addtail(q, rp + L->MsgPort_mp_MsgList, io);
        q->sig_recvd |= 1u << (qa_rd8(q, rp + L->MsgPort_mp_SigBit) & 31);
    }
}
static int pend_find(uint64_t io)
{
    int i;
    for (i = 0; i < npend; i++) if (pend[i].io == io) return i;
    return -1;
}
static void pend_del(int i) { pend[i] = pend[--npend]; }

/* completes the timer requests that are due; 1 if any */
int qa_dev_due(qa_ctx *q)
{
    uint64_t now = qa_now_us();
    int i, any = 0;
    for (i = 0; i < npend; )
        if (pend[i].due_us <= now) { uint64_t io = pend[i].io; pend_del(i); reply(q, io); any = 1; }
        else i++;
    return any;
}
/* microseconds to the next timer request, or -1 if none waits */
int64_t qa_dev_pending(qa_ctx *q)
{
    uint64_t now = qa_now_us(), m = 0;
    int i;
    (void)q;
    if (!npend) return -1;
    for (i = 0; i < npend; i++) if (!i || pend[i].due_us < m) m = pend[i].due_us;
    return m > now ? (int64_t)(m - now) : 0;
}

static uint64_t tv_us(qa_ctx *q, uint64_t tv) { return (uint64_t)qa_rd32(q, tv + L->timeval_tv_secs) * 1000000u + qa_rd32(q, tv + L->timeval_tv_micro); }
static void tv_set(qa_ctx *q, uint64_t tv, uint64_t us)
{
    qa_wr32(q, tv + L->timeval_tv_secs, (uint32_t)(us / 1000000u));
    qa_wr32(q, tv + L->timeval_tv_micro, (uint32_t)(us % 1000000u));
}

/* a timer command; returns 1 if the request is done now, 0 if it waits */
static int timer_cmd(qa_ctx *q, uint64_t io)
{
    uint16_t cmd = qa_rd16(q, io + L->IORequest_io_Command);
    uint64_t unit = qa_rdptr(q, io + L->IORequest_io_Unit), tv = io + L->timerequest_tr_time;
    qa_wr8(q, io + L->IORequest_io_Error, 0);
    if (cmd == 9) {                                         /* TR_ADDREQUEST */
        uint64_t t = tv_us(q, tv), due = (unit == 3 || unit == 4) ? t : qa_now_us() + t;
        if (npend >= MAXT) return 1;
        pend[npend].io = io; pend[npend].due_us = due; npend++;
        return 0;
    }
    if (cmd == 10) { tv_set(q, tv, qa_now_us()); return 1; }   /* TR_GETSYSTIME */
    return 1;
}

/* OpenDevice(name, unit, ioreq, flags): 0 on success */
static uint64_t inputbase;
static int is_input(qa_ctx *q, uint64_t io) { return io && inputbase && qa_rdptr(q, io + L->IORequest_io_Device) == inputbase; }
uint64_t qa_d_opendevice(qa_ctx *q)
{
    char name[64];
    uint64_t io = A(2);
    qa_str(q, A(0), name, sizeof(name));
    if (!strcmp(name, "timer.device") && io) {
        if (!timerbase) timerbase = qa_open_library(q, "timer.device", 0);
        qa_wrptr(q, io + L->IORequest_io_Device, timerbase);
        qa_wrptr(q, io + L->IORequest_io_Unit, A(1));
        qa_wr8(q, io + L->IORequest_io_Error, 0);
        return 0;
    }
    if (!strcmp(name, "input.device") && io) {
        if (!inputbase) inputbase = qa_open_library(q, "input.device", 0);
        qa_wrptr(q, io + L->IORequest_io_Device, inputbase);
        qa_wrptr(q, io + L->IORequest_io_Unit, 0);
        qa_wr8(q, io + L->IORequest_io_Error, 0);
        return 0;
    }
    qa_log(q, "OpenDevice(\"%s\", %u): not available in QRXAROS86", name, (unsigned)A(1));
    if (io) qa_wr8(q, io + L->IORequest_io_Error, (uint8_t)-1);
    return (uint64_t)(q->is64 ? (uint64_t)-1 : 0xFFu);
}
uint64_t qa_d_closedevice(qa_ctx *q) { int i = pend_find(A(0)); if (i >= 0) pend_del(i); return 0; }
static int is_timer(qa_ctx *q, uint64_t io) { return io && timerbase && qa_rdptr(q, io + L->IORequest_io_Device) == timerbase; }
uint64_t qa_d_doio(qa_ctx *q)
{
    uint64_t io = A(0);
    if (is_input(q, io)) { qa_wr8(q, io + L->IORequest_io_Error, 0); return 0; }
    if (!is_timer(q, io)) return (uint64_t)-1 & 0xFF;
    if (!timer_cmd(q, io)) {
        int i = pend_find(io);
        int64_t w = qa_dev_pending(q);
        if (i >= 0) {
            uint64_t now = qa_now_us();
            if (pend[i].due_us > now) usleep((useconds_t)(pend[i].due_us - now));
            pend_del(i);
        }
        (void)w;
    }
    return qa_rd8(q, io + L->IORequest_io_Error);
}
uint64_t qa_d_sendio(qa_ctx *q)
{
    uint64_t io = A(0);
    qa_wr8(q, io + L->IORequest_io_Message + L->Message_mn_Node + L->Node_ln_Type, 5);    /* NT_MESSAGE: in use */
    if (is_input(q, io)) qa_wr8(q, io + L->IORequest_io_Error, 0);
    if (!is_timer(q, io) || timer_cmd(q, io)) reply(q, io);
    return 0;
}
uint64_t qa_d_checkio(qa_ctx *q)
{
    uint64_t io = A(0);
    qa_dev_due(q);
    return pend_find(io) >= 0 ? 0 : io;
}
static void unlink_reply(qa_ctx *q, uint64_t io)
{
    uint64_t rp = qa_rdptr(q, io + L->IORequest_io_Message + L->Message_mn_ReplyPort), n;
    if (!rp) return;
    for (n = qa_rdptr(q, rp + L->MsgPort_mp_MsgList + L->List_lh_Head); n && qa_rdptr(q, n + L->Node_ln_Succ); n = qa_rdptr(q, n + L->Node_ln_Succ))
        if (n == io) { qa_remove(q, io); break; }
}
uint64_t qa_d_waitio(qa_ctx *q)
{
    uint64_t io = A(0);
    int i = pend_find(io);
    if (i >= 0) {
        uint64_t now = qa_now_us();
        if (pend[i].due_us > now) usleep((useconds_t)(pend[i].due_us - now));
        pend_del(i);
        qa_wr8(q, io + L->IORequest_io_Message + L->Message_mn_Node + L->Node_ln_Type, 7);
    } else unlink_reply(q, io);
    return qa_rd8(q, io + L->IORequest_io_Error);
}
uint64_t qa_d_abortio(qa_ctx *q)
{
    uint64_t io = A(0);
    int i = pend_find(io);
    if (i >= 0) { pend_del(i); qa_wr8(q, io + L->IORequest_io_Error, (uint8_t)-2); reply(q, io); }   /* IOERR_ABORTED */
    return 0;
}
uint64_t qa_d_createiorequest(qa_ctx *q)
{
    uint64_t port = A(0), size = A(1) & 0xFFFFFFFFu, io;
    if (!port || size < L->Message_SIZE) return 0;
    io = qa_alloc(q, size, 1);
    if (!io) return 0;
    qa_wr8(q, io + L->Message_mn_Node + L->Node_ln_Type, 7);
    qa_wrptr(q, io + L->Message_mn_ReplyPort, port);
    qa_wr16(q, io + L->Message_mn_Length, (uint16_t)size);
    return io;
}
uint64_t qa_d_deleteiorequest(qa_ctx *q) { int i = pend_find(A(0)); if (i >= 0) pend_del(i); if (A(0)) qa_free(q, A(0)); return 0; }

/* timer.device's library functions: AddTime(dest, src) -42, SubTime -48, CmpTime -54, ReadEClock -60, GetSysTime -66 */
static uint64_t t_addtime(qa_ctx *q) { tv_set(q, A(0), tv_us(q, A(0)) + tv_us(q, A(1))); return 0; }
static uint64_t t_subtime(qa_ctx *q) { uint64_t a = tv_us(q, A(0)), b = tv_us(q, A(1)); tv_set(q, A(0), a > b ? a - b : 0); return 0; }
static uint64_t t_cmptime(qa_ctx *q)
{
    uint64_t a = tv_us(q, A(0)), b = tv_us(q, A(1));
    return a == b ? 0 : (a > b ? (uint64_t)(q->is64 ? (uint64_t)-1 : 0xFFFFFFFFu) : 1);   /* -1 if dest > src */
}
static uint64_t t_readeclock(qa_ctx *q)
{
    uint64_t us = qa_now_us(), ticks = us * 709379u / 1000000u;
    if (A(0)) { qa_wr32(q, A(0), (uint32_t)(ticks >> 32)); qa_wr32(q, A(0) + 4, (uint32_t)ticks); }
    return 709379;
}
static uint64_t t_getsystime(qa_ctx *q) { if (A(0)) tv_set(q, A(0), qa_now_us()); return 0; }
static const qa_func timer_funcs[] = {
    { -42, "AddTime", t_addtime }, { -48, "SubTime", t_subtime }, { -54, "CmpTime", t_cmptime },
    { -60, "ReadEClock", t_readeclock }, { -66, "GetSysTime", t_getsystime },
};
const qa_libdef qa_timer_dev = { "timer.device", 50, timer_funcs, sizeof(timer_funcs) / sizeof(timer_funcs[0]), 0, 0, NULL, 0 };
/* input.device: opens, and every command succeeds without doing anything (an input handler a program
 * adds is not called: its windows get their input as IDCMP messages); PeekQualifier -42 gives 0 */
static uint64_t i_peekqualifier(qa_ctx *q) { (void)q; return 0; }
static const qa_func input_funcs[] = { { -42, "PeekQualifier", i_peekqualifier } };
const qa_libdef qa_input_dev = { "input.device", 50, input_funcs, 1, 0, 0, NULL, 0 };
/* amigaguide.library: opens (Hollywood's player insists on it), but no help window opens:
 * OpenAmigaGuide fails, the rest does nothing */
static uint64_t ag_zero(qa_ctx *q) { (void)q; return 0; }
static const qa_func ag_funcs[] = {
    { -36, "LockAmigaGuideBase", ag_zero }, { -42, "UnlockAmigaGuideBase", ag_zero },
    { -54, "OpenAmigaGuideA", ag_zero }, { -60, "OpenAmigaGuideAsyncA", ag_zero }, { -66, "CloseAmigaGuide", ag_zero },
    { -72, "AmigaGuideSignal", ag_zero }, { -78, "GetAmigaGuideMsg", ag_zero }, { -84, "ReplyAmigaGuideMsg", ag_zero },
    { -90, "SetAmigaGuideContextA", ag_zero }, { -96, "SendAmigaGuideContextA", ag_zero },
    { -102, "SendAmigaGuideCmdA", ag_zero }, { -108, "SetAmigaGuideAttrsA", ag_zero },
    { -114, "GetAmigaGuideAttr", ag_zero }, { -126, "LoadXRef", ag_zero }, { -132, "ExpungeXRef", ag_zero },
    { -138, "AddAGHostA", ag_zero }, { -144, "RemoveAGHostA", ag_zero }, { -210, "GetAmigaGuideString", ag_zero },
};
const qa_libdef qa_amigaguide_lib = { "amigaguide.library", 50, ag_funcs, sizeof(ag_funcs) / sizeof(ag_funcs[0]), 0, 0, NULL, 0 };
