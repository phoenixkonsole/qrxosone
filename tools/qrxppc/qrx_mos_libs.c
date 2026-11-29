/*
 * QRXMorphOS: utility.library, intuition.library, graphics.library and
 * locale.library, plus the table of libraries a program can open.
 *
 * The intuition layer has no windows yet: requesters are written to the
 * console (stderr), and window/screen calls fail cleanly so programs take
 * their "cannot open window" path instead of crashing.
 */
#include "qrx_mos.h"

#include <ctype.h>
#include <string.h>
#include <time.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define MEMF_CLEAR (1u << 16)

#define TAG_DONE 0u
#define TAG_IGNORE 1u
#define TAG_MORE 2u
#define TAG_SKIP 3u

/* ---------------------------------------------------------------- tags */

static uint32_t next_tag(qrx_mos_t *m, uint32_t *pp)
{
    uint32_t t = *pp;
    for (;;) {
        uint32_t tag;
        if (!t)
            return 0;
        tag = RD32(t);
        switch (tag) {
        case TAG_DONE:
            *pp = 0;
            return 0;
        case TAG_IGNORE:
            t += 8;
            continue;
        case TAG_MORE:
            t = RD32(t + 4);
            continue;
        case TAG_SKIP:
            t += 8 * (RD32(t + 4) + 1);
            continue;
        default:
            *pp = t + 8;
            return t;
        }
    }
}

static uint32_t find_tag(qrx_mos_t *m, uint32_t tag, uint32_t list)
{
    uint32_t it;
    while ((it = next_tag(m, &list)) != 0) {
        if (RD32(it) == tag)
            return it;
    }
    return 0;
}

static uint32_t u_findtagitem(qrx_mos_t *m)
{
    return find_tag(m, QRX_D(0), QRX_A(0));
}

static uint32_t u_gettagdata(qrx_mos_t *m)
{
    uint32_t it = find_tag(m, QRX_D(0), QRX_A(0));
    return it ? RD32(it + 4) : QRX_D(1);
}

static uint32_t u_nexttagitem(qrx_mos_t *m)
{
    uint32_t pp = QRX_A(0), t = RD32(pp), r;
    r = next_tag(m, &t);
    WR32(pp, t);
    return r;
}

static uint32_t u_packbooltags(qrx_mos_t *m)
{
    uint32_t flags = QRX_D(0), list = QRX_A(0), map = QRX_A(1), it;
    while ((it = next_tag(m, &list)) != 0) {
        uint32_t mp = map, tag = RD32(it);
        while (RD32(mp)) {
            if (RD32(mp) == tag) {
                if (RD32(it + 4))
                    flags |= RD32(mp + 4);
                else
                    flags &= ~RD32(mp + 4);
            }
            mp += 8;
        }
    }
    return flags;
}

static uint32_t u_allocatetagitems(qrx_mos_t *m)
{
    return qrx_mos_alloc(m, QRX_D(0) * 8u + 8u, MEMF_CLEAR);
}

static uint32_t u_clonetagitems(qrx_mos_t *m)
{
    uint32_t list = QRX_A(0), it, n = 0, out, o;
    uint32_t walk = list;
    while (next_tag(m, &walk))
        n++;
    out = qrx_mos_alloc(m, n * 8u + 8u, MEMF_CLEAR);
    if (!out)
        return 0;
    o = out;
    while ((it = next_tag(m, &list)) != 0) {
        WR32(o, RD32(it));
        WR32(o + 4, RD32(it + 4));
        o += 8;
    }
    return out;
}

