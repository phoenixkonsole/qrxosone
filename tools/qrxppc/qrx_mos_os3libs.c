/*
 * rexxsyslib.library, commodities.library and lowlevel.library for the HLE layers (QRXOS3's AmigaOS 3
 * programs first; MorphOS programs open the same tables).
 *
 * rexxsyslib: the argument strings and RexxMsg packets live in guest memory as on AmigaOS
 * (struct RexxArg: ra_Size, ra_Length, ra_Flags, ra_Hash, then the string, which the program sees);
 * there is no ARexx server (RexxMast), so a program's FindPort("REXX") finds nothing and its own
 * ARexx port simply receives no commands.
 *
 * commodities: brokers and objects are guest blocks with their type, state and error; there is no
 * input handler, so hotkeys do nothing (the program runs); QRXOS3 --cx-popup sends one CXCMD_APPEAR
 * and one hotkey event.
 *
 * lowlevel: GetKey is AROS' own, port 1 a game controller made of keys (see l_readjoyport), the
 * mouse on port 0; QRXOS3 runs the VBlank interrupts; ElapsedTime measures with the host's clock.
 */
#include "qrx_mos.h"

#include <stdio.h>
#include <string.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define RD8(a) qrx_mos_rd8(m, (a))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define MEMF_CLEAR (1u << 16)

static uint32_t nop0(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t true1(qrx_mos_t *m)
{
    (void)m;
    return 1;
}

/* ---------------------------------------------------------------- rexxsyslib */

/* struct RexxArg: ra_Size 0, ra_Length 4, ra_Flags 6, ra_Hash 7, ra_Buff 8 */
static uint32_t argstring(qrx_mos_t *m, uint32_t src, uint32_t len)
{
    uint32_t size = (8u + len + 1u + 7u) & ~7u, ra, i, hash = 0;
    if (len > 0xFFFFu)
        return 0;
    ra = qrx_mos_alloc(m, size, MEMF_CLEAR);
    if (!ra)
        return 0;
    WR32(ra, size);
    WR16(ra + 4, len);
    if (src && len && qrx_mos_valid(m, src, len))
        qrx_mos_copy(m->mem + ra + 8, m->mem + src, len);
    for (i = 0; i < len; i++)
        hash += RD8(ra + 8 + i);
    WR8(ra + 7, hash);
    return ra + 8;
}

static uint32_t r_createargstring(qrx_mos_t *m)
{
    return argstring(m, QRX_A(0), QRX_D(0));
}

static void free_argstring(qrx_mos_t *m, uint32_t s)
{
    if (s >= 8 && qrx_mos_valid(m, s - 8, 8))
        qrx_mos_dealloc(m, s - 8);
}

static uint32_t r_deleteargstring(qrx_mos_t *m)
{
    free_argstring(m, QRX_A(0));
    return 0;
}

static uint32_t r_lengthargstring(qrx_mos_t *m)
{
    uint32_t s = QRX_A(0);
    return s >= 8 && qrx_mos_valid(m, s - 8, 8) ? RD16(s - 4) : 0;
}

/* struct RexxMsg (128 bytes): Message 0-19, rm_TaskBlock 20, rm_LibBase 24, rm_Action 28, rm_Result1 32,
 * rm_Result2 36, rm_Args[16] 40, rm_PassPort 104, rm_CommAddr 108, rm_FileExt 112, rm_Stdin 116,
 * rm_Stdout 120, rm_avail 124 */
static uint32_t rexx_name;

static uint32_t r_createrexxmsg(qrx_mos_t *m)
{
    uint32_t msg = qrx_mos_alloc(m, 128, MEMF_CLEAR);
    if (!msg)
        return 0;
    if (!rexx_name)
        rexx_name = qrx_mos_perm_str(m, "REXX");
    WR8(msg + 8, 5);                    /* NT_MESSAGE */
    WR32(msg + 10, rexx_name);          /* ln_Name: IsRexxMsg looks at it */
    WR32(msg + 14, QRX_A(0));           /* mn_ReplyPort */
    WR16(msg + 18, 128);
    WR32(msg + 24, QRX_A(6));           /* rm_LibBase */
    WR32(msg + 108, QRX_D(0));          /* rm_CommAddr: the host name */
    WR32(msg + 112, QRX_A(1));          /* rm_FileExt */
    return msg;
}

static uint32_t r_deleterexxmsg(qrx_mos_t *m)
{
    if (QRX_A(0))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static uint32_t r_clearrexxmsg(qrx_mos_t *m)
{
    uint32_t msg = QRX_A(0), n = QRX_D(0), i;
    for (i = 0; msg && i < n && i < 16; i++) {
        free_argstring(m, RD32(msg + 40 + 4 * i));
        WR32(msg + 40 + 4 * i, 0);
    }
    return 0;
}

static uint32_t cvi2arg(qrx_mos_t *m, int32_t v)
{
    char b[16];
    int n = 0;
    uint32_t u = v < 0 ? (uint32_t)-(int64_t)v : (uint32_t)v, i, s;
    do {
        b[n++] = (char)('0' + u % 10u);
        u /= 10u;
    } while (u && n < 12);
    if (v < 0)
        b[n++] = '-';
    s = argstring(m, 0, (uint32_t)n);
    for (i = 0; s && i < (uint32_t)n; i++)
        WR8(s + i, b[n - 1 - (int)i]);
    return s;
}

/* FillRexxMsg(msg A0, count D0, mask D1): each argument a string pointer, or an integer where the
 * mask's bit is set; all made argstrings, or none */
static uint32_t r_fillrexxmsg(qrx_mos_t *m)
{
    uint32_t msg = QRX_A(0), n = QRX_D(0), mask = QRX_D(1), i, made[16];
    for (i = 0; msg && i < n && i < 16; i++) {
        uint32_t a = RD32(msg + 40 + 4 * i);
        made[i] = (mask >> i) & 1u ? cvi2arg(m, (int32_t)a) : a ? argstring(m, a, qrx_mos_strlen(m, a)) : 0;
        if ((a || ((mask >> i) & 1u)) && !made[i]) {
            while (i--)
                free_argstring(m, made[i]);
            return 0;
        }
    }
    for (i = 0; msg && i < n && i < 16; i++)
        WR32(msg + 40 + 4 * i, made[i]);
    return 1;
}

static uint32_t r_isrexxmsg(qrx_mos_t *m)
{
    uint32_t msg = QRX_A(0), name;
    char s[8];
    if (!msg || !qrx_mos_valid(m, msg, 20))
        return 0;
    name = RD32(msg + 10);
    if (!name)
        return 0;
    qrx_mos_str(m, name, s, sizeof(s));
    return strcmp(s, "REXX") == 0;
}

static uint32_t r_strcmpn(qrx_mos_t *m)
{
    uint32_t a = QRX_A(0), b = QRX_A(1), n = QRX_D(0), i;
    for (i = 0; i < n; i++) {
        int d = (int)RD8(a + i) - (int)RD8(b + i);
        if (d)
            return (uint32_t)(d < 0 ? -1 : 1);
    }
    return 0;
}

static uint32_t r_strlen(qrx_mos_t *m)
{
    return qrx_mos_strlen(m, QRX_A(0));
}

/* CVa2i(buffer A0): the decimal number there; D1 the digits it read */
static uint32_t r_cva2i(qrx_mos_t *m)
{
    uint32_t p = QRX_A(0), n = 0;
    int neg = 0;
    int32_t v = 0;
    if (RD8(p) == '-') {
        neg = 1;
        n++;
    }
    while (RD8(p + n) >= '0' && RD8(p + n) <= '9')
        v = v * 10 + (RD8(p + n++) - '0');
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), n);
    return (uint32_t)(neg ? -v : v);
}

/* CVi2a(buffer A0, value D0, digits D1): writes the number, returns its length (A0 after it) */
static uint32_t r_cvi2a(qrx_mos_t *m)
{
    char b[16];
    uint32_t p = QRX_A(0), max = QRX_D(1), i;
    int32_t v = (int32_t)QRX_D(0);
    int n = 0;
    uint32_t u = v < 0 ? (uint32_t)-(int64_t)v : (uint32_t)v;
    do {
        b[n++] = (char)('0' + u % 10u);
        u /= 10u;
    } while (u && n < 12);
    if (v < 0)
        b[n++] = '-';
    if ((uint32_t)n > max)
        n = (int)max;
    for (i = 0; i < (uint32_t)n; i++)
        WR8(p + i, b[n - 1 - (int)i]);
    qrx_mos_setreg(m, QRX_MOS_EH_A(0), p + (uint32_t)n);
    return (uint32_t)n;
}

static uint32_t r_cvi2arg(qrx_mos_t *m)
{
    return cvi2arg(m, (int32_t)QRX_D(0));
}

static const qrx_mos_func_t rexxsyslib_funcs[] = {
    { -126, "CreateArgstring", r_createargstring, 0 },
    { -132, "DeleteArgstring", r_deleteargstring, 0 },
    { -138, "LengthArgstring", r_lengthargstring, 0 },
    { -144, "CreateRexxMsg", r_createrexxmsg, 0 },
    { -150, "DeleteRexxMsg", r_deleterexxmsg, 0 },
    { -156, "ClearRexxMsg", r_clearrexxmsg, 0 },
    { -162, "FillRexxMsg", r_fillrexxmsg, 0 },
    { -168, "IsRexxMsg", r_isrexxmsg, 0 },
    { -252, "StrcmpN", r_strcmpn, 0 },
    { -288, "Strlen", r_strlen, 0 },
    { -300, "CVa2i", r_cva2i, 0 },
    { -306, "CVi2a", r_cvi2a, 0 },
    { -312, "CVi2arg", r_cvi2arg, 0 },
    { -450, "LockRexxBase", nop0, 0 },
    { -456, "UnlockRexxBase", nop0, 0 },
};

/* RexxSysBase is larger than a struct Library (rl_Flags, rl_Shadow, rl_Chunk... up to 128 bytes) */
const qrx_mos_libdef_t qrx_mos_rexxsyslib_lib = {
    "rexxsyslib.library", 45, 1, 128, rexxsyslib_funcs,
    sizeof(rexxsyslib_funcs) / sizeof(rexxsyslib_funcs[0])
};

/* --------------------------------------------------------------- commodities */

/* a CxObj here (32 bytes): type 0, error 4, active 8, broker's port 12, name 16 (a copy, 0 if none) */
#define CX_BROKER 7u
#define CBERR_DUP 2u
#define CBERR_VERSION 3u

static uint32_t brokers[32];

