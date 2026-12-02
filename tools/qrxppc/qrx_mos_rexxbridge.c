/*
 * ARexx between programs in different QRXOS3 / QRXMorphOS processes (QRX OS One 64).
 *
 * Every QRXOS3 or QRXMorphOS process has its own guest memory: a public port one program adds
 * (amigentd's "AMIGENT", an editor's ARexx port) is in its own exec port list only, and a second
 * program (amigent-status) never finds it. Here a named public port is also made a native AROS
 * port, "QRXBR:<name>". FindPort in another process finds that and hands out a stand-in port;
 * a message put there is taken as a RexxMsg and travels as text: rm_Action, the arguments (strings,
 * or numbers that are no argument strings) and, back, rm_Result1 and rm_Result2 (a string with
 * RXFF_RESULT and Result1 0). On the other side it becomes a RexxMsg in that program's memory, put
 * to its port; the reply goes back the same way. Each process looks at its native ports with its
 * timers (qrx_mos_timers), so a program waiting for a reply keeps the scheduler polling.
 * Messages that are no RexxMsg cannot cross (their pointers mean nothing in the other memory).
 * On the host (no AROS) this is empty: each program is its own process with nothing to meet.
 */
#include "qrx_mos.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __AROS__
#include <exec/ports.h>
#include <proto/exec.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#ifndef MEMF_CLEAR
#define MEMF_CLEAR (1u << 16)
#endif
#define RXFF_RESULT (1u << 17)

#define BR_ARGS 16
#define BR_STR 1024
#define BR_RES 4096
#define BR_PORTS 16
#define BR_PEND 32

struct brmsg {
    struct Message msg;
    LONG action, result1, result2;
    UBYTE isstr[BR_ARGS];
    LONG ival[BR_ARGS];
    char arg[BR_ARGS][BR_STR];
    UBYTE res_isstr;
    char res[BR_RES];
};

/* the ports this process exports, the stand-ins it handed out, messages on the way */
static struct { qrx_mos_t *m; uint32_t guest; struct MsgPort *port; char name[96]; } exp[BR_PORTS];
static struct { qrx_mos_t *m; uint32_t guest; char name[96]; } proxy[BR_PORTS];
static struct { qrx_mos_t *m; uint32_t guest; struct brmsg *bm; int inbound; } pend[BR_PEND];
static struct MsgPort *replyport;      /* native replies to what this process sent */
static uint32_t breply;                /* guest port the inbound RexxMsgs are replied to */
static uint32_t rexx_name;
static int active;

static uint32_t argstr(qrx_mos_t *m, const char *s, uint32_t len)
{
    /* struct RexxArg as rexxsyslib makes it: ra_Size, ra_Length, ra_Flags, ra_Hash, the string */
    uint32_t size = (8u + len + 1u + 7u) & ~7u, ra, i, hash = 0;
    ra = qrx_mos_alloc(m, size, MEMF_CLEAR);
    if (!ra)
        return 0;
    WR32(ra, size);
    qrx_mos_wr16(m, ra + 4, (uint16_t)len);
    qrx_mos_put(m, ra + 8, s, len);
    for (i = 0; i < len; i++)
        hash += (uint8_t)s[i];
    qrx_mos_wr8(m, ra + 7, (uint8_t)hash);
    return ra + 8;
}

/* an argument string of this memory: its RexxArg header gives the length, a 0 ends it */
static int is_argstr(qrx_mos_t *m, uint32_t p)
{
    uint32_t len;
    if (p < 8 || !qrx_mos_valid(m, p - 8, 8))
        return 0;
    len = qrx_mos_rd16(m, p - 4);
    return qrx_mos_valid(m, p, len + 1u) && qrx_mos_rd8(m, p + len) == 0 &&
           RD32(p - 8) >= 8u + len + 1u && RD32(p - 8) < 8u + len + 16u;
}

static void cstr(qrx_mos_t *m, uint32_t p, char *out, size_t n)
{
    qrx_mos_str(m, p, out, n);
}