static uint32_t u_freetagitems(qrx_mos_t *m)
{
    qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static uint32_t u_taginarray(qrx_mos_t *m)
{
    uint32_t a = QRX_A(0), v;
    while ((v = RD32(a)) != TAG_DONE) {
        if (v == QRX_D(0))
            return 1;
        a += 4;
    }
    return 0;
}

static uint32_t u_filtertagitems(qrx_mos_t *m)
{
    uint32_t list = QRX_A(0), arr = QRX_A(1), logic = QRX_D(0), it, n = 0;
    while ((it = next_tag(m, &list)) != 0) {
        uint32_t a = arr, v, in = 0;
        while ((v = RD32(a)) != TAG_DONE) {
            if (v == RD32(it)) {
                in = 1;
                break;
            }
            a += 4;
        }
        if ((logic == 0) == (in != 0))     /* TAGFILTER_AND = 0 keeps listed */
            n++;
        else
            WR32(it, TAG_IGNORE);
    }
    return n;
}

static uint32_t u_callhookpkt(qrx_mos_t *m)
{
    return qrx_mos_call_hook(m, QRX_A(0), QRX_A(2), QRX_A(1));
}

/* ClockData: sec 0, min 2, hour 4, mday 6, month 8, year 10, wday 12 */
static uint32_t u_amiga2date(qrx_mos_t *m)
{
    time_t t = (time_t)QRX_D(0) + 252460800L;
    struct tm tm;
    uint32_t cd = QRX_A(0);
    gmtime_r(&t, &tm);
    qrx_mos_wr16(m, cd + 0, (uint16_t)tm.tm_sec);
    qrx_mos_wr16(m, cd + 2, (uint16_t)tm.tm_min);
    qrx_mos_wr16(m, cd + 4, (uint16_t)tm.tm_hour);
    qrx_mos_wr16(m, cd + 6, (uint16_t)tm.tm_mday);
    qrx_mos_wr16(m, cd + 8, (uint16_t)(tm.tm_mon + 1));
    qrx_mos_wr16(m, cd + 10, (uint16_t)(tm.tm_year + 1900));
    qrx_mos_wr16(m, cd + 12, (uint16_t)tm.tm_wday);
    return 0;
}

static long days_from_civil(long y, unsigned mo, unsigned d)
{
    long era;
    unsigned yoe, doy, doe;
    y -= mo <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}

static uint32_t u_date2amiga(qrx_mos_t *m)
{
    uint32_t cd = QRX_A(0);
    long days = days_from_civil(qrx_mos_rd16(m, cd + 10), qrx_mos_rd16(m, cd + 8),
                                qrx_mos_rd16(m, cd + 6));
    long s = days * 86400L + qrx_mos_rd16(m, cd + 4) * 3600L +
             qrx_mos_rd16(m, cd + 2) * 60L + qrx_mos_rd16(m, cd);
    return (uint32_t)(s - 252460800L);
}

static uint32_t u_checkdate(qrx_mos_t *m)
{
    uint32_t cd = QRX_A(0);
    unsigned mo = qrx_mos_rd16(m, cd + 8), d = qrx_mos_rd16(m, cd + 6);
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || qrx_mos_rd16(m, cd + 4) > 23 ||
        qrx_mos_rd16(m, cd + 2) > 59 || qrx_mos_rd16(m, cd) > 59)
        return 0;
    return u_date2amiga(m);
}

static uint32_t u_smult32(qrx_mos_t *m)
{
    return (uint32_t)((int32_t)QRX_D(0) * (int32_t)QRX_D(1));
}

static uint32_t u_umult32(qrx_mos_t *m)
{
    return QRX_D(0) * QRX_D(1);
}

static uint32_t u_sdivmod32(qrx_mos_t *m)
{
    int32_t a = (int32_t)QRX_D(0), b = (int32_t)QRX_D(1);
    if (b == 0)
        return 0;
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), (uint32_t)(a % b));
    return (uint32_t)(a / b);
}

static uint32_t u_udivmod32(qrx_mos_t *m)
{
    uint32_t a = QRX_D(0), b = QRX_D(1);
    if (b == 0)
        return 0;
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), a % b);
    return a / b;
}

static uint32_t u_smult64(qrx_mos_t *m)
{
    int64_t r = (int64_t)(int32_t)QRX_D(0) * (int32_t)QRX_D(1);
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), (uint32_t)((uint64_t)r >> 32));
    return (uint32_t)r;
}