static uint32_t cxobj(qrx_mos_t *m, uint32_t type)
{
    uint32_t o = qrx_mos_alloc(m, 32, MEMF_CLEAR);
    if (o)
        WR32(o, type);
    return o;
}

#define CX_SEND 3u
static uint32_t first_sender;

/* CreateCxObj(type D0, arg1 A0, arg2 A1): a sender keeps its port (12) and ID (16) */
static uint32_t c_createcxobj(qrx_mos_t *m)
{
    uint32_t o = cxobj(m, QRX_D(0));
    if (o && QRX_D(0) == CX_SEND) {
        WR32(o + 12, QRX_A(0));
        WR32(o + 16, QRX_A(1));
        if (!first_sender)
            first_sender = o;
    }
    return o;
}

/* CxBroker(newbroker A0, error D0): nb_Version 0, nb_Name 2, nb_Title 6, nb_Descr 10, nb_Unique 14,
 * nb_Flags 16, nb_Pri 18, nb_Port 20 */
static uint32_t c_cxbroker(qrx_mos_t *m)
{
    uint32_t nb = QRX_A(0), errp = QRX_D(0), o, i, err = 0;
    char name[64], other[64];
    if (!nb || !qrx_mos_valid(m, nb, 24))
        return 0;
    qrx_mos_str(m, RD32(nb + 2), name, sizeof(name));
    if (RD8(nb) > 5)
        err = CBERR_VERSION;
    for (i = 0; !err && i < 32; i++) {
        if (!brokers[i])
            continue;
        qrx_mos_str(m, RD32(brokers[i] + 16), other, sizeof(other));
        if (strcmp(name, other) == 0 && (RD16(nb + 14) & 1u))   /* NBU_UNIQUE */
            err = CBERR_DUP;
    }
    if (err) {
        if (errp)
            WR32(errp, err);
        return 0;
    }
    o = cxobj(m, CX_BROKER);
    if (!o)
        return 0;
    WR32(o + 12, RD32(nb + 20));
    WR32(o + 16, qrx_mos_perm_str(m, name));
    for (i = 0; i < 32; i++)
        if (!brokers[i]) {
            brokers[i] = o;
            break;
        }
    if (errp)
        WR32(errp, 0);
    return o;
}

/* a CxMsg here (64 bytes): struct Message (20), type 20, id 24, data 28, an InputEvent at 32 */
#define CXM_IEVENT 0x20u
#define CXM_COMMAND 0x40u
#define CXCMD_APPEAR 35u

static void cx_send(qrx_mos_t *m, uint32_t port, uint32_t type, uint32_t id)
{
    uint32_t msg = qrx_mos_alloc(m, 64, MEMF_CLEAR);
    if (!msg)
        return;
    WR16(msg + 18, 64);
    WR32(msg + 20, type);
    WR32(msg + 24, id);
    if (type == CXM_IEVENT) {
        WR32(msg + 28, msg + 32);
        WR8(msg + 36, 1);       /* ie_Class IECLASS_RAWKEY */
        WR16(msg + 38, 0x40);   /* ie_Code: the space bar */
    }
    qrx_mos_put_msg(m, port, msg);
}

/* QRXOS3 --cx-popup stands in for Exchange's "Show" and one press of the hotkey: when the first
 * broker is activated it gets CXM_COMMAND CXCMD_APPEAR, and the first sender object (a hotkey's
 * CX_SEND) a CXM_IEVENT with its ID, so a commodity that starts hidden (a hotkey launcher) shows its
 * window; there is no input handler for real hotkeys. */
static void cx_appear(qrx_mos_t *m, uint32_t o)
{
    static int sent;
    uint32_t port = RD32(o + 12);
    if (sent || !m->cx_popup || !port || RD32(o) != CX_BROKER)
        return;
    sent = 1;
    cx_send(m, port, CXM_COMMAND, CXCMD_APPEAR);
    if (first_sender && RD32(first_sender + 12))
        cx_send(m, RD32(first_sender + 12), CXM_IEVENT, RD32(first_sender + 16));
}

static uint32_t c_activatecxobj(qrx_mos_t *m)
{
    uint32_t o = QRX_A(0), old;
    if (!o)
        return 0;
    old = RD32(o + 8);
    WR32(o + 8, QRX_D(0) ? 1u : 0u);
    if (QRX_D(0))
        cx_appear(m, o);
    return old;
}

static uint32_t c_cxmsgtype(qrx_mos_t *m)
{
    return QRX_A(0) && qrx_mos_valid(m, QRX_A(0), 64) ? RD32(QRX_A(0) + 20) : 0;
}

static uint32_t c_cxmsgid(qrx_mos_t *m)
{
    return QRX_A(0) && qrx_mos_valid(m, QRX_A(0), 64) ? RD32(QRX_A(0) + 24) : 0;
}

static uint32_t c_cxmsgdata(qrx_mos_t *m)
{
    return QRX_A(0) && qrx_mos_valid(m, QRX_A(0), 64) ? RD32(QRX_A(0) + 28) : 0;
}

static uint32_t c_deletecxobj(qrx_mos_t *m)
{
    uint32_t o = QRX_A(0), i;
    if (!o)
        return 0;
    for (i = 0; i < 32; i++)
        if (brokers[i] == o)
            brokers[i] = 0;
    if (first_sender == o)
        first_sender = 0;
    qrx_mos_dealloc(m, o);
    return 0;
}

static uint32_t c_cxobjtype(qrx_mos_t *m)
{
    return QRX_A(0) ? RD32(QRX_A(0)) : 0;
}

static uint32_t c_cxobjerror(qrx_mos_t *m)
{
    return QRX_A(0) ? RD32(QRX_A(0) + 4) : 0;
}

static uint32_t c_clearcxobjerror(qrx_mos_t *m)
{
    if (QRX_A(0))
        WR32(QRX_A(0) + 4, 0);
    return 0;
}

/* ParseIX(description A0, ix A1): an empty struct InputXpression (always matches nothing here) */
static uint32_t c_parseix(qrx_mos_t *m)
{
    uint32_t ix = QRX_A(1);
    if (ix && qrx_mos_valid(m, ix, 12))
        memset(m->mem + ix, 0, 12);
    return 0;
}

static uint32_t c_invertkeymap(qrx_mos_t *m)
{
    (void)m;
    return 0;   /* FALSE: no event for the character */
}

static const qrx_mos_func_t commodities_funcs[] = {
    { -30, "CreateCxObj", c_createcxobj, 0 },
    { -36, "CxBroker", c_cxbroker, 0 },
    { -42, "ActivateCxObj", c_activatecxobj, 0 },
    { -48, "DeleteCxObj", c_deletecxobj, 0 },
    { -54, "DeleteCxObjAll", c_deletecxobj, 0 },
    { -60, "CxObjType", c_cxobjtype, 0 },
    { -66, "CxObjError", c_cxobjerror, 0 },
    { -72, "ClearCxObjError", c_clearcxobjerror, 0 },
    { -78, "SetCxObjPri", nop0, 0 },
    { -84, "AttachCxObj", nop0, 0 },
    { -90, "EnqueueCxObj", nop0, 0 },
    { -96, "InsertCxObj", nop0, 0 },
    { -102, "RemoveCxObj", nop0, 0 },
    { -114, "SetTranslate", nop0, 0 },
    { -120, "SetFilter", nop0, 0 },
    { -126, "SetFilterIX", nop0, 0 },
    { -132, "ParseIX", c_parseix, 0 },
    { -138, "CxMsgType", c_cxmsgtype, 0 },
    { -144, "CxMsgData", c_cxmsgdata, 0 },
    { -150, "CxMsgID", c_cxmsgid, 0 },
    { -156, "DivertCxMsg", nop0, 0 },
    { -162, "RouteCxMsg", nop0, 0 },
    { -168, "DisposeCxMsg", nop0, 0 },
    { -174, "InvertKeyMap", c_invertkeymap, 0 },
    { -180, "AddIEvents", nop0, 0 },
    { -186, "CopyBrokerList", nop0, 0 },
    { -192, "FreeBrokerList", nop0, 0 },
    { -198, "BrokerCommand", nop0, 0 },
    { -204, "MatchIX", nop0, 0 },
};

const qrx_mos_libdef_t qrx_mos_commodities_lib = {
    "commodities.library", 40, 1, 64, commodities_funcs,
    sizeof(commodities_funcs) / sizeof(commodities_funcs[0])
};

/* ----------------------------------------------------------------- lowlevel */

#define JP_TYPE_GAMECTLR (1u << 28)
#define JP_TYPE_MOUSE (2u << 28)
#define JP_TYPE_JOYSTK (3u << 28)

/* The keyboard from the program's windows (RAWKEY, kept in m->keys by the HLE's IDCMP pump):
 * GetKey, QueryKeys, and a game controller in port 1 made of keys, as emulators do: cursor keys
 * for the stick, Space, Return or Ctrl for red (A), Alt or Backspace for blue (B), H yellow, G
 * green, P (or the keypad's Enter) play/start, Esc reverse/back. */
static uint32_t ll_qual(qrx_mos_t *m)        /* IEQUALIFIER_* -> LLKB_*: the same low 8 bits */
{
    return m->key_qual & 0xFFu;
}
static uint32_t l_readjoyport(qrx_mos_t *m)
{
    uint32_t port = QRX_D(0), r = JP_TYPE_GAMECTLR;
    const uint8_t *k = m->keys;
    if (port == 0)
        return JP_TYPE_MOUSE;
    if (port != 1)
        return port < 4 ? JP_TYPE_JOYSTK : 0;
    if (k[0x4C]) r |= 8u;                                       /* up */
    if (k[0x4D]) r |= 4u;                                       /* down */
    if (k[0x4F]) r |= 2u;                                       /* left */
    if (k[0x4E]) r |= 1u;                                       /* right */
    if (k[0x40] || k[0x44] || k[0x63]) r |= 1u << 22;           /* Space, Return, Ctrl: red (A) */
    if (k[0x41] || k[0x64] || k[0x65]) r |= 1u << 23;           /* Backspace, Alt: blue (B) */
    if (k[0x25]) r |= 1u << 21;                                 /* H: yellow */
    if (k[0x24]) r |= 1u << 20;                                 /* G: green */
    if (k[0x19] || k[0x43]) r |= 1u << 17;                      /* P, Enter: play (start) */
    if (k[0x45]) r |= 1u << 18;                                 /* Esc: reverse (back) */
    return r;
}

static uint32_t l_getkey(qrx_mos_t *m)
{
    /* the last key while it is down (0xFF: none), the qualifiers in the high word */
    uint32_t key = m->last_key & 0x7Fu;
    return (m->keys[key] ? key : 0xFFu) | ll_qual(m) << 16;
}

