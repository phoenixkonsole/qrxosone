/* QRXAROS86: rexxsyslib.library for AROS i386, x86_64 and AArch64 programs, and their ARexx ports.
 *
 * The library: argstrings (struct RexxArg in front of the text: ra_Size, ra_Length, then the
 * bytes), RexxMsgs (named "REXX", as IsRexxMsg expects), FillRexxMsg/ClearRexxMsg and the small
 * conversion helpers. In QRX OS One 64 a public port the program adds (AddPort with a name, as
 * EDGESNAP or WHATSAMI) gets a native twin of the same name: a native RexxMsg that arrives there
 * becomes a RexxMsg in the program's memory (action, arguments as argstrings) at its port, and when
 * the program replies, rm_Result1 and, with RXFF_RESULT, the result string go back to the sender.
 * On Linux the library is there and nothing arrives. */
#include "qrx_aros86.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __AROS__
#include <proto/exec.h>
#include <proto/rexxsyslib.h>
#include <rexx/storage.h>
#include <rexx/errors.h>
struct RxsLib *RexxSysBase;
#endif

#define A(i) qa_arg(q, (i))
#define P ((uint64_t)q->psize)
#define L (q->L)

#define RXFF_RESULT_ 0x00020000u
#define RXARGMASK_ 0x0000000Fu

/* struct RexxMsg in the program's memory: after the exec Message, two private IPTRs, rm_Action and
 * rm_Result1 (LONGs), rm_Result2 and rm_Args[16] (IPTRs), rm_PassPort, rm_CommAddr, rm_FileExt,
 * rm_Stdin, rm_Stdout, rm_Unused1 */
static uint64_t msz(qa_ctx *q) { return (L->Message_mn_Length + 2 + P - 1) & ~(P - 1); }
#define R_ACTION (msz(q) + 2 * P)
#define R_RES1 (msz(q) + 2 * P + 4)
#define R_RES2 (msz(q) + 2 * P + 8)
#define R_ARGS (R_RES2 + P)
#define R_PASS (R_ARGS + 16 * P)
#define R_COMM (R_PASS + P)
#define R_EXT (R_PASS + 2 * P)
#define R_SIZE ((R_PASS + 5 * P + 4 + P - 1) & ~(P - 1))

static uint64_t rexx_name;            /* "REXX", the ln_Name of every RexxMsg */

/* -------------------------------------------------------------- argstrings */
static uint64_t argstring(qa_ctx *q, const char *s, uint32_t len)
{
    uint64_t a = qa_alloc(q, 8 + (uint64_t)len + 1, 1);
    if (!a) return 0;
    qa_wr32(q, a, 8 + len + 1);                        /* ra_Size */
    qa_wr16(q, a + 4, (uint16_t)(len > 0xFFFF ? 0xFFFF : len));   /* ra_Length */
    if (len) qa_write(q, a + 8, s, len);
    qa_wr8(q, a + 8 + len, 0);
    return a + 8;
}
static void argstring_free(qa_ctx *q, uint64_t p) { if (p) qa_free(q, p - 8); }
static char *guest_text(qa_ctx *q, uint64_t p, uint32_t *len)
{
    size_t cap = 256, n = 0;
    char *b = (char *)malloc(cap);
    if (!b) return NULL;
    while (p) {
        uint8_t c = qa_rd8(q, p + n);
        if (!c || n >= (1u << 20)) break;
        if (n + 1 >= cap) { char *nb = (char *)realloc(b, cap * 2); if (!nb) break; b = nb; cap *= 2; }
        b[n++] = (char)c;
    }
    b[n] = 0;
    if (len) *len = (uint32_t)n;
    return b;
}

static uint64_t x_createargstring(qa_ctx *q)
{
    uint32_t len = (uint32_t)A(1);
    char *b = (char *)malloc((size_t)len + 1);
    uint64_t r;
    if (!b) return 0;
    if (len && A(0)) qa_read(q, A(0), b, len);
    r = argstring(q, b, A(0) ? len : 0);
    free(b);
    return r;
}
static uint64_t x_deleteargstring(qa_ctx *q) { argstring_free(q, A(0)); return 0; }
static uint64_t x_lengthargstring(qa_ctx *q) { return A(0) ? qa_rd16(q, A(0) - 4) : 0; }

