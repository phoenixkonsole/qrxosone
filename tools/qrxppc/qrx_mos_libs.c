/*
 * QRXMorphOS: utility.library, intuition.library, graphics.library and
 * locale.library, plus the table of libraries a program can open.
 *
 * intuition, graphics and cybergraphics live in qrx_mos_gui.c.
 */
#include "qrx_mos.h"
#include <stdint.h>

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

/* V47 (AmigaOS 3.2) ----------------------------------------------------------------------------- */

/* VSNPrintf(buffer A0, bufsize D0, fmt A1, data A2): RawDoFmt's formats into a limited buffer, always
 * NUL-terminated; returns the size the whole output needs, NUL included */
struct vsn { qrx_mos_t *m; uint32_t buf, size, n; };

static void vsn_putc(void *ctx, char c)
{
    struct vsn *v = (struct vsn *)ctx;
    if (v->buf && v->n + 1u < v->size)
        qrx_mos_wr8(v->m, v->buf + v->n, (uint8_t)c);
    v->n++;
}

static uint32_t u_vsnprintf(qrx_mos_t *m)
{
    struct vsn v;
    v.m = m;
    v.buf = QRX_A(0);
    v.size = QRX_D(0);
    v.n = 0;
    qrx_mos_rawfmt(m, QRX_A(1), QRX_A(2), vsn_putc, &v);
    if (v.buf && v.size)
        qrx_mos_wr8(m, v.buf + (v.n < v.size ? v.n : v.size - 1u), 0);
    return v.n + 1u;
}

/* Strncpy / Strncat(dst A1, src A0, bufsize D0): the end (the NUL) of dst, or 0 if cut */
static uint32_t strn_to(qrx_mos_t *m, uint32_t dst, uint32_t at, uint32_t src, uint32_t size)
{
    uint32_t i = at;
    while (src) {
        uint8_t c = qrx_mos_rd8(m, src++);
        if (!c)
            break;
        if (i + 1u >= size) {
            qrx_mos_wr8(m, dst + i, 0);
            return 0;
        }
        qrx_mos_wr8(m, dst + i++, c);
    }
    qrx_mos_wr8(m, dst + i, 0);
    return dst + i;
}

static uint32_t u_strncpy(qrx_mos_t *m)
{
    if (!QRX_A(1) || !QRX_D(0))
        return 0;
    return strn_to(m, QRX_A(1), 0, QRX_A(0), QRX_D(0));
}

static uint32_t u_strncat(qrx_mos_t *m)
{
    uint32_t dst = QRX_A(1), size = QRX_D(0), n;
    if (!dst || !size)
        return 0;
    n = qrx_mos_strlen(m, dst);
    if (n + 1u > size)
        return 0;
    return strn_to(m, dst, n, QRX_A(0), size);
}

/* UDivMod64 / SDivMod64(hi D1, lo D0, divisor D2): quotient in D0, remainder in D1; on overflow
 * the registers stay as they are */
static uint32_t u_udivmod64(qrx_mos_t *m)
{
    uint64_t n = (uint64_t)QRX_D(1) << 32 | QRX_D(0), q;
    uint32_t d = QRX_D(2);
    if (!d || (q = n / d) > 0xFFFFFFFFu)
        return QRX_D(0);
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), (uint32_t)(n % d));
    return (uint32_t)q;
}

static uint32_t u_sdivmod64(qrx_mos_t *m)
{
    int64_t n = (int64_t)((uint64_t)QRX_D(1) << 32 | QRX_D(0)), q;
    int32_t d = (int32_t)QRX_D(2);
    if (!d || (d == -1 && n == INT64_MIN))
        return QRX_D(0);
    q = n / d;
    if (q > INT32_MAX || q < INT32_MIN)
        return QRX_D(0);
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), (uint32_t)(int32_t)(n % d));
    return (uint32_t)(int32_t)q;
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
    { -312, "VSNPrintf", u_vsnprintf, 0 },
    { -438, "Strncpy", u_strncpy, 0 },
    { -444, "Strncat", u_strncat, 0 },
    { -450, "SDivMod64", u_sdivmod64, 0 },
    { -456, "UDivMod64", u_udivmod64, 0 },
};

const qrx_mos_libdef_t qrx_mos_utility_lib = {
    "utility.library", 51, 10, 64, utility_funcs,
    sizeof(utility_funcs) / sizeof(utility_funcs[0])
};