static int pend_add(qrx_mos_t *m, uint32_t guest, struct brmsg *bm, int inbound)
{
    int i;
    for (i = 0; i < BR_PEND; i++)
        if (!pend[i].bm) {
            pend[i].m = m;
            pend[i].guest = guest;
            pend[i].bm = bm;
            pend[i].inbound = inbound;
            return 1;
        }
    return 0;
}

void qrx_mos_bridge_export(qrx_mos_t *m, uint32_t port)
{
    char name[96];
    int i;
    if (!RD32(port + 10) || getenv("QRX_MOS_NOBRIDGE"))
        return;
    cstr(m, RD32(port + 10), name, sizeof(name));
    if (!name[0] || !strcmp(name, "REXX"))
        return;
    for (i = 0; i < BR_PORTS; i++)
        if (!exp[i].port) {
            struct MsgPort *p = CreateMsgPort();
            char *nm;
            if (!p)
                return;
            nm = AllocVec(strlen(name) + 8, MEMF_PUBLIC);
            if (!nm) {
                DeleteMsgPort(p);
                return;
            }
            sprintf(nm, "QRXBR:%s", name);
            p->mp_Node.ln_Name = nm;
            p->mp_Node.ln_Pri = 0;
            /* (the signal is this process' own; it polls the port, nobody waits on it) */
            AddPort(p);
            exp[i].m = m;
            exp[i].guest = port;
            exp[i].port = p;
            snprintf(exp[i].name, sizeof(exp[i].name), "%s", name);
            active = 1;
            return;
        }
}

static void unexport(int i)
{
    struct Message *msg;
    RemPort(exp[i].port);
    /* messages that arrived and were not taken: back unanswered (RC 20) */
    while ((msg = GetMsg(exp[i].port)) != NULL) {
        ((struct brmsg *)msg)->result1 = 20;
        ReplyMsg(msg);
    }
    FreeVec(exp[i].port->mp_Node.ln_Name);
    DeleteMsgPort(exp[i].port);
    exp[i].port = NULL;
    exp[i].m = NULL;
}

void qrx_mos_bridge_unexport(qrx_mos_t *m, uint32_t port)
{
    int i;
    for (i = 0; i < BR_PORTS; i++)
        if (exp[i].port && exp[i].m == m && exp[i].guest == port)
            unexport(i);
}

uint32_t qrx_mos_bridge_find(qrx_mos_t *m, const char *name)
{
    char nn[110];
    struct MsgPort *p;
    uint32_t g;
    int i;
    if (!name[0] || !strcmp(name, "REXX"))
        return 0;
    for (i = 0; i < BR_PORTS; i++)
        if (exp[i].port && !strcmp(exp[i].name, name))
            return 0;                   /* this process' own: the guest list has it */
    snprintf(nn, sizeof(nn), "QRXBR:%s", name);
    Forbid();
    p = FindPort((CONST_STRPTR)nn);
    Permit();
    if (!p)
        return 0;
    for (i = 0; i < BR_PORTS; i++)
        if (proxy[i].guest && proxy[i].m == m && !strcmp(proxy[i].name, name))
            return proxy[i].guest;
    for (i = 0; i < BR_PORTS; i++)
        if (!proxy[i].guest) {
            /* a MsgPort with the name, PA_IGNORE, its own empty list */
            g = qrx_mos_alloc(m, 34, MEMF_CLEAR);
            if (!g)
                return 0;
            qrx_mos_wr8(m, g + 8, 4);                    /* NT_MSGPORT */
            WR32(g + 10, qrx_mos_perm_str(m, name));
            qrx_mos_wr8(m, g + 14, 2);                   /* PA_IGNORE */
            WR32(g + 20, g + 24);
            WR32(g + 28, g + 20);
            proxy[i].m = m;
            proxy[i].guest = g;
            snprintf(proxy[i].name, sizeof(proxy[i].name), "%s", name);
            active = 1;
            return g;
        }
    return 0;
}