/* -------------------------------------------------------------- RexxMsgs */
static uint64_t rexxmsg_new(qa_ctx *q, uint64_t port, uint64_t ext, uint64_t host)
{
    uint64_t m = qa_alloc(q, R_SIZE, 1);
    if (!m) return 0;
    if (!rexx_name) rexx_name = qa_strdup(q, "REXX");
    qa_wrptr(q, m + L->Message_mn_Node + L->Node_ln_Name, rexx_name);
    qa_wr8(q, m + L->Message_mn_Node + L->Node_ln_Type, 5);         /* NT_MESSAGE */
    qa_wrptr(q, m + L->Message_mn_ReplyPort, port);
    qa_wr16(q, m + L->Message_mn_Length, (uint16_t)R_SIZE);
    qa_wrptr(q, m + R_EXT, ext);
    qa_wrptr(q, m + R_COMM, host);
    return m;
}
static uint64_t x_createrexxmsg(qa_ctx *q) { return rexxmsg_new(q, A(0), A(1), A(2)); }
static uint64_t x_deleterexxmsg(qa_ctx *q) { if (A(0)) qa_free(q, A(0)); return 0; }
static uint64_t x_clearrexxmsg(qa_ctx *q)
{
    uint64_t m = A(0);
    uint32_t i, n = (uint32_t)A(1);
    if (!m) return 0;
    for (i = 0; i < n && i < 16; i++) {
        argstring_free(q, qa_rdptr(q, m + R_ARGS + i * P));
        qa_wrptr(q, m + R_ARGS + i * P, 0);
    }
    return 0;
}
static uint64_t x_fillrexxmsg(qa_ctx *q)
{
    uint64_t m = A(0);
    uint32_t i, n = (uint32_t)A(1), mask = (uint32_t)A(2);
    if (!m) return 0;
    for (i = 0; i < n && i < 16; i++) {
        uint64_t v = qa_rdptr(q, m + R_ARGS + i * P), a;
        if (mask & (1u << i)) {                          /* an integer */
            char b[24];
            snprintf(b, sizeof(b), "%ld", (long)(int32_t)v);
            a = argstring(q, b, (uint32_t)strlen(b));
        } else {
            uint32_t len = 0;
            char *s = v ? guest_text(q, v, &len) : NULL;
            a = s ? argstring(q, s, len) : 0;
            free(s);
            if (!v) continue;
        }
        if (!a) return 0;
        qa_wrptr(q, m + R_ARGS + i * P, a);
    }
    return 1;
}
static uint64_t x_isrexxmsg(qa_ctx *q)
{
    uint64_t m = A(0), nm;
    char b[8];
    if (!m) return 0;
    nm = qa_rdptr(q, m + L->Message_mn_Node + L->Node_ln_Name);
    if (!nm) return 0;
    qa_str(q, nm, b, sizeof(b));
    return !strcmp(b, "REXX");
}
static uint64_t x_strcmpn(qa_ctx *q)
{
    uint32_t i, n = (uint32_t)A(2);
    for (i = 0; i < n; i++) {
        int a = qa_rd8(q, A(0) + i), b = qa_rd8(q, A(1) + i);
        if (a != b) return (uint64_t)(int64_t)(a < b ? -1 : 1);
    }
    return 0;
}
static uint64_t x_strlen(qa_ctx *q) { uint32_t n = 0; while (A(0) && qa_rd8(q, A(0) + n)) n++; return n; }
static uint64_t x_cva2i(qa_ctx *q) { char b[32]; qa_str(q, A(0), b, sizeof(b)); return (uint64_t)(int64_t)(int32_t)strtol(b, NULL, 10); }
static uint64_t x_cvi2a(qa_ctx *q)
{
    char b[24];
    int n = snprintf(b, sizeof(b), "%ld", (long)(int32_t)A(1));
    if (A(0)) qa_write(q, A(0), b, (uint64_t)n + 1);
    return (uint64_t)n;
}
static uint64_t x_cvi2arg(qa_ctx *q)
{
    char b[24];
    snprintf(b, sizeof(b), "%ld", (long)(int32_t)A(0));
    return argstring(q, b, (uint32_t)strlen(b));
}
static uint64_t x_zero(qa_ctx *q) { (void)q; return 0; }