static uint32_t u_umult64(qrx_mos_t *m)
{
    uint64_t r = (uint64_t)QRX_D(0) * QRX_D(1);
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), (uint32_t)(r >> 32));
    return (uint32_t)r;
}

static int stricmp_n(qrx_mos_t *m, uint32_t a, uint32_t b, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        int x = tolower(qrx_mos_rd8(m, a + i)), y = tolower(qrx_mos_rd8(m, b + i));
        if (x != y)
            return x < y ? -1 : 1;
        if (!x)
            return 0;
    }
    return 0;
}

static uint32_t u_stricmp(qrx_mos_t *m)
{
    return (uint32_t)stricmp_n(m, QRX_A(0), QRX_A(1), 0xFFFFFFFFu);
}

static uint32_t u_strnicmp(qrx_mos_t *m)
{
    return (uint32_t)stricmp_n(m, QRX_A(0), QRX_A(1), QRX_D(0));
}

static uint32_t u_toupper(qrx_mos_t *m)
{
    return (uint32_t)toupper((int)(QRX_D(0) & 0xFF));
}

static uint32_t u_tolower(qrx_mos_t *m)
{
    return (uint32_t)tolower((int)(QRX_D(0) & 0xFF));
}

static uint32_t u_getuniqueid(qrx_mos_t *m)
{
    static uint32_t id = 0x1000;
    (void)m;
    return id++;
}

static const qrx_mos_func_t utility_funcs[] = {
    { -30, "FindTagItem", u_findtagitem, 0 },
    { -36, "GetTagData", u_gettagdata, 0 },
    { -42, "PackBoolTags", u_packbooltags, 0 },
    { -48, "NextTagItem", u_nexttagitem, 0 },
    { -66, "AllocateTagItems", u_allocatetagitems, 0 },
    { -72, "CloneTagItems", u_clonetagitems, 0 },
    { -78, "FreeTagItems", u_freetagitems, 0 },
    { -90, "TagInArray", u_taginarray, 0 },
    { -96, "FilterTagItems", u_filtertagitems, 0 },
    { -102, "CallHookPkt", u_callhookpkt, 0 },
    { -120, "Amiga2Date", u_amiga2date, 0 },
    { -126, "Date2Amiga", u_date2amiga, 0 },
    { -132, "CheckDate", u_checkdate, 0 },
    { -138, "SMult32", u_smult32, 0 },
    { -144, "UMult32", u_umult32, 0 },
    { -150, "SDivMod32", u_sdivmod32, 0 },
    { -156, "UDivMod32", u_udivmod32, 0 },
    { -162, "Stricmp", u_stricmp, 0 },
    { -168, "Strnicmp", u_strnicmp, 0 },
    { -174, "ToUpper", u_toupper, 0 },
    { -180, "ToLower", u_tolower, 0 },
    { -198, "SMult64", u_smult64, 0 },
    { -204, "UMult64", u_umult64, 0 },
    { -270, "GetUniqueID", u_getuniqueid, 0 },
};

const qrx_mos_libdef_t qrx_mos_utility_lib = {
    "utility.library", 51, 10, 64, utility_funcs,
    sizeof(utility_funcs) / sizeof(utility_funcs[0])
};

/* ----------------------------------------------------------- intuition */

struct con_out {
    FILE *fp;
};

static void con_putc(void *ctx, char c)
{
    fputc(c, ((struct con_out *)ctx)->fp);
}

/* EasyStruct: es_StructSize 0, es_Flags 4, es_Title 8, es_TextFormat 12,
 * es_GadgetFormat 16.  The argument stream feeds both format strings. */