int qrx_mos_bridge_put(qrx_mos_t *m, uint32_t port, uint32_t msg)
{
    struct brmsg *bm;
    struct MsgPort *p;
    char nn[110];
    int i, k = -1;
    for (i = 0; i < BR_PORTS; i++)
        if (proxy[i].guest == port && proxy[i].m == m)
            k = i;
    if (k < 0)
        return 0;
    if (!replyport && !(replyport = CreateMsgPort()))
        return 0;
    bm = AllocVec(sizeof(*bm), MEMF_PUBLIC | MEMF_CLEAR);
    if (!bm)
        return 0;
    bm->msg.mn_Node.ln_Type = NT_MESSAGE;
    bm->msg.mn_ReplyPort = replyport;
    bm->msg.mn_Length = sizeof(*bm);
    bm->action = (LONG)RD32(msg + 28);
    for (i = 0; i < BR_ARGS; i++) {
        uint32_t a = RD32(msg + 40 + 4u * (uint32_t)i);
        if (!a)
            continue;
        if (is_argstr(m, a)) {
            bm->isstr[i] = 1;
            cstr(m, a, bm->arg[i], BR_STR);
        } else {
            bm->ival[i] = (LONG)a;
        }
    }
    snprintf(nn, sizeof(nn), "QRXBR:%s", proxy[k].name);
    Forbid();
    p = FindPort((CONST_STRPTR)nn);
    if (p && pend_add(m, msg, bm, 0))
        PutMsg(p, &bm->msg);
    Permit();
    if (!p) {
        /* the other program ended: an unanswered reply, as a port that went away gives */
        FreeVec(bm);
        WR32(msg + 32, 20);
        WR32(msg + 36, 0);
        qrx_mos_reply_msg(m, msg);
    }
    return 1;
}

/* the guest's reply to an inbound message: back to the sender */
static void inbound_replied(qrx_mos_t *m, uint32_t g)
{
    int i, a;
    for (i = 0; i < BR_PEND; i++) {
        struct brmsg *bm = pend[i].bm;
        if (!bm || !pend[i].inbound || pend[i].m != m || pend[i].guest != g)
            continue;
        bm->result1 = (LONG)RD32(g + 32);
        bm->result2 = (LONG)RD32(g + 36);
        bm->res_isstr = 0;
        if ((bm->action & RXFF_RESULT) && bm->result1 == 0 && bm->result2 && is_argstr(m, (uint32_t)bm->result2)) {
            bm->res_isstr = 1;
            cstr(m, (uint32_t)bm->result2, bm->res, BR_RES);
            qrx_mos_dealloc(m, (uint32_t)bm->result2 - 8u);
        }
        for (a = 0; a < BR_ARGS; a++) {
            uint32_t p = RD32(g + 40 + 4u * (uint32_t)a);
            if (p && bm->isstr[a] && is_argstr(m, p))
                qrx_mos_dealloc(m, p - 8u);
        }
        qrx_mos_dealloc(m, g);
        pend[i].bm = NULL;
        ReplyMsg(&bm->msg);
        return;
    }
}