static const qa_func rexx_funcs[] = {
    { -126, "CreateArgstring", x_createargstring }, { -132, "DeleteArgstring", x_deleteargstring },
    { -138, "LengthArgstring", x_lengthargstring }, { -144, "CreateRexxMsg", x_createrexxmsg },
    { -150, "DeleteRexxMsg", x_deleterexxmsg }, { -156, "ClearRexxMsg", x_clearrexxmsg },
    { -162, "FillRexxMsg", x_fillrexxmsg }, { -168, "IsRexxMsg", x_isrexxmsg },
    { -252, "StrcmpN", x_strcmpn }, { -288, "Strlen", x_strlen }, { -300, "CVa2i", x_cva2i },
    { -306, "CVi2a", x_cvi2a }, { -312, "CVi2arg", x_cvi2arg },
    { -450, "LockRexxBase", x_zero }, { -456, "UnlockRexxBase", x_zero },
};
const qa_libdef qa_rexxsyslib_lib = { "rexxsyslib.library", 45, rexx_funcs, sizeof(rexx_funcs) / sizeof(rexx_funcs[0]), 0, 0, NULL, 0 };

/* -------------------------------------------------------------- the ports */
#ifdef __AROS__
#define MAXRP 8
#define MAXPEND 32
static struct { uint64_t g; struct MsgPort *n; char *name; } rport[MAXRP];
static struct { uint64_t g; struct RexxMsg *n; int nargs; } pend[MAXPEND];
static uint64_t reply_port;           /* where the program's replies to bridged messages go */

void qa_rexx_addport(qa_ctx *q, uint64_t port)
{
    uint64_t nmp = qa_rdptr(q, port + L->MsgPort_mp_Node + L->Node_ln_Name);
    char name[64];
    int i, k = -1;
    if (!nmp) return;
    qa_str(q, nmp, name, sizeof(name));
    if (!name[0]) return;
    for (i = 0; i < MAXRP; i++) { if (rport[i].g == port) return; if (!rport[i].g && k < 0) k = i; }
    if (k < 0) return;
    Forbid();
    if (FindPort((CONST_STRPTR)name)) { Permit(); qa_log(q, "public port %s: a native one has that name; not shared", name); return; }
    Permit();
    rport[k].n = CreateMsgPort();
    if (!rport[k].n) return;
    rport[k].name = strdup(name);
    rport[k].n->mp_Node.ln_Name = (char *)rport[k].name;
    rport[k].n->mp_Node.ln_Pri = (BYTE)qa_rd8(q, port + L->MsgPort_mp_Node + L->Node_ln_Pri);
    AddPort(rport[k].n);
    rport[k].g = port;
    if (q->trace) qa_log(q, "public port %s: shared with the system", name);
}
static void drop(int i)
{
    struct Message *m;
    RemPort(rport[i].n);
    while ((m = GetMsg(rport[i].n))) {
        if (IsRexxMsg((struct RexxMsg *)m)) ((struct RexxMsg *)m)->rm_Result1 = RC_FATAL;
        ReplyMsg(m);
    }
    DeleteMsgPort(rport[i].n);
    free(rport[i].name);
    rport[i].g = 0; rport[i].n = NULL; rport[i].name = NULL;
}
void qa_rexx_remport(qa_ctx *q, uint64_t port)
{
    int i;
    (void)q;
    for (i = 0; i < MAXRP; i++) if (rport[i].g && rport[i].g == port) drop(i);
}
uint32_t qa_rexx_sigmask(void)
{
    uint32_t m = 0;
    int i;
    for (i = 0; i < MAXRP; i++) if (rport[i].n) m |= 1u << rport[i].n->mp_SigBit;
    return m;
}
uint64_t qa_rexx_replyport(void) { return reply_port; }