static uint32_t i_easyrequestargs(qrx_mos_t *m)
{
    uint32_t es = QRX_A(1), args = QRX_A(3);
    char title[128];
    struct con_out o;
    uint32_t gadgets = 1, g;
    char c;

    o.fp = stderr;
    qrx_mos_str(m, RD32(es + 8), title, sizeof(title));
    fprintf(stderr, "\n[%s]\n", title[0] ? title : "Request");
    args = qrx_mos_rawfmt(m, RD32(es + 12), args, con_putc, &o);
    fputs("\n[ ", stderr);
    qrx_mos_rawfmt(m, RD32(es + 16), args, con_putc, &o);
    fputs(" ]\n", stderr);
    fflush(stderr);
    for (g = RD32(es + 16); g && (c = (char)qrx_mos_rd8(m, g)) != 0; g++)
        if (c == '|')
            gadgets++;
    /* No user to ask: choose the rightmost gadget (0, "cancel"). */
    (void)gadgets;
    return 0;
}

static uint32_t i_fail(qrx_mos_t *m)
{
    if (m->trace)
        qrx_mos_log(m, "intuition: no display in this QRXMorphOS build");
    return 0;
}

static uint32_t i_openwindowtaglist(qrx_mos_t *m)
{
    uint32_t tags = QRX_A(1), it;
    char title[128] = "";
    if ((it = find_tag(m, 0x8000006Eu, tags)) != 0) /* WA_Title */
        qrx_mos_str(m, RD32(it + 4), title, sizeof(title));
    qrx_mos_log(m, "OpenWindowTagList(\"%s\"): no display in this QRXMorphOS build",
                title);
    return 0;
}

static uint32_t i_nop(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t i_displaybeep(qrx_mos_t *m)
{
    (void)m;
    fputc('\a', stderr);
    return 0;
}

static const qrx_mos_func_t intuition_funcs[] = {
    { -72, "CloseWindow", i_nop, 0 },
    { -66, "CloseScreen", i_nop, 0 },
    { -96, "DisplayBeep", i_displaybeep, 0 },
    { -198, "OpenScreen", i_fail, 0 },
    { -204, "OpenWindow", i_fail, 0 },
    { -510, "LockPubScreen", i_fail, 0 },
    { -516, "UnlockPubScreen", i_nop, 0 },
    { -588, "EasyRequestArgs", i_easyrequestargs, 0 },
    { -606, "OpenWindowTagList", i_openwindowtaglist, 0 },
    { -612, "OpenScreenTagList", i_fail, 0 },
};

const qrx_mos_libdef_t qrx_mos_intuition_lib = {
    "intuition.library", 51, 30, 128, intuition_funcs,
    sizeof(intuition_funcs) / sizeof(intuition_funcs[0])
};

const qrx_mos_libdef_t qrx_mos_graphics_lib = {
    "graphics.library", 51, 30, 256, NULL, 0
};

/* -------------------------------------------------------------- locale */

static uint32_t l_opencatalog(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t l_getcatalogstr(qrx_mos_t *m)
{
    return QRX_A(1);
}

static uint32_t l_openlocale(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static const qrx_mos_func_t locale_funcs[] = {
    { -36, "CloseCatalog", i_nop, 0 },
    { -42, "CloseLocale", i_nop, 0 },
    { -72, "GetCatalogStr", l_getcatalogstr, 0 },
    { -150, "OpenCatalogA", l_opencatalog, 0 },
    { -156, "OpenLocale", l_openlocale, 0 },
};

const qrx_mos_libdef_t qrx_mos_locale_lib = {
    "locale.library", 51, 10, 64, locale_funcs,
    sizeof(locale_funcs) / sizeof(locale_funcs[0])
};

/* exec.library must be first: its base becomes SysBase. */
const qrx_mos_libdef_t *const qrx_mos_libraries[] = {
    &qrx_mos_exec_lib,
    &qrx_mos_dos_lib,
    &qrx_mos_utility_lib,
    &qrx_mos_intuition_lib,
    &qrx_mos_graphics_lib,
    &qrx_mos_locale_lib,
    &qrx_mos_timer_dev,
};

const uint32_t qrx_mos_nlibraries =
    sizeof(qrx_mos_libraries) / sizeof(qrx_mos_libraries[0]);