/* QueryKeys(array A0, count D1): struct KeyQuery { UWORD kq_KeyCode; UWORD kq_Pressed; } */
static uint32_t l_querykeys(qrx_mos_t *m)
{
    uint32_t a = QRX_A(0), n = QRX_D(1) & 0xFFu, i;
    for (i = 0; a && i < n; i++)
        WR16(a + 4 * i + 2, m->keys[RD16(a + 4 * i) & 0x7F] ? 0xFFFF : 0);
    return 0;
}

static uint32_t l_addint(qrx_mos_t *m)
{
    uint32_t h = qrx_mos_alloc(m, 16, MEMF_CLEAR);
    if (h) {
        WR32(h, QRX_A(0));
        WR32(h + 4, QRX_A(1));
    }
    return h;
}

static uint32_t l_remint(qrx_mos_t *m)
{
    if (QRX_A(1))
        qrx_mos_dealloc(m, QRX_A(1));
    return 0;
}

/* ElapsedTime(context A0, struct EClockVal): the time since the context's last value, as 16.16
 * seconds (at most 0xFFFF.FFFF); the context gets the E-clock now */
static uint32_t l_elapsedtime(qrx_mos_t *m)
{
    uint32_t c = QRX_A(0);
    uint64_t now = qrx_mos_now_ms() * 709379ull / 1000ull, last, d, r;
    if (!c)
        return 0;
    last = (uint64_t)RD32(c) << 32 | RD32(c + 4);
    WR32(c, (uint32_t)(now >> 32));
    WR32(c + 4, (uint32_t)now);
    d = now > last ? now - last : 0;
    r = (d << 16) / 709379ull;
    return r > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)r;
}

static const qrx_mos_func_t lowlevel_funcs[] = {
    { -30, "ReadJoyPort", l_readjoyport, 0 },
    { -36, "GetLanguageSelection", nop0, 0 },      /* LANG_UNKNOWN: the program's default */
    { -48, "GetKey", l_getkey, 0 },
    { -54, "QueryKeys", l_querykeys, 0 },
    { -60, "AddKBInt", l_addint, 0 },
    { -66, "RemKBInt", l_remint, 0 },
    { -72, "SystemControlA", nop0, 0 },            /* 0: every tag taken */
    { -78, "AddTimerInt", l_addint, 0 },
    { -84, "RemTimerInt", l_remint, 0 },
    { -90, "StopTimerInt", nop0, 0 },
    { -96, "StartTimerInt", nop0, 0 },
    { -102, "ElapsedTime", l_elapsedtime, 0 },
    { -108, "AddVBlankInt", l_addint, 0 },
    { -114, "RemVBlankInt", l_remint, 0 },
    { -132, "SetJoyPortAttrsA", true1, 0 },
};

const qrx_mos_libdef_t qrx_mos_lowlevel_lib = {
    "lowlevel.library", 40, 1, 64, lowlevel_funcs,
    sizeof(lowlevel_funcs) / sizeof(lowlevel_funcs[0])
};

/* ----------------------------------------------------- console.device's functions */

/* RawKeyConvert(events A0, buffer A1, length D1, keymap A2): keymap's MapRawKey has the same
 * registers; the device's own requests (a console in a window) are not there */
static uint32_t cd_rawkeyconvert(qrx_mos_t *m)
{
    uint32_t i;
    for (i = 0; i < m->nlibs; i++)
        if (!strcmp(m->libs[i].def->name, "keymap.library"))
            return qrx_mos_lib_call(m, i, -42);
    return (uint32_t)-1;
}

static const qrx_mos_func_t console_funcs[] = {
    { -42, "CDInputHandler", nop0, 0 },
    { -48, "RawKeyConvert", cd_rawkeyconvert, 0 },
};

const qrx_mos_libdef_t qrx_mos_console_dev = {
    "console.device", 40, 1, 64, console_funcs,
    sizeof(console_funcs) / sizeof(console_funcs[0])
};

/* -------------------------------------------------------- ciaa/ciab.resource
 * AddICRVector(D0 bit, A1 interrupt), RemICRVector(D0, A1), AbleICR(D0 mask), SetICR(D0 mask). A
 * vector added is enabled, as on AmigaOS; QRXOS3 calls the timer A and B ones at the rate of the
 * timer's latch in the chip registers (The Player 6.1's music, befehl's timing). */
static int cia_of(qrx_mos_t *m)
{
    uint32_t i;
    for (i = 0; i < m->nlibs; i++)
        if (m->libs[i].base == QRX_A(6))
            return !strcmp(m->libs[i].def->name, "ciab.resource");
    return 0;
}
static uint32_t cia_addicrvector(qrx_mos_t *m)
{
    int c = cia_of(m);
    uint32_t bit = QRX_D(0), is = QRX_A(1);
    if (bit > 4)
        return is;
    if (m->cia_vec[c][bit] && m->cia_vec[c][bit] != is)
        return m->cia_vec[c][bit];                 /* someone else's: refused */
    m->cia_vec[c][bit] = is;
    m->cia_able[c] |= (uint8_t)(1u << bit);
    if (qrx_mos_env_on("QRX_OS3_AUDIODEBUG")) {
        uint32_t code = RD32(is + 18), i;
        char hex[200];
        for (i = 0; i < 48; i++)
            snprintf(hex + 4 * i, 5, "%04x", RD16(code + 2 * i));
        qrx_mos_log(m, "cia%c AddICRVector(%u) code %08x data %08x: %s", c ? 'b' : 'a', bit, code, RD32(is + 14), hex);
    }
    return 0;
}
static uint32_t cia_remicrvector(qrx_mos_t *m)
{
    int c = cia_of(m);
    uint32_t bit = QRX_D(0);
    if (bit <= 4 && m->cia_vec[c][bit] == QRX_A(1)) {
        m->cia_vec[c][bit] = 0;
        m->cia_able[c] &= (uint8_t)~(1u << bit);
    }
    return 0;
}
static uint32_t cia_ableicr(qrx_mos_t *m)
{
    int c = cia_of(m);
    uint32_t mask = QRX_D(0), old = m->cia_able[c];
    if (mask & 0x80)
        m->cia_able[c] |= (uint8_t)(mask & 0x1F);
    else
        m->cia_able[c] &= (uint8_t)~(mask & 0x1F);
    return old;
}
static const qrx_mos_func_t cia_funcs[] = {
    { -6, "AddICRVector", cia_addicrvector, 0 },
    { -12, "RemICRVector", cia_remicrvector, 0 },
    { -18, "AbleICR", cia_ableicr, 0 },
    { -24, "SetICR", nop0, 0 },
};
const qrx_mos_libdef_t qrx_mos_ciaa_res = {
    "ciaa.resource", 37, 1, 64, cia_funcs, sizeof(cia_funcs) / sizeof(cia_funcs[0])
};
const qrx_mos_libdef_t qrx_mos_ciab_res = {
    "ciab.resource", 37, 1, 64, cia_funcs, sizeof(cia_funcs) / sizeof(cia_funcs[0])
};

/* ----------------------------------------------------------------------- nonvolatile.library */

/* Every item is a host file ENVARC:nv/<app>/<item> (else ENV:, T: or SYS: holds nv/); sizes are
 * counted in tens of bytes as on AmigaOS, the store holds 1 MB. GetCopyNV/GetNVInfo/GetNVList
 * hand out single guest blocks which FreeNVData frees; an item's protection (NVEF_DELETE) is the
 * file .<item> beside it, and DeleteNV refuses a protected item. */
#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>

#ifdef __AROS__
#include <proto/dos.h>
static void nv_mkdir(const char *p)
{
    BPTR l = CreateDir((CONST_STRPTR)p);
    if (l)
        UnLock(l);
}
#else
static void nv_mkdir(const char *p) { mkdir(p, 0755); }
#endif

static int nv_isdir(const char *p)
{
#ifdef __AROS__
    BPTR l = Lock((CONST_STRPTR)p, SHARED_LOCK);
    if (l)
        UnLock(l);
    return l != 0;
#else
    struct stat st;
    return stat(p, &st) == 0;
#endif
}

static void nv_clean(char *s)
{
    for (; *s; s++)
        if (*s == '/' || *s == ':' || *s == '\\')
            *s = '_';
}

/* host path of the item (item 0: the app's directory, app 0: the nv directory) */
static int nv_path(qrx_mos_t *m, uint32_t app, uint32_t item, int create, char *out, size_t size)
{
    char base[QRX_MOS_PATH], a[64], i[64];
    static const char *const roots[] = { "ENVARC:", "ENV:", "T:", "SYS:T", "SYS:" };
    unsigned r;
    for (r = 0; r < sizeof(roots) / sizeof(roots[0]); r++)
        if (qrx_mos_dos_host_path(m, roots[r], base, sizeof(base)) && nv_isdir(base))
            break;
    if (r == sizeof(roots) / sizeof(roots[0]))
        return 0;
    /* on AROS the host path of ENVARC: is ENVARC: itself, where a '/' would go to the parent */
    snprintf(out, size, "%s%snv", base, base[0] && (base[strlen(base) - 1] == ':' || base[strlen(base) - 1] == '/') ? "" : "/");
    if (create)
        nv_mkdir(out);
    if (!app)
        return 1;
    qrx_mos_str(m, app, a, sizeof(a));
    nv_clean(a);
    snprintf(out + strlen(out), size - strlen(out), "/%s", a);
    if (create)
        nv_mkdir(out);
    if (!item)
        return 1;
    qrx_mos_str(m, item, i, sizeof(i));
    nv_clean(i);
    snprintf(out + strlen(out), size - strlen(out), "/%s", i);
    return 1;
}

static uint32_t nv_getcopy(qrx_mos_t *m)
{
    char p[QRX_MOS_PATH + 160];
    FILE *f;
    long n;
    uint32_t d = 0, k;
    if (!nv_path(m, QRX_A(0), QRX_A(1), 0, p, sizeof(p)) || !(f = fopen(p, "rb")))
        return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n >= 0 && (d = qrx_mos_alloc(m, (uint32_t)n + 1, MEMF_CLEAR)) != 0)
        for (k = 0; k < (uint32_t)n; k++) {
            int c = fgetc(f);
            if (c == EOF)
                break;
            WR8(d + k, c);
        }
    fclose(f);
    return d;
}