static uint32_t i_nop(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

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

/* OpenLocale(name): one struct Locale (168 bytes) for everybody, English in ISO-8859-1; programs
 * read its number and date formats (AmiArcadia the group separator) */
static uint32_t l_openlocale(qrx_mos_t *m)
{
    static qrx_mos_t *owner;
    static uint32_t loc;
    static const struct { uint32_t off; const char *s; } strs[] = {
        { 0, "english" }, { 4, "english.language" }, { 8, "english" },
        { 72, "%A %e-%b-%Y %H:%M:%S" }, { 76, "%A %e-%b-%Y" }, { 80, "%H:%M:%S" },
        { 84, "%e-%b-%y %H:%M" }, { 88, "%e-%b-%y" }, { 92, "%H:%M" },
        { 96, "." }, { 100, "," }, { 104, "," }, { 108, "\003" }, { 112, "\003" },
        { 116, "." }, { 120, "," }, { 124, "," }, { 128, "\003" }, { 132, "\003" },
        { 140, "$" }, { 144, "c" }, { 148, "USD " }, { 152, "" }, { 160, "-" },
    };
    unsigned k;
    if (owner == m && loc)
        return loc;
    loc = qrx_mos_perm(m, 168, 4);
    if (!loc)
        return 0;
    owner = m;
    for (k = 0; k < sizeof(strs) / sizeof(strs[0]); k++)
        qrx_mos_wr32(m, loc + strs[k].off, qrx_mos_perm_str(m, strs[k].s));
    qrx_mos_wr32(m, loc + 52, 4);                      /* loc_CodeSet: ISO-8859-1 */
    qrx_mos_wr32(m, loc + 60, 44);                     /* loc_TelephoneCode */
    qrx_mos_wr8(m, loc + 69, 1);                       /* loc_CalendarType: Monday first */
    qrx_mos_wr8(m, loc + 136, 2);                      /* loc_MonFracDigits */
    qrx_mos_wr8(m, loc + 137, 2);
    qrx_mos_wr8(m, loc + 157, 1);                      /* loc_MonPositiveSignPos */
    qrx_mos_wr8(m, loc + 165, 1);
    return loc;
}

/* The character classes of the locale above (ISO-8859-1).  libnix builds its
 * ctype table from them once a program has a Locale: without them every class
 * was empty, and BlueFox' start-up parsing never found a digit or a space. */
#define LC_UPPER 1u
#define LC_LOWER 2u
#define LC_DIGIT 4u
#define LC_SPACE 8u
#define LC_PUNCT 16u
#define LC_CNTRL 32u
#define LC_XDIGIT 64u
#define LC_PRINT 128u

static unsigned l_class(uint32_t c)
{
    unsigned k = 0;
    c &= 0xFFu;
    if (c < 0x80u) {
        if (isupper((int)c)) k |= LC_UPPER;
        if (islower((int)c)) k |= LC_LOWER;
        if (isdigit((int)c)) k |= LC_DIGIT;
        if (isspace((int)c)) k |= LC_SPACE;
        if (ispunct((int)c)) k |= LC_PUNCT;
        if (iscntrl((int)c)) k |= LC_CNTRL;
        if (isxdigit((int)c)) k |= LC_XDIGIT;
        if (isprint((int)c)) k |= LC_PRINT;
        return k;
    }
    if (c < 0xA0u)
        return LC_CNTRL;
    k = LC_PRINT;
    if (c == 0xA0u)
        return k | LC_SPACE;
    if (c >= 0xC0u && c <= 0xDEu && c != 0xD7u)
        return k | LC_UPPER;
    if (c >= 0xDFu && c != 0xF7u)
        return k | LC_LOWER;
    return k | LC_PUNCT;            /* the signs between: currency, quotes, ... */
}

#define L_IS(name, test) \
    static uint32_t name(qrx_mos_t *m) { unsigned k = l_class(QRX_D(0)); return (test) ? 1u : 0u; }
L_IS(l_isalnum, k & (LC_UPPER | LC_LOWER | LC_DIGIT))
L_IS(l_isalpha, k & (LC_UPPER | LC_LOWER))
L_IS(l_iscntrl, k & LC_CNTRL)
L_IS(l_isdigit, k & LC_DIGIT)
L_IS(l_isgraph, (k & LC_PRINT) && !(k & LC_SPACE))
L_IS(l_islower, k & LC_LOWER)
L_IS(l_isprint, k & LC_PRINT)
L_IS(l_ispunct, k & LC_PUNCT)
L_IS(l_isspace, k & LC_SPACE)
L_IS(l_isupper, k & LC_UPPER)
L_IS(l_isxdigit, k & LC_XDIGIT)

static uint32_t l_lower(uint32_t c)
{
    c &= 0xFFu;
    return (l_class(c) & LC_UPPER) ? c + 0x20u : c;
}

static uint32_t l_upper(uint32_t c)
{
    c &= 0xFFu;
    return ((l_class(c) & LC_LOWER) && c != 0xDFu && c != 0xFFu) ? c - 0x20u : c;
}

static uint32_t l_convtolower(qrx_mos_t *m) { return l_lower(QRX_D(0)); }
static uint32_t l_convtoupper(qrx_mos_t *m) { return l_upper(QRX_D(0)); }

/* GetLocaleStr(locale, stringNum): the English strings of libraries/locale.h */
static uint32_t l_getlocalestr(qrx_mos_t *m)
{
    static const char *const str[] = {
        "", "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
        "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat",
        "January", "February", "March", "April", "May", "June", "July", "August",
        "September", "October", "November", "December",
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
        "Yes", "No", "AM", "PM", "\xAD", "-", "\"", "\"", "Yesterday", "Today", "Tomorrow", "Future",
    };
    static qrx_mos_t *owner;
    static uint32_t addr[sizeof(str) / sizeof(str[0])];
    uint32_t n = QRX_D(0);
    if (owner != m) {
        memset(addr, 0, sizeof(addr));
        owner = m;
    }
    if (!n || n >= sizeof(str) / sizeof(str[0]))
        return 0;
    if (!addr[n])
        addr[n] = qrx_mos_perm_str(m, str[n]);
    return addr[n];
}

/* StrnCmp(locale, s1 A1, s2 A2, len D0, type D1): -1/0/1; SC_ASCII 0 and
 * SC_COLLATE1 1 ignore case, SC_COLLATE2 2 does not */
static uint32_t l_strncmp(qrx_mos_t *m)
{
    uint32_t a = QRX_A(1), b = QRX_A(2), n = QRX_D(0), type = QRX_D(1), i;
    for (i = 0; n == 0xFFFFFFFFu || (int32_t)n < 0 || i < n; i++) {
        uint32_t x = qrx_mos_rd8(m, a + i), y = qrx_mos_rd8(m, b + i);
        if (type != 2) {
            x = l_upper(x);
            y = l_upper(y);
        }
        if (x != y)
            return x < y ? (uint32_t)-1 : 1u;
        if (!x)
            break;
    }
    return 0;
}

/* StrConvert(locale, string A1, buffer A2, size D0, type D1): a copy (the
 * sorting key of this locale is the string itself), the length */
static uint32_t l_strconvert(qrx_mos_t *m)
{
    uint32_t s = QRX_A(1), d = QRX_A(2), size = QRX_D(0), i = 0;
    if (!size)
        return 0;
    while (i + 1 < size) {
        uint8_t c = qrx_mos_rd8(m, s + i);
        if (!c)
            break;
        qrx_mos_wr8(m, d + i, c);
        i++;
    }
    qrx_mos_wr8(m, d + i, 0);
    return i;
}

/* FormatDate(locale A0, template A1, DateStamp A2, putCharFunc A3): the locale.library codes
 * (%a %A %b %B %c %C %d %D %e %h %H %I %j %m %M %n %p %q %Q %r %R %S %t %T %U %w %W %x %X %y %Y %%)
 * through strftime in English; each character, then the final NUL, goes to the guest hook
 * (A0 hook, A2 locale, A1 character) */
static uint32_t l_formatdate(qrx_mos_t *m)
{
    char fmt[256], out[512];
    uint32_t ds = QRX_A(2), hook = QRX_A(3), loc = QRX_A(0);
    struct tm tm;
    time_t t;
    size_t i, o = 0;
    if (!QRX_A(1) || !ds || !hook)
        return 0;
    qrx_mos_str(m, QRX_A(1), fmt, sizeof(fmt));
    t = (time_t)252460800 + (time_t)qrx_mos_rd32(m, ds) * 86400 + (time_t)qrx_mos_rd32(m, ds + 4) * 60 +
        (time_t)(qrx_mos_rd32(m, ds + 8) / 50);   /* 1978-01-01 */
    gmtime_r(&t, &tm);
    for (i = 0; fmt[i] && o + 64 < sizeof(out); i++) {
        char f[4] = "%", c = fmt[i + 1];
        if (fmt[i] != '%' || !c) {
            out[o++] = fmt[i];
            continue;
        }
        i++;
        switch (c) {    /* the Amiga's own codes; the rest mean the same in strftime */
        case 'q': o += (size_t)snprintf(out + o, sizeof(out) - o, "%d", tm.tm_hour); continue;
        case 'Q': o += (size_t)snprintf(out + o, sizeof(out) - o, "%d", tm.tm_hour % 12 ? tm.tm_hour % 12 : 12); continue;
        case 'C': f[1] = 'c'; break;
        default: f[1] = c; break;
        }
        o += strftime(out + o, sizeof(out) - o, f, &tm);
    }
    for (i = 0; i < o; i++)
        qrx_mos_call_hook(m, hook, loc, (uint8_t)out[i]);
    qrx_mos_call_hook(m, hook, loc, 0);
    return 0;
}

static const qrx_mos_func_t locale_funcs[] = {
    { -36, "CloseCatalog", i_nop, 0 },
    { -42, "CloseLocale", i_nop, 0 },
    { -48, "ConvToLower", l_convtolower, 0 },
    { -54, "ConvToUpper", l_convtoupper, 0 },
    { -60, "FormatDate", l_formatdate, 0 },
    { -72, "GetCatalogStr", l_getcatalogstr, 0 },
    { -78, "GetLocaleStr", l_getlocalestr, 0 },
    { -84, "IsAlNum", l_isalnum, 0 },
    { -90, "IsAlpha", l_isalpha, 0 },
    { -96, "IsCntrl", l_iscntrl, 0 },
    { -102, "IsDigit", l_isdigit, 0 },
    { -108, "IsGraph", l_isgraph, 0 },
    { -114, "IsLower", l_islower, 0 },
    { -120, "IsPrint", l_isprint, 0 },
    { -126, "IsPunct", l_ispunct, 0 },
    { -132, "IsSpace", l_isspace, 0 },
    { -138, "IsUpper", l_isupper, 0 },
    { -144, "IsXDigit", l_isxdigit, 0 },
    { -150, "OpenCatalogA", l_opencatalog, 0 },
    { -156, "OpenLocale", l_openlocale, 0 },
    { -174, "StrConvert", l_strconvert, 0 },
    { -180, "StrnCmp", l_strncmp, 0 },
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
    &qrx_mos_cybergraphics_lib,
    &qrx_mos_gadtools_lib,
    &qrx_mos_diskfont_lib,
    &qrx_mos_icon_lib,
    &qrx_mos_iffparse_lib,
    &qrx_mos_workbench_lib,
    &qrx_mos_asl_lib,
    &qrx_mos_keymap_lib,
    &qrx_mos_clipboard_lib,
    &qrx_mos_usergroup_lib,
    &qrx_mos_tinygl_lib,
    &qrx_mos_powersdl_lib,
    &qrx_mos_powersdl_mixer_lib,
    &qrx_mos_powersdl_image_lib,
    &qrx_mos_powersdl_ttf_lib,
    &qrx_mos_sdl2_lib,
    &qrx_mos_sdl2_image_lib,
    &qrx_mos_sdl2_mixer_lib,
    &qrx_mos_sdl2_ttf_lib,
    &qrx_mos_ixemul_lib,
    &qrx_mos_xadmaster_lib,
    &qrx_mos_objdata_lib,
    &qrx_mos_datatypes_lib,
    &qrx_mos_openssl4_lib,
    &qrx_mos_openssl3_lib,
    &qrx_mos_multimedia_lib,
    &qrx_mos_reggae_audio_output_lib,
    &qrx_mos_reggae_memory_stream_lib,
    &qrx_mos_reggae_file_stream_lib,
    &qrx_mos_reggae_rawaudio_lib,
    &qrx_mos_jfif_lib,
    &qrx_mos_png_lib,
    &qrx_mos_vorbisfile_lib,
    &qrx_mos_fluidsynth_lib,
    &qrx_mos_ttengine_lib,
    &qrx_mos_z_lib,
    &qrx_mos_screennotify_lib,
    &qrx_mos_random_lib,
    &qrx_mos_openurl_lib,
    &qrx_mos_charsets_lib,
    &qrx_mos_layers_lib,
    &qrx_mos_amigaguide_lib,
    &qrx_mos_mathieeedoubbas_lib,
    &qrx_mos_mathieeedoubtrans_lib,
    &qrx_mos_mathieeesingbas_lib,
    &qrx_mos_mathieeesingtrans_lib,
    &qrx_mos_mathffp_lib,
    &qrx_mos_mathtrans_lib,
    &qrx_mos_reqtools_lib,
    &qrx_mos_bsdsocket_lib,
#ifdef __AROS__
    &qrx_mos_muimaster_lib,   /* Zune: only in QRX OS One */
#endif
    &qrx_mos_timer_dev,
    &qrx_mos_input_hle,
    &qrx_mos_ahi_dev,
    &qrx_mos_rexxsyslib_lib,    /* qrx_mos_os3libs.c */
    &qrx_mos_ciaa_res,          /* qrx_mos_os3libs.c */
    &qrx_mos_ciab_res,
    &qrx_mos_maggie_lib,        /* qrx_os3_maggie.c */
    &qrx_mos_commodities_lib,
    &qrx_mos_lowlevel_lib,
    &qrx_mos_nonvolatile_lib,
    &qrx_mos_version_lib,
    &qrx_mos_expansion_lib,
    &qrx_mos_console_dev,
};

const qrx_mos_libdef_t *qrx_mos_extra_libraries[QRX_MOS_MAX_EXTRA];
uint32_t qrx_mos_nextra;

const uint32_t qrx_mos_nlibraries =
    sizeof(qrx_mos_libraries) / sizeof(qrx_mos_libraries[0]);