uint64_t qrx_mos_bridge_pump(qrx_mos_t *m)
{
    struct Message *nm;
    uint32_t g;
    int i, a;
    if (!active)
        return 0;
    /* messages for the ports this process exports: RexxMsgs in its memory */
    for (i = 0; i < BR_PORTS; i++) {
        if (!exp[i].port || exp[i].m != m)
            continue;
        while ((nm = GetMsg(exp[i].port)) != NULL) {
            struct brmsg *bm = (struct brmsg *)nm;
            if (!breply) {
                breply = qrx_mos_alloc(m, 34, MEMF_CLEAR);
                if (breply) {
                    qrx_mos_wr8(m, breply + 8, 4);
                    qrx_mos_wr8(m, breply + 14, 2);      /* PA_IGNORE: looked at here */
                    WR32(breply + 20, breply + 24);
                    WR32(breply + 28, breply + 20);
                }
            }
            if (!rexx_name)
                rexx_name = qrx_mos_perm_str(m, "REXX");
            g = breply ? qrx_mos_alloc(m, 128, MEMF_CLEAR) : 0;
            if (!g || !pend_add(m, g, bm, 1)) {
                if (g)
                    qrx_mos_dealloc(m, g);
                bm->result1 = 20;
                ReplyMsg(nm);
                continue;
            }
            qrx_mos_wr8(m, g + 8, 5);                    /* NT_MESSAGE */
            WR32(g + 10, rexx_name);
            WR32(g + 14, breply);
            qrx_mos_wr16(m, g + 18, 128);
            WR32(g + 28, (uint32_t)bm->action);
            for (a = 0; a < BR_ARGS; a++) {
                if (bm->isstr[a])
                    WR32(g + 40 + 4u * (uint32_t)a, argstr(m, bm->arg[a], (uint32_t)strlen(bm->arg[a])));
                else if (bm->ival[a])
                    WR32(g + 40 + 4u * (uint32_t)a, (uint32_t)bm->ival[a]);
            }
            qrx_mos_put_msg(m, exp[i].guest, g);
        }
    }
    /* replies the programs here gave to those */
    while (breply && (g = qrx_mos_get_msg(m, breply)) != 0)
        inbound_replied(m, g);
    /* replies from the other side to what programs here sent */
    while (replyport && (nm = GetMsg(replyport)) != NULL) {
        struct brmsg *bm = (struct brmsg *)nm;
        for (i = 0; i < BR_PEND; i++) {
            if (pend[i].bm != bm || pend[i].inbound)
                continue;
            if (pend[i].m == m) {
                uint32_t msg = pend[i].guest;
                WR32(msg + 32, (uint32_t)bm->result1);
                WR32(msg + 36, bm->res_isstr ? argstr(m, bm->res, (uint32_t)strlen(bm->res))
                                             : (uint32_t)bm->result2);
                qrx_mos_reply_msg(m, msg);
            }
            pend[i].bm = NULL;
            break;
        }
        FreeVec(bm);
    }
    return qrx_mos_now_ms() + 10u;      /* look again soon */
}

void qrx_mos_bridge_close(qrx_mos_t *m)
{
    int i;
    for (i = 0; i < BR_PORTS; i++) {
        if (exp[i].port && exp[i].m == m)
            unexport(i);
        if (proxy[i].m == m)
            proxy[i].guest = 0;
    }
    /* sent and not answered: the answers would come to a port that is gone */
    for (i = 0; i < BR_PEND; i++)
        if (pend[i].bm && pend[i].m == m) {
            if (pend[i].inbound) {
                pend[i].bm->result1 = 20;
                ReplyMsg(&pend[i].bm->msg);
            }
            pend[i].bm = NULL;      /* (an outbound one is freed by nobody: rare, at exit) */
        }
    if (replyport) {
        struct Message *nm;
        while ((nm = GetMsg(replyport)) != NULL)
            FreeVec(nm);
        DeleteMsgPort(replyport);
        replyport = NULL;
    }
}

#else   /* the host: each program is a process of its own */

void qrx_mos_bridge_export(qrx_mos_t *m, uint32_t port) { (void)m; (void)port; }
void qrx_mos_bridge_unexport(qrx_mos_t *m, uint32_t port) { (void)m; (void)port; }
uint32_t qrx_mos_bridge_find(qrx_mos_t *m, const char *name) { (void)m; (void)name; return 0; }
int qrx_mos_bridge_put(qrx_mos_t *m, uint32_t port, uint32_t msg) { (void)m; (void)port; (void)msg; return 0; }
uint64_t qrx_mos_bridge_pump(qrx_mos_t *m) { (void)m; return 0; }
void qrx_mos_bridge_close(qrx_mos_t *m) { (void)m; }

#endif