static uint32_t nv_free(qrx_mos_t *m)
{
    if (QRX_A(0))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static uint32_t nv_store(qrx_mos_t *m)
{
    char p[QRX_MOS_PATH + 160];
    FILE *f;
    uint32_t n = QRX_D(0) * 10, k;
    if (!QRX_A(1) || !nv_path(m, QRX_A(0), QRX_A(1), 1, p, sizeof(p)) || !(f = fopen(p, "wb"))) {
        qrx_mos_log(m, "StoreNV: cannot write %s", QRX_A(1) ? p : "(no item)");
        return 1;                   /* NVERR_FATAL */
    }
    for (k = 0; k < n; k++)
        fputc(RD8(QRX_A(2) + k), f);
    fclose(f);
    return 0;
}

/* the protection of an item: a file .<item> next to it holding the mask (NVEF_DELETE = 1) */
static void nv_protpath(const char *item, char *out, size_t size)
{
    const char *sl = strrchr(item, '/');
    size_t d = sl ? (size_t)(sl - item) + 1 : 0;
    snprintf(out, size, "%.*s.%s", (int)d, item, item + d);
}

static uint32_t nv_prot(const char *item)
{
    char p[QRX_MOS_PATH + 200];
    FILE *f;
    unsigned v = 0;
    nv_protpath(item, p, sizeof(p));
    if ((f = fopen(p, "rb")) != NULL) {
        if (fscanf(f, "%u", &v) != 1)
            v = 0;
        fclose(f);
    }
    return v;
}

static uint32_t nv_delete(qrx_mos_t *m)
{
    char p[QRX_MOS_PATH + 160], q[QRX_MOS_PATH + 200];
    if (!nv_path(m, QRX_A(0), QRX_A(1), 0, p, sizeof(p)) || (nv_prot(p) & 1))
        return 0;
    nv_protpath(p, q, sizeof(q));
    remove(q);
    return remove(p) == 0;
}

static uint32_t nv_setprot(qrx_mos_t *m)
{
    char p[QRX_MOS_PATH + 160], q[QRX_MOS_PATH + 200];
    FILE *f;
    if (!nv_path(m, QRX_A(0), QRX_A(1), 0, p, sizeof(p)) || !(f = fopen(p, "rb")))
        return 0;
    fclose(f);
    nv_protpath(p, q, sizeof(q));
    if (!(QRX_D(2) & 1))
        return remove(q) == 0 || 1;
    if (!(f = fopen(q, "wb")))
        return 0;
    fprintf(f, "%u", (unsigned)QRX_D(2));
    fclose(f);
    return 1;
}

typedef struct { char name[64]; uint32_t size, prot; } nv_ent_t;

/* the entries of a directory: name, size in bytes (~0 for a directory) */
static int nv_readdir(const char *dir, nv_ent_t *e, int max)
{
    int n = 0;
#ifdef __AROS__
    BPTR l = Lock((CONST_STRPTR)dir, SHARED_LOCK);
    struct FileInfoBlock *fib;
    if (!l)
        return 0;
    if ((fib = AllocDosObject(DOS_FIB, NULL)) != NULL) {
        if (Examine(l, fib))
            while (n < max && ExNext(l, fib)) {
                if (fib->fib_FileName[0] == '.')
                    continue;
                snprintf(e[n].name, sizeof(e[n].name), "%s", fib->fib_FileName);
                e[n].size = fib->fib_DirEntryType > 0 ? ~0u : (uint32_t)fib->fib_Size;
                n++;
            }
        FreeDosObject(DOS_FIB, fib);
    }
    UnLock(l);
#else
    DIR *d = opendir(dir);
    struct dirent *de;
    char q[QRX_MOS_PATH + 400];
    if (!d)
        return 0;
    while (n < max && (de = readdir(d)) != NULL) {
        struct stat st;
        if (de->d_name[0] == '.')
            continue;
        snprintf(q, sizeof(q), "%s/%s", dir, de->d_name);
        if (stat(q, &st) != 0)
            continue;
        snprintf(e[n].name, sizeof(e[n].name), "%s", de->d_name);
        e[n].size = S_ISDIR(st.st_mode) ? ~0u : (uint32_t)st.st_size;
        n++;
    }
    closedir(d);
#endif
    return n;
}

#define NV_MAX 256

/* the items of an app, after its NVEF_APPNAME entry */
static int nv_collect(const char *root, const char *app, nv_ent_t *out, int at, uint32_t *used)
{
    nv_ent_t items[NV_MAX];
    char dir[QRX_MOS_PATH + 200], f[QRX_MOS_PATH + 300];
    int k, n;
    snprintf(dir, sizeof(dir), "%s/%s", root, app);
    n = nv_readdir(dir, items, NV_MAX);
    if (at < NV_MAX) {
        snprintf(out[at].name, sizeof(out[at].name), "%s", app);
        out[at].size = 0;
        out[at].prot = 0x80000000u;    /* NVEF_APPNAME */
        at++;
    }
    for (k = 0; k < n && at < NV_MAX; k++) {
        if (items[k].size == ~0u)
            continue;
        snprintf(f, sizeof(f), "%s/%s", dir, items[k].name);
        out[at] = items[k];
        out[at].size = (items[k].size + 9) / 10;
        out[at].prot = nv_prot(f);
        *used += out[at].size;
        at++;
    }
    return at;
}

/* one guest block: MinList (12 bytes), then the NVEntry nodes (MinNode 0, nve_Name 8,
 * nve_Size 12, nve_Protection 16) with their names, so FreeNVData frees all of it; with no app
 * every app comes with its items, the app's own entry marked NVEF_APPNAME */
static uint32_t nv_list(qrx_mos_t *m, uint32_t app, uint32_t *used)
{
    static nv_ent_t e[NV_MAX];
    nv_ent_t apps[NV_MAX];
    char root[QRX_MOS_PATH + 160], a[64];
    int n = 0, k, na;
    uint32_t l, at, prev, bytes = 12;
    *used = 0;
    if (nv_path(m, 0, 0, 0, root, sizeof(root))) {
        if (app) {
            qrx_mos_str(m, app, a, sizeof(a));
            nv_clean(a);
            n = nv_collect(root, a, e, 0, used);
            if (n)
                memmove(e, e + 1, (size_t)--n * sizeof(e[0]));   /* items only */
        } else {
            na = nv_readdir(root, apps, NV_MAX);
            for (k = 0; k < na; k++)
                if (apps[k].size == ~0u)
                    n = nv_collect(root, apps[k].name, e, n, used);
        }
    }
    for (k = 0; k < n; k++)
        bytes += 20 + (uint32_t)strlen(e[k].name) + 1;
    if (!(l = qrx_mos_alloc(m, bytes + 1, MEMF_CLEAR)))
        return 0;
    WR32(l, l + 4);                    /* empty: lh_Head = &lh_Tail, lh_TailPred = &lh_Head */
    WR32(l + 8, l);
    prev = l;
    at = l + 12;
    for (k = 0; k < n; k++) {
        uint32_t len = (uint32_t)strlen(e[k].name), c;
        for (c = 0; c < len; c++)
            WR8(at + 20 + c, e[k].name[c]);
        WR32(at + 8, at + 20);
        WR32(at + 12, e[k].size);
        WR32(at + 16, e[k].prot);
        WR32(at, l + 4);               /* AddTail */
        WR32(at + 4, prev);
        WR32(prev, at);
        WR32(l + 8, at);
        prev = at;
        at += 20 + len + 1;
    }
    return l;
}

static uint32_t nv_getlist(qrx_mos_t *m)
{
    uint32_t used;
    return nv_list(m, QRX_A(0), &used);
}

static uint32_t nv_getinfo(qrx_mos_t *m)
{
    uint32_t used, i, l = nv_list(m, 0, &used);
    if (l)
        qrx_mos_dealloc(m, l);
    i = qrx_mos_alloc(m, 8, MEMF_CLEAR);
    if (i) {
        WR32(i, 100000);               /* 1 MB, in tens of bytes */
        WR32(i + 4, used < 100000 ? 100000 - used : 0);
    }
    return i;
}

static const qrx_mos_func_t nonvolatile_funcs[] = {
    { -30, "GetCopyNV", nv_getcopy, 0 },
    { -36, "FreeNVData", nv_free, 0 },
    { -42, "StoreNV", nv_store, 0 },
    { -48, "DeleteNV", nv_delete, 0 },
    { -54, "GetNVInfo", nv_getinfo, 0 },
    { -60, "GetNVList", nv_getlist, 0 },
    { -66, "SetNVProtection", nv_setprot, 0 },
};

const qrx_mos_libdef_t qrx_mos_nonvolatile_lib = {
    "nonvolatile.library", 40, 1, 64, nonvolatile_funcs, sizeof(nonvolatile_funcs) / sizeof(nonvolatile_funcs[0])
};

/* ----------------------------------------------------------------------- version.library */

/* no functions: programs open it for its version, the system's (AmigaOS 3.2 as the ReAction
 * classes of QRXOS3) */
static const qrx_mos_func_t version_funcs[] = {
    { -30, "", 0, 0 },
};

const qrx_mos_libdef_t qrx_mos_version_lib = {
    "version.library", 47, 1, 64, version_funcs, 1
};

/* ----------------------------------------------------------------------- expansion.library */

/* No Zorro boards in QRX OS One 64: ExpansionBase's BoardList (+60, made empty in make_library)
 * stays empty, FindConfigDev finds nothing, and the bindings are free. identify.library and
 * programs that look for boards (AmbianceMC) need it to open. */
static uint32_t ex_allocconfigdev(qrx_mos_t *m)
{
    return qrx_mos_alloc(m, 68, 1u << 16);     /* struct ConfigDev, MEMF_CLEAR */
}

static uint32_t ex_freeconfigdev(qrx_mos_t *m)
{
    if (QRX_A(0))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static const qrx_mos_func_t expansion_funcs[] = {
    { -30, "AddConfigDev", nop0, 0 },
    { -36, "AddBootNode", nop0, 0 },
    { -42, "AllocBoardMem", nop0, 0 },
    { -48, "AllocConfigDev", ex_allocconfigdev, 0 },
    { -54, "AllocExpansionMem", nop0, 0 },
    { -60, "ConfigBoard", nop0, 0 },
    { -66, "ConfigChain", nop0, 0 },
    { -72, "FindConfigDev", nop0, 0 },
    { -78, "FreeBoardMem", nop0, 0 },
    { -84, "FreeConfigDev", ex_freeconfigdev, 0 },
    { -90, "FreeExpansionMem", nop0, 0 },
    { -96, "ReadExpansionByte", nop0, 0 },
    { -102, "ReadExpansionRom", nop0, 0 },
    { -108, "RemConfigDev", nop0, 0 },
    { -114, "WriteExpansionByte", nop0, 0 },
    { -120, "ObtainConfigBinding", nop0, 0 },
    { -126, "ReleaseConfigBinding", nop0, 0 },
    { -132, "SetCurrentBinding", nop0, 0 },
    { -138, "GetCurrentBinding", nop0, 0 },
    { -144, "MakeDosNode", nop0, 0 },
    { -150, "AddDosNode", nop0, 0 },
};

const qrx_mos_libdef_t qrx_mos_expansion_lib = {
    "expansion.library", 40, 1, 100, expansion_funcs, sizeof(expansion_funcs) / sizeof(expansion_funcs[0])
};

/* ----------------------------------------------------------------------- asl.library */

/* The requesters are guest blocks laid out as AmigaOS' (struct FileRequester: fr_File 4,
 * fr_Drawer 8, fr_LeftEdge..fr_Height 22..28, fr_NumArgs 32, fr_ArgList 36, fr_UserData 40,
 * fr_Pattern 52), with the strings they point to after them. A file requester is answered by
 * the host's own ASL file requester (AROS' asl.library in QRX OS One 64); the tags a program
 * gives at AllocAslRequest are the defaults of each AslRequest, as on AmigaOS, and the answer
 * (drawer, file, pattern) is the next request's start. QRX_MOS_ASL="drawer|file" answers every
 * file requester without asking (tests, unattended runs); where there is no host requester,
 * a request is cancelled. Font and screen mode requesters are cancelled (the program keeps its
 * defaults). */
#ifdef __AROS__
#include <proto/exec.h>
#include <proto/asl.h>
#include <proto/dos.h>
#include <libraries/asl.h>
#include <utility/tagitem.h>
struct Library *AslBase;
#endif
#include <stdlib.h>

#define ASL_TB 0x80080000u
#define ASL_STR 512u                 /* each string buffer after the structure */
#define ASL_HDR 64u                  /* the structure itself (all three kinds fit) */
#define ASL_MAX 16

typedef struct {
    uint32_t addr, type, args;       /* the guest block, ASL_*Request, its WBArg array */
    char title[128], drawer[QRX_MOS_PATH], file[256], pattern[128], ok[32], cancel[32];
    uint32_t flags1, flags2, userdata;
} asl_req_t;
static asl_req_t asl_reqs[ASL_MAX];

static asl_req_t *asl_find(uint32_t addr)
{
    unsigned i;
    for (i = 0; addr && i < ASL_MAX; i++)
        if (asl_reqs[i].addr == addr)
            return &asl_reqs[i];
    return NULL;
}

static void asl_str(qrx_mos_t *m, uint32_t a, char *out, size_t size)
{
    if (a && qrx_mos_valid(m, a, 1))
        qrx_mos_str(m, a, out, (uint32_t)size);
}

/* the tags of a file requester (old ASL_ names share the numbers) */
static void asl_tags(qrx_mos_t *m, asl_req_t *r, uint32_t tags)
{
    uint32_t i;
    for (i = 0; tags && i < 256 && qrx_mos_valid(m, tags, 8); i++) {
        uint32_t t = RD32(tags), d = RD32(tags + 4);
        tags += 8;
        if (t == 0)                                  /* TAG_DONE */
            break;
        if (t == 2) {                                /* TAG_MORE */
            tags = d;
            continue;
        }
        if (t == 1 || t == 3)                        /* TAG_IGNORE, TAG_SKIP */
        {
            if (t == 3)
                tags += 8 * d;
            continue;
        }
        switch (t - ASL_TB) {
        case 1: asl_str(m, d, r->title, sizeof(r->title)); break;
        case 8: asl_str(m, d, r->file, sizeof(r->file)); break;
        case 9: asl_str(m, d, r->drawer, sizeof(r->drawer)); break;
        case 10: asl_str(m, d, r->pattern, sizeof(r->pattern)); break;
        case 18: asl_str(m, d, r->ok, sizeof(r->ok)); break;
        case 19: asl_str(m, d, r->cancel, sizeof(r->cancel)); break;
        case 20: r->flags1 = d; break;
        case 22: r->flags2 = d; break;
        case 44: r->flags1 = d ? r->flags1 | (1u << 5) : r->flags1 & ~(1u << 5); break;
        case 45: r->flags1 = d ? r->flags1 | (1u << 3) : r->flags1 & ~(1u << 3); break;
        case 46: r->flags1 = d ? r->flags1 | (1u << 0) : r->flags1 & ~(1u << 0); break;
        case 47: r->flags2 = d ? r->flags2 | (1u << 0) : r->flags2 & ~(1u << 0); break;
        case 52: r->userdata = d; break;
        case 60: r->flags2 = d ? r->flags2 | (1u << 2) : r->flags2 & ~(1u << 2); break;
        default: break;
        }
    }
}

/* writes the answer into the guest structure: fr_File, fr_Drawer, fr_Pattern, the WBArgs */
static void asl_out(qrx_mos_t *m, asl_req_t *r, char **names, uint32_t n)
{
    uint32_t a = r->addr, s = a + ASL_HDR, i;
    snprintf((char *)m->mem + s, ASL_STR, "%s", r->file);
    snprintf((char *)m->mem + s + ASL_STR, ASL_STR, "%s", r->drawer);
    snprintf((char *)m->mem + s + 2 * ASL_STR, ASL_STR, "%s", r->pattern);
    WR32(a + 4, s);
    WR32(a + 8, s + ASL_STR);
    WR32(a + 52, s + 2 * ASL_STR);
    WR32(a + 40, r->userdata);
    if (r->args) {
        qrx_mos_dealloc(m, r->args);
        r->args = 0;
    }
    WR32(a + 32, 0);
    WR32(a + 36, 0);
    if (!n)
        return;
    /* WBArg { wa_Lock, wa_Name } per file, the names after the array; all share one lock */
    {
        uint32_t len = 8 * n, k, lock, at;
        for (k = 0; k < n; k++)
            len += (uint32_t)strlen(names[k]) + 1;
        r->args = qrx_mos_alloc(m, len, MEMF_CLEAR);
        if (!r->args)
            return;
        lock = qrx_mos_dos_lock_path(m, r->drawer[0] ? r->drawer : "");
        at = r->args + 8 * n;
        for (i = 0; i < n; i++) {
            WR32(r->args + 8 * i, lock);
            WR32(r->args + 8 * i + 4, at);
            strcpy((char *)m->mem + at, names[i]);
            at += (uint32_t)strlen(names[i]) + 1;
        }
        WR32(a + 32, n);
        WR32(a + 36, r->args);
    }
}

/* AllocAslRequest(D0 type, A0 tags) */
static uint32_t asl_alloc(qrx_mos_t *m, uint32_t type, uint32_t tags)
{
    unsigned i;
    asl_req_t *r = NULL;
    if (type > 2)
        return 0;
    for (i = 0; i < ASL_MAX && !r; i++)
        if (!asl_reqs[i].addr)
            r = &asl_reqs[i];
    if (!r)
        return 0;
    memset(r, 0, sizeof(*r));
    r->addr = qrx_mos_alloc(m, ASL_HDR + 3 * ASL_STR, MEMF_CLEAR);
    if (!r->addr)
        return 0;
    r->type = type;
    if (type == 0) {
        strcpy(r->pattern, "#?");
        asl_tags(m, r, tags);
        asl_out(m, r, NULL, 0);
    } else if (type == 2) {
        /* struct ScreenModeRequester: sm_DisplayID 0, width 4, height 8, depth 12 */
        WR32(r->addr + 4, 640);
        WR32(r->addr + 8, 480);
        WR16(r->addr + 12, 8);
    }
    return r->addr;
}

static uint32_t asl_allocaslrequest(qrx_mos_t *m)
{
    return asl_alloc(m, QRX_D(0), QRX_A(0));
}

static uint32_t asl_allocfilerequest(qrx_mos_t *m)
{
    return asl_alloc(m, 0, 0);
}

static uint32_t asl_free(qrx_mos_t *m)
{
    asl_req_t *r = asl_find(QRX_A(0));
    if (!r)
        return 0;
    if (r->args)
        qrx_mos_dealloc(m, r->args);
    qrx_mos_dealloc(m, r->addr);
    memset(r, 0, sizeof(*r));
    return 0;
}

/* the host's file requester: 1 with r->drawer/file (and names[] for multi-select) set */
static int asl_ask(qrx_mos_t *m, asl_req_t *r, char ***names, uint32_t *n)
{
    const char *env = getenv("QRX_MOS_ASL");
    *names = NULL;
    *n = 0;
    if (env) {
        const char *bar = strchr(env, '|');
        if (!*env)
            return 0;
        if (bar) {
            snprintf(r->drawer, sizeof(r->drawer), "%.*s", (int)(bar - env), env);
            snprintf(r->file, sizeof(r->file), "%s", bar + 1);
        } else
            snprintf(r->file, sizeof(r->file), "%s", env);
        return 1;
    }
#ifdef __AROS__
    {
        struct FileRequester *fr;
        struct TagItem t[12];
        int k = 0, ok = 0;
        char drawer[QRX_MOS_PATH];
        if (!AslBase)
            AslBase = OpenLibrary((CONST_STRPTR)"asl.library", 37);
        if (!AslBase)
            return 0;
        /* the drawer as the host knows it (PROGDIR:, assigns of this program) */
        if (!r->drawer[0] || !qrx_mos_host_path(m, r->drawer, drawer, sizeof(drawer)))
            snprintf(drawer, sizeof(drawer), "%s", r->drawer);
        if (r->title[0]) { t[k].ti_Tag = ASLFR_TitleText; t[k++].ti_Data = (IPTR)r->title; }
        t[k].ti_Tag = ASLFR_InitialDrawer; t[k++].ti_Data = (IPTR)drawer;
        t[k].ti_Tag = ASLFR_InitialFile; t[k++].ti_Data = (IPTR)r->file;
        if (r->pattern[0]) { t[k].ti_Tag = ASLFR_InitialPattern; t[k++].ti_Data = (IPTR)r->pattern; }
        if (r->ok[0]) { t[k].ti_Tag = ASLFR_PositiveText; t[k++].ti_Data = (IPTR)r->ok; }
        if (r->cancel[0]) { t[k].ti_Tag = ASLFR_NegativeText; t[k++].ti_Data = (IPTR)r->cancel; }
        t[k].ti_Tag = ASLFR_Flags1; t[k++].ti_Data = r->flags1 & ((1u << 5) | (1u << 3) | (1u << 0));
        t[k].ti_Tag = ASLFR_Flags2; t[k++].ti_Data = r->flags2 & ((1u << 0) | (1u << 2));
        t[k].ti_Tag = TAG_DONE; t[k].ti_Data = 0;
        fr = (struct FileRequester *)AllocAslRequest(ASL_FileRequest, t);
        if (!fr)
            return 0;
        if (AslRequest(fr, NULL)) {
            ok = 1;
            snprintf(r->drawer, sizeof(r->drawer), "%s", fr->fr_Drawer ? (char *)fr->fr_Drawer : "");
            snprintf(r->file, sizeof(r->file), "%s", fr->fr_File ? (char *)fr->fr_File : "");
            if (fr->fr_Pattern)
                snprintf(r->pattern, sizeof(r->pattern), "%s", (char *)fr->fr_Pattern);
            if ((r->flags1 & (1u << 3)) && fr->fr_NumArgs > 0) {
                LONG i;
                *names = calloc((size_t)fr->fr_NumArgs, sizeof(char *));
                for (i = 0; *names && i < fr->fr_NumArgs; i++)
                    (*names)[(*n)++] = strdup(fr->fr_ArgList[i].wa_Name ? (char *)fr->fr_ArgList[i].wa_Name : "");
            }
        }
        FreeAslRequest(fr);
        return ok;
    }
#else
    (void)m;
    (void)r;
    return 0;
#endif
}

/* AslRequest(A0 requester, A1 tags): TRUE once the user picked */
static uint32_t asl_request(qrx_mos_t *m, uint32_t req, uint32_t tags)
{
    asl_req_t *r = asl_find(req), save;
    char **names;
    uint32_t n, i, ok;
    if (!r)
        return 0;
    if (r->type != 0) {
        qrx_mos_log(m, "AslRequest: %s requester cancelled (not shown)", r->type == 1 ? "font" : "screen mode");
        return 0;
    }
    save = *r;
    asl_tags(m, r, tags);
    ok = (uint32_t)asl_ask(m, r, &names, &n);
    if (!ok) {
        save.args = r->args;
        *r = save;                   /* a cancel leaves the previous answer */
        return 0;
    }
    if (!n && (r->flags1 & (1u << 3)) && r->file[0]) {
        names = calloc(1, sizeof(char *));
        if (names)
            names[n++] = strdup(r->file);
    }
    asl_out(m, r, names, n);
    for (i = 0; i < n; i++)
        free(names[i]);
    free(names);
    return 1;
}

static uint32_t asl_aslrequest(qrx_mos_t *m)
{
    return asl_request(m, QRX_A(0), QRX_A(1));
}

static uint32_t asl_requestfile(qrx_mos_t *m)
{
    return asl_request(m, QRX_A(0), 0);
}

/* muimaster's MUI_AllocAslRequest (D0, A0), MUI_AslRequest (A0, A1) and MUI_FreeAslRequest (A0)
 * take asl.library's registers */
uint32_t qrx_mos_asl_alloc_req(qrx_mos_t *m) { return asl_allocaslrequest(m); }
uint32_t qrx_mos_asl_request(qrx_mos_t *m) { return asl_aslrequest(m); }
uint32_t qrx_mos_asl_free_req(qrx_mos_t *m) { return asl_free(m); }

static const qrx_mos_func_t asl_funcs[] = {
    { -30, "AllocFileRequest", asl_allocfilerequest, 0 },
    { -36, "FreeFileRequest", asl_free, 0 },
    { -42, "RequestFile", asl_requestfile, 0 },
    { -48, "AllocAslRequest", asl_allocaslrequest, 0 },
    { -54, "FreeAslRequest", asl_free, 0 },
    { -60, "AslRequest", asl_aslrequest, 0 },
    { -66, "AbortAslRequest", nop0, 0 },
    { -72, "ActivateAslRequest", nop0, 0 },
    { -96, "", 0, 0 },
};

const qrx_mos_libdef_t qrx_mos_asl_lib = {
    "asl.library", 51, 0, 256, asl_funcs, sizeof(asl_funcs) / sizeof(asl_funcs[0])
};

/* ------------------------------------------------------------------- reqtools.library */

/* reqtools' requesters on what QRXOS3 has: rtEZRequestA is intuition's EasyRequest (same
 * '|'-separated gadgets and RawDoFmt arguments, the same numbering: 1.., the last 0), the file
 * requester the host's ASL one (as asl.library's above; FREQF_MULTISELECT gives an rtFileList).
 * rtGetStringA, rtGetLongA, the font, palette and screen mode requesters are cancelled. The
 * guest structures are laid out as reqtools.h has them (rtFileRequester: Flags 8, Dir 16,
 * MatchPat 20; struct ReqToolsBase: the public library bases from offset 42). */
#define RT_TB 0x80000000u

static int lib_index(qrx_mos_t *m, const char *name)
{
    uint32_t i;
    for (i = 0; i < m->nlibs; i++)
        if (!strcmp(m->libs[i].def->name, name))
            return (int)i;
    return -1;
}

/* a guest copy of a string (0 for none) */
static uint32_t gstr(qrx_mos_t *m, const char *s)
{
    uint32_t n = (uint32_t)strlen(s) + 1u, a = qrx_mos_alloc(m, n, 0);
    if (a)
        memcpy(m->mem + a, s, n);
    return a;
}

static uint32_t rt_tag(qrx_mos_t *m, uint32_t tags, uint32_t want, uint32_t def)
{
    uint32_t i;
    for (i = 0; tags && i < 256 && qrx_mos_valid(m, tags, 8); i++) {
        uint32_t t = RD32(tags), d = RD32(tags + 4);
        tags += 8;
        if (t == 0) break;
        if (t == 2) { tags = d; continue; }
        if (t == 3) { tags += 8 * d; continue; }
        if (t == want)
            return d;
    }
    return def;
}

static void rt_fileattrs(qrx_mos_t *m, uint32_t req, uint32_t tags)
{
    uint32_t v;
    char s[QRX_MOS_PATH];
    if ((v = rt_tag(m, tags, RT_TB + 50, 0xFFFFFFFFu)) != 0xFFFFFFFFu) {      /* RTFI_Dir */
        s[0] = 0;
        asl_str(m, v, s, sizeof(s));
        WR32(req + 16, gstr(m, s));
    }
    if ((v = rt_tag(m, tags, RT_TB + 51, 0xFFFFFFFFu)) != 0xFFFFFFFFu) {      /* RTFI_MatchPat */
        s[0] = 0;
        asl_str(m, v, s, sizeof(s));
        WR32(req + 20, gstr(m, s));
    }
    if ((v = rt_tag(m, tags, RT_TB + 40, 0xFFFFFFFFu)) != 0xFFFFFFFFu)        /* RTFI_Flags */
        WR32(req + 8, v);
}

/* rtAllocRequestA(D0 type, A0 tags) */
static uint32_t rt_allocrequest(qrx_mos_t *m)
{
    uint32_t type = QRX_D(0), r;
    if (type > 3)
        return 0;
    r = qrx_mos_alloc(m, 128, MEMF_CLEAR);
    if (r && type == 0) {
        WR32(r + 16, gstr(m, ""));
        WR32(r + 20, gstr(m, ""));
        rt_fileattrs(m, r, QRX_A(0));
    }
    return r;
}

static uint32_t rt_freerequest(qrx_mos_t *m)   /* rtFreeRequest(A1) */
{
    if (QRX_A(1) && qrx_mos_alloc_size(m, QRX_A(1)) >= 128)
        qrx_mos_dealloc(m, QRX_A(1));
    return 0;
}

static uint32_t rt_changereqattr(qrx_mos_t *m)   /* rtChangeReqAttrA(A1 req, A0 tags) */
{
    if (QRX_A(1))
        rt_fileattrs(m, QRX_A(1), QRX_A(0));
    return 0;
}

/* rtFileRequestA(A1 req, A2 file buffer (108 bytes), A3 title, A0 tags) */
static uint32_t rt_filerequest(qrx_mos_t *m)
{
    uint32_t req = QRX_A(1), fbuf = QRX_A(2), tags = QRX_A(0), flags, i;
    asl_req_t r;
    char **names = NULL;
    uint32_t n = 0;
    if (!req)
        return 0;
    rt_fileattrs(m, req, tags);
    flags = RD32(req + 8);
    memset(&r, 0, sizeof(r));
    asl_str(m, QRX_A(3), r.title, sizeof(r.title));
    asl_str(m, RD32(req + 16), r.drawer, sizeof(r.drawer));
    asl_str(m, fbuf, r.file, sizeof(r.file));
    asl_str(m, RD32(req + 20), r.pattern, sizeof(r.pattern));
    asl_str(m, rt_tag(m, tags, RT_TB + 42, 0), r.ok, sizeof(r.ok));          /* RTFI_OkText */
    if (flags & 2u) r.flags1 |= 1u << 5;                  /* FREQF_SAVE */
    if (flags & 1u) r.flags1 |= 1u << 3;                  /* FREQF_MULTISELECT */
    if (flags & 8u) r.flags2 |= 1u << 0;                  /* FREQF_NOFILES */
    if (!asl_ask(m, &r, &names, &n))
        return 0;
    WR32(req + 16, gstr(m, r.drawer));
    if (fbuf && qrx_mos_valid(m, fbuf, 108))
        snprintf((char *)m->mem + fbuf, 108, "%s", r.file);
    if (!(flags & 1u))
        return 1;
    {
        /* struct rtFileList { Next, StrLen, Name } per file */
        uint32_t first = 0, prev = 0;
        if (!n && r.file[0]) {
            names = calloc(1, sizeof(char *));
            if (names)
                names[n++] = strdup(r.file);
        }
        for (i = 0; i < n; i++) {
            uint32_t node = qrx_mos_alloc(m, 12, MEMF_CLEAR);
            if (!node)
                break;
            WR32(node + 4, (uint32_t)strlen(names[i]));
            WR32(node + 8, gstr(m, names[i]));
            if (prev)
                WR32(prev, node);
            else
                first = node;
            prev = node;
        }
        for (i = 0; i < n; i++)
            free(names[i]);
        free(names);
        return first ? first : 1;
    }
}

static uint32_t rt_freefilelist(qrx_mos_t *m)   /* rtFreeFileList(A0) */
{
    uint32_t node = QRX_A(0), guard = 0;
    while (node && guard++ < 4096 && qrx_mos_alloc_size(m, node) >= 12) {
        uint32_t next = RD32(node);
        if (RD32(node + 8))
            qrx_mos_dealloc(m, RD32(node + 8));
        qrx_mos_dealloc(m, node);
        node = next;
    }
    return 0;
}

/* rtEZRequestA(A1 body, A2 gadgets, A3 reqinfo, A4 args, A0 tags) as EasyRequestArgs */
static uint32_t rt_ezrequest(qrx_mos_t *m)
{
    int ii = lib_index(m, "intuition.library");
    uint32_t body = QRX_A(1), gads = QRX_A(2), info = QRX_A(3), args = QRX_A(4), tags = QRX_A(0);
    uint32_t es, title, save[4], k, r;
    if (ii < 0)
        return 0;
    title = rt_tag(m, tags, RT_TB + 20, 0);                       /* RTEZ_ReqTitle */
    if (!title && info)
        title = RD32(info + 12);                                  /* rtReqInfo.ReqTitle */
    es = qrx_mos_alloc(m, 20, MEMF_CLEAR);
    if (!es)
        return 0;
    WR32(es, 20);
    WR32(es + 8, title);
    WR32(es + 12, body);
    WR32(es + 16, gads ? gads : 0);
    for (k = 0; k < 4; k++)
        save[k] = QRX_A(k);
    qrx_mos_setreg(m, QRX_MOS_EH_A(0), rt_tag(m, tags, RT_TB + 1, 0));   /* RT_Window */
    qrx_mos_setreg(m, QRX_MOS_EH_A(1), es);
    qrx_mos_setreg(m, QRX_MOS_EH_A(2), 0);
    qrx_mos_setreg(m, QRX_MOS_EH_A(3), args);
    r = qrx_mos_lib_call(m, (uint32_t)ii, -588);
    for (k = 0; k < 4; k++)
        qrx_mos_setreg(m, QRX_MOS_EH_A(k), save[k]);
    qrx_mos_dealloc(m, es);
    return r;
}

static uint32_t rt_cancel(qrx_mos_t *m)
{
    qrx_mos_log(m, "reqtools: string, number, font, palette and screen mode requesters are cancelled");
    return 0;
}

static uint32_t rt_lockwindow(qrx_mos_t *m)
{
    return QRX_A(0) ? QRX_A(0) : 1;
}

/* rtGetVScreenSize(A0 screen, A1 &width, A2 &height): the screen's size; 0 (no spacing hint) */
static uint32_t rt_getvscreensize(qrx_mos_t *m)
{
    uint32_t s = QRX_A(0), w = 640, h = 480;
    if (s && qrx_mos_valid(m, s, 16)) {
        w = RD16(s + 12);
        h = RD16(s + 14);
    }
    if (QRX_A(1)) WR32(QRX_A(1), w);
    if (QRX_A(2)) WR32(QRX_A(2), h);
    return 0;
}

/* rtSpread(A0 pos[], A1 size[], D0 total size, D1 min, D2 max, D3 num): even gaps */
static uint32_t rt_spread(qrx_mos_t *m)
{
    uint32_t pos = QRX_A(0), size = QRX_A(1), total = QRX_D(0), lo = QRX_D(1), hi = QRX_D(2), n = QRX_D(3), i;
    int32_t free_ = (int32_t)(hi - lo) - (int32_t)total, at = (int32_t)lo;
    if (!n || n > 256)
        return 0;
    for (i = 0; i < n; i++) {
        int32_t gap = n > 1 ? free_ * (int32_t)i / (int32_t)(n - 1) : free_ / 2;
        WR32(pos + 4 * i, (uint32_t)(at + gap));
        at += (int32_t)RD32(size + 4 * i);
    }
    return 0;
}

static uint32_t rt_closewindowsafely(qrx_mos_t *m)   /* rtCloseWindowSafely(A0) */
{
    int ii = lib_index(m, "intuition.library");
    return ii >= 0 ? qrx_mos_lib_call(m, (uint32_t)ii, -72) : 0;
}

static uint32_t rt_lockprefs(qrx_mos_t *m)
{
    static qrx_mos_t *owner;
    static uint32_t prefs;
    if (owner != m) {
        owner = m;
        prefs = qrx_mos_perm(m, 128, 4);
    }
    return prefs;
}

static const qrx_mos_func_t reqtools_funcs[] = {
    { -30, "rtAllocRequestA", rt_allocrequest, 0 },
    { -36, "rtFreeRequest", rt_freerequest, 0 },
    { -42, "rtFreeReqBuffer", nop0, 0 },
    { -48, "rtChangeReqAttrA", rt_changereqattr, 0 },
    { -54, "rtFileRequestA", rt_filerequest, 0 },
    { -60, "rtFreeFileList", rt_freefilelist, 0 },
    { -66, "rtEZRequestA", rt_ezrequest, 0 },
    { -72, "rtGetStringA", rt_cancel, 0 },
    { -78, "rtGetLongA", rt_cancel, 0 },
    { -84, "rtInternalGetPasswordA", rt_cancel, 0 },
    { -90, "rtInternalEnterPasswordA", rt_cancel, 0 },
    { -96, "rtFontRequestA", rt_cancel, 0 },
    { -102, "rtPaletteRequestA", rt_cancel, 0 },
    { -108, "rtReqHandlerA", nop0, 0 },
    { -114, "rtSetWaitPointer", nop0, 0 },
    { -120, "rtGetVScreenSize", rt_getvscreensize, 0 },
    { -126, "rtSetReqPosition", nop0, 0 },
    { -132, "rtSpread", rt_spread, 0 },
    { -138, "rtScreenToFrontSafely", nop0, 0 },
    { -144, "rtScreenModeRequestA", rt_cancel, 0 },
    { -150, "rtCloseWindowSafely", rt_closewindowsafely, 0 },
    { -156, "rtLockWindow", rt_lockwindow, 0 },
    { -162, "rtUnlockWindow", nop0, 0 },
    { -168, "rtLockPrefs", rt_lockprefs, 0 },
    { -174, "rtUnlockPrefs", nop0, 0 },
};

const qrx_mos_libdef_t qrx_mos_reqtools_lib = {
    "reqtools.library", 39, 0, 64, reqtools_funcs, sizeof(reqtools_funcs) / sizeof(reqtools_funcs[0])
};

/* struct ReqToolsBase's public fields: the bases of intuition, graphics, dos, gadtools, utility */
void qrx_mos_reqtools_init(qrx_mos_t *m)
{
    static const char *const names[5] = { "intuition.library", "graphics.library", "dos.library",
                                          "gadtools.library", "utility.library" };
    uint32_t base = qrx_mos_find_lib(m, "reqtools.library", 0), k;
    if (!base)
        return;
    for (k = 0; k < 5; k++)
        WR32(base + 42 + 4 * k, qrx_mos_find_lib(m, names[k], 0));
}

/* ------------------------------------------------------------------ z.library */

/* z.library (zlib in a library, fd as in AROS' workbench/devs/diskimage/sfd/z_lib.sfd) on the
 * host's zlib. A guest z_stream (next_in 0, avail_in 4, total_in 8, next_out 12, avail_out 16,
 * total_out 20, msg 24, state 28, zalloc 32, zfree 36, opaque 40, data_type 44, adler 48) has a host
 * z_stream beside it, found by the guest address; its buffers are guest memory seen directly. */
#include <zlib.h>

#define ZS_MAX 32
static struct { qrx_mos_t *m; uint32_t g; z_stream h; } zs[ZS_MAX];

static z_stream *zs_get(qrx_mos_t *m, uint32_t g, int make)
{
    int i, f = -1;
    if (!g || !qrx_mos_valid(m, g, 56))
        return NULL;
    for (i = 0; i < ZS_MAX; i++) {
        if (zs[i].m == m && zs[i].g == g)
            return &zs[i].h;
        if (!zs[i].m && f < 0)
            f = i;
    }
    if (!make || f < 0)
        return NULL;
    memset(&zs[f], 0, sizeof(zs[f]));
    zs[f].m = m;
    zs[f].g = g;
    return &zs[f].h;
}

static void zs_drop(qrx_mos_t *m, uint32_t g)
{
    int i;
    for (i = 0; i < ZS_MAX; i++)
        if (zs[i].m == m && zs[i].g == g)
            memset(&zs[i], 0, sizeof(zs[i]));
}

static void zs_in(qrx_mos_t *m, uint32_t g, z_stream *h)
{
    uint32_t ni = RD32(g), no = RD32(g + 12);
    h->next_in = ni ? m->mem + ni : Z_NULL;
    h->avail_in = RD32(g + 4);
    h->total_in = RD32(g + 8);
    h->next_out = no ? m->mem + no : Z_NULL;
    h->avail_out = RD32(g + 16);
    h->total_out = RD32(g + 20);
}

static void zs_out(qrx_mos_t *m, uint32_t g, z_stream *h)
{
    static uint32_t msgbuf;
    if (h->next_in)
        WR32(g, (uint32_t)(h->next_in - m->mem));
    WR32(g + 4, h->avail_in);
    WR32(g + 8, (uint32_t)h->total_in);
    if (h->next_out)
        WR32(g + 12, (uint32_t)(h->next_out - m->mem));
    WR32(g + 16, h->avail_out);
    WR32(g + 20, (uint32_t)h->total_out);
    if (h->msg) {
        if (!msgbuf)
            msgbuf = qrx_mos_alloc(m, 128, 0);
        if (msgbuf) {
            size_t k;
            for (k = 0; k < 127 && h->msg[k]; k++)
                WR8(msgbuf + k, h->msg[k]);
            WR8(msgbuf + k, 0);
        }
        WR32(g + 24, msgbuf);
    } else {
        WR32(g + 24, 0);
    }
    WR32(g + 28, g);    /* state: not NULL while the stream lives */
    WR32(g + 44, (uint32_t)h->data_type);
    WR32(g + 48, (uint32_t)h->adler);
}

/* the call on the host stream with the guest's fields around it */
#define ZCALL(make, expr)                                    \
    uint32_t g = QRX_A(0);                                   \
    z_stream *h = zs_get(m, g, make);                        \
    int r;                                                   \
    if (!h)                                                  \
        return (uint32_t)Z_STREAM_ERROR;                     \
    zs_in(m, g, h);                                          \
    r = (expr);                                              \
    zs_out(m, g, h)

static uint32_t z_version(qrx_mos_t *m)
{
    static uint32_t v;
    if (!v)
        v = qrx_mos_perm_str(m, zlibVersion());
    return v;
}

static uint32_t z_deflateinit(qrx_mos_t *m)
{
    ZCALL(1, deflateInit(h, (int)QRX_D(0)));
    return (uint32_t)r;
}

static uint32_t z_deflate(qrx_mos_t *m)
{
    ZCALL(0, deflate(h, (int)QRX_D(0)));
    return (uint32_t)r;
}

static uint32_t z_deflateend(qrx_mos_t *m)
{
    ZCALL(0, deflateEnd(h));
    WR32(g + 28, 0);
    zs_drop(m, g);
    return (uint32_t)r;
}

static uint32_t z_inflateinit(qrx_mos_t *m)
{
    ZCALL(1, inflateInit(h));
    return (uint32_t)r;
}

static uint32_t z_inflate(qrx_mos_t *m)
{
    ZCALL(0, inflate(h, (int)QRX_D(0)));
    return (uint32_t)r;
}

static uint32_t z_inflateend(qrx_mos_t *m)
{
    ZCALL(0, inflateEnd(h));
    WR32(g + 28, 0);
    zs_drop(m, g);
    return (uint32_t)r;
}

static uint32_t z_deflateinit2(qrx_mos_t *m)
{
    ZCALL(1, deflateInit2(h, (int)QRX_D(0), (int)QRX_D(1), (int)QRX_D(2), (int)QRX_D(3), (int)QRX_D(4)));
    return (uint32_t)r;
}

static uint32_t z_deflatesetdictionary(qrx_mos_t *m)
{
    ZCALL(0, deflateSetDictionary(h, QRX_A(1) ? m->mem + QRX_A(1) : Z_NULL, QRX_D(0)));
    return (uint32_t)r;
}

static uint32_t z_deflatecopy(qrx_mos_t *m)
{
    uint32_t src = QRX_A(1);
    z_stream *hs = zs_get(m, src, 0);
    ZCALL(1, hs ? deflateCopy(h, hs) : Z_STREAM_ERROR);
    return (uint32_t)r;
}

static uint32_t z_deflatereset(qrx_mos_t *m)
{
    ZCALL(0, deflateReset(h));
    return (uint32_t)r;
}

static uint32_t z_deflateparams(qrx_mos_t *m)
{
    ZCALL(0, deflateParams(h, (int)QRX_D(0), (int)QRX_D(1)));
    return (uint32_t)r;
}

static uint32_t z_inflateinit2(qrx_mos_t *m)
{
    ZCALL(1, inflateInit2(h, (int)QRX_D(0)));
    return (uint32_t)r;
}

static uint32_t z_inflatesetdictionary(qrx_mos_t *m)
{
    ZCALL(0, inflateSetDictionary(h, QRX_A(1) ? m->mem + QRX_A(1) : Z_NULL, QRX_D(0)));
    return (uint32_t)r;
}

static uint32_t z_inflatereset(qrx_mos_t *m)
{
    ZCALL(0, inflateReset(h));
    return (uint32_t)r;
}

static uint32_t z_inflatesync(qrx_mos_t *m)
{
    ZCALL(0, inflateSync(h));
    return (uint32_t)r;
}

/* Compress/Uncompress(dest A0, destLen A1, source A2, sourceLen D0) */
static uint32_t z_compress(qrx_mos_t *m)
{
    uLongf dl;
    int r;
    if (!QRX_A(1) || !qrx_mos_valid(m, QRX_A(1), 4))
        return (uint32_t)Z_STREAM_ERROR;
    dl = RD32(QRX_A(1));
    if (!qrx_mos_valid(m, QRX_A(0), (uint32_t)dl) || !qrx_mos_valid(m, QRX_A(2), QRX_D(0)))
        return (uint32_t)Z_STREAM_ERROR;
    r = compress(m->mem + QRX_A(0), &dl, m->mem + QRX_A(2), QRX_D(0));
    WR32(QRX_A(1), (uint32_t)dl);
    return (uint32_t)r;
}

static uint32_t z_uncompress(qrx_mos_t *m)
{
    uLongf dl;
    int r;
    if (!QRX_A(1) || !qrx_mos_valid(m, QRX_A(1), 4))
        return (uint32_t)Z_STREAM_ERROR;
    dl = RD32(QRX_A(1));
    if (!qrx_mos_valid(m, QRX_A(0), (uint32_t)dl) || !qrx_mos_valid(m, QRX_A(2), QRX_D(0)))
        return (uint32_t)Z_STREAM_ERROR;
    r = uncompress(m->mem + QRX_A(0), &dl, m->mem + QRX_A(2), QRX_D(0));
    WR32(QRX_A(1), (uint32_t)dl);
    return (uint32_t)r;
}

/* Adler32/CRC32(start D0, buf A0, len D1) */
static uint32_t z_adler32(qrx_mos_t *m)
{
    if (!QRX_A(0) || !qrx_mos_valid(m, QRX_A(0), QRX_D(1)))
        return (uint32_t)adler32(QRX_D(0), Z_NULL, 0);
    return (uint32_t)adler32(QRX_D(0), m->mem + QRX_A(0), QRX_D(1));
}

static uint32_t z_crc32(qrx_mos_t *m)
{
    if (!QRX_A(0) || !qrx_mos_valid(m, QRX_A(0), QRX_D(1)))
        return (uint32_t)crc32(QRX_D(0), Z_NULL, 0);
    return (uint32_t)crc32(QRX_D(0), m->mem + QRX_A(0), QRX_D(1));
}

static const qrx_mos_func_t z_funcs[] = {
    { -30, "ZlibVersion", z_version, 0 },
    { -36, "DeflateInit", z_deflateinit, 0 },
    { -42, "Deflate", z_deflate, 0 },
    { -48, "DeflateEnd", z_deflateend, 0 },
    { -54, "InflateInit", z_inflateinit, 0 },
    { -60, "Inflate", z_inflate, 0 },
    { -66, "InflateEnd", z_inflateend, 0 },
    { -72, "DeflateInit2", z_deflateinit2, 0 },
    { -78, "DeflateSetDictionary", z_deflatesetdictionary, 0 },
    { -84, "DeflateCopy", z_deflatecopy, 0 },
    { -90, "DeflateReset", z_deflatereset, 0 },
    { -96, "DeflateParams", z_deflateparams, 0 },
    { -102, "InflateInit2", z_inflateinit2, 0 },
    { -108, "InflateSetDictionary", z_inflatesetdictionary, 0 },
    { -114, "InflateReset", z_inflatereset, 0 },
    { -120, "Compress", z_compress, 0 },
    { -126, "Uncompress", z_uncompress, 0 },
    { -132, "Adler32", z_adler32, 0 },
    { -138, "CRC32", z_crc32, 0 },
    { -144, "InflateSync", z_inflatesync, 0 },
};

/* MorphOS' own z.library is also called straight through its vectors, SysV with no base
 * (Papio's Diapos opening .pptx): -30 zlibVersion(), -90 inflateInit2_(strm, windowBits, version, size),
 * -96 inflate(strm, flush), -102 inflateEnd(strm), -150 crc32(crc, buf, len). These vectors hold other functions for 68k
 * callers (DeflateReset, DeflateParams, InflateInit2), so they are a table of their own. */
#define ZCALL_SYSV(make, expr)                               \
    uint32_t g = QRX_R(3);                                   \
    z_stream *h = zs_get(m, g, make);                        \
    int r;                                                   \
    if (!h)                                                  \
        return (uint32_t)Z_STREAM_ERROR;                     \
    zs_in(m, g, h);                                          \
    r = (expr);                                              \
    zs_out(m, g, h)
static uint32_t zd_inflateinit2(qrx_mos_t *m)
{
    ZCALL_SYSV(1, inflateInit2(h, (int)QRX_R(4)));
    return (uint32_t)r;
}
static uint32_t zd_inflate(qrx_mos_t *m)
{
    ZCALL_SYSV(0, inflate(h, (int)QRX_R(4)));
    return (uint32_t)r;
}
static uint32_t zd_inflateend(qrx_mos_t *m)
{
    ZCALL_SYSV(0, inflateEnd(h));
    WR32(g + 28, 0);
    zs_drop(m, g);
    return (uint32_t)r;
}
/* -150 crc32(crc, buf, len): Pixelios checks its PNG chunks with it */
static uint32_t zd_crc32(qrx_mos_t *m)
{
    uint32_t a = QRX_R(4), n = QRX_R(5);
    if (!a || !qrx_mos_valid(m, a, n))
        return (uint32_t)crc32(QRX_R(3), Z_NULL, 0);
    return (uint32_t)crc32(QRX_R(3), m->mem + a, n);
}
static const qrx_mos_func_t z_direct[] = {
    { -30, "zlibVersion", z_version, 1 },   /* Python's zlib module (Medusa) */
    { -90, "inflateInit2_", zd_inflateinit2, 1 },
    { -96, "inflate", zd_inflate, 1 },
    { -102, "inflateEnd", zd_inflateend, 1 },
    { -150, "crc32", zd_crc32, 1 },
};

/* zstd.library (a placeholder): Python 3.14's _zstd module asks only for the version when it is
 * imported (Medusa): -30 ZSTD_versionNumber(), -36 ZSTD_versionString() */
static uint32_t zstd_vnum(qrx_mos_t *m) { (void)m; return 10507; }
static uint32_t zstd_vstr(qrx_mos_t *m)
{
    static uint32_t v;
    if (!v)
        v = qrx_mos_perm_str(m, "1.5.7");
    return v;
}
static const qrx_mos_func_t zstd_direct[] = {
    { -30, "ZSTD_versionNumber", zstd_vnum, 1 },
    { -36, "ZSTD_versionString", zstd_vstr, 1 },
};

/* a function for a direct SysV jump through a vector whose library function is a 68k one */
const qrx_mos_func_t *qrx_mos_direct_func(const char *lib, int32_t lvo)
{
    static const qrx_mos_func_t uptime = { -72, "GetUpTime", qrx_mos_t_getuptime, 0 };
    unsigned k;
    if (strcmp(lib, "timer.device") == 0 && lvo == -72)
        return &uptime;   /* MorphUAE */
    if (strcmp(lib, "zstd.library") == 0)
        for (k = 0; k < sizeof(zstd_direct) / sizeof(zstd_direct[0]); k++)
            if (zstd_direct[k].lvo == lvo)
                return &zstd_direct[k];
    if (strcmp(lib, "z.library") == 0)
        for (k = 0; k < sizeof(z_direct) / sizeof(z_direct[0]); k++)
            if (z_direct[k].lvo == lvo)
                return &z_direct[k];
    return NULL;
}

const qrx_mos_libdef_t qrx_mos_z_lib = {
    "z.library", 53, 1, 64, z_funcs, sizeof(z_funcs) / sizeof(z_funcs[0])
};