/* native messages at the shared ports: RexxMsgs go to the program, others are replied */
int qa_rexx_msgs(qa_ctx *q)
{
    int i, got = 0;
    for (i = 0; i < MAXRP; i++) {
        struct Message *m;
        if (!rport[i].n) continue;
        while ((m = GetMsg(rport[i].n))) {
            struct RexxMsg *rm = (struct RexxMsg *)m;
            uint64_t g;
            int k, a, n;
            if (!RexxSysBase) RexxSysBase = (struct RxsLib *)OpenLibrary((CONST_STRPTR)"rexxsyslib.library", 33);
            if (!RexxSysBase || !IsRexxMsg(rm)) { ReplyMsg(m); continue; }
            for (k = 0; k < MAXPEND && pend[k].g; k++) ;
            if (!reply_port) {
                reply_port = qa_alloc(q, L->MsgPort_SIZE, 1);
                if (reply_port) {
                    qa_wr8(q, reply_port + L->MsgPort_mp_Flags, 2);          /* PA_IGNORE */
                    qa_newlist(q, reply_port + L->MsgPort_mp_MsgList);
                }
            }
            g = (k < MAXPEND && reply_port) ? rexxmsg_new(q, reply_port, 0, 0) : 0;
            if (!g) { rm->rm_Result1 = RC_FATAL; ReplyMsg(m); continue; }
            qa_wr32(q, g + R_ACTION, (uint32_t)rm->rm_Action);
            n = (int)(rm->rm_Action & RXARGMASK_);
            if ((rm->rm_Action & 0xFF000000u) == RXCOMM && n == 0) n = 0;
            for (a = 0; a <= n && a < 16; a++) {
                STRPTR s = (STRPTR)rm->rm_Args[a];
                if (s) qa_wrptr(q, g + R_ARGS + (uint64_t)a * P, argstring(q, (const char *)s, LengthArgstring((UBYTE *)s)));
            }
            pend[k].g = g; pend[k].n = rm; pend[k].nargs = n + 1;
            if (q->trace) qa_log(q, "ARexx to %s: %s", rport[i].name, rm->rm_Args[0] ? (char *)rm->rm_Args[0] : "");
            qa_wr8(q, g + L->Message_mn_Node + L->Node_ln_Type, 5);
            qa_addtail(q, rport[i].g + L->MsgPort_mp_MsgList, g);
            qa_signal_port(q, rport[i].g);
            got = 1;
        }
    }
    return got;
}

/* the program replied a bridged RexxMsg: its results to the native sender */
void qa_rexx_replied(qa_ctx *q, uint64_t g)
{
    int k, a;
    for (k = 0; k < MAXPEND; k++) if (pend[k].g == g) break;
    if (k == MAXPEND) return;
    {
        struct RexxMsg *rm = pend[k].n;
        int32_t r1 = (int32_t)qa_rd32(q, g + R_RES1);
        uint64_t r2 = qa_rdptr(q, g + R_RES2);
        rm->rm_Result1 = r1;
        rm->rm_Result2 = 0;
        if (r1 == 0 && (rm->rm_Action & RXFF_RESULT_) && r2) {
            uint32_t len = qa_rd16(q, r2 - 4);
            char *s = (char *)malloc((size_t)len + 1);
            if (s) {
                qa_read(q, r2, s, len);
                s[len] = 0;
                rm->rm_Result2 = (IPTR)CreateArgstring((UBYTE *)s, len);
                free(s);
            }
            argstring_free(q, r2);
        } else if (r1 != 0) rm->rm_Result2 = (IPTR)r2;          /* a secondary error code */
        if (q->trace) qa_log(q, "ARexx reply: rc %ld%s%s", (long)r1, rm->rm_Result2 && !r1 ? ", result " : "",
                             rm->rm_Result2 && !r1 ? (char *)rm->rm_Result2 : "");
        for (a = 0; a < pend[k].nargs && a < 16; a++) argstring_free(q, qa_rdptr(q, g + R_ARGS + (uint64_t)a * P));
        qa_free(q, g);
        pend[k].g = 0;
        ReplyMsg((struct Message *)rm);
    }
}

void qa_rexx_cleanup(qa_ctx *q)
{
    int i;
    for (i = 0; i < MAXPEND; i++) if (pend[i].g) { pend[i].n->rm_Result1 = RC_FATAL; ReplyMsg((struct Message *)pend[i].n); pend[i].g = 0; }
    for (i = 0; i < MAXRP; i++) if (rport[i].n) drop(i);
    if (RexxSysBase) CloseLibrary((struct Library *)RexxSysBase);
    RexxSysBase = NULL;
    reply_port = 0;
    (void)q;
}
#else
void qa_rexx_addport(qa_ctx *q, uint64_t port)
{
    uint64_t nmp = qa_rdptr(q, port + L->MsgPort_mp_Node + L->Node_ln_Name);
    char name[64];
    if (!q->trace || !nmp) return;
    qa_str(q, nmp, name, sizeof(name));
    qa_log(q, "public port %s (not shared on this host)", name);
}
void qa_rexx_remport(qa_ctx *q, uint64_t port) { (void)q; (void)port; }
uint32_t qa_rexx_sigmask(void) { return 0; }
uint64_t qa_rexx_replyport(void) { return 0; }
int qa_rexx_msgs(qa_ctx *q) { (void)q; return 0; }
void qa_rexx_replied(qa_ctx *q, uint64_t g) { (void)q; (void)g; }
void qa_rexx_cleanup(qa_ctx *q) { (void)q; }
#endif
