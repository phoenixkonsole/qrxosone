/* QRXDarwin: Foundation's services natively on the host: process information, bundles, user defaults,
 * notifications, the file manager, threads and locks, the run loop with its timers, dates, exceptions
 * and errors, URLs, key-value coding, NSInvocation, and the C functions of Foundation (NSLog,
 * NSSearchPathForDirectoriesInDomains, NSStringFromClass, the geometry functions, ...).
 * The value classes (strings, collections, numbers, data) are in qd_foundation.c. See docs/QRXDARWIN.md. */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))
#define SELF A(0)
#define ARG(i) A(2 + (i))
#define SEL_IS(s) (!strcmp(qd_str(q, A(1)), s))

static uint32_t ar(qd_t *q, uint32_t o) { return qd_objc_autorelease(q, o); }
static uint32_t retain(qd_t *q, uint32_t o) { return o ? qd_objc_retain(q, o) : 0; }
static void release(qd_t *q, uint32_t o) { if (o) qd_objc_release(q, o); }
static uint32_t C(qd_t *q, const char *n) { uint32_t c = qd_objc_class(q, n); return c ? c : qd_objc_native_class(q, n); }
static const char *S(qd_t *q, uint32_t o) { const char *s = qd_ns_cstr(q, o); return s ? s : ""; }
static uint32_t str(qd_t *q, const char *s) { return qd_ns_string(q, s); }
static uint32_t obj_new(qd_t *q, const char *cls, uint32_t extra) { return qd_objc_alloc(q, C(q, cls), extra); }
static void self_ret(qd_t *q) { RET(SELF); }
static void nil_ret(qd_t *q) { RET(0); }
static void yes_ret(qd_t *q) { RET(1); }
static void noop(qd_t *q) { (void)q; }

static double now_ref(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec - 978307200.0 + tv.tv_usec / 1e6;
}
static double dget(qd_t *q, uint32_t a) { uint64_t b = (uint64_t)qd_r32(q, a) << 32 | qd_r32(q, a + 4); double d; memcpy(&d, &b, 8); return d; }
static void dput(qd_t *q, uint32_t a, double d) { uint64_t b; memcpy(&b, &d, 8); qd_w32(q, a, (uint32_t)(b >> 32)); qd_w32(q, a + 4, (uint32_t)b); }

/* the Mac home folder: QRX_DARWIN_HOME/Users/<user> (like the File Manager, qd_carbon.c) */
static int mkdirs(const char *path);
static const char *home(void)
{
    static char h[4096];
    if (!h[0]) {
        const char *r = getenv("QRX_DARWIN_HOME"), *u = getenv("USER");
        if (r) snprintf(h, sizeof h, "%s/Users/%s", r, u ? u : "qrx");
        else snprintf(h, sizeof h, "%s/.qrx-darwin/Users/%s", getenv("HOME") ? getenv("HOME") : "/tmp", u ? u : "qrx");
        /* the folders every Mac OS X home has: programs create theirs inside without making these */
        for (const char **d = (const char *[]){ "Library/Preferences", "Library/Caches", "Library/Application Support",
                                                "Library/Cookies", "Documents", "Desktop", "Downloads", "Movies",
                                                "Music", "Pictures", "Public", NULL }; *d; d++) {
            char b[4096];
            snprintf(b, sizeof b, "%s/%s", h, *d);
            mkdirs(b);
        }
    }
    return h;
}
const char *qd_ns_home(void) { return home(); }
static const char *home_root(void)
{
    static char h[4096];
    if (!h[0]) {
        const char *r = getenv("QRX_DARWIN_HOME");
        if (r) snprintf(h, sizeof h, "%s", r);
        else snprintf(h, sizeof h, "%s/.qrx-darwin", getenv("HOME") ? getenv("HOME") : "/tmp");
    }
    return h;
}
static int mkdirs(const char *path)
{
    char t[4096];
    snprintf(t, sizeof t, "%s", path);
    for (char *p = t + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(t, 0755); *p = '/'; }
    return mkdir(t, 0755) == 0 || errno == EEXIST;
}
static const char *hp(qd_t *q, uint32_t s, char *b, size_t n)
{
    const char *m = qd_ns_cstr(q, s);
    if (!m && s) m = qd_cf_url_path(q, s);
    return qd_host_path(q, m ? m : "", b, n);
}

/* ---- NSDate: isa, the time (double, seconds since 2001) ---- */
static uint32_t date_new(qd_t *q, double t) { uint32_t o = obj_new(q, "NSDate", 8); dput(q, o + 4, t); return o; }
static double date_t(qd_t *q, uint32_t o) { return o ? dget(q, o + 4) : 0; }
uint32_t qd_ns_date(qd_t *q, double t) { return date_new(q, t); }
double qd_ns_date_value(qd_t *q, uint32_t o) { return date_t(q, o); }
static void datec_alloc(qd_t *q) { RET(qd_objc_alloc(q, SELF, 8)); }
/* class constructors make the receiver's class, so +[NSCalendarDate date...] gives an NSCalendarDate */
static uint32_t date_of(qd_t *q, uint32_t cls, double t) { uint32_t o = qd_objc_alloc(q, cls, 8); dput(q, o + 4, t); return o; }
static void datec_date(qd_t *q) { RET(ar(q, date_of(q, SELF, now_ref()))); }
static void datec_sinceNow(qd_t *q) { RET(ar(q, date_of(q, SELF, now_ref() + qd_farg(q, 0)))); }
static void datec_sinceRef(qd_t *q) { RET(ar(q, date_of(q, SELF, qd_farg(q, 0)))); }
static void datec_since1970(qd_t *q) { RET(ar(q, date_of(q, SELF, qd_farg(q, 0) - 978307200.0))); }
static void datec_distantFuture(qd_t *q) { static uint32_t d; if (!d) d = retain(q, date_new(q, 63113904000.0)); RET(d); }
static void datec_distantPast(qd_t *q) { static uint32_t d; if (!d) d = retain(q, date_new(q, -63114076800.0)); RET(d); }
static void datec_refNow(qd_t *q) { qd_fret(q, now_ref()); }
static void datei_init(qd_t *q) { dput(q, SELF + 4, now_ref()); RET(SELF); }
static void datei_sinceRef(qd_t *q) { dput(q, SELF + 4, qd_farg(q, 0)); RET(SELF); }
static void datei_sinceNow(qd_t *q) { dput(q, SELF + 4, now_ref() + qd_farg(q, 0)); RET(SELF); }
static void datei_since1970(qd_t *q) { dput(q, SELF + 4, qd_farg(q, 0) - 978307200.0); RET(SELF); }
static void date_ref(qd_t *q) { qd_fret(q, date_t(q, SELF)); }
static void date_sinceNow(qd_t *q) { qd_fret(q, date_t(q, SELF) - now_ref()); }
static void date_since1970(qd_t *q) { qd_fret(q, date_t(q, SELF) + 978307200.0); }
static void date_sinceDate(qd_t *q) { qd_fret(q, date_t(q, SELF) - date_t(q, ARG(0))); }
static void date_adding(qd_t *q) { RET(ar(q, date_of(q, qd_r32(q, SELF), date_t(q, SELF) + qd_farg(q, 0)))); }
static void date_compare(qd_t *q) { double a = date_t(q, SELF), b = date_t(q, ARG(0)); RET(a < b ? (uint32_t)-1 : a > b); }
static void date_earlier(qd_t *q) { RET(date_t(q, SELF) <= date_t(q, ARG(0)) ? SELF : ARG(0)); }
static void date_later(qd_t *q) { RET(date_t(q, SELF) >= date_t(q, ARG(0)) ? SELF : ARG(0)); }
static void date_isEqual(qd_t *q) { RET(ARG(0) && qd_objc_is_kind(q, ARG(0), C(q, "NSDate")) && date_t(q, SELF) == date_t(q, ARG(0))); }
static void date_description(qd_t *q)
{
    time_t t = (time_t)(date_t(q, SELF) + 978307200.0);
    struct tm tm;
    char b[64];
    localtime_r(&t, &tm);
    strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S %z", &tm);
    RET(str(q, b));
}
static void date_copy(qd_t *q) { RET(retain(q, SELF)); }
static void date_hash(qd_t *q) { RET((uint32_t)(int64_t)date_t(q, SELF)); }
static void date_withCalendarFormat(qd_t *q);
static const qd_objc_method_t m_NSDate[] = {
    { "+alloc", datec_alloc }, { "+allocWithZone:", datec_alloc }, { "+date", datec_date },
    { "+dateWithTimeIntervalSinceNow:", datec_sinceNow }, { "+dateWithTimeIntervalSinceReferenceDate:", datec_sinceRef },
    { "+dateWithTimeIntervalSince1970:", datec_since1970 }, { "+distantFuture", datec_distantFuture },
    { "+distantPast", datec_distantPast }, { "+timeIntervalSinceReferenceDate", datec_refNow },
    { "-init", datei_init }, { "-initWithTimeIntervalSinceReferenceDate:", datei_sinceRef },
    { "-initWithTimeIntervalSinceNow:", datei_sinceNow }, { "-initWithTimeIntervalSince1970:", datei_since1970 },
    { "-timeIntervalSinceReferenceDate", date_ref }, { "-timeIntervalSinceNow", date_sinceNow },
    { "-timeIntervalSince1970", date_since1970 }, { "-timeIntervalSinceDate:", date_sinceDate },
    { "-addTimeInterval:", date_adding }, { "-dateByAddingTimeInterval:", date_adding },
    { "-compare:", date_compare }, { "-earlierDate:", date_earlier }, { "-laterDate:", date_later },
    { "-isEqual:", date_isEqual }, { "-isEqualToDate:", date_isEqual }, { "-hash", date_hash },
    { "-description", date_description }, { "-copyWithZone:", date_copy },
    { "-dateWithCalendarFormat:timeZone:", date_withCalendarFormat }, { NULL }
};

/* ---- NSCalendarDate: an NSDate shown in the local time zone ---- */
static void cal_tm(qd_t *q, uint32_t o, struct tm *tm)
{
    time_t t = (time_t)floor(date_t(q, o) + 978307200.0);
    localtime_r(&t, tm);
}
static double cal_make(int y, int mo, int d, int h, int mi, double sec)
{
    struct tm tm = { 0 };
    tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d; tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = 0; tm.tm_isdst = -1;
    return (double)mktime(&tm) - 978307200.0 + sec;
}
static void cal_year(qd_t *q) { struct tm tm; cal_tm(q, SELF, &tm); RET((uint32_t)(tm.tm_year + 1900)); }
static void cal_month(qd_t *q) { struct tm tm; cal_tm(q, SELF, &tm); RET((uint32_t)(tm.tm_mon + 1)); }
static void cal_day(qd_t *q) { struct tm tm; cal_tm(q, SELF, &tm); RET((uint32_t)tm.tm_mday); }
static void cal_hour(qd_t *q) { struct tm tm; cal_tm(q, SELF, &tm); RET((uint32_t)tm.tm_hour); }
static void cal_minute(qd_t *q) { struct tm tm; cal_tm(q, SELF, &tm); RET((uint32_t)tm.tm_min); }
static void cal_second(qd_t *q) { struct tm tm; cal_tm(q, SELF, &tm); RET((uint32_t)tm.tm_sec); }
static void cal_weekday(qd_t *q) { struct tm tm; cal_tm(q, SELF, &tm); RET((uint32_t)tm.tm_wday); }
static void cal_yday(qd_t *q) { struct tm tm; cal_tm(q, SELF, &tm); RET((uint32_t)(tm.tm_yday + 1)); }
static void cal_era_day(qd_t *q)
{
    struct tm tm;
    cal_tm(q, SELF, &tm);
    /* days since 1 Jan 1 (proleptic Gregorian), counting from 1 */
    long y = tm.tm_year + 1900 - 1;
    RET((uint32_t)(y * 365 + y / 4 - y / 100 + y / 400 + tm.tm_yday + 1));
}
static void cal_with_ymd(qd_t *q)   /* +dateWithYear:month:day:hour:minute:second:timeZone: */
{
    RET(ar(q, date_of(q, SELF, cal_make((int)ARG(0), (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4), (int)ARG(5)))));
}
static void cal_init_ymd(qd_t *q) { dput(q, SELF + 4, cal_make((int)ARG(0), (int)ARG(1), (int)ARG(2), (int)ARG(3), (int)ARG(4), (int)ARG(5))); RET(SELF); }
static void cal_adding(qd_t *q)   /* -dateByAddingYears:months:days:hours:minutes:seconds: */
{
    struct tm tm;
    cal_tm(q, SELF, &tm);
    double frac = date_t(q, SELF) - floor(date_t(q, SELF));
    double t = cal_make(tm.tm_year + 1900 + (int)ARG(0), tm.tm_mon + 1 + (int)ARG(1), tm.tm_mday + (int)ARG(2),
                        tm.tm_hour + (int)ARG(3), tm.tm_min + (int)ARG(4), tm.tm_sec + (int)ARG(5) + frac);
    RET(ar(q, date_of(q, qd_r32(q, SELF), t)));
}
static void cal_format(qd_t *q, uint32_t o, uint32_t fmt)
{
    const char *f = fmt ? qd_ns_cstr(q, fmt) : NULL;
    char b[256];
    struct tm tm;
    cal_tm(q, o, &tm);
    if (!f) f = "%Y-%m-%d %H:%M:%S %z";
    /* the NSCalendarDate format is strftime's, plus %F (milliseconds) */
    char g[256]; size_t k = 0;
    for (const char *p = f; *p && k < sizeof g - 4; p++) {
        if (p[0] == '%' && p[1] == 'F') { int ms = (int)((date_t(q, o) - floor(date_t(q, o))) * 1000); k += (size_t)snprintf(g + k, sizeof g - k, "%03d", ms); p++; }
        else g[k++] = *p;
    }
    g[k] = 0;
    strftime(b, sizeof b, g, &tm);
    RET(str(q, b));
}
static void cal_descriptionWithFormat(qd_t *q) { cal_format(q, SELF, ARG(0)); }
static void cal_description(qd_t *q) { cal_format(q, SELF, 0); }
static void cal_timeZone(qd_t *q) { RET(qd_objc_send(q, qd_objc_class(q, "NSTimeZone"), "localTimeZone", 0, NULL)); }
static void date_withCalendarFormat(qd_t *q) { RET(ar(q, date_of(q, qd_objc_class(q, "NSCalendarDate"), date_t(q, SELF)))); }
static const qd_objc_method_t m_NSCalendarDate[] = {
    { "+calendarDate", datec_date }, { "+dateWithYear:month:day:hour:minute:second:timeZone:", cal_with_ymd },
    { "-initWithYear:month:day:hour:minute:second:timeZone:", cal_init_ymd },
    { "-yearOfCommonEra", cal_year }, { "-monthOfYear", cal_month }, { "-dayOfMonth", cal_day }, { "-hourOfDay", cal_hour },
    { "-minuteOfHour", cal_minute }, { "-secondOfMinute", cal_second }, { "-dayOfWeek", cal_weekday }, { "-dayOfYear", cal_yday },
    { "-dayOfCommonEra", cal_era_day }, { "-dateByAddingYears:months:days:hours:minutes:seconds:", cal_adding },
    { "-descriptionWithCalendarFormat:", cal_descriptionWithFormat }, { "-description", cal_description },
    { "-timeZone", cal_timeZone }, { "-setTimeZone:", noop }, { "-setCalendarFormat:", noop },
    { NULL }
};

/* ---- NSFormatter / NSNumberFormatter: isa, +4 format, +8 minimum, +12 maximum, +16 flags (1 allows floats,
 * 2 set), +20 max fraction digits (-1 from the format), +24 min fraction digits, +28 number style ---- */
#define NF_FORMAT 4
#define NF_MIN 8
#define NF_MAX 12
#define NF_FLAGS 16
#define NF_MAXFRAC 20
#define NF_MINFRAC 24
#define NF_STYLE 28
static uint32_t snd(qd_t *q, uint32_t o, const char *s, int n, uint32_t a, uint32_t b)
{
    uint32_t args[2] = { a, b };
    return o ? qd_objc_send(q, o, s, n, args) : 0;
}
static void fmt_stringFor(qd_t *q) { uint32_t v = ARG(0); RET(v ? (qd_cf_type(q, v) == QD_TID_STRING ? v : snd(q, v, "description", 0, 0, 0)) : 0); }
static void fmt_editingString(qd_t *q) { RET(snd(q, SELF, "stringForObjectValue:", 1, ARG(0), 0)); }
static void fmt_getObject(qd_t *q) { if (ARG(0)) qd_w32(q, ARG(0), ARG(1)); RET(1); }
static void fmt_copy(qd_t *q) { RET(retain(q, SELF)); }
static const qd_objc_method_t m_NSFormatter[] = {
    { "-stringForObjectValue:", fmt_stringFor }, { "-editingStringForObjectValue:", fmt_editingString },
    { "-attributedStringForObjectValue:withDefaultAttributes:", nil_ret },
    { "-getObjectValue:forString:errorDescription:", fmt_getObject },
    { "-isPartialStringValid:newEditingString:errorDescription:", yes_ret },
    { "-initWithCoder:", self_ret }, { "-encodeWithCoder:", noop }, { "-copyWithZone:", fmt_copy },
    { NULL }
};
static void nf_defaults(qd_t *q, uint32_t o)
{
    qd_w32(q, o + NF_FLAGS, 1);
    qd_w32(q, o + NF_MAXFRAC, (uint32_t)-1);
}
static void nf_init(qd_t *q) { nf_defaults(q, SELF); RET(SELF); }
static void nf_set_obj(qd_t *q, uint32_t o, uint32_t off, uint32_t v)
{
    uint32_t old = qd_r32(q, o + off);
    qd_w32(q, o + off, retain(q, v));
    release(q, old);
}
static void nf_initWithCoder(qd_t *q)
{
    uint32_t self = SELF, coder = ARG(0);
    nf_defaults(q, self);
    if (snd(q, coder, "containsValueForKey:", 1, str(q, "NS.allowsfloats"), 0) & 0xFF)
        qd_w32(q, self + NF_FLAGS, (snd(q, coder, "decodeBoolForKey:", 1, str(q, "NS.allowsfloats"), 0) & 0xFF) ? 1 : 0);
    uint32_t f = snd(q, coder, "decodeObjectForKey:", 1, str(q, "NS.positiveformat"), 0);
    uint32_t mn = snd(q, coder, "decodeObjectForKey:", 1, str(q, "NS.min"), 0), mx = snd(q, coder, "decodeObjectForKey:", 1, str(q, "NS.max"), 0);
    if (f) nf_set_obj(q, self, NF_FORMAT, f);
    if (mn) nf_set_obj(q, self, NF_MIN, mn);
    if (mx) nf_set_obj(q, self, NF_MAX, mx);
    RET(self);
}
static void nf_dealloc(qd_t *q)
{
    uint32_t self = SELF;
    release(q, qd_r32(q, self + NF_FORMAT)); release(q, qd_r32(q, self + NF_MIN)); release(q, qd_r32(q, self + NF_MAX));
    qd_w32(q, self + NF_FORMAT, 0); qd_w32(q, self + NF_MIN, 0); qd_w32(q, self + NF_MAX, 0);
}
static void nf_format(qd_t *q) { uint32_t f = qd_r32(q, SELF + NF_FORMAT); RET(f ? f : str(q, "")); }
static void nf_setFormat(qd_t *q) { nf_set_obj(q, SELF, NF_FORMAT, ARG(0)); }
static void nf_minimum(qd_t *q) { RET(qd_r32(q, SELF + NF_MIN)); }
static void nf_setMinimum(qd_t *q) { nf_set_obj(q, SELF, NF_MIN, ARG(0)); }
static void nf_maximum(qd_t *q) { RET(qd_r32(q, SELF + NF_MAX)); }
static void nf_setMaximum(qd_t *q) { nf_set_obj(q, SELF, NF_MAX, ARG(0)); }
static void nf_allowsFloats(qd_t *q) { RET(qd_r32(q, SELF + NF_FLAGS) & 1); }
static void nf_setAllowsFloats(qd_t *q) { uint32_t f = qd_r32(q, SELF + NF_FLAGS); qd_w32(q, SELF + NF_FLAGS, (ARG(0) & 0xFF) ? f | 1 : f & ~1u); }
static void nf_style(qd_t *q) { RET(qd_r32(q, SELF + NF_STYLE)); }
static void nf_setStyle(qd_t *q) { qd_w32(q, SELF + NF_STYLE, ARG(0)); }
static void nf_maxFrac(qd_t *q) { int32_t m = (int32_t)qd_r32(q, SELF + NF_MAXFRAC); RET(m < 0 ? 3 : m); }
static void nf_setMaxFrac(qd_t *q) { qd_w32(q, SELF + NF_MAXFRAC, ARG(0)); }
static void nf_minFrac(qd_t *q) { RET(qd_r32(q, SELF + NF_MINFRAC)); }
static void nf_setMinFrac(qd_t *q) { qd_w32(q, SELF + NF_MINFRAC, ARG(0)); }
static double nf_num(qd_t *q, uint32_t v)
{
    if (!v) return 0;
    int t = qd_cf_type(q, v);
    if (t == QD_TID_NUMBER) return qd_cf_number_value(q, v);
    if (t == QD_TID_STRING) return atof(S(q, v));
    return (double)(int32_t)snd(q, v, "intValue", 0, 0, 0);
}
/* fraction digits: max/min set explicitly, else from the format ("0.00" -> 2), else none without floats */
static void nf_digits(qd_t *q, uint32_t o, int *mn, int *mx)
{
    int32_t m = (int32_t)qd_r32(q, o + NF_MAXFRAC);
    *mn = (int)qd_r32(q, o + NF_MINFRAC);
    if (m >= 0) { *mx = m; return; }
    uint32_t f = qd_r32(q, o + NF_FORMAT);
    const char *s = f ? S(q, f) : "", *dot = strchr(s, '.');
    *mx = 0;
    if (dot) {
        int k = 0;
        for (const char *p = dot + 1; *p == '0' || *p == '#'; p++) { k++; if (*p == '0') (*mn)++; }
        *mx = k;
    } else if (!*s && (qd_r32(q, o + NF_FLAGS) & 1)) *mx = 6;
}
static void nf_stringFor(qd_t *q)
{
    uint32_t self = SELF, v = ARG(0);
    if (!v) { RET(0); return; }
    if (qd_cf_type(q, v) == QD_TID_STRING) { RET(v); return; }
    double d = nf_num(q, v);
    int mn, mx;
    nf_digits(q, self, &mn, &mx);
    if (!(qd_r32(q, self + NF_FLAGS) & 1)) mx = mn = 0;
    char b[64];
    snprintf(b, sizeof b, "%.*f", mx, d);
    if (mx > mn && strchr(b, '.')) {   /* drop optional trailing zeros */
        char *e = b + strlen(b) - 1, *dot = strchr(b, '.');
        while (e > dot + mn && *e == '0') *e-- = 0;
        if (e == dot) *e = 0;
    }
    RET(str(q, b));
}
static void nf_stringFromNumber(qd_t *q) { nf_stringFor(q); }
static int nf_parse(qd_t *q, uint32_t self, const char *s, double *out, const char **err)
{
    while (*s == ' ') s++;
    char *end;
    double d = strtod(s, &end);
    while (*end == ' ') end++;
    if (!*s || *end) { *err = "Invalid number"; return 0; }
    if (!(qd_r32(q, self + NF_FLAGS) & 1) && d != floor(d)) { *err = "Floating point numbers are not allowed"; return 0; }
    uint32_t mn = qd_r32(q, self + NF_MIN), mx = qd_r32(q, self + NF_MAX);
    if (mn && d < nf_num(q, mn)) { *err = "Value too small"; return 0; }
    if (mx && d > nf_num(q, mx)) { *err = "Value too large"; return 0; }
    *out = d;
    return 1;
}
static void nf_getObject(qd_t *q)
{
    uint32_t self = SELF, out = ARG(0), s = ARG(1), errp = ARG(2);
    double d;
    const char *err = NULL;
    if (!nf_parse(q, self, S(q, s), &d, &err)) {
        if (errp) qd_w32(q, errp, ar(q, str(q, err)));
        RET(0);
        return;
    }
    if (out) qd_w32(q, out, ar(q, qd_cf_number(q, d)));
    RET(1);
}
static void nf_numberFromString(qd_t *q)
{
    double d;
    const char *err;
    RET(nf_parse(q, SELF, S(q, ARG(0)), &d, &err) ? ar(q, qd_cf_number(q, d)) : 0);
}
static const qd_objc_method_t m_NSNumberFormatter[] = {
    { "-init", nf_init }, { "-initWithCoder:", nf_initWithCoder }, { "-dealloc", nf_dealloc },
    { "-format", nf_format }, { "-setFormat:", nf_setFormat }, { "-positiveFormat", nf_format }, { "-setPositiveFormat:", nf_setFormat },
    { "-setNegativeFormat:", noop }, { "-minimum", nf_minimum }, { "-setMinimum:", nf_setMinimum },
    { "-maximum", nf_maximum }, { "-setMaximum:", nf_setMaximum }, { "-allowsFloats", nf_allowsFloats },
    { "-setAllowsFloats:", nf_setAllowsFloats }, { "-numberStyle", nf_style }, { "-setNumberStyle:", nf_setStyle },
    { "-maximumFractionDigits", nf_maxFrac }, { "-setMaximumFractionDigits:", nf_setMaxFrac },
    { "-minimumFractionDigits", nf_minFrac }, { "-setMinimumFractionDigits:", nf_setMinFrac },
    { "-setFormatterBehavior:", noop }, { "-formatterBehavior", nil_ret }, { "-setGeneratesDecimalNumbers:", noop },
    { "-setLocalizesFormat:", noop }, { "-setHasThousandSeparators:", noop }, { "-setLenient:", noop },
    { "-setUsesGroupingSeparator:", noop }, { "-setLocale:", noop }, { "-setRoundingMode:", noop },
    { "-stringForObjectValue:", nf_stringFor }, { "-stringFromNumber:", nf_stringFromNumber },
    { "-getObjectValue:forString:errorDescription:", nf_getObject }, { "-numberFromString:", nf_numberFromString },
    { NULL }
};
/* ---- NSDecimalNumber: the values are plain CFNumbers (doubles) ---- */
static void dn_mantissa(qd_t *q)   /* +decimalNumberWithMantissa:(unsigned long long) exponent:(short) isNegative:(BOOL) */
{
    double m = (double)((uint64_t)ARG(0) << 32 | ARG(1));
    int e = (int16_t)ARG(2);
    double v = m * pow(10, e);
    RET(ar(q, qd_cf_number(q, (ARG(3) & 0xFF) ? -v : v)));
}
static void dn_string(qd_t *q) { RET(ar(q, qd_cf_number(q, ARG(0) ? atof(S(q, ARG(0))) : 0))); }
static void dn_zero(qd_t *q) { RET(ar(q, qd_cf_number(q, 0))); }
static void dn_one(qd_t *q) { RET(ar(q, qd_cf_number(q, 1))); }
static void dn_nan(qd_t *q) { RET(ar(q, qd_cf_number(q, NAN))); }
static void dn_max(qd_t *q) { RET(ar(q, qd_cf_number(q, 1e300))); }
static void dn_min(qd_t *q) { RET(ar(q, qd_cf_number(q, -1e300))); }
static const qd_objc_method_t m_NSDecimalNumber[] = {
    { "+decimalNumberWithMantissa:exponent:isNegative:", dn_mantissa }, { "+decimalNumberWithString:", dn_string },
    { "+decimalNumberWithString:locale:", dn_string }, { "+zero", dn_zero }, { "+one", dn_one }, { "+notANumber", dn_nan },
    { "+maximumDecimalNumber", dn_max }, { "+minimumDecimalNumber", dn_min },
    { NULL }
};

/* ---- NSProcessInfo ---- */
static void pic_processInfo(qd_t *q) { static uint32_t p; if (!p) p = retain(q, obj_new(q, "NSProcessInfo", 0)); RET(p); }
static void pi_processName(qd_t *q)
{
    const char *e = q->exe_path ? strrchr(q->exe_path, '/') : NULL;
    RET(str(q, e ? e + 1 : q->exe_path ? q->exe_path : "qrx"));
}
static void pi_arguments(qd_t *q)
{
    uint32_t a = qd_cf_array(q);
    qd_cf_array_append(q, a, qd_cf_string(q, q->exe_path ? q->exe_path : "qrx"));
    RET(ar(q, a));
}
extern char **environ;
static void pi_environment(qd_t *q)
{
    uint32_t d = qd_cf_dict(q);
    for (char **e = environ; *e; e++) {
        const char *eq = strchr(*e, '=');
        if (!eq || !strncmp(*e, "QRX_", 4)) continue;
        qd_cf_dict_set(q, d, qd_cf_string_n(q, *e, (size_t)(eq - *e)), qd_cf_string(q, eq + 1));
    }
    if (qd_cf_dict_find(q, d, qd_cf_string(q, "HOME")) < 0) qd_cf_dict_set(q, d, qd_cf_string(q, "HOME"), qd_cf_string(q, home()));
    RET(ar(q, d));
}
static void pi_pid(qd_t *q) { RET(getpid()); }
static void pi_unique(qd_t *q)
{
    static unsigned n;
    char b[96];
    snprintf(b, sizeof b, "%d-%lx-%u", getpid(), (unsigned long)time(NULL), ++n);
    RET(str(q, b));
}
static void pi_osVersion(qd_t *q) { RET(str(q, "Version 10.5.8 (Build 9L31a)")); }
static void pi_hostName(qd_t *q) { char b[256]; if (gethostname(b, sizeof b)) strcpy(b, "qrx"); RET(str(q, b)); }
static void pi_os(qd_t *q) { RET(5); }        /* NSMACHOperatingSystem */
static void pi_memory(qd_t *q) { q->p.cpu.gpr[3] = 0; q->p.cpu.gpr[4] = 0x40000000u; }
static void pi_cpus(qd_t *q) { RET(1); }
static void pi_uptime(qd_t *q) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); qd_fret(q, t.tv_sec + t.tv_nsec / 1e9); }
static const qd_objc_method_t m_NSProcessInfo[] = {
    { "+processInfo", pic_processInfo }, { "-processName", pi_processName }, { "-arguments", pi_arguments },
    { "-environment", pi_environment }, { "-processIdentifier", pi_pid }, { "-globallyUniqueString", pi_unique },
    { "-operatingSystemVersionString", pi_osVersion }, { "-hostName", pi_hostName }, { "-operatingSystem", pi_os },
    { "-physicalMemory", pi_memory }, { "-processorCount", pi_cpus }, { "-activeProcessorCount", pi_cpus },
    { "-systemUptime", pi_uptime }, { "-setProcessName:", noop }, { NULL }
};

/* ---- NSBundle: isa, path (string), info dictionary, localized strings tables (dictionary) ---- */
static uint32_t bundles;      /* path -> bundle */
const char *qd_image_path_for(uint32_t addr);       /* qd_main.c: the file of the image holding an address */
const char *qd_image_path_at(int i);                /* the file of the i-th loaded image, or NULL */
static const char *user_language(void)
{
    static char l[16];
    if (!l[0]) {
        const char *e = getenv("QRX_DARWIN_LANG");
        if (!e || !*e) e = getenv("LANG");
        snprintf(l, sizeof l, "%.2s", e && isalpha((unsigned char)e[0]) && strcmp(e, "C") && strncmp(e, "POSIX", 5) ? e : "en");
    }
    return l;
}
static const char *lang_dir(const char *iso)
{
    static const char *map[][2] = { { "en", "English" }, { "de", "German" }, { "fr", "French" }, { "it", "Italian" },
                                    { "es", "Spanish" }, { "nl", "Dutch" }, { "ja", "Japanese" }, { NULL, NULL } };
    for (int i = 0; map[i][0]; i++) if (!strcmp(map[i][0], iso)) return map[i][1];
    return iso;
}
static uint32_t bundle_for_path(qd_t *q, const char *path)
{
    if (!bundles) bundles = retain(q, qd_cf_dict(q));
    char b[4096];
    snprintf(b, sizeof b, "%s", path);
    size_t n = strlen(b);
    while (n > 1 && b[n - 1] == '/') b[--n] = 0;
    uint32_t key = qd_cf_string(q, b);
    int i = qd_cf_dict_find(q, bundles, key);
    if (i >= 0) return qd_cf_dict_value(q, bundles, (uint32_t)i);
    struct stat st;
    if (stat(b, &st) || !S_ISDIR(st.st_mode)) return 0;
    uint32_t o = obj_new(q, "NSBundle", 12);
    qd_w32(q, o + 4, retain(q, key));
    qd_objc_retain(q, o);
    qd_cf_dict_set(q, bundles, key, o);
    return o;
}
static const char *bpath(qd_t *q, uint32_t b) { return S(q, qd_r32(q, b + 4)); }
static int is_framework(const char *p) { size_t n = strlen(p); return n > 10 && !strcmp(p + n - 10, ".framework"); }
static void resources_dir(qd_t *q, uint32_t b, char *out, size_t n)
{
    const char *p = bpath(q, b);
    struct stat st;
    snprintf(out, n, "%s/Contents/Resources", p);
    if (!stat(out, &st)) return;
    snprintf(out, n, "%s/Resources", p);
    if (!stat(out, &st)) return;
    snprintf(out, n, "%s/Versions/Current/Resources", p);
    if (!stat(out, &st)) return;
    snprintf(out, n, "%s/Versions/A/Resources", p);
    if (!stat(out, &st)) return;
    snprintf(out, n, "%s", p);
}
static uint32_t bundle_info(qd_t *q, uint32_t b)
{
    uint32_t d = qd_r32(q, b + 8);
    if (d) return d;
    char path[4096], res[4096];
    struct stat st;
    snprintf(path, sizeof path, "%s/Contents/Info.plist", bpath(q, b));
    if (stat(path, &st)) { resources_dir(q, b, res, sizeof res); snprintf(path, sizeof path, "%s/Info.plist", res); }
    FILE *f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *buf = malloc((size_t)n + 1);
        size_t r = fread(buf, 1, (size_t)n, f);
        fclose(f);
        d = qd_plist_parse(q, buf, r);
        free(buf);
    }
    if (!d || qd_cf_type(q, d) != QD_TID_DICT) d = qd_cf_dict(q);
    qd_w32(q, b + 8, retain(q, d));
    return d;
}
/* a resource: Resources/[subdir/]name.type, then the language folders */
static int find_res(qd_t *q, uint32_t b, const char *name, const char *type, const char *sub, char *out, size_t n)
{
    char res[4096], file[1024];
    struct stat st;
    resources_dir(q, b, res, sizeof res);
    if (type && *type && strncmp(name, "", 1) && !strchr(name, '.')) snprintf(file, sizeof file, "%s.%s", name, type);
    else if (type && *type) {
        size_t nl = strlen(name), tl = strlen(type);
        if (nl > tl && name[nl - tl - 1] == '.' && !strcmp(name + nl - tl, type)) snprintf(file, sizeof file, "%s", name);
        else snprintf(file, sizeof file, "%s.%s", name, type);
    } else snprintf(file, sizeof file, "%s", name);
    const char *lang = user_language();
    const char *dirs[] = { "", NULL, NULL, "English.lproj/", "en.lproj/", "Base.lproj/" };
    char l1[64], l2[64];
    snprintf(l1, sizeof l1, "%s.lproj/", lang_dir(lang));
    snprintf(l2, sizeof l2, "%s.lproj/", lang);
    dirs[1] = l1;
    dirs[2] = l2;
    for (int i = 0; i < 6; i++) {
        snprintf(out, n, "%s/%s%s%s%s", res, dirs[i], sub && *sub ? sub : "", sub && *sub ? "/" : "", file);
        if (!stat(out, &st)) return 1;
    }
    /* a bundle without a Resources folder (plug-ins, old frameworks) */
    snprintf(out, n, "%s/%s", bpath(q, b), file);
    return !stat(out, &st);
}
uint32_t qd_ns_main_bundle(qd_t *q) { return bundle_for_path(q, qd_bundle_root(q)); }
static void bc_mainBundle(qd_t *q) { RET(qd_ns_main_bundle(q)); }
static void bc_bundleWithPath(qd_t *q) { char b[4096]; RET(bundle_for_path(q, hp(q, ARG(0), b, sizeof b))); }
static void bi_initWithPath(qd_t *q) { char b[4096]; RET(bundle_for_path(q, hp(q, ARG(0), b, sizeof b))); }
static uint32_t bundle_for_image(qd_t *q, const char *file)
{
    /* .../Foo.framework/Versions/A/Foo or .../Foo.app/Contents/MacOS/Foo or a bundle's executable */
    char b[4096];
    snprintf(b, sizeof b, "%s", file);
    char *f = strstr(b, ".framework/");
    if (f) { f[10] = 0; return bundle_for_path(q, b); }
    f = strstr(b, "/Contents/MacOS/");
    if (f) { *f = 0; return bundle_for_path(q, b); }
    return qd_ns_main_bundle(q);
}
static void bc_bundleForClass(qd_t *q)
{
    const char *file = qd_image_path_for(ARG(0));
    RET(file ? bundle_for_image(q, file) : qd_ns_main_bundle(q));
}
static void bc_bundleWithIdentifier(qd_t *q)
{
    const char *id = S(q, ARG(0));
    /* the loaded images' frameworks, then the main bundle */
    for (int i = 0; i < 64; i++) {
        const char *file = qd_image_path_at(i);
        if (!file) break;
        uint32_t b = bundle_for_image(q, file);
        uint32_t v = b ? qd_cf_dict_get(q, bundle_info(q, b), "CFBundleIdentifier") : 0;
        if (v && !strcmp(S(q, v), id)) { RET(b); return; }
    }
    uint32_t mb = qd_ns_main_bundle(q), v = qd_cf_dict_get(q, bundle_info(q, mb), "CFBundleIdentifier");
    RET(v && !strcmp(S(q, v), id) ? mb : 0);
}
static void bc_allFrameworks(qd_t *q)
{
    uint32_t a = qd_cf_array(q);
    for (int i = 0; i < 64; i++) {
        const char *file = qd_image_path_at(i);
        if (!file) break;
        if (strstr(file, ".framework/")) qd_cf_array_append(q, a, bundle_for_image(q, file));
    }
    RET(ar(q, a));
}
static void b_bundlePath(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void b_resourcePath(qd_t *q) { char r[4096]; resources_dir(q, SELF, r, sizeof r); RET(str(q, r)); }
static void b_executablePath(qd_t *q)
{
    char b[4096];
    uint32_t ex = qd_cf_dict_get(q, bundle_info(q, SELF), "CFBundleExecutable");
    const char *p = bpath(q, SELF), *n = ex ? S(q, ex) : NULL;
    if (!n) { const char *s = strrchr(p, '/'); static char nm[256]; snprintf(nm, sizeof nm, "%s", s ? s + 1 : p); char *d = strrchr(nm, '.'); if (d) *d = 0; n = nm; }
    if (is_framework(p)) snprintf(b, sizeof b, "%s/%s", p, n);
    else snprintf(b, sizeof b, "%s/Contents/MacOS/%s", p, n);
    RET(str(q, b));
}
static void b_identifier(qd_t *q) { RET(qd_cf_dict_get(q, bundle_info(q, SELF), "CFBundleIdentifier")); }
static void b_infoDictionary(qd_t *q) { RET(bundle_info(q, SELF)); }
static void b_objectForInfoKey(qd_t *q)
{
    uint32_t v = qd_cf_dict_get(q, bundle_info(q, SELF), S(q, ARG(0)));
    if (!v && !strcmp(S(q, ARG(0)), "CFBundleName")) v = qd_cf_dict_get(q, bundle_info(q, SELF), "CFBundleExecutable");
    RET(v);
}
static void b_pathForResource(qd_t *q)
{
    /* pathForResource:ofType:, pathForResource:ofType:inDirectory:, +pathForResource:ofType:inDirectory: (a path) */
    char out[4096];
    uint32_t b = SELF;
    const char *sub = SEL_IS("pathForResource:ofType:inDirectory:") || SEL_IS("pathForResource:ofType:inDirectory:forLocalization:") ? S(q, ARG(2)) : NULL;
    if (!ARG(0)) { RET(0); return; }
    if (qd_objc_is_kind(q, SELF, qd_r32(q, C(q, "NSBundle")))) {   /* the class method: a directory */
        char h[4096];
        b = bundle_for_path(q, hp(q, ARG(2), h, sizeof h));
        sub = NULL;
        if (!b) { RET(0); return; }
    }
    if (find_res(q, b, S(q, ARG(0)), ARG(1) ? S(q, ARG(1)) : NULL, sub, out, sizeof out)) RET(str(q, out));
    else RET(0);
}
static void b_URLForResource(qd_t *q)
{
    char out[4096];
    if (find_res(q, SELF, S(q, ARG(0)), ARG(1) ? S(q, ARG(1)) : NULL, SEL_IS("URLForResource:withExtension:subdirectory:") ? S(q, ARG(2)) : NULL, out, sizeof out))
        RET(ar(q, qd_cf_url(q, out, 0)));
    else RET(0);
}
static void b_pathsForResources(qd_t *q)
{
    char res[4096], dir[4200];
    resources_dir(q, SELF, res, sizeof res);
    const char *type = ARG(0) ? S(q, ARG(0)) : "", *sub = ARG(1) ? S(q, ARG(1)) : "";
    uint32_t a = qd_cf_array(q);
    const char *subs[] = { "", "English.lproj", NULL };
    for (int k = 0; subs[k]; k++) {
        snprintf(dir, sizeof dir, "%s/%s%s%s", res, subs[k], *sub ? "/" : "", sub);
        DIR *d = opendir(dir);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            size_t l = strlen(e->d_name), tl = strlen(type);
            if (e->d_name[0] == '.' || (tl && (l <= tl + 1 || e->d_name[l - tl - 1] != '.' || strcmp(e->d_name + l - tl, type)))) continue;
            char f[4600];
            snprintf(f, sizeof f, "%s/%s", dir, e->d_name);
            qd_cf_array_append(q, a, qd_cf_string(q, f));
        }
        if (d) closedir(d);
    }
    RET(ar(q, a));
}
static void b_localizedString(qd_t *q)
{
    /* localizedStringForKey:value:table: -- Localizable.strings (or the table) of the user's language */
    uint32_t key = ARG(0), val = ARG(1);
    const char *table = ARG(2) ? S(q, ARG(2)) : "Localizable";
    uint32_t tabs = qd_r32(q, SELF + 12);
    if (!tabs) { tabs = retain(q, qd_cf_dict(q)); qd_w32(q, SELF + 12, tabs); }
    uint32_t t = qd_cf_dict_get(q, tabs, table);
    if (!t) {
        char path[4096];
        t = 0;
        if (find_res(q, SELF, table, "strings", NULL, path, sizeof path)) {
            FILE *f = fopen(path, "rb");
            if (f) {
                fseek(f, 0, SEEK_END);
                long n = ftell(f);
                fseek(f, 0, SEEK_SET);
                uint8_t *buf = malloc((size_t)n + 1);
                size_t r = fread(buf, 1, (size_t)n, f);
                fclose(f);
                t = qd_plist_parse(q, buf, r);
                free(buf);
            }
        }
        if (!t || qd_cf_type(q, t) != QD_TID_DICT) t = qd_cf_dict(q);
        qd_cf_dict_set(q, tabs, qd_cf_string(q, table), t);
    }
    uint32_t v = key ? qd_cf_dict_get(q, t, S(q, key)) : 0;
    RET(v ? v : val && qd_cf_string_len(q, val) ? val : key ? key : str(q, ""));
}
static void b_load(qd_t *q)
{
    char b[4096];
    q->p.cpu.gpr[3] = SELF;
    uint32_t ex = qd_cf_dict_get(q, bundle_info(q, SELF), "CFBundleExecutable");
    const char *p = bpath(q, SELF);
    if (is_framework(p)) snprintf(b, sizeof b, "%s/%s", p, ex ? S(q, ex) : "");
    else snprintf(b, sizeof b, "%s/Contents/MacOS/%s", p, ex ? S(q, ex) : "");
    RET(qd_load_bundle(q, b) >= 0);
}
static void b_principalClass(qd_t *q)
{
    uint32_t n = qd_cf_dict_get(q, bundle_info(q, SELF), "NSPrincipalClass");
    RET(n ? qd_objc_class(q, S(q, n)) : 0);
}
static void b_classNamed(qd_t *q) { RET(qd_objc_class(q, S(q, ARG(0)))); }
static void b_subpath(qd_t *q)
{
    char b[4096], r[4096];
    const char *sel = qd_str(q, A(1)), *p = bpath(q, SELF);
    if (strstr(sel, "PlugIns")) snprintf(b, sizeof b, "%s/Contents/PlugIns", p);
    else if (strstr(sel, "privateFrameworks")) snprintf(b, sizeof b, "%s/Contents/Frameworks", p);
    else if (strstr(sel, "sharedFrameworks")) snprintf(b, sizeof b, "%s/Contents/SharedFrameworks", p);
    else if (strstr(sel, "sharedSupport")) snprintf(b, sizeof b, "%s/Contents/SharedSupport", p);
    else { resources_dir(q, SELF, r, sizeof r); snprintf(b, sizeof b, "%s", r); }
    RET(str(q, b));
}
static void b_auxExecutable(qd_t *q)
{
    char b[4096];
    snprintf(b, sizeof b, "%s/Contents/MacOS/%s", bpath(q, SELF), S(q, ARG(0)));
    struct stat st;
    RET(stat(b, &st) ? 0 : str(q, b));
}
static void b_localizations(qd_t *q)
{
    uint32_t a = qd_cf_array(q);
    qd_cf_array_append(q, a, qd_cf_string(q, strcmp(user_language(), "en") ? user_language() : "English"));
    if (strcmp(user_language(), "en")) qd_cf_array_append(q, a, qd_cf_string(q, "English"));
    RET(ar(q, a));
}
static void b_devLocalization(qd_t *q) { RET(str(q, "English")); }
static void b_bundleURL(qd_t *q) { RET(ar(q, qd_cf_url(q, bpath(q, SELF), 1))); }
static void b_description(qd_t *q) { char b[4200]; snprintf(b, sizeof b, "NSBundle <%s>", bpath(q, SELF)); RET(str(q, b)); }
static const qd_objc_method_t m_NSBundle[] = {
    { "+mainBundle", bc_mainBundle }, { "+bundleWithPath:", bc_bundleWithPath }, { "-initWithPath:", bi_initWithPath },
    { "+bundleForClass:", bc_bundleForClass }, { "+bundleWithIdentifier:", bc_bundleWithIdentifier },
    { "+allFrameworks", bc_allFrameworks }, { "+allBundles", bc_allFrameworks },
    { "+pathForResource:ofType:inDirectory:", b_pathForResource },
    { "-bundlePath", b_bundlePath }, { "-resourcePath", b_resourcePath }, { "-executablePath", b_executablePath },
    { "-bundleIdentifier", b_identifier }, { "-infoDictionary", b_infoDictionary }, { "-localizedInfoDictionary", b_infoDictionary },
    { "-objectForInfoDictionaryKey:", b_objectForInfoKey },
    { "-pathForResource:ofType:", b_pathForResource }, { "-pathForResource:ofType:inDirectory:", b_pathForResource },
    { "-pathForResource:ofType:inDirectory:forLocalization:", b_pathForResource },
    { "-URLForResource:withExtension:", b_URLForResource }, { "-URLForResource:withExtension:subdirectory:", b_URLForResource },
    { "-pathsForResourcesOfType:inDirectory:", b_pathsForResources },
    { "-localizedStringForKey:value:table:", b_localizedString },
    { "-load", b_load }, { "-isLoaded", yes_ret }, { "-loadAndReturnError:", b_load }, { "-principalClass", b_principalClass },
    { "-classNamed:", b_classNamed }, { "-builtInPlugInsPath", b_subpath }, { "-privateFrameworksPath", b_subpath },
    { "-sharedFrameworksPath", b_subpath }, { "-sharedSupportPath", b_subpath },
    { "-pathForAuxiliaryExecutable:", b_auxExecutable }, { "-localizations", b_localizations },
    { "-preferredLocalizations", b_localizations }, { "-developmentLocalization", b_devLocalization },
    { "-bundleURL", b_bundleURL }, { "-description", b_description }, { "-retain", self_ret }, { "-release", noop },
    { NULL }
};

/* ---- NSUserDefaults: the application's domain (a plist in ~/Library/Preferences), registered defaults,
 * NSGlobalDomain read from .GlobalPreferences.plist ---- */
static uint32_t ud_app, ud_reg, ud_global;
static int ud_dirty;
static void ud_path(qd_t *q, const char *domain, char *out, size_t n)
{
    (void)q;
    snprintf(out, n, "%s/Library/Preferences/%s.plist", home(), domain);
}
static const char *ud_domain(qd_t *q)
{
    static char d[256];
    if (!d[0]) {
        uint32_t mb = qd_ns_main_bundle(q), id = mb ? qd_cf_dict_get(q, bundle_info(q, mb), "CFBundleIdentifier") : 0;
        snprintf(d, sizeof d, "%s", id ? S(q, id) : "qrx.darwin.app");
    }
    return d;
}
static uint32_t ud_load(qd_t *q, const char *domain)
{
    char path[4096];
    ud_path(q, domain, path, sizeof path);
    FILE *f = fopen(path, "rb");
    uint32_t d = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *b = malloc((size_t)n + 1);
        size_t r = fread(b, 1, (size_t)n, f);
        fclose(f);
        d = qd_plist_parse(q, b, r);
        free(b);
    }
    return d && qd_cf_type(q, d) == QD_TID_DICT ? d : qd_cf_dict(q);
}
static void ud_init(qd_t *q)
{
    if (ud_app) return;
    ud_app = retain(q, ud_load(q, ud_domain(q)));
    ud_reg = retain(q, qd_cf_dict(q));
    ud_global = retain(q, ud_load(q, ".GlobalPreferences"));
}
static void ud_sync(qd_t *q)
{
    if (!ud_dirty) return;
    char path[4096];
    ud_path(q, ud_domain(q), path, sizeof path);
    char dir[4096];
    snprintf(dir, sizeof dir, "%s/Library/Preferences", home());
    mkdirs(dir);
    char *x = qd_plist_xml(q, ud_app);
    FILE *f = x ? fopen(path, "wb") : NULL;
    if (f) { fputs(x, f); fclose(f); }
    free(x);
    ud_dirty = 0;
}
static uint32_t ud_get(qd_t *q, uint32_t key)
{
    ud_init(q);
    const char *k = S(q, key);
    uint32_t v = qd_cf_dict_get(q, ud_app, k);
    if (!v) v = qd_cf_dict_get(q, ud_global, k);
    if (!v) v = qd_cf_dict_get(q, ud_reg, k);
    if (!v && !strcmp(k, "AppleLanguages")) {
        v = qd_cf_array(q);
        qd_cf_array_append(q, v, qd_cf_string(q, user_language()));
        if (strcmp(user_language(), "en")) qd_cf_array_append(q, v, qd_cf_string(q, "en"));
    }
    if (!v && !strcmp(k, "AppleLocale")) v = qd_cf_string(q, user_language());
    return v;
}
static void ud_set(qd_t *q, uint32_t key, uint32_t v)
{
    ud_init(q);
    int i = qd_cf_dict_find(q, ud_app, key);
    if (!v) { if (i >= 0) qd_cf_dict_remove_at(q, ud_app, (uint32_t)i); }
    else qd_cf_dict_set(q, ud_app, i >= 0 ? qd_cf_dict_key(q, ud_app, (uint32_t)i) : qd_cf_string(q, S(q, key)), retain(q, v));
    ud_dirty = 1;
}
static double ud_num(qd_t *q, uint32_t v)
{
    if (!v) return 0;
    int t = qd_cf_type(q, v);
    if (t == QD_TID_BOOLEAN) return qd_cf_bool_value(q, v);
    if (t == QD_TID_NUMBER) return qd_cf_number_value(q, v);
    if (t == QD_TID_STRING) { const char *s = S(q, v); return !strcasecmp(s, "YES") || !strcasecmp(s, "true") ? 1 : atof(s); }
    return 0;
}
static void udc_standard(qd_t *q) { static uint32_t u; if (!u) u = retain(q, obj_new(q, "NSUserDefaults", 0)); ud_init(q); RET(u); }
static void ud_objectForKey(qd_t *q) { RET(ud_get(q, ARG(0))); }
static void ud_typed(qd_t *q)
{
    /* stringForKey:, arrayForKey:, dictionaryForKey:, dataForKey:, stringArrayForKey: */
    uint32_t v = ud_get(q, ARG(0));
    int t = v ? qd_cf_type(q, v) : 0;
    const char *sel = qd_str(q, A(1));
    int want = sel[0] == 's' && sel[6] == 'F' ? QD_TID_STRING : sel[0] == 'a' || sel[0] == 's' ? QD_TID_ARRAY :
               sel[0] == 'd' && sel[1] == 'i' ? QD_TID_DICT : QD_TID_DATA;
    if (want == QD_TID_STRING && t == QD_TID_NUMBER) { RET(qd_objc_send0(q, v, "stringValue")); return; }
    RET(t == want ? v : 0);
}
static void ud_boolForKey(qd_t *q) { RET(ud_num(q, ud_get(q, ARG(0))) != 0); }
static void ud_integerForKey(qd_t *q) { RET((uint32_t)(int32_t)ud_num(q, ud_get(q, ARG(0)))); }
static void ud_doubleForKey(qd_t *q) { qd_fret(q, ud_num(q, ud_get(q, ARG(0)))); }
static void ud_setObject(qd_t *q) { ud_set(q, ARG(1), ARG(0)); }
static void ud_removeObject(qd_t *q) { ud_set(q, ARG(0), 0); }
static void ud_setBool(qd_t *q) { ud_set(q, ARG(1), qd_cf_bool(q, (ARG(0) & 0xFF) != 0)); }
static void ud_setInteger(qd_t *q) { ud_set(q, ARG(1), qd_cf_number(q, (int32_t)ARG(0))); }
static void ud_setFloat(qd_t *q) { ud_set(q, A(3), qd_cf_number(q, qd_farg(q, 0))); }       /* float: f1 and one word */
static void ud_setDouble(qd_t *q) { ud_set(q, A(4), qd_cf_number(q, qd_farg(q, 0))); }      /* double: f1 and two words */
static void ud_registerDefaults(qd_t *q)
{
    ud_init(q);
    uint32_t d = ARG(0);
    for (uint32_t i = 0, n = qd_cf_dict_count(q, d); i < n; i++)
        qd_cf_dict_set(q, ud_reg, qd_cf_dict_key(q, d, i), retain(q, qd_cf_dict_value(q, d, i)));
}
static void ud_synchronize(qd_t *q) { ud_sync(q); RET(1); }
static void ud_dictionaryRepresentation(qd_t *q)
{
    ud_init(q);
    uint32_t d = qd_cf_dict(q);
    uint32_t src[3] = { ud_reg, ud_global, ud_app };
    for (int k = 0; k < 3; k++)
        for (uint32_t i = 0, n = qd_cf_dict_count(q, src[k]); i < n; i++) qd_cf_dict_set(q, d, qd_cf_dict_key(q, src[k], i), qd_cf_dict_value(q, src[k], i));
    RET(ar(q, d));
}
static void ud_persistentDomain(qd_t *q)
{
    ud_init(q);
    const char *n = S(q, ARG(0));
    if (!strcmp(n, ud_domain(q))) RET(ud_app);
    else if (!strcmp(n, "NSGlobalDomain")) RET(ud_global);
    else RET(ar(q, ud_load(q, n)));
}
static void ud_setPersistentDomain(qd_t *q)
{
    ud_init(q);
    if (!strcmp(S(q, ARG(1)), ud_domain(q))) { ud_app = retain(q, qd_objc_send0(q, ARG(0), "mutableCopy")); ud_dirty = 1; }
}
static void ud_forced(qd_t *q) { RET(0); }
static const qd_objc_method_t m_NSUserDefaults[] = {
    { "+standardUserDefaults", udc_standard }, { "-init", self_ret }, { "-objectForKey:", ud_objectForKey },
    { "-stringForKey:", ud_typed }, { "-arrayForKey:", ud_typed }, { "-dictionaryForKey:", ud_typed },
    { "-dataForKey:", ud_typed }, { "-stringArrayForKey:", ud_typed },
    { "-boolForKey:", ud_boolForKey }, { "-integerForKey:", ud_integerForKey }, { "-floatForKey:", ud_doubleForKey },
    { "-doubleForKey:", ud_doubleForKey }, { "-setObject:forKey:", ud_setObject }, { "-removeObjectForKey:", ud_removeObject },
    { "-setBool:forKey:", ud_setBool }, { "-setInteger:forKey:", ud_setInteger }, { "-setFloat:forKey:", ud_setFloat },
    { "-setDouble:forKey:", ud_setDouble }, { "-registerDefaults:", ud_registerDefaults }, { "-synchronize", ud_synchronize },
    { "-dictionaryRepresentation", ud_dictionaryRepresentation }, { "-persistentDomainForName:", ud_persistentDomain },
    { "-setPersistentDomain:forName:", ud_setPersistentDomain }, { "-removePersistentDomainForName:", noop },
    { "-addSuiteNamed:", noop }, { "-removeSuiteNamed:", noop }, { "-objectIsForcedForKey:", ud_forced },
    { "-objectIsForcedForKey:inDomain:", ud_forced }, { "-volatileDomainForName:", ud_persistentDomain },
    { "-setVolatileDomain:forName:", noop },
    { NULL }
};

/* ---- notifications: NSNotification = isa, name, object, userInfo ---- */
uint32_t qd_ns_notification(qd_t *q, uint32_t name, uint32_t obj, uint32_t info)
{
    uint32_t n = obj_new(q, "NSNotification", 12);
    qd_w32(q, n + 4, retain(q, name));
    qd_w32(q, n + 8, obj);
    qd_w32(q, n + 12, retain(q, info));
    return n;
}
static void nc_notification(qd_t *q) { RET(ar(q, qd_ns_notification(q, ARG(0), ARG(1), SEL_IS("notificationWithName:object:userInfo:") ? ARG(2) : 0))); }
static void n_initWithName(qd_t *q)
{
    qd_w32(q, SELF + 4, retain(q, ARG(0)));
    qd_w32(q, SELF + 8, ARG(1));
    qd_w32(q, SELF + 12, retain(q, ARG(2)));
    RET(SELF);
}
static void n_name(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void n_object(qd_t *q) { RET(qd_r32(q, SELF + 8)); }
static void n_userInfo(qd_t *q) { RET(qd_r32(q, SELF + 12)); }
static const qd_objc_method_t m_NSNotification[] = {
    { "+notificationWithName:object:", nc_notification }, { "+notificationWithName:object:userInfo:", nc_notification },
    { "-initWithName:object:userInfo:", n_initWithName },
    { "-name", n_name }, { "-object", n_object }, { "-userInfo", n_userInfo }, { NULL }
};
/* observers: one table per center (default, distributed, workspace) */
typedef struct { uint32_t center, observer, sel, name, object; int dead; } obs_t;
static obs_t *obs;
static int nobs, capobs;
static void ncc_default(qd_t *q)
{
    static uint32_t c[4];
    const char *cn = qd_objc_class_name(q, SELF);    /* SELF is a class: its name */
    (void)cn;
    int k = qd_objc_is_kind(q, SELF, qd_r32(q, C(q, "NSDistributedNotificationCenter"))) ? 1 : 0;
    if (!c[k]) c[k] = retain(q, qd_objc_alloc(q, SELF, 0));
    RET(c[k]);
}
uint32_t qd_ns_default_center(qd_t *q)
{
    uint32_t a[1] = { 0 };
    (void)a;
    return qd_objc_send0(q, C(q, "NSNotificationCenter"), "defaultCenter");
}
static void nc_addObserver(qd_t *q)
{
    if (nobs == capobs) { capobs = capobs ? 2 * capobs : 256; obs = realloc(obs, capobs * sizeof *obs); }
    obs[nobs].center = SELF;
    obs[nobs].observer = ARG(0);
    obs[nobs].sel = ARG(1);
    obs[nobs].name = ARG(2) ? retain(q, ARG(2)) : 0;
    obs[nobs].object = ARG(3);
    obs[nobs].dead = 0;
    nobs++;
}
static void nc_removeObserver(qd_t *q)
{
    int all = SEL_IS("removeObserver:");
    for (int i = 0; i < nobs; i++) {
        if (obs[i].center != SELF || obs[i].observer != ARG(0)) continue;
        if (!all && ARG(1) && (!obs[i].name || !qd_cf_equal(q, obs[i].name, ARG(1)))) continue;
        if (!all && ARG(2) && obs[i].object != ARG(2)) continue;
        obs[i].dead = 1;
    }
    int k = 0;
    for (int i = 0; i < nobs; i++) if (!obs[i].dead) obs[k++] = obs[i];
    nobs = k;
}
static void post(qd_t *q, uint32_t center, uint32_t note)
{
    uint32_t name = qd_r32(q, note + 4), object = qd_r32(q, note + 8);
    int n = nobs;
    obs_t *snap = malloc((n + 1) * sizeof *snap);
    memcpy(snap, obs, n * sizeof *snap);
    for (int i = 0; i < n; i++) {
        if (snap[i].center != center) continue;
        if (snap[i].name && !qd_cf_equal(q, snap[i].name, name)) continue;
        if (snap[i].object && snap[i].object != object) continue;
        /* removed meanwhile? */
        int alive = 0;
        for (int k = 0; k < nobs; k++) if (obs[k].observer == snap[i].observer && obs[k].sel == snap[i].sel && obs[k].center == center) { alive = 1; break; }
        if (!alive) continue;
        qd_objc_send1(q, snap[i].observer, qd_str(q, snap[i].sel), note);
    }
    free(snap);
}
void qd_ns_post(qd_t *q, const char *name, uint32_t object, uint32_t info)
{
    uint32_t c = qd_ns_default_center(q);
    post(q, c, ar(q, qd_ns_notification(q, qd_cf_string(q, name), object, info)));
}
static void nc_postNotification(qd_t *q) { post(q, SELF, ARG(0)); }
static void nc_postName(qd_t *q)
{
    uint32_t info = strstr(qd_str(q, A(1)), "userInfo:") ? ARG(2) : 0;
    post(q, SELF, ar(q, qd_ns_notification(q, ARG(0), ARG(1), info)));
}
static const qd_objc_method_t m_NSNotificationCenter[] = {
    { "+defaultCenter", ncc_default }, { "-addObserver:selector:name:object:", nc_addObserver },
    { "-addObserver:selector:name:object:suspensionBehavior:", nc_addObserver },
    { "-removeObserver:", nc_removeObserver }, { "-removeObserver:name:object:", nc_removeObserver },
    { "-postNotification:", nc_postNotification }, { "-postNotificationName:object:", nc_postName },
    { "-postNotificationName:object:userInfo:", nc_postName },
    { "-postNotificationName:object:userInfo:deliverImmediately:", nc_postName },
    { "-postNotificationName:object:userInfo:options:", nc_postName },
    { "-setSuspended:", noop }, { NULL }
};
/* NSNotificationQueue: posted at once */
static void nqc_default(qd_t *q) { static uint32_t c; if (!c) c = retain(q, obj_new(q, "NSNotificationQueue", 0)); RET(c); }
static void nq_enqueue(qd_t *q) { post(q, qd_ns_default_center(q), ARG(0)); }
static const qd_objc_method_t m_NSNotificationQueue[] = {
    { "+defaultQueue", nqc_default }, { "-enqueueNotification:postingStyle:", nq_enqueue },
    { "-enqueueNotification:postingStyle:coalesceMask:forModes:", nq_enqueue }, { "-dequeueNotificationsMatching:coalesceMask:", noop },
    { NULL }
};

/* ---- NSFileManager ---- */
static void fmc_default(qd_t *q) { static uint32_t m; if (!m) m = retain(q, obj_new(q, "NSFileManager", 4)); RET(m); }
static void set_error(qd_t *q, uint32_t errp, int e);
static void fm_fileExists(qd_t *q)
{
    char b[4096];
    struct stat st;
    int ok = !stat(hp(q, ARG(0), b, sizeof b), &st);
    if (SEL_IS("fileExistsAtPath:isDirectory:") && ARG(1)) *qd_ptr(q, ARG(1)) = ok && S_ISDIR(st.st_mode);
    RET(ok);
}
static void fm_access(qd_t *q)
{
    char b[4096];
    const char *sel = qd_str(q, A(1));
    int m = strstr(sel, "Readable") ? R_OK : strstr(sel, "Executable") ? X_OK : W_OK;
    RET(!access(hp(q, ARG(0), b, sizeof b), m));
}
static void fm_createDirectory(qd_t *q)
{
    char b[4096];
    const char *p = hp(q, ARG(0), b, sizeof b);
    int deep = SEL_IS("_web_createDirectoryAtPathWithIntermediateDirectories:attributes:") ||
               (SEL_IS("createDirectoryAtPath:withIntermediateDirectories:attributes:error:") && (ARG(1) & 0xFF));
    int ok = deep ? mkdirs(p) : !mkdir(p, 0755);
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: mkdir %s (%s) -> %d\n", p, qd_ns_cstr(q, ARG(0)) ? qd_ns_cstr(q, ARG(0)) : "?", ok);
    if (!ok && SEL_IS("createDirectoryAtPath:withIntermediateDirectories:attributes:error:")) set_error(q, ARG(3), errno);
    RET(ok);
}
static int cmp_names(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static uint32_t list_dir(qd_t *q, const char *p, int deep, const char *prefix, uint32_t a)
{
    DIR *d = opendir(p);
    if (!d) return a;
    char *names[4096];
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < 4096)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names[n++] = strdup(e->d_name);
    closedir(d);
    qsort(names, (size_t)n, sizeof *names, cmp_names);
    for (int i = 0; i < n; i++) {
        char rel[4096], full[8192];
        snprintf(rel, sizeof rel, "%s%s%s", prefix, *prefix ? "/" : "", names[i]);
        qd_cf_array_append(q, a, qd_cf_string(q, rel));
        snprintf(full, sizeof full, "%s/%s", p, names[i]);
        struct stat st;
        if (deep && !lstat(full, &st) && S_ISDIR(st.st_mode)) list_dir(q, full, 1, rel, a);
        free(names[i]);
    }
    return a;
}
static void fm_contents(qd_t *q)
{
    char b[4096];
    const char *p = hp(q, ARG(0), b, sizeof b);
    DIR *d = opendir(p);
    if (!d) { if (SEL_IS("contentsOfDirectoryAtPath:error:")) set_error(q, ARG(1), errno); RET(0); return; }
    closedir(d);
    RET(ar(q, list_dir(q, p, 0, "", qd_cf_array(q))));
}
static void fm_subpaths(qd_t *q)
{
    char b[4096];
    RET(ar(q, list_dir(q, hp(q, ARG(0), b, sizeof b), 1, "", qd_cf_array(q))));
}
static void fm_enumerator(qd_t *q)
{
    char b[4096];
    uint32_t a = list_dir(q, hp(q, ARG(0), b, sizeof b), 1, "", qd_cf_array(q));
    RET(qd_objc_send0(q, a, "objectEnumerator"));
}
static int rm_rf(const char *p)
{
    struct stat st;
    if (lstat(p, &st)) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(p);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char c[8192];
            snprintf(c, sizeof c, "%s/%s", p, e->d_name);
            rm_rf(c);
        }
        if (d) closedir(d);
        return rmdir(p);
    }
    return unlink(p);
}
static void fm_remove(qd_t *q)
{
    char b[4096];
    int ok = !rm_rf(hp(q, ARG(0), b, sizeof b));
    if (!ok && SEL_IS("removeItemAtPath:error:")) set_error(q, ARG(1), errno);
    RET(ok);
}
static int copy_file(const char *a, const char *b)
{
    struct stat st;
    if (stat(a, &st)) return -1;
    if (S_ISDIR(st.st_mode)) {
        mkdir(b, 0755);
        DIR *d = opendir(a);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char x[8192], y[8192];
            snprintf(x, sizeof x, "%s/%s", a, e->d_name);
            snprintf(y, sizeof y, "%s/%s", b, e->d_name);
            copy_file(x, y);
        }
        if (d) closedir(d);
        return 0;
    }
    FILE *f = fopen(a, "rb"), *g = f ? fopen(b, "wb") : NULL;
    char buf[65536];
    size_t n;
    while (g && (n = fread(buf, 1, sizeof buf, f)) > 0) fwrite(buf, 1, n, g);
    if (f) fclose(f);
    if (g) fclose(g);
    return g ? 0 : -1;
}
static void fm_move(qd_t *q)
{
    char a[4096], b[4096];
    int ok = !rename(hp(q, ARG(0), a, sizeof a), hp(q, ARG(1), b, sizeof b));
    if (!ok && strstr(qd_str(q, A(1)), "error:")) set_error(q, ARG(2), errno);
    RET(ok);
}
static void fm_copy(qd_t *q)
{
    char a[4096], b[4096];
    int ok = !copy_file(hp(q, ARG(0), a, sizeof a), hp(q, ARG(1), b, sizeof b));
    if (!ok && strstr(qd_str(q, A(1)), "error:")) set_error(q, ARG(2), errno);
    RET(ok);
}
static void fm_attributes(qd_t *q)
{
    char b[4096];
    struct stat st;
    const char *p = hp(q, ARG(0), b, sizeof b);
    int link = SEL_IS("fileAttributesAtPath:traverseLink:") && !(ARG(1) & 0xFF);
    if (link ? lstat(p, &st) : stat(p, &st)) {
        if (SEL_IS("attributesOfItemAtPath:error:")) set_error(q, ARG(1), errno);
        RET(0);
        return;
    }
    uint32_t d = qd_cf_dict(q);
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFileSize"), qd_cf_number(q, (double)st.st_size));
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFileType"), qd_cf_string(q, S_ISDIR(st.st_mode) ? "NSFileTypeDirectory" :
                   S_ISLNK(st.st_mode) ? "NSFileTypeSymbolicLink" : "NSFileTypeRegular"));
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFileModificationDate"), date_new(q, (double)st.st_mtime - 978307200.0));
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFileCreationDate"), date_new(q, (double)st.st_ctime - 978307200.0));
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFilePosixPermissions"), qd_cf_number(q, st.st_mode & 07777));
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFileReferenceCount"), qd_cf_number(q, (double)st.st_nlink));
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFileSystemFileNumber"), qd_cf_number(q, (double)st.st_ino));
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFileOwnerAccountName"), qd_cf_string(q, getenv("USER") ? getenv("USER") : "qrx"));
    RET(ar(q, d));
}
static void fm_fsAttributes(qd_t *q)
{
    uint32_t d = qd_cf_dict(q);
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFileSystemSize"), qd_cf_number(q, 64e9));
    qd_cf_dict_set(q, d, qd_cf_string(q, "NSFileSystemFreeSize"), qd_cf_number(q, 16e9));
    RET(ar(q, d));
}
static void fm_createFile(qd_t *q)
{
    char b[4096];
    FILE *f = fopen(hp(q, ARG(0), b, sizeof b), "wb");
    if (!f) { RET(0); return; }
    uint32_t d = ARG(1), n = d ? qd_cf_data_len(q, d) : 0;
    if (n) fwrite(qd_ptr(q, qd_cf_data_ptr(q, d)), 1, n, f);
    fclose(f);
    RET(1);
}
static void fm_contentsAtPath(qd_t *q) { RET(qd_objc_send1(q, C(q, "NSData"), "dataWithContentsOfFile:", ARG(0))); }
static void fm_currentDirectory(qd_t *q) { char b[4096]; RET(str(q, getcwd(b, sizeof b) ? b : "/")); }
static void fm_changeDirectory(qd_t *q) { char b[4096]; RET(!chdir(hp(q, ARG(0), b, sizeof b))); }
static void fm_displayName(qd_t *q) { RET(qd_objc_send0(q, ARG(0), "lastPathComponent")); }
static void fm_fsRep(qd_t *q) { RET(qd_objc_send0(q, ARG(0), "fileSystemRepresentation")); }
static void fm_stringWithFsRep(qd_t *q) { RET(ar(q, qd_cf_string_n(q, (const char *)qd_ptr(q, ARG(0)), ARG(1)))); }
static void fm_linkDest(qd_t *q)
{
    char b[4096], t[4096];
    ssize_t n = readlink(hp(q, ARG(0), b, sizeof b), t, sizeof t - 1);
    if (n < 0) { RET(0); return; }
    t[n] = 0;
    RET(str(q, t));
}
static void fm_createLink(qd_t *q)
{
    char b[4096];
    RET(!symlink(S(q, ARG(1)), hp(q, ARG(0), b, sizeof b)));
}
static void fm_setAttributes(qd_t *q) { RET(1); }
static void fm_contentsEqual(qd_t *q)
{
    uint32_t a = qd_objc_send1(q, C(q, "NSData"), "dataWithContentsOfFile:", ARG(0));
    uint32_t b = qd_objc_send1(q, C(q, "NSData"), "dataWithContentsOfFile:", ARG(1));
    RET(a && b && qd_objc_send1(q, a, "isEqualToData:", b));
}
static const qd_objc_method_t m_NSFileManager[] = {
    { "+defaultManager", fmc_default }, { "-init", self_ret },
    { "-fileExistsAtPath:", fm_fileExists }, { "-fileExistsAtPath:isDirectory:", fm_fileExists },
    { "-isReadableFileAtPath:", fm_access }, { "-isWritableFileAtPath:", fm_access },
    { "-isExecutableFileAtPath:", fm_access }, { "-isDeletableFileAtPath:", fm_access },
    { "-createDirectoryAtPath:attributes:", fm_createDirectory },
    { "-_web_createDirectoryAtPathWithIntermediateDirectories:attributes:", fm_createDirectory },
    { "-createDirectoryAtPath:withIntermediateDirectories:attributes:error:", fm_createDirectory },
    { "-contentsOfDirectoryAtPath:error:", fm_contents }, { "-directoryContentsAtPath:", fm_contents },
    { "-subpathsAtPath:", fm_subpaths }, { "-subpathsOfDirectoryAtPath:error:", fm_subpaths },
    { "-enumeratorAtPath:", fm_enumerator },
    { "-removeItemAtPath:error:", fm_remove }, { "-removeFileAtPath:handler:", fm_remove },
    { "-moveItemAtPath:toPath:error:", fm_move }, { "-movePath:toPath:handler:", fm_move },
    { "-copyItemAtPath:toPath:error:", fm_copy }, { "-copyPath:toPath:handler:", fm_copy },
    { "-attributesOfItemAtPath:error:", fm_attributes }, { "-fileAttributesAtPath:traverseLink:", fm_attributes },
    { "-attributesOfFileSystemForPath:error:", fm_fsAttributes }, { "-fileSystemAttributesAtPath:", fm_fsAttributes },
    { "-createFileAtPath:contents:attributes:", fm_createFile }, { "-contentsAtPath:", fm_contentsAtPath },
    { "-currentDirectoryPath", fm_currentDirectory }, { "-changeCurrentDirectoryPath:", fm_changeDirectory },
    { "-displayNameAtPath:", fm_displayName }, { "-fileSystemRepresentationWithPath:", fm_fsRep },
    { "-stringWithFileSystemRepresentation:length:", fm_stringWithFsRep },
    { "-destinationOfSymbolicLinkAtPath:error:", fm_linkDest }, { "-pathContentOfSymbolicLinkAtPath:", fm_linkDest },
    { "-createSymbolicLinkAtPath:withDestinationPath:error:", fm_createLink }, { "-createSymbolicLinkAtPath:pathContent:", fm_createLink },
    { "-setAttributes:ofItemAtPath:error:", fm_setAttributes }, { "-changeFileAttributes:atPath:", fm_setAttributes },
    { "-contentsEqualAtPath:andPath:", fm_contentsEqual }, { "-setDelegate:", noop },
    { NULL }
};

/* ---- NSError: isa, domain, code, userInfo ---- */
static uint32_t error_new(qd_t *q, uint32_t domain, int32_t code, uint32_t info)
{
    uint32_t e = obj_new(q, "NSError", 12);
    qd_w32(q, e + 4, retain(q, domain));
    qd_w32(q, e + 8, (uint32_t)code);
    qd_w32(q, e + 12, retain(q, info));
    return e;
}
static void set_error(qd_t *q, uint32_t errp, int e)
{
    if (!errp) return;
    uint32_t info = qd_cf_dict(q);
    qd_cf_dict_set(q, info, qd_cf_string(q, "NSLocalizedDescription"), qd_cf_string(q, strerror(e)));
    qd_w32(q, errp, ar(q, error_new(q, qd_cf_string(q, "NSPOSIXErrorDomain"), e, info)));
}
static void errc_error(qd_t *q) { RET(ar(q, error_new(q, ARG(0), (int32_t)ARG(1), ARG(2)))); }
static void erri_init(qd_t *q)
{
    qd_w32(q, SELF + 4, retain(q, ARG(0)));
    qd_w32(q, SELF + 8, ARG(1));
    qd_w32(q, SELF + 12, retain(q, ARG(2)));
    RET(SELF);
}
static void err_domain(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void err_code(qd_t *q) { RET(qd_r32(q, SELF + 8)); }
static void err_userInfo(qd_t *q) { RET(qd_r32(q, SELF + 12)); }
static void err_localized(qd_t *q)
{
    uint32_t info = qd_r32(q, SELF + 12);
    const char *sel = qd_str(q, A(1));
    const char *key = !strcmp(sel, "localizedDescription") ? "NSLocalizedDescription" :
                      !strcmp(sel, "localizedFailureReason") ? "NSLocalizedFailureReason" : "NSLocalizedRecoverySuggestion";
    uint32_t v = info ? qd_cf_dict_get(q, info, key) : 0;
    if (!v && !strcmp(key, "NSLocalizedDescription")) {
        char b[512];
        snprintf(b, sizeof b, "The operation couldn't be completed. (%s error %d.)", S(q, qd_r32(q, SELF + 4)), (int32_t)qd_r32(q, SELF + 8));
        v = str(q, b);
    }
    RET(v);
}
static void err_description(qd_t *q)
{
    char b[512];
    snprintf(b, sizeof b, "Error Domain=%s Code=%d", S(q, qd_r32(q, SELF + 4)), (int32_t)qd_r32(q, SELF + 8));
    RET(str(q, b));
}
static const qd_objc_method_t m_NSError[] = {
    { "+errorWithDomain:code:userInfo:", errc_error }, { "-initWithDomain:code:userInfo:", erri_init },
    { "-domain", err_domain }, { "-code", err_code }, { "-userInfo", err_userInfo },
    { "-localizedDescription", err_localized }, { "-_web_localizedDescription", err_localized }, { "-localizedFailureReason", err_localized },
    { "-localizedRecoverySuggestion", err_localized }, { "-localizedRecoveryOptions", nil_ret },
    { "-recoveryAttempter", nil_ret }, { "-description", err_description }, { NULL }
};

/* ---- NSException: isa, name, reason, userInfo ---- */
static uint32_t exc_new(qd_t *q, uint32_t name, uint32_t reason, uint32_t info)
{
    uint32_t e = obj_new(q, "NSException", 12);
    qd_w32(q, e + 4, retain(q, name));
    qd_w32(q, e + 8, retain(q, reason));
    qd_w32(q, e + 12, retain(q, info));
    return e;
}
void qd_ns_raise(qd_t *q, const char *name, const char *reason)
{
    fprintf(stderr, "qrx-darwin: objc: raise %s: %s (lr %08x)\n", name, reason, q->p.cpu.lr);
    qd_objc_throw(q, ar(q, exc_new(q, qd_cf_string(q, name), qd_cf_string(q, reason), 0)));
}
static void excc_exception(qd_t *q) { RET(ar(q, exc_new(q, ARG(0), ARG(1), ARG(2)))); }
static void exci_init(qd_t *q)
{
    qd_w32(q, SELF + 4, retain(q, ARG(0)));
    qd_w32(q, SELF + 8, retain(q, ARG(1)));
    qd_w32(q, SELF + 12, retain(q, ARG(2)));
    RET(SELF);
}
static void excc_raise(qd_t *q)
{
    /* +raise:format:, +raise:format:arguments: */
    char *r = SEL_IS("raise:format:arguments:") ? qd_format_objc(q, S(q, ARG(1)), 0, ARG(2)) : qd_format_objc(q, S(q, ARG(1)), 4, 0);
    fprintf(stderr, "qrx-darwin: objc: raise %s: %s (lr %08x)\n", S(q, ARG(0)), r, q->p.cpu.lr);
    uint32_t e = ar(q, exc_new(q, ARG(0), qd_cf_string(q, r), 0));
    free(r);
    qd_objc_throw(q, e);
}
static void exc_raise(qd_t *q)
{
    fprintf(stderr, "qrx-darwin: objc: raise %s: %s (lr %08x)\n", S(q, qd_r32(q, SELF + 4)), S(q, qd_r32(q, SELF + 8)), q->p.cpu.lr);
    qd_objc_throw(q, SELF);
}
static void exc_name(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void exc_reason(qd_t *q) { RET(qd_r32(q, SELF + 8)); }
static void exc_userInfo(qd_t *q) { RET(qd_r32(q, SELF + 12)); }
static void exc_stack(qd_t *q) { RET(ar(q, qd_cf_array(q))); }
static const qd_objc_method_t m_NSException[] = {
    { "+exceptionWithName:reason:userInfo:", excc_exception }, { "-initWithName:reason:userInfo:", exci_init },
    { "+raise:format:", excc_raise }, { "+raise:format:arguments:", excc_raise }, { "-raise", exc_raise },
    { "-name", exc_name }, { "-reason", exc_reason }, { "-userInfo", exc_userInfo },
    { "-callStackReturnAddresses", exc_stack }, { "-description", exc_reason }, { NULL }
};
static void ahc_current(qd_t *q) { static uint32_t h; if (!h) h = retain(q, obj_new(q, "NSAssertionHandler", 0)); RET(h); }
static void ah_failure(qd_t *q)
{
    /* handleFailureInMethod:object:file:lineNumber:description:, handleFailureInFunction:file:lineNumber:description: */
    int m = SEL_IS("handleFailureInMethod:object:file:lineNumber:description:");
    uint32_t file = ARG(m ? 2 : 1), line = ARG(m ? 3 : 2), fmt = ARG(m ? 4 : 3);
    char *d = qd_format_objc(q, S(q, fmt), m ? 7 : 6, 0);
    fprintf(stderr, "qrx-darwin: objc: assertion failure in %s, %s:%u: %s\n", m ? qd_str(q, ARG(0)) : S(q, ARG(0)), S(q, file), line, d);
    uint32_t e = ar(q, exc_new(q, qd_cf_string(q, "NSInternalInconsistencyException"), qd_cf_string(q, d), 0));
    free(d);
    qd_objc_throw(q, e);
}
static const qd_objc_method_t m_NSAssertionHandler[] = {
    { "+currentHandler", ahc_current }, { "-handleFailureInMethod:object:file:lineNumber:description:", ah_failure },
    { "-handleFailureInFunction:file:lineNumber:description:", ah_failure }, { NULL }
};

/* ---- threads, locks: the threads are cooperative (qd_main.c), so locks never block ---- */
static uint32_t thread_obj[64], thread_id[64];
static uint32_t thread_for(qd_t *q, uint32_t id)
{
    for (int i = 0; i < 64; i++) if (thread_obj[i] && thread_id[i] == id) return thread_obj[i];
    for (int i = 0; i < 64; i++) if (!thread_obj[i]) { thread_obj[i] = retain(q, obj_new(q, "NSThread", 16)); thread_id[i] = id; return thread_obj[i]; }
    return thread_obj[0];
}
static uint32_t main_thread_id;
static uint32_t main_id(qd_t *q) { if (!main_thread_id) main_thread_id = qd_thread_self(q); return main_thread_id; }
static void thc_current(qd_t *q) { main_id(q); RET(thread_for(q, qd_thread_self(q))); }
static void thc_main(qd_t *q) { RET(thread_for(q, main_id(q))); }
static void thc_isMain(qd_t *q) { RET(qd_thread_self(q) == main_id(q)); }
static void th_isMain(qd_t *q) { RET(SELF == thread_for(q, main_id(q))); }
static void th_threadDictionary(qd_t *q)
{
    uint32_t d = qd_r32(q, SELF + 4);
    if (!d) { d = retain(q, qd_cf_dict(q)); qd_w32(q, SELF + 4, d); }
    RET(d);
}
/* a new thread starts in a stub that sends the message: the argument block is target, selector, object */
static void thread_entry(qd_t *q)
{
    uint32_t blk = A(0), pool = obj_new(q, "NSAutoreleasePool", 12);
    qd_objc_send0(q, pool, "init");
    qd_objc_send1(q, qd_r32(q, blk), qd_str(q, qd_r32(q, blk + 4)), qd_r32(q, blk + 8));
    qd_objc_send0(q, pool, "drain");
    RET(0);
}
static uint32_t start_thread(qd_t *q, uint32_t target, uint32_t sel, uint32_t arg)
{
    static uint32_t entry;
    if (!entry) entry = qd_stub_for(q, "NSThread entry", thread_entry);
    uint32_t blk = qd_malloc(q, 12);
    qd_w32(q, blk, retain(q, target));
    qd_w32(q, blk + 4, sel);
    qd_w32(q, blk + 8, retain(q, arg));
    return qd_thread_create(q, entry, blk);
}
static void thc_detach(qd_t *q) { main_id(q); start_thread(q, ARG(1), ARG(0), ARG(2)); }
static void thi_initWithTarget(qd_t *q)
{
    qd_w32(q, SELF + 8, retain(q, ARG(0)));
    qd_w32(q, SELF + 12, ARG(1));
    qd_w32(q, SELF + 16, retain(q, ARG(2)));
    RET(SELF);
}
static void th_start(qd_t *q)
{
    main_id(q);
    uint32_t t = qd_r32(q, SELF + 8), s = qd_r32(q, SELF + 12);
    uint32_t id = t ? start_thread(q, t, s, qd_r32(q, SELF + 16)) : start_thread(q, SELF, qd_objc_sel(q, "main"), 0);
    for (int i = 0; i < 64; i++) if (!thread_obj[i]) { thread_obj[i] = retain(q, SELF); thread_id[i] = id; break; }
}
static void thc_sleep(qd_t *q) { qd_yield(q, qd_farg(q, 0)); }
static void thc_sleepUntil(qd_t *q) { double d = date_t(q, ARG(0)) - now_ref(); qd_yield(q, d > 0 ? d : 0); }
static void thc_priority(qd_t *q) { qd_fret(q, 0.5); }
static void thc_setPriority(qd_t *q) { RET(1); }
static void thc_exit(qd_t *q) { qd_thread_exit(q, 0); }
static const qd_objc_method_t m_NSThread[] = {
    { "+currentThread", thc_current }, { "+mainThread", thc_main }, { "+isMainThread", thc_isMain },
    { "-isMainThread", th_isMain }, { "-threadDictionary", th_threadDictionary },
    { "+detachNewThreadSelector:toTarget:withObject:", thc_detach }, { "-initWithTarget:selector:object:", thi_initWithTarget },
    { "-init", self_ret }, { "-start", th_start }, { "+sleepForTimeInterval:", thc_sleep }, { "+sleepUntilDate:", thc_sleepUntil },
    { "-setName:", noop }, { "-name", nil_ret }, { "+threadPriority", thc_priority }, { "+setThreadPriority:", thc_setPriority },
    { "-setStackSize:", noop }, { "+isMultiThreaded", yes_ret }, { "+exit", thc_exit }, { "-cancel", noop },
    { "-isCancelled", nil_ret }, { "-isFinished", nil_ret }, { "-isExecuting", yes_ret },
    { NULL }
};
static void lock_try(qd_t *q) { RET(1); }
static void cond_wait(qd_t *q) { qd_yield(q, 0.001); RET(1); }
static void cond_waitUntil(qd_t *q)
{
    double d = date_t(q, ARG(0)) - now_ref();
    qd_yield(q, d > 0.01 ? 0.01 : d > 0 ? d : 0);
    RET(0);
}
static void clock_condition(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void clock_init(qd_t *q) { qd_w32(q, SELF + 4, ARG(0)); RET(SELF); }
static void clock_unlockWith(qd_t *q) { qd_w32(q, SELF + 4, ARG(0)); }
static const qd_objc_method_t m_NSLock[] = {
    { "-lock", noop }, { "-unlock", noop }, { "-tryLock", lock_try }, { "-lockBeforeDate:", lock_try },
    { "-setName:", noop }, { "-wait", cond_wait }, { "-waitUntilDate:", cond_waitUntil }, { "-signal", noop },
    { "-broadcast", noop }, { NULL }
};
static const qd_objc_method_t m_NSConditionLock[] = {
    { "-initWithCondition:", clock_init }, { "-condition", clock_condition }, { "-lockWhenCondition:", noop },
    { "-unlockWithCondition:", clock_unlockWith }, { "-tryLockWhenCondition:", lock_try },
    { "-lockWhenCondition:beforeDate:", lock_try }, { NULL }
};

/* ---- the run loop and timers ---- */
typedef struct { uint32_t timer, target, sel, info; double fire, interval; int repeats, valid; } tmr_t;
static tmr_t *tmrs;
static int ntmrs, captmrs;
static tmr_t *tmr_of(uint32_t t) { for (int i = 0; i < ntmrs; i++) if (tmrs[i].timer == t) return &tmrs[i]; return NULL; }
/* NSTimer: isa, (the state is in the table) */
static uint32_t timer_new(qd_t *q, double interval, uint32_t target, uint32_t sel, uint32_t info, int repeats, int scheduled)
{
    uint32_t t = obj_new(q, "NSTimer", 4);
    if (ntmrs == captmrs) { captmrs = captmrs ? 2 * captmrs : 64; tmrs = realloc(tmrs, captmrs * sizeof *tmrs); }
    tmr_t *e = &tmrs[ntmrs++];
    memset(e, 0, sizeof *e);
    e->timer = t;
    e->target = retain(q, target);
    e->sel = sel;
    e->info = retain(q, info);
    e->interval = interval < 0.0001 ? 0.0001 : interval;
    e->fire = now_ref() + interval;
    e->repeats = repeats;
    e->valid = scheduled ? 1 : 2;          /* 2: valid, not in a run loop yet */
    if (scheduled) retain(q, t);
    return t;
}
/* scheduledTimerWithTimeInterval:target:selector:userInfo:repeats: -- the interval is a double (f1, words 2-3) */
static void tmc_scheduled(qd_t *q)
{
    int sch = !strncmp(qd_str(q, A(1)), "scheduled", 9);
    if (strstr(qd_str(q, A(1)), "invocation:")) {
        uint32_t t = timer_new(q, qd_farg(q, 0), A(4), qd_objc_sel(q, "invoke"), 0, A(5) & 0xFF, sch);
        tmr_t *e = tmr_of(t);
        e->target = retain(q, A(4));
        e->sel = qd_objc_sel(q, "qrxFireInvocation");
        RET(sch ? ar(q, t) : ar(q, t));
        return;
    }
    RET(ar(q, timer_new(q, qd_farg(q, 0), A(4), A(5), A(6), A(7) & 0xFF, sch)));
}
static void tm_initWithFireDate(qd_t *q)
{
    /* initWithFireDate:interval:target:selector:userInfo:repeats: (date A2, interval f1 = words 3-4) */
    tmr_t *old = tmr_of(SELF);
    (void)old;
    uint32_t t = timer_new(q, qd_farg(q, 0), A(5), A(6), A(7), qd_arg(q, 8) & 0xFF, 0);
    tmr_t *e = tmr_of(t);
    e->fire = date_t(q, A(2));
    RET(t);
}
static void tm_invalidate(qd_t *q) { tmr_t *e = tmr_of(SELF); if (e && e->valid) { e->valid = 0; } }
static void tm_isValid(qd_t *q) { tmr_t *e = tmr_of(SELF); RET(e && e->valid); }
static void tm_fire(qd_t *q)
{
    tmr_t *e = tmr_of(SELF);
    if (!e) return;
    uint32_t tgt = e->target, sel = e->sel;
    if (sel == qd_objc_sel(q, "qrxFireInvocation")) qd_objc_send0(q, tgt, "invoke");
    else qd_objc_send1(q, tgt, qd_str(q, sel), SELF);
}
static void tm_fireDate(qd_t *q) { tmr_t *e = tmr_of(SELF); RET(ar(q, date_new(q, e ? e->fire : 0))); }
static void tm_setFireDate(qd_t *q) { tmr_t *e = tmr_of(SELF); if (e) e->fire = date_t(q, ARG(0)); }
static void tm_userInfo(qd_t *q) { tmr_t *e = tmr_of(SELF); RET(e ? e->info : 0); }
static void tm_interval(qd_t *q) { tmr_t *e = tmr_of(SELF); qd_fret(q, e && e->repeats ? e->interval : 0); }
static const qd_objc_method_t m_NSTimer[] = {
    { "+scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:", tmc_scheduled },
    { "+timerWithTimeInterval:target:selector:userInfo:repeats:", tmc_scheduled },
    { "+scheduledTimerWithTimeInterval:invocation:repeats:", tmc_scheduled },
    { "+timerWithTimeInterval:invocation:repeats:", tmc_scheduled },
    { "-initWithFireDate:interval:target:selector:userInfo:repeats:", tm_initWithFireDate },
    { "-invalidate", tm_invalidate }, { "-isValid", tm_isValid }, { "-fire", tm_fire }, { "-fireDate", tm_fireDate },
    { "-setFireDate:", tm_setFireDate }, { "-userInfo", tm_userInfo }, { "-timeInterval", tm_interval }, { NULL }
};
/* delayed performs: performSelector:withObject:afterDelay: */
typedef struct { uint32_t target, sel, arg, thread, serial; double when; int live; } perf_t;
static perf_t *perfs;
static int nperfs, capperfs;
static uint32_t perf_serial;
/* on the run loop of the thread that asks (performSelectorOnMainThread: that of the main thread) */
static uint32_t perform_on(qd_t *q, uint32_t target, uint32_t sel, uint32_t arg, double delay, uint32_t thread)
{
    if (nperfs == capperfs) { capperfs = capperfs ? 2 * capperfs : 64; perfs = realloc(perfs, capperfs * sizeof *perfs); }
    perfs[nperfs].target = retain(q, target);
    perfs[nperfs].sel = sel;
    perfs[nperfs].arg = retain(q, arg);
    perfs[nperfs].when = now_ref() + delay;
    perfs[nperfs].live = 1;
    perfs[nperfs].thread = thread;
    perfs[nperfs].serial = ++perf_serial;
    nperfs++;
    return perf_serial;
}
static void perform_later(qd_t *q, uint32_t target, uint32_t sel, uint32_t arg, double delay)
{
    perform_on(q, target, sel, arg, delay, qd_thread_self(q));
}
static int perf_pending(uint32_t serial)
{
    for (int i = 0; i < nperfs; i++) if (perfs[i].live && perfs[i].serial == serial) return 1;
    return 0;
}
static uint8_t in_timers_tab[256];          /* per thread: one thread's callouts may wait on another */
/* fire what is due; returns the seconds until the next timer (or 1) */
double qd_ns_run_timers(qd_t *q)
{
    double t = now_ref(), next = 1;
    uint32_t self = qd_thread_self(q);
    uint8_t *in_timers = &in_timers_tab[((self - 0x8F3FF000u) >> 4) & 0xFF];
    if (*in_timers) return 0.01;
    *in_timers = 1;
    int main_thread = self == 0x8F3FF000u;
    for (int i = 0; i < nperfs; i++) {
        if (perfs[i].live != 1 || perfs[i].when > t || perfs[i].thread != self) continue;
        perfs[i].live = 2;                  /* running: a waiting thread goes on once it is done */
        perf_t p = perfs[i];
        qd_objc_send1(q, p.target, qd_str(q, p.sel), p.arg);
        for (int j = 0; j < nperfs; j++) if (perfs[j].serial == p.serial) perfs[j].live = 0;
    }
    int k = 0;
    for (int i = 0; i < nperfs; i++) if (perfs[i].live) perfs[k++] = perfs[i];
    nperfs = k;
    /* timers, sockets and connections are the main run loop's: another thread's run loop only
     * performs what was asked of that thread (WebKit insists on its main thread) */
    for (int i = 0; main_thread && i < ntmrs; i++) {
        if (tmrs[i].valid != 1 || tmrs[i].fire > t) continue;
        uint32_t tm = tmrs[i].timer;
        if (tmrs[i].repeats) { tmrs[i].fire += tmrs[i].interval; if (tmrs[i].fire < t) tmrs[i].fire = t + tmrs[i].interval; }
        else tmrs[i].valid = 0;
        q->p.cpu.gpr[3] = tm;
        uint32_t a[1] = { tm };
        (void)a;
        tmr_t *e = tmr_of(tm);
        uint32_t tgt = e->target, sel = e->sel;
        if (sel == qd_objc_sel(q, "qrxFireInvocation")) qd_objc_send0(q, tgt, "invoke");
        else qd_objc_send1(q, tgt, qd_str(q, sel), tm);
    }
    k = 0;
    for (int i = 0; i < ntmrs; i++) {
        if (tmrs[i].valid) { tmrs[k++] = tmrs[i]; if (tmrs[i].valid == 1 && tmrs[i].fire - t < next) next = tmrs[i].fire - t; }
    }
    ntmrs = k;
    for (int i = 0; i < nperfs; i++) if (perfs[i].when - t < next) next = perfs[i].when - t;
    next = qd_cf_run_timers(q, next);    /* those of this thread's run loop */
    *in_timers = 0;
    return next < 0 ? 0 : next;
}
static void rlc_current(qd_t *q) { static uint32_t r; if (!r) r = retain(q, obj_new(q, "NSRunLoop", 0)); RET(r); }
static void rl_addTimer(qd_t *q) { tmr_t *e = tmr_of(ARG(0)); if (e && e->valid == 2) { e->valid = 1; retain(q, ARG(0)); } }
static void rl_currentMode(qd_t *q) { RET(str(q, "kCFRunLoopDefaultMode")); }
void qd_ns_run_once(qd_t *q, double max_wait)
{
    if (qd_thread_self(q) != 0x8F3FF000u) {
        qd_net_pump(q);                     /* sources added to this thread's run loop */
        double next = qd_ns_run_timers(q);
        if (next > max_wait) next = max_wait;
        qd_yield(q, next > 0.02 ? 0.02 : next > 0 ? next : 0);
        return;
    }
    qd_host_pump(q);
    qd_net_pump(q);
    qd_nsurl_pump(q);
    qd_cf_run_observers(q, 2);              /* kCFRunLoopBeforeTimers */
    double next = qd_ns_run_timers(q);
    if (next > max_wait) next = max_wait;
    if (next > 0.02) next = 0.02;
    qd_cf_run_observers(q, 0x20);           /* kCFRunLoopBeforeWaiting */
    qd_yield(q, next > 0 ? next : 0);
    qd_cf_run_observers(q, 0x40);           /* kCFRunLoopAfterWaiting */
}
static void rl_runUntil(qd_t *q)
{
    /* runMode:beforeDate:, runUntilDate:, run (a while) */
    uint32_t d = SEL_IS("runMode:beforeDate:") ? ARG(1) : SEL_IS("runUntilDate:") ? ARG(0) : 0;
    double until = d ? date_t(q, d) : now_ref() + 3600;
    if (until > now_ref() + 0.05 && SEL_IS("runMode:beforeDate:")) until = now_ref() + 0.05;
    do qd_ns_run_once(q, until - now_ref()); while (now_ref() < until && !q->exited && !SEL_IS("runMode:beforeDate:"));
    RET(1);
}
static void rl_perform(qd_t *q) { perform_later(q, ARG(1), ARG(0), ARG(2), 0); }
static void rl_cfRunLoop(qd_t *q) { RET(0x52554E4Cu); }
static const qd_objc_method_t m_NSRunLoop[] = {
    { "+currentRunLoop", rlc_current }, { "+mainRunLoop", rlc_current }, { "-addTimer:forMode:", rl_addTimer },
    { "-currentMode", rl_currentMode }, { "-runMode:beforeDate:", rl_runUntil }, { "-runUntilDate:", rl_runUntil },
    { "-run", rl_runUntil }, { "-performSelector:target:argument:order:modes:", rl_perform },
    { "-cancelPerformSelectorsWithTarget:", noop }, { "-getCFRunLoop", rl_cfRunLoop }, { "-addPort:forMode:", noop },
    { "-removePort:forMode:", noop }, { NULL }
};

/* ---- NSObject: performing later, on the main thread, key-value coding ---- */
static void o_performAfterDelay(qd_t *q)
{
    /* performSelector:withObject:afterDelay: (delay double: f1, words 4-5), ...inModes: */
    perform_later(q, SELF, ARG(0), ARG(1), qd_farg(q, 0));
}
static void o_performOnMainThread(qd_t *q)
{
    /* performSelectorOnMainThread:withObject:waitUntilDone:(modes:): on the main thread now; from
     * another thread queued for the main thread's run loop, waiting for it if asked to */
    if (qd_thread_self(q) == 0x8F3FF000u) { qd_objc_send1(q, SELF, qd_str(q, ARG(0)), ARG(1)); return; }
    uint32_t serial = perform_on(q, SELF, ARG(0), ARG(1), 0, 0x8F3FF000u);
    if (ARG(2) & 0xFF)
        while (perf_pending(serial)) qd_yield(q, 0.001);
}
static void o_performInBackground(qd_t *q) { start_thread(q, SELF, ARG(0), ARG(1)); }
static void oc_cancelPrevious(qd_t *q)
{
    for (int i = 0; i < nperfs; i++)
        if (perfs[i].target == ARG(0) && (SEL_IS("cancelPreviousPerformRequestsWithTarget:") || (perfs[i].sel == ARG(1) && perfs[i].arg == ARG(2))))
            perfs[i].live = 0;
}
/* key-value coding: an accessor, else an instance variable _key or key */
uint32_t qd_objc_ivar_offset(qd_t *q, uint32_t cls, const char *name, char *type)
{
    for (uint32_t c = cls, d = 0; c && d < 64; c = qd_r32(q, c + 4), d++) {
        uint32_t il = qd_r32(q, c + 24), n = il ? qd_r32(q, il) : 0;
        for (uint32_t i = 0; i < n && n < 4096; i++) {
            const char *in = qd_str(q, qd_r32(q, il + 4 + 12 * i));
            if (in && !strcmp(in, name)) { const char *t = qd_str(q, qd_r32(q, il + 8 + 12 * i)); *type = t ? t[0] : '@'; return qd_r32(q, il + 12 + 12 * i); }
        }
    }
    return 0;
}
static void o_valueForKey(qd_t *q)
{
    const char *k = S(q, ARG(0));
    char sel[512], iv[512], t = 0;
    snprintf(sel, sizeof sel, "%s", k);
    if (qd_objc_responds(q, SELF, sel)) { RET(qd_objc_send0(q, SELF, sel)); return; }
    snprintf(sel, sizeof sel, "is%c%s", toupper((unsigned char)k[0]), k + 1);
    if (*k && qd_objc_responds(q, SELF, sel)) { RET(qd_cf_bool(q, qd_objc_send0(q, SELF, sel) & 0xFF)); return; }
    snprintf(iv, sizeof iv, "_%s", k);
    uint32_t off = qd_objc_ivar_offset(q, qd_r32(q, SELF), iv, &t);
    if (!off) off = qd_objc_ivar_offset(q, qd_r32(q, SELF), k, &t);
    if (off) {
        uint32_t v = qd_r32(q, SELF + off);
        if (t == '@' || t == '#') RET(v);
        else if (t == 'c' || t == 'C') RET(qd_cf_number(q, (int8_t)*qd_ptr(q, SELF + off)));
        else RET(ar(q, qd_cf_number(q, (int32_t)v)));
        return;
    }
    fprintf(stderr, "qrx-darwin: objc: valueForKey: %s on %s: no such key\n", k, qd_objc_class_name(q, SELF));
    RET(0);
}
static void o_setValueForKey(qd_t *q)
{
    const char *k = S(q, ARG(1));
    char sel[512], iv[512], t = 0;
    snprintf(sel, sizeof sel, "set%c%s:", toupper((unsigned char)k[0]), k + 1);
    if (*k && qd_objc_responds(q, SELF, sel)) {
        uint32_t v = ARG(0);
        /* a scalar setter (its type string says so) takes the number's value */
        const char *types = qd_str(q, qd_objc_method_types(q, qd_r32(q, SELF), qd_objc_sel(q, sel)));
        int ct = v ? qd_cf_type(q, v) : 0;
        if (types && (ct == QD_TID_NUMBER || ct == QD_TID_BOOLEAN)) {
            const char *a = types;
            for (int n = 0; n < 3 && *a; n++) { while (*a && !isdigit((unsigned char)*a)) a++; while (isdigit((unsigned char)*a)) a++; }
            while (*a && strchr("rnNoORV", *a)) a++;
            if (*a && *a != '@') v = (uint32_t)(int32_t)(ct == QD_TID_BOOLEAN ? qd_cf_bool_value(q, v) : qd_cf_number_value(q, v));
        }
        qd_objc_send1(q, SELF, sel, v);
        return;
    }
    snprintf(iv, sizeof iv, "_%s", k);
    uint32_t off = qd_objc_ivar_offset(q, qd_r32(q, SELF), iv, &t);
    if (!off) off = qd_objc_ivar_offset(q, qd_r32(q, SELF), k, &t);
    if (off) {
        if (t == '@') { uint32_t old = qd_r32(q, SELF + off); qd_w32(q, SELF + off, retain(q, ARG(0))); release(q, old); }
        else qd_w32(q, SELF + off, (uint32_t)(int32_t)qd_cf_number_value(q, ARG(0)));
        return;
    }
    fprintf(stderr, "qrx-darwin: objc: setValue:forKey: %s on %s: no such key\n", k, qd_objc_class_name(q, SELF));
}
static void o_valueForKeyPath(qd_t *q)
{
    char b[1024];
    snprintf(b, sizeof b, "%s", S(q, ARG(0)));
    uint32_t o = SELF;
    for (char *t = strtok(b, "."); t && o; t = strtok(NULL, ".")) o = qd_objc_send1(q, o, "valueForKey:", str(q, t));
    RET(o);
}
static void o_setValueForKeyPath(qd_t *q)
{
    char b[1024];
    snprintf(b, sizeof b, "%s", S(q, ARG(1)));
    char *last = strrchr(b, '.');
    uint32_t o = SELF;
    if (last) {
        *last++ = 0;
        uint32_t a[1] = { str(q, b) };
        o = qd_objc_send(q, SELF, "valueForKeyPath:", 1, a);
    } else last = b;
    uint32_t args[2] = { ARG(0), str(q, last) };
    if (o) qd_objc_send(q, o, "setValue:forKey:", 2, args);
}
static void o_kvoNoop(qd_t *q) { (void)q; }
static void o_methodSignature(qd_t *q);
static void o_forwardInvocation(qd_t *q)
{
    fprintf(stderr, "qrx-darwin: objc: %s does not forward invocations\n", qd_objc_class_name(q, SELF));
}
static const qd_objc_method_t m_NSObject_cat[] = {
    { "-performSelector:withObject:afterDelay:", o_performAfterDelay },
    { "-performSelector:withObject:afterDelay:inModes:", o_performAfterDelay },
    { "-performSelectorOnMainThread:withObject:waitUntilDone:", o_performOnMainThread },
    { "-performSelectorOnMainThread:withObject:waitUntilDone:modes:", o_performOnMainThread },
    { "-performSelector:onThread:withObject:waitUntilDone:", o_performOnMainThread },
    { "-performSelectorInBackground:withObject:", o_performInBackground },
    { "+cancelPreviousPerformRequestsWithTarget:", oc_cancelPrevious },
    { "+cancelPreviousPerformRequestsWithTarget:selector:object:", oc_cancelPrevious },
    { "-valueForKey:", o_valueForKey }, { "-setValue:forKey:", o_setValueForKey },
    { "-valueForKeyPath:", o_valueForKeyPath }, { "-setValue:forKeyPath:", o_setValueForKeyPath },
    { "-addObserver:forKeyPath:options:context:", o_kvoNoop }, { "-removeObserver:forKeyPath:", o_kvoNoop },
    { "-willChangeValueForKey:", o_kvoNoop }, { "-didChangeValueForKey:", o_kvoNoop },
    { "+setKeys:triggerChangeNotificationsForDependentKey:", o_kvoNoop },
    { "-bind:toObject:withKeyPath:options:", o_kvoNoop }, { "-unbind:", o_kvoNoop },
    { "-methodSignatureForSelector:", o_methodSignature }, { "+instanceMethodSignatureForSelector:", o_methodSignature },
    { "-forwardInvocation:", o_forwardInvocation }, { "-awakeAfterUsingCoder:", self_ret },
    { "-replacementObjectForCoder:", self_ret }, { "-classForCoder", nil_ret },
    { NULL }
};

/* ---- NSMethodSignature (isa, types) and NSInvocation (isa, signature, target, selector, args[8], return[2]) ---- */
static void o_methodSignature(qd_t *q)
{
    uint32_t sel = ARG(0), cls = SEL_IS("instanceMethodSignatureForSelector:") ? SELF : qd_r32(q, SELF);
    uint32_t types = qd_objc_method_types(q, cls, sel);
    if (!types) { RET(0); return; }
    uint32_t sig = obj_new(q, "NSMethodSignature", 4);
    qd_w32(q, sig + 4, types);
    RET(ar(q, sig));
}
static int sig_nargs(const char *t)
{
    int n = 0;
    while (*t) {
        while (*t && strchr("rnNoORV", *t)) t++;
        if (!*t) break;
        if (*t == '{' || *t == '(' || *t == '[') {
            char open = *t, close = open == '{' ? '}' : open == '(' ? ')' : ']';
            int d = 0;
            do { if (*t == open) d++; else if (*t == close) d--; t++; } while (*t && d);
        } else if (*t == '^') { t++; continue; }
        else t++;
        while (isdigit((unsigned char)*t) || *t == '-') t++;
        n++;
    }
    return n - 1;
}
static void msc_signature(qd_t *q) { uint32_t s = obj_new(q, "NSMethodSignature", 4); qd_w32(q, s + 4, qd_strdup(q, qd_str(q, ARG(0)))); RET(ar(q, s)); }
static void ms_numberOfArguments(qd_t *q) { RET(sig_nargs(qd_str(q, qd_r32(q, SELF + 4)))); }
static void ms_returnType(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void ms_returnLength(qd_t *q) { const char *t = qd_str(q, qd_r32(q, SELF + 4)); RET(t[0] == 'v' ? 0 : t[0] == 'd' || t[0] == 'q' ? 8 : 4); }
static void ms_isOneway(qd_t *q) { RET(0); }
static const qd_objc_method_t m_NSMethodSignature[] = {
    { "+signatureWithObjCTypes:", msc_signature }, { "-numberOfArguments", ms_numberOfArguments },
    { "-methodReturnType", ms_returnType }, { "-methodReturnLength", ms_returnLength }, { "-isOneway", ms_isOneway },
    { NULL }
};
#define INV_SIG 4
#define INV_ARGS 8          /* 8 words: target, selector, arguments */
#define INV_RET 40
static void invc_withSignature(qd_t *q) { uint32_t i = obj_new(q, "NSInvocation", 48); qd_w32(q, i + INV_SIG, retain(q, ARG(0))); RET(ar(q, i)); }
static void inv_setTarget(qd_t *q) { qd_w32(q, SELF + INV_ARGS, ARG(0)); }
static void inv_target(qd_t *q) { RET(qd_r32(q, SELF + INV_ARGS)); }
static void inv_setSelector(qd_t *q) { qd_w32(q, SELF + INV_ARGS + 4, ARG(0)); }
static void inv_selector(qd_t *q) { RET(qd_r32(q, SELF + INV_ARGS + 4)); }
static void inv_setArgument(qd_t *q) { if (ARG(1) < 8) qd_w32(q, SELF + INV_ARGS + 4 * ARG(1), qd_r32(q, ARG(0))); }
static void inv_getArgument(qd_t *q) { if (ARG(1) < 8) qd_w32(q, ARG(0), qd_r32(q, SELF + INV_ARGS + 4 * ARG(1))); }
static void inv_invoke(qd_t *q)
{
    uint32_t a[8];
    for (int i = 0; i < 8; i++) a[i] = qd_r32(q, SELF + INV_ARGS + 4 * i);
    if (SEL_IS("invokeWithTarget:")) a[0] = ARG(0);
    if (!a[0]) return;
    uint32_t imp = qd_objc_imp(q, qd_r32(q, a[0]), a[1]);
    uint32_t r = imp ? qd_call(q, imp, 8, a) : 0;
    qd_w32(q, SELF + INV_RET, r);
}
static void inv_getReturnValue(qd_t *q) { qd_w32(q, ARG(0), qd_r32(q, SELF + INV_RET)); }
static void inv_setReturnValue(qd_t *q) { qd_w32(q, SELF + INV_RET, qd_r32(q, ARG(0))); }
static void inv_signature(qd_t *q) { RET(qd_r32(q, SELF + INV_SIG)); }
static const qd_objc_method_t m_NSInvocation[] = {
    { "+invocationWithMethodSignature:", invc_withSignature }, { "-setTarget:", inv_setTarget }, { "-target", inv_target },
    { "-setSelector:", inv_setSelector }, { "-selector", inv_selector }, { "-setArgument:atIndex:", inv_setArgument },
    { "-getArgument:atIndex:", inv_getArgument }, { "-invoke", inv_invoke }, { "-invokeWithTarget:", inv_invoke },
    { "-getReturnValue:", inv_getReturnValue }, { "-setReturnValue:", inv_setReturnValue },
    { "-retainArguments", noop }, { "-methodSignature", inv_signature }, { "-qrxFireInvocation", inv_invoke },
    { NULL }
};

/* ---- NSURL: the CoreFoundation URL object (a path for file URLs, else the URL text) ---- */
typedef struct { char scheme[32], user[128], pass[128], host[512], path[4096], query[4096], fragment[1024], params[512]; int port; } url_t;
static void url_parse(const char *s, url_t *u)
{
    memset(u, 0, sizeof *u);
    u->port = -1;
    const char *p = s, *c = strchr(s, ':');
    if (c && c > s && strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.") == (size_t)(c - s)) {
        snprintf(u->scheme, sizeof u->scheme, "%.*s", (int)(c - s), s);
        p = c + 1;
    }
    const char *h = strchr(p, '#');
    if (h) { snprintf(u->fragment, sizeof u->fragment, "%s", h + 1); }
    size_t n = h ? (size_t)(h - p) : strlen(p);
    char rest[8192];
    snprintf(rest, sizeof rest, "%.*s", (int)n, p);
    char *qm = strchr(rest, '?');
    if (qm) { snprintf(u->query, sizeof u->query, "%s", qm + 1); *qm = 0; }
    char *r = rest;
    if (r[0] == '/' && r[1] == '/') {
        r += 2;
        char *sl = strchr(r, '/');
        char auth[1024];
        snprintf(auth, sizeof auth, "%.*s", sl ? (int)(sl - r) : (int)strlen(r), r);
        r = sl ? sl : r + strlen(r);
        char *at = strrchr(auth, '@'), *hostp = auth;
        if (at) {
            *at = 0;
            char *colon = strchr(auth, ':');
            if (colon) { *colon = 0; snprintf(u->pass, sizeof u->pass, "%s", colon + 1); }
            snprintf(u->user, sizeof u->user, "%s", auth);
            hostp = at + 1;
        }
        char *pc = hostp[0] == '[' ? strchr(hostp, ']') : hostp;
        pc = pc ? strchr(pc, ':') : NULL;
        if (pc) { u->port = atoi(pc + 1); *pc = 0; }
        snprintf(u->host, sizeof u->host, "%s", hostp);
    }
    char *semi = strchr(r, ';');
    if (semi) { snprintf(u->params, sizeof u->params, "%s", semi + 1); *semi = 0; }
    snprintf(u->path, sizeof u->path, "%s", r);
}
/* the URL's text (file URLs: file://localhost + path) */
static const char *url_text(qd_t *q, uint32_t o, char *b, size_t n)
{
    const char *p = qd_cf_url_path(q, o);
    if (!p) { b[0] = 0; return b; }
    if (p[0] == '/') snprintf(b, n, "file://localhost%s%s", p, qd_r32(q, o + 12) && p[strlen(p) - 1] != '/' ? "/" : "");
    else snprintf(b, n, "%s", p);
    return b;
}
static uint32_t url_from_text(qd_t *q, const char *s)
{
    if (!strncmp(s, "file://", 7)) {
        const char *p = s + 7;
        if (!strncmp(p, "localhost", 9)) p += 9;
        char d[4096];
        size_t k = 0;
        for (; *p && *p != '?' && *p != '#' && k < sizeof d - 1; p++) {
            if (p[0] == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) { char h[3] = { p[1], p[2], 0 }; d[k++] = (char)strtol(h, NULL, 16); p += 2; }
            else d[k++] = *p;
        }
        d[k] = 0;
        int dir = k > 1 && d[k - 1] == '/';
        if (dir) d[k - 1] = 0;
        return qd_cf_url(q, d, dir);
    }
    return qd_cf_url(q, s, 0);
}
static int url_ok(const char *s)
{
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) if (*p <= ' ' || *p == '"' || *p == '<' || *p == '>' || *p == '\\' || *p == '^' || *p == '`' || *p == '{' || *p == '|' || *p == '}' || *p >= 0x7F) return 0;
    return 1;
}
/* RFC 3986 relative resolution */
static void url_resolve(const char *base, const char *rel, char *out, size_t n)
{
    url_t b, r;
    url_parse(rel, &r);
    if (r.scheme[0]) { snprintf(out, n, "%s", rel); return; }
    url_parse(base, &b);
    if (rel[0] == '/' && rel[1] == '/') { snprintf(out, n, "%s:%s", b.scheme, rel); return; }
    char path[8192];
    if (!rel[0] || rel[0] == '#') { snprintf(out, n, "%.*s%s", (int)(strchr(base, '#') ? strchr(base, '#') - base : (long)strlen(base)), base, rel); return; }
    if (rel[0] == '?') { snprintf(path, sizeof path, "%s", b.path); }
    else if (rel[0] == '/') snprintf(path, sizeof path, "%s", r.path);
    else {
        snprintf(path, sizeof path, "%s", b.path);
        char *sl = strrchr(path, '/');
        if (sl) sl[1] = 0; else path[0] = 0;
        if (!path[0] && b.host[0]) strcpy(path, "/");
        strncat(path, r.path, sizeof path - strlen(path) - 1);
    }
    /* remove dot segments */
    char outp[8192] = "", *segs[1024];
    int ns = 0, lead = path[0] == '/', trail = 0;
    size_t pl = strlen(path);
    if (pl && (path[pl - 1] == '/' || (pl >= 2 && !strcmp(path + pl - 2, "/.")) || (pl >= 3 && !strcmp(path + pl - 3, "/..")))) trail = 1;
    for (char *t = strtok(path, "/"); t && ns < 1024; t = strtok(NULL, "/")) {
        if (!strcmp(t, ".")) continue;
        if (!strcmp(t, "..")) { if (ns) ns--; continue; }
        segs[ns++] = t;
    }
    size_t k = 0;
    if (lead) outp[k++] = '/';
    for (int i = 0; i < ns; i++) k += (size_t)snprintf(outp + k, sizeof outp - k, "%s%s", i ? "/" : "", segs[i]);
    if (trail && k && outp[k - 1] != '/') outp[k++] = '/', outp[k] = 0;
    char auth[1024] = "";
    if (b.host[0]) {
        if (b.port >= 0) snprintf(auth, sizeof auth, "//%s%s%s%s%s:%d", b.user, b.pass[0] ? ":" : "", b.pass, b.user[0] ? "@" : "", b.host, b.port);
        else snprintf(auth, sizeof auth, "//%s%s%s%s%s", b.user, b.pass[0] ? ":" : "", b.pass, b.user[0] ? "@" : "", b.host);
    } else if (!strcmp(b.scheme, "file")) strcpy(auth, "//");
    const char *qry = r.query[0] ? r.query : rel[0] == '?' ? r.query : "";
    snprintf(out, n, "%s:%s%s%s%s%s%s", b.scheme, auth, outp, qry[0] || strchr(rel, '?') ? "?" : "", qry, r.fragment[0] ? "#" : "", r.fragment);
}
static void urlc_alloc(qd_t *q) { RET(qd_cf_url(q, "", 0)); }
static void urlc_URLWithString(qd_t *q)
{
    const char *s = qd_ns_cstr(q, ARG(0));
    if (!s || !url_ok(s)) { RET(0); return; }
    if (SEL_IS("URLWithString:relativeToURL:") && ARG(1)) {
        char base[8192], out[8192];
        url_resolve(url_text(q, ARG(1), base, sizeof base), s, out, sizeof out);
        RET(ar(q, url_from_text(q, out)));
        return;
    }
    RET(ar(q, url_from_text(q, s)));
}
static void urli_initWithString(qd_t *q)
{
    const char *s = qd_ns_cstr(q, ARG(0));
    if (!s || !url_ok(s)) { RET(0); return; }
    char out[8192];
    if (SEL_IS("initWithString:relativeToURL:") && ARG(1)) { char base[8192]; url_resolve(url_text(q, ARG(1), base, sizeof base), s, out, sizeof out); s = out; }
    RET(url_from_text(q, s));
}
static void urlc_fileURL(qd_t *q)
{
    char b[4096];
    const char *p = S(q, ARG(0));
    if (p[0] != '/') { char cwd[2048]; snprintf(b, sizeof b, "%s/%s", getcwd(cwd, sizeof cwd) ? cwd : "", p); p = b; }
    uint32_t u = qd_cf_url(q, p, strstr(qd_str(q, A(1)), "isDirectory:") ? ARG(1) & 0xFF : 0);
    RET(qd_str(q, A(1))[0] == 'f' ? ar(q, u) : u);
}
static void url_absoluteString(qd_t *q) { char b[8192]; RET(str(q, url_text(q, SELF, b, sizeof b))); }
static void url_part(qd_t *q)
{
    char b[8192];
    url_t u;
    url_parse(url_text(q, SELF, b, sizeof b), &u);
    const char *sel = qd_str(q, A(1));
    const char *p = qd_cf_url_path(q, SELF);
    if (!strcmp(sel, "path") || !strcmp(sel, "relativePath")) {
        if (p && p[0] == '/') { RET(str(q, p)); return; }
        char d[4096];
        size_t k = 0;
        for (const char *s = u.path; *s && k < sizeof d - 1; s++) {
            if (s[0] == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) { char h[3] = { s[1], s[2], 0 }; d[k++] = (char)strtol(h, NULL, 16); s += 2; }
            else d[k++] = *s;
        }
        d[k] = 0;
        if (k > 1 && d[k - 1] == '/') d[k - 1] = 0;
        RET(str(q, d));
        return;
    }
    const char *v = !strcmp(sel, "scheme") ? u.scheme : !strcmp(sel, "host") ? u.host : !strcmp(sel, "query") ? u.query :
                    !strcmp(sel, "fragment") ? u.fragment : !strcmp(sel, "user") ? u.user : !strcmp(sel, "password") ? u.pass :
                    !strcmp(sel, "parameterString") ? u.params : NULL;
    if (!strcmp(sel, "resourceSpecifier")) { const char *c = strchr(b, ':'); RET(str(q, c ? c + 1 : b)); return; }
    if (!strcmp(sel, "port")) { RET(u.port >= 0 ? ar(q, qd_cf_number(q, u.port)) : 0); return; }
    RET(v && (*v || !strcmp(sel, "path")) ? str(q, v) : 0);
}
static void url_isFileURL(qd_t *q) { const char *p = qd_cf_url_path(q, SELF); RET(p && (p[0] == '/' || !strncmp(p, "file:", 5))); }
static void url_self(qd_t *q) { RET(SELF); }
static void url_isEqual(qd_t *q)
{
    char a[8192], b[8192];
    RET(ARG(0) == SELF || (ARG(0) && qd_cf_type(q, ARG(0)) == QD_TID_URL && !strcmp(url_text(q, SELF, a, sizeof a), url_text(q, ARG(0), b, sizeof b))));
}
static void url_hash(qd_t *q) { char b[8192]; uint32_t h = 5381; for (const char *s = url_text(q, SELF, b, sizeof b); *s; s++) h = h * 33 + (uint8_t)*s; RET(h); }
static void url_lastPathComponent(qd_t *q) { RET(qd_objc_send0(q, qd_objc_send0(q, SELF, "path"), "lastPathComponent")); }
static void url_pathExtension(qd_t *q) { RET(qd_objc_send0(q, qd_objc_send0(q, SELF, "path"), "pathExtension")); }
static void url_appendingPathComponent(qd_t *q)
{
    const char *p = qd_cf_url_path(q, SELF);
    char b[8192];
    if (p && p[0] == '/') { snprintf(b, sizeof b, "%s%s%s", p, p[strlen(p) - 1] == '/' ? "" : "/", S(q, ARG(0))); RET(ar(q, qd_cf_url(q, b, 0))); return; }
    snprintf(b, sizeof b, "%s%s%s", p ? p : "", p && p[0] && p[strlen(p) - 1] == '/' ? "" : "/", S(q, ARG(0)));
    RET(ar(q, url_from_text(q, b)));
}
static void url_baseURL(qd_t *q) { RET(0); }
static const qd_objc_method_t m_NSURL[] = {
    { "+alloc", urlc_alloc }, { "+allocWithZone:", urlc_alloc },
    { "+URLWithString:", urlc_URLWithString }, { "+URLWithString:relativeToURL:", urlc_URLWithString },
    { "-initWithString:", urli_initWithString }, { "-initWithString:relativeToURL:", urli_initWithString },
    { "+fileURLWithPath:", urlc_fileURL }, { "+fileURLWithPath:isDirectory:", urlc_fileURL },
    { "-initFileURLWithPath:", urlc_fileURL }, { "-initFileURLWithPath:isDirectory:", urlc_fileURL },
    { "-absoluteString", url_absoluteString }, { "-relativeString", url_absoluteString }, { "-description", url_absoluteString },
    { "-scheme", url_part }, { "-host", url_part }, { "-port", url_part }, { "-path", url_part }, { "-relativePath", url_part },
    { "-query", url_part }, { "-fragment", url_part }, { "-user", url_part }, { "-password", url_part },
    { "-parameterString", url_part }, { "-resourceSpecifier", url_part }, { "-isFileURL", url_isFileURL },
    { "-standardizedURL", url_self }, { "-absoluteURL", url_self }, { "-baseURL", url_baseURL },
    { "-isEqual:", url_isEqual }, { "-hash", url_hash }, { "-copyWithZone:", url_self }, { "-copy", url_self },
    { "-lastPathComponent", url_lastPathComponent }, { "-pathExtension", url_pathExtension },
    { "-URLByAppendingPathComponent:", url_appendingPathComponent },
    { NULL }
};
const char *qd_url_text(qd_t *q, uint32_t url, char *b, size_t n) { return url_text(q, url, b, n); }
uint32_t qd_url_from_text(qd_t *q, const char *s) { return url_from_text(q, s); }
void qd_url_resolve(const char *base, const char *rel, char *out, size_t n) { url_resolve(base, rel, out, n); }

/* ---- NSPropertyListSerialization ---- */
static void plsc_fromData(qd_t *q)
{
    /* propertyListFromData:mutabilityOption:format:errorDescription:, propertyListWithData:options:format:error: */
    uint32_t d = ARG(0), fmt = ARG(2);
    uint32_t n = qd_cf_data_len(q, d), p = qd_cf_data_ptr(q, d);
    uint32_t o = n ? qd_plist_parse(q, qd_ptr(q, p), n) : 0;
    if (fmt) qd_w32(q, fmt, n >= 8 && !memcmp(qd_ptr(q, p), "bplist00", 8) ? 200 : 100);
    RET(o ? ar(q, o) : 0);
}
static void plsc_dataFrom(qd_t *q)
{
    char *x = qd_plist_xml(q, ARG(0));
    RET(x ? ar(q, qd_cf_data(q, x, (uint32_t)strlen(x))) : 0);
    free(x);
}
static void plsc_valid(qd_t *q) { RET(1); }
static const qd_objc_method_t m_NSPropertyListSerialization[] = {
    { "+propertyListFromData:mutabilityOption:format:errorDescription:", plsc_fromData },
    { "+propertyListWithData:options:format:error:", plsc_fromData },
    { "+dataFromPropertyList:format:errorDescription:", plsc_dataFrom },
    { "+dataWithPropertyList:format:options:error:", plsc_dataFrom }, { "+propertyList:isValidForFormat:", plsc_valid },
    { NULL }
};

/* ---- the classes ---- */
const qd_objc_ncls_t qd_foundation_classes2[] = {
    { "NSDate", "NSObject", 12, m_NSDate }, { "NSCalendarDate", "NSDate", 12, m_NSCalendarDate },
    { "NSProcessInfo", "NSObject", 4, m_NSProcessInfo },
    { "NSFormatter", "NSObject", 4, m_NSFormatter }, { "NSNumberFormatter", "NSFormatter", 64, m_NSNumberFormatter },
    { "NSDecimalNumber", "NSNumber", 4, m_NSDecimalNumber },
    { "NSBundle", "NSObject", 16, m_NSBundle },
    { "NSUserDefaults", "NSObject", 4, m_NSUserDefaults },
    { "NSNotification", "NSObject", 16, m_NSNotification },
    { "NSNotificationCenter", "NSObject", 4, m_NSNotificationCenter },
    { "NSDistributedNotificationCenter", "NSNotificationCenter", 4, NULL },
    { "NSNotificationQueue", "NSObject", 4, m_NSNotificationQueue },
    { "NSFileManager", "NSObject", 8, m_NSFileManager },
    { "NSError", "NSObject", 16, m_NSError },
    { "NSException", "NSObject", 16, m_NSException },
    { "NSAssertionHandler", "NSObject", 4, m_NSAssertionHandler },
    { "NSThread", "NSObject", 24, m_NSThread },
    { "NSLock", "NSObject", 8, m_NSLock }, { "NSRecursiveLock", "NSLock", 8, NULL },
    { "NSCondition", "NSLock", 8, NULL }, { "NSConditionLock", "NSLock", 8, m_NSConditionLock },
    { "NSTimer", "NSObject", 8, m_NSTimer },
    { "NSRunLoop", "NSObject", 4, m_NSRunLoop },
    { "NSMethodSignature", "NSObject", 8, m_NSMethodSignature },
    { "NSInvocation", "NSObject", 52, m_NSInvocation },
    { "NSURL", "NSObject", 16, m_NSURL },
    { "NSPropertyListSerialization", "NSObject", 4, m_NSPropertyListSerialization },
    { NULL }
};
void qd_nsservices_init(qd_t *q) { qd_objc_add_methods(q, qd_objc_class(q, "NSObject"), m_NSObject_cat); }

/* ---- C functions ---- */
static void f_NSLog(qd_t *q)
{
    char *s = qd_format_objc(q, S(q, A(0)), 1, 0);
    fprintf(stderr, "%s\n", s);
    free(s);
}
static void f_NSLogv(qd_t *q)
{
    char *s = qd_format_objc(q, S(q, A(0)), 0, A(1));
    fprintf(stderr, "%s\n", s);
    free(s);
}
static void f_NSStringFromClass(qd_t *q) { RET(A(0) ? str(q, qd_str(q, qd_r32(q, A(0) + 8))) : 0); }
static void f_NSClassFromString(qd_t *q)
{
    const char *n = qd_ns_cstr(q, A(0));
    uint32_t c = n ? qd_objc_class(q, n) : 0;
    if (!c && n) c = qd_objc_native_class(q, n);
    RET(c);
}
static void f_NSSelectorFromString(qd_t *q) { const char *n = qd_ns_cstr(q, A(0)); RET(n ? qd_objc_sel(q, n) : 0); }
static void f_NSStringFromSelector(qd_t *q) { RET(A(0) ? str(q, qd_str(q, A(0))) : 0); }
static void f_NSHomeDirectory(qd_t *q) { RET(str(q, home())); }
static void f_NSUserName(qd_t *q) { RET(str(q, getenv("USER") ? getenv("USER") : "qrx")); }
static void f_NSFullUserName(qd_t *q) { RET(str(q, "QRX User")); }
static void f_NSTemporaryDirectory(qd_t *q)
{
    char b[4096];
    snprintf(b, sizeof b, "%s/tmp/", home_root());
    mkdirs(b);
    RET(str(q, b));
}
static void f_NSOpenStepRootDirectory(qd_t *q) { RET(str(q, "/")); }
/* NSSearchPathForDirectoriesInDomains(directory, domainMask, expandTilde) */
static void f_NSSearchPathForDirectoriesInDomains(qd_t *q)
{
    uint32_t dir = A(0), mask = A(1), a = qd_cf_array(q);
    const char *sub;
    switch (dir) {
    case 1: sub = "Applications"; break;
    case 2: sub = "Applications/Demos"; break;
    case 3: sub = "Developer/Applications"; break;
    case 4: sub = "Applications/Utilities"; break;
    case 5: sub = "Library"; break;
    case 6: sub = "Developer"; break;
    case 7: sub = "Users"; break;
    case 8: sub = "Library/Documentation"; break;
    case 9: sub = "Documents"; break;
    case 10: sub = "Library/CoreServices"; break;
    case 11: sub = "Library/Autosave Information"; break;
    case 12: sub = "Desktop"; break;
    case 13: sub = "Library/Caches"; break;
    case 14: sub = "Library/Application Support"; break;
    case 15: sub = "Downloads"; break;
    case 16: sub = "Library/Input Methods"; break;
    case 17: sub = "Movies"; break;
    case 18: sub = "Music"; break;
    case 19: sub = "Pictures"; break;
    case 21: sub = "Public"; break;
    case 22: sub = "Library/PreferencePanes"; break;
    default: sub = "Library"; break;
    }
    char b[4096];
    if (mask & 1) { snprintf(b, sizeof b, "%s/%s", home(), sub); qd_cf_array_append(q, a, qd_cf_string(q, b)); }
    if ((mask & 2) && dir != 9 && dir != 12 && dir != 15) { snprintf(b, sizeof b, "%s/%s", home_root(), sub); qd_cf_array_append(q, a, qd_cf_string(q, b)); }
    if ((mask & 8) && (dir == 5 || dir == 10 || dir == 1 || dir == 4)) { snprintf(b, sizeof b, "%s/System/%s", home_root(), sub); qd_cf_array_append(q, a, qd_cf_string(q, b)); }
    RET(ar(q, a));
}
/* geometry: NSRect/NSPoint/NSSize are floats passed as words; struct results through the pointer in r3 */
static float fw(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
static uint32_t wf(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }
static void put_rect(qd_t *q, uint32_t r, float x, float y, float w, float h) { qd_w32(q, r, wf(x)); qd_w32(q, r + 4, wf(y)); qd_w32(q, r + 8, wf(w)); qd_w32(q, r + 12, wf(h)); }
#define RX(i) fw(A(i))
static void f_NSEqualRects(qd_t *q) { RET(RX(0) == RX(4) && RX(1) == RX(5) && RX(2) == RX(6) && RX(3) == RX(7)); }
static void f_NSEqualPoints(qd_t *q) { RET(RX(0) == RX(2) && RX(1) == RX(3)); }
static void f_NSEqualSizes(qd_t *q) { RET(RX(0) == RX(2) && RX(1) == RX(3)); }
static void f_NSIsEmptyRect(qd_t *q) { RET(!(RX(2) > 0) || !(RX(3) > 0)); }
static void f_NSPointInRect(qd_t *q) { float x = RX(0), y = RX(1); RET(x >= RX(2) && y >= RX(3) && x < RX(2) + RX(4) && y < RX(3) + RX(5)); }
static void f_NSMouseInRect(qd_t *q)
{
    float x = RX(0), y = RX(1), ry = RX(3), rh = RX(5);
    int flipped = A(6) & 0xFF;
    RET(x >= RX(2) && x < RX(2) + RX(4) && (flipped ? y >= ry && y < ry + rh : y > ry && y <= ry + rh));
}
static void f_NSContainsRect(qd_t *q)
{
    RET(!(!(RX(6) > 0) || !(RX(7) > 0)) && RX(4) >= RX(0) && RX(5) >= RX(1) && RX(4) + RX(6) <= RX(0) + RX(2) && RX(5) + RX(7) <= RX(1) + RX(3));
}
static void f_NSIntersectsRect(qd_t *q)
{
    RET(RX(2) > 0 && RX(3) > 0 && RX(6) > 0 && RX(7) > 0 && RX(0) < RX(4) + RX(6) && RX(4) < RX(0) + RX(2) && RX(1) < RX(5) + RX(7) && RX(5) < RX(1) + RX(3));
}
static void f_NSIntersectionRect(qd_t *q)
{
    uint32_t r = A(0);
    float x = fmaxf(RX(1), RX(5)), y = fmaxf(RX(2), RX(6)), x2 = fminf(RX(1) + RX(3), RX(5) + RX(7)), y2 = fminf(RX(2) + RX(4), RX(6) + RX(8 < 8 ? 8 : 8));
    y2 = fminf(RX(2) + RX(4), RX(6) + fw(qd_arg(q, 8)));
    if (x2 <= x || y2 <= y) put_rect(q, r, 0, 0, 0, 0); else put_rect(q, r, x, y, x2 - x, y2 - y);
}
static void f_NSUnionRect(qd_t *q)
{
    uint32_t r = A(0);
    float ax = RX(1), ay = RX(2), aw = RX(3), ah = RX(4), bx = RX(5), by = RX(6), bw = RX(7), bh = fw(qd_arg(q, 8));
    if (!(aw > 0) || !(ah > 0)) { put_rect(q, r, bx, by, bw, bh); return; }
    if (!(bw > 0) || !(bh > 0)) { put_rect(q, r, ax, ay, aw, ah); return; }
    float x = fminf(ax, bx), y = fminf(ay, by), x2 = fmaxf(ax + aw, bx + bw), y2 = fmaxf(ay + ah, by + bh);
    put_rect(q, r, x, y, x2 - x, y2 - y);
}
static void f_NSInsetRect(qd_t *q) { put_rect(q, A(0), RX(1) + RX(5), RX(2) + RX(6), RX(3) - 2 * RX(5), RX(4) - 2 * RX(6)); }
static void f_NSOffsetRect(qd_t *q) { put_rect(q, A(0), RX(1) + RX(5), RX(2) + RX(6), RX(3), RX(4)); }
static void f_NSIntegralRect(qd_t *q)
{
    float x = RX(1), y = RX(2), w = RX(3), h = RX(4);
    if (!(w > 0) || !(h > 0)) { put_rect(q, A(0), 0, 0, 0, 0); return; }
    float x1 = floorf(x), y1 = floorf(y);
    put_rect(q, A(0), x1, y1, ceilf(x + w) - x1, ceilf(y + h) - y1);
}
static void f_NSDivideRect(qd_t *q)
{
    /* NSDivideRect(NSRect in (words 0-3), NSRect *slice, NSRect *rem, float amount, NSRectEdge edge) */
    float x = RX(0), y = RX(1), w = RX(2), h = RX(3), amt = (float)qd_farg(q, 0);
    uint32_t sl = A(4), rem = A(5), edge = A(7);
    float a;
    switch (edge) {
    case 0: a = fminf(amt, w); put_rect(q, sl, x, y, a, h); put_rect(q, rem, x + a, y, w - a, h); break;
    case 1: a = fminf(amt, h); put_rect(q, sl, x, y, w, a); put_rect(q, rem, x, y + a, w, h - a); break;
    case 2: a = fminf(amt, w); put_rect(q, sl, x + w - a, y, a, h); put_rect(q, rem, x, y, w - a, h); break;
    default: a = fminf(amt, h); put_rect(q, sl, x, y + h - a, w, a); put_rect(q, rem, x, y, w, h - a); break;
    }
}
static void f_NSStringFromRect(qd_t *q) { char b[128]; snprintf(b, sizeof b, "{{%g, %g}, {%g, %g}}", RX(0), RX(1), RX(2), RX(3)); RET(str(q, b)); }
static void f_NSStringFromPoint(qd_t *q) { char b[64]; snprintf(b, sizeof b, "{%g, %g}", RX(0), RX(1)); RET(str(q, b)); }
static void f_NSStringFromSize(qd_t *q) { char b[64]; snprintf(b, sizeof b, "{%g, %g}", RX(0), RX(1)); RET(str(q, b)); }
static void f_NSStringFromRange(qd_t *q) { char b[64]; snprintf(b, sizeof b, "{%u, %u}", A(0), A(1)); RET(str(q, b)); }
static void scan_floats(const char *s, float *v, int n)
{
    int k = 0;
    while (*s && k < n) {
        while (*s && !(isdigit((unsigned char)*s) || *s == '-' || *s == '.')) s++;
        if (!*s) break;
        char *e;
        v[k++] = strtof(s, &e);
        s = e;
    }
    while (k < n) v[k++] = 0;
}
static void f_NSRectFromString(qd_t *q) { float v[4]; scan_floats(S(q, A(1)), v, 4); put_rect(q, A(0), v[0], v[1], v[2], v[3]); }
static void f_NSPointFromString(qd_t *q) { float v[2]; scan_floats(S(q, A(1)), v, 2); qd_w32(q, A(0), wf(v[0])); qd_w32(q, A(0) + 4, wf(v[1])); }
static void f_NSRangeFromString(qd_t *q) { float v[2]; scan_floats(S(q, A(1)), v, 2); qd_w32(q, A(0), (uint32_t)v[0]); qd_w32(q, A(0) + 4, (uint32_t)v[1]); }
static void f_NSUnionRange(qd_t *q)
{
    uint32_t a = A(1), al = A(2), b = A(3), bl = A(4), lo = a < b ? a : b, hi = a + al > b + bl ? a + al : b + bl;
    qd_w32(q, A(0), lo);
    qd_w32(q, A(0) + 4, hi - lo);
}
static void f_NSIntersectionRange(qd_t *q)
{
    uint32_t a = A(1), al = A(2), b = A(3), bl = A(4), lo = a > b ? a : b, hi = a + al < b + bl ? a + al : b + bl;
    qd_w32(q, A(0), hi > lo ? lo : 0);
    qd_w32(q, A(0) + 4, hi > lo ? hi - lo : 0);
}
/* memory */
static void f_NSAllocateObject(qd_t *q) { RET(qd_objc_alloc(q, A(0), A(1))); }
static void f_NSDeallocateObject(qd_t *q) { (void)q; }
static void f_NSCopyObject(qd_t *q)
{
    uint32_t o = A(0), cls = o ? qd_r32(q, o) : 0, size = cls ? qd_r32(q, cls + 20) + A(1) : 0;
    uint32_t c = size ? qd_malloc(q, size) : 0;
    if (c) memcpy(qd_ptr(q, c), qd_ptr(q, o), size);
    RET(c);
}
static void f_NSIncrementExtraRefCount(qd_t *q) { qd_objc_retain(q, A(0)); }
static void f_NSDecrementExtraRefCountWasZero(qd_t *q)
{
    uint32_t n = qd_objc_retain_count(A(0));
    if (n <= 1) { RET(1); return; }
    qd_objc_release(q, A(0));
    RET(0);
}
static void f_NSExtraRefCount(qd_t *q) { RET(qd_objc_retain_count(A(0)) - 1); }
static void f_NSShouldRetainWithZone(qd_t *q) { RET(1); }
static void f_NSDefaultMallocZone(qd_t *q) { RET(0); }
static void f_NSZoneMalloc(qd_t *q) { RET(qd_malloc(q, A(1))); }
static void f_NSZoneCalloc(qd_t *q) { uint32_t n = A(1) * A(2), a = qd_malloc(q, n ? n : 4); memset(qd_ptr(q, a), 0, n); RET(a); }
static void f_NSZoneRealloc(qd_t *q) { RET(qd_realloc(q, A(1), A(2))); }
static void f_NSZoneFree(qd_t *q) { qd_free(q, A(1)); }
static void f_NSZoneFromPointer(qd_t *q) { RET(0); }
static void f_NSPageSize(qd_t *q) { RET(4096); }
static void f_NSRoundUpToMultipleOfPageSize(qd_t *q) { RET((A(0) + 4095) & ~4095u); }
static void f_NSRealMemoryAvailable(qd_t *q) { RET(0x40000000u); }
static void f_NSGetSizeAndAlignment(qd_t *q)
{
    const char *t = qd_str(q, A(0));
    uint32_t sz = t && (*t == 'd' || *t == 'q' || *t == 'Q') ? 8 : t && (*t == 'c' || *t == 'C') ? 1 : t && (*t == 's' || *t == 'S') ? 2 : 4;
    if (A(1)) qd_w32(q, A(1), sz);
    if (A(2)) qd_w32(q, A(2), sz);
    RET(t ? A(0) + 1 : 0);
}
/* map tables (NSMapTable C API): a dictionary keyed by the pointer */
static void f_NSCreateMapTable(qd_t *q) { RET(qd_cf_dict(q)); }
static uint32_t ptr_key(qd_t *q, uint32_t k) { return qd_cf_number(q, (double)k); }
static void f_NSMapInsert(qd_t *q) { qd_cf_dict_set(q, A(0), ptr_key(q, A(1)), A(2)); }
static void f_NSMapGet(qd_t *q) { int i = qd_cf_dict_find(q, A(0), ptr_key(q, A(1))); RET(i >= 0 ? qd_cf_dict_value(q, A(0), (uint32_t)i) : 0); }
static void f_NSMapRemove(qd_t *q) { int i = qd_cf_dict_find(q, A(0), ptr_key(q, A(1))); if (i >= 0) qd_cf_dict_remove_at(q, A(0), (uint32_t)i); }
static void f_NSCountMapTable(qd_t *q) { RET(qd_cf_dict_count(q, A(0))); }
static void f_NSFreeMapTable(qd_t *q) { (void)q; }
static void f_NSResetMapTable(qd_t *q) { while (qd_cf_dict_count(q, A(0))) qd_cf_dict_remove_at(q, A(0), 0); }

static void str_init(qd_t *q, uint32_t a, const char *s) { qd_w32(q, a, qd_cf_string(q, s)); }
#define NSSTR(sym, text) static void init_##sym(qd_t *q, uint32_t a) { str_init(q, a, text); }
NSSTR(NSInternalInconsistencyException, "NSInternalInconsistencyException")
NSSTR(NSInvalidArgumentException, "NSInvalidArgumentException")
NSSTR(NSRangeException, "NSRangeException")
NSSTR(NSGenericException, "NSGenericException")
NSSTR(NSMallocException, "NSMallocException")
NSSTR(NSObjectNotAvailableException, "NSObjectNotAvailableException")
NSSTR(NSDestinationInvalidException, "NSDestinationInvalidException")
NSSTR(NSFileHandleOperationException, "NSFileHandleOperationException")
NSSTR(NSInvalidUnarchiveOperationException, "NSInvalidUnarchiveOperationException")
NSSTR(NSDefaultRunLoopMode, "kCFRunLoopDefaultMode")
NSSTR(NSRunLoopCommonModes, "kCFRunLoopCommonModes")
NSSTR(NSLocalizedDescriptionKey, "NSLocalizedDescription")
NSSTR(NSLocalizedFailureReasonErrorKey, "NSLocalizedFailureReason")
NSSTR(NSLocalizedRecoverySuggestionErrorKey, "NSLocalizedRecoverySuggestion")
NSSTR(NSUnderlyingErrorKey, "NSUnderlyingError")
NSSTR(NSFilePathErrorKey, "NSFilePath")
NSSTR(NSErrorFailingURLStringKey, "NSErrorFailingURLStringKey")
NSSTR(NSURLErrorFailingURLErrorKey, "NSErrorFailingURLKey")
NSSTR(NSURLErrorFailingURLStringErrorKey, "NSErrorFailingURLStringKey")
NSSTR(NSPOSIXErrorDomain, "NSPOSIXErrorDomain")
NSSTR(NSOSStatusErrorDomain, "NSOSStatusErrorDomain")
NSSTR(NSCocoaErrorDomain, "NSCocoaErrorDomain")
NSSTR(NSMachErrorDomain, "NSMachErrorDomain")
NSSTR(NSURLErrorDomain, "NSURLErrorDomain")
NSSTR(NSFileType, "NSFileType")
NSSTR(NSFileSize, "NSFileSize")
NSSTR(NSFileModificationDate, "NSFileModificationDate")
NSSTR(NSFileCreationDate, "NSFileCreationDate")
NSSTR(NSFilePosixPermissions, "NSFilePosixPermissions")
NSSTR(NSFileTypeDirectory, "NSFileTypeDirectory")
NSSTR(NSFileTypeRegular, "NSFileTypeRegular")
NSSTR(NSFileTypeSymbolicLink, "NSFileTypeSymbolicLink")
NSSTR(NSFileHFSTypeCode, "NSFileHFSTypeCode")
NSSTR(NSFileHFSCreatorCode, "NSFileHFSCreatorCode")
NSSTR(NSFileSystemFreeSize, "NSFileSystemFreeSize")
NSSTR(NSFileSystemSize, "NSFileSystemSize")
NSSTR(NSFileExtensionHidden, "NSFileExtensionHidden")
NSSTR(NSFileOwnerAccountName, "NSFileOwnerAccountName")
NSSTR(NSFileImmutable, "NSFileImmutable")
NSSTR(NSFileBusy, "NSFileBusy")
NSSTR(NSUserDefaultsDidChangeNotification, "NSUserDefaultsDidChangeNotification")
NSSTR(NSThreadWillExitNotification, "NSThreadWillExitNotification")
NSSTR(NSWillBecomeMultiThreadedNotification, "NSWillBecomeMultiThreadedNotification")
NSSTR(NSBundleDidLoadNotification, "NSBundleDidLoadNotification")
NSSTR(NSLoadedClasses, "NSLoadedClasses")
NSSTR(NSGlobalDomain, "NSGlobalDomain")
NSSTR(NSArgumentDomain, "NSArgumentDomain")
NSSTR(NSRegistrationDomain, "NSRegistrationDomain")
NSSTR(NSTaskDidTerminateNotification, "NSTaskDidTerminateNotification")
NSSTR(NSFileHandleDataAvailableNotification, "NSFileHandleDataAvailableNotification")
NSSTR(NSFileHandleReadCompletionNotification, "NSFileHandleReadCompletionNotification")
NSSTR(NSFileHandleReadToEndOfFileCompletionNotification, "NSFileHandleReadToEndOfFileCompletionNotification")
NSSTR(NSFileHandleNotificationDataItem, "NSFileHandleNotificationDataItem")
NSSTR(NSSystemTimeZoneDidChangeNotification, "NSSystemTimeZoneDidChangeNotification")
NSSTR(NSCurrentLocaleDidChangeNotification, "kCFLocaleCurrentLocaleDidChangeNotification")
NSSTR(NSHTTPCookieManagerAcceptPolicyChangedNotification, "NSHTTPCookieManagerAcceptPolicyChangedNotification")
NSSTR(NSHTTPCookieManagerCookiesChangedNotification, "NSHTTPCookieManagerCookiesChangedNotification")
NSSTR(NSURLCredentialStorageChangedNotification, "NSURLCredentialStorageChangedNotification")
NSSTR(NSURLAuthenticationMethodDefault, "NSURLAuthenticationMethodDefault")
NSSTR(NSURLAuthenticationMethodHTMLForm, "NSURLAuthenticationMethodHTMLForm")
NSSTR(NSURLAuthenticationMethodHTTPBasic, "NSURLAuthenticationMethodHTTPBasic")
NSSTR(NSURLAuthenticationMethodHTTPDigest, "NSURLAuthenticationMethodHTTPDigest")
NSSTR(NSURLAuthenticationMethodNTLM, "NSURLAuthenticationMethodNTLM")
NSSTR(NSURLAuthenticationMethodNegotiate, "NSURLAuthenticationMethodNegotiate")
NSSTR(NSURLAuthenticationMethodClientCertificate, "NSURLAuthenticationMethodClientCertificate")
NSSTR(NSURLAuthenticationMethodServerTrust, "NSURLAuthenticationMethodServerTrust")
NSSTR(NSURLProtectionSpaceHTTP, "http")
NSSTR(NSURLProtectionSpaceHTTPS, "https")
NSSTR(NSURLProtectionSpaceFTP, "ftp")
NSSTR(NSURLProtectionSpaceHTTPProxy, "http")
NSSTR(NSURLProtectionSpaceHTTPSProxy, "https")
NSSTR(NSURLProtectionSpaceFTPProxy, "ftp")
NSSTR(NSURLProtectionSpaceSOCKSProxy, "SOCKS")
NSSTR(NSGrammarRange, "NSGrammarRange")
NSSTR(NSGrammarUserDescription, "NSGrammarUserDescription")
NSSTR(NSGrammarCorrections, "NSGrammarCorrections")
NSSTR(NSHTTPCookieName, "Name")
NSSTR(NSHTTPCookieValue, "Value")
NSSTR(NSHTTPCookieDomain, "Domain")
NSSTR(NSHTTPCookiePath, "Path")
NSSTR(NSHTTPCookieExpires, "Expires")
NSSTR(NSHTTPCookieSecure, "Secure")
NSSTR(NSHTTPCookieDiscard, "Discard")
NSSTR(NSHTTPCookieVersion, "Version")
NSSTR(NSHTTPCookieOriginURL, "OriginURL")
NSSTR(NSHTTPCookieMaximumAge, "Max-Age")
static void init_version(qd_t *q, uint32_t a) { dput(q, a, 677.27); }    /* Mac OS X 10.5.8 */
static void init_zero_point(qd_t *q, uint32_t a) { (void)q; (void)a; }
#define NSX(n) { "_" #n, NULL, 4, init_##n }
const qd_export_t qd_nsservices[] = {
    { "_NSLog", f_NSLog }, { "_NSLogv", f_NSLogv }, { "_NSStringFromClass", f_NSStringFromClass },
    { "_NSClassFromString", f_NSClassFromString }, { "_NSSelectorFromString", f_NSSelectorFromString },
    { "_NSStringFromSelector", f_NSStringFromSelector }, { "_NSHomeDirectory", f_NSHomeDirectory },
    { "_NSUserName", f_NSUserName }, { "_NSFullUserName", f_NSFullUserName }, { "_NSTemporaryDirectory", f_NSTemporaryDirectory },
    { "_NSOpenStepRootDirectory", f_NSOpenStepRootDirectory },
    { "_NSSearchPathForDirectoriesInDomains", f_NSSearchPathForDirectoriesInDomains },
    { "_NSEqualRects", f_NSEqualRects }, { "_NSEqualPoints", f_NSEqualPoints }, { "_NSEqualSizes", f_NSEqualSizes },
    { "_NSIsEmptyRect", f_NSIsEmptyRect }, { "_NSPointInRect", f_NSPointInRect }, { "_NSMouseInRect", f_NSMouseInRect },
    { "_NSContainsRect", f_NSContainsRect }, { "_NSIntersectsRect", f_NSIntersectsRect },
    { "_NSIntersectionRect", f_NSIntersectionRect }, { "_NSUnionRect", f_NSUnionRect }, { "_NSInsetRect", f_NSInsetRect },
    { "_NSOffsetRect", f_NSOffsetRect }, { "_NSIntegralRect", f_NSIntegralRect }, { "_NSDivideRect", f_NSDivideRect },
    { "_NSStringFromRect", f_NSStringFromRect }, { "_NSStringFromPoint", f_NSStringFromPoint },
    { "_NSStringFromSize", f_NSStringFromSize }, { "_NSStringFromRange", f_NSStringFromRange },
    { "_NSRectFromString", f_NSRectFromString }, { "_NSPointFromString", f_NSPointFromString },
    { "_NSSizeFromString", f_NSPointFromString }, { "_NSRangeFromString", f_NSRangeFromString },
    { "_NSUnionRange", f_NSUnionRange }, { "_NSIntersectionRange", f_NSIntersectionRange },
    { "_NSAllocateObject", f_NSAllocateObject }, { "_NSDeallocateObject", f_NSDeallocateObject },
    { "_NSCopyObject", f_NSCopyObject }, { "_NSIncrementExtraRefCount", f_NSIncrementExtraRefCount },
    { "_NSDecrementExtraRefCountWasZero", f_NSDecrementExtraRefCountWasZero }, { "_NSExtraRefCount", f_NSExtraRefCount },
    { "_NSShouldRetainWithZone", f_NSShouldRetainWithZone }, { "_NSDefaultMallocZone", f_NSDefaultMallocZone },
    { "_NSZoneMalloc", f_NSZoneMalloc }, { "_NSZoneCalloc", f_NSZoneCalloc }, { "_NSZoneRealloc", f_NSZoneRealloc },
    { "_NSZoneFree", f_NSZoneFree }, { "_NSZoneFromPointer", f_NSZoneFromPointer }, { "_NSPageSize", f_NSPageSize },
    { "_NSRoundUpToMultipleOfPageSize", f_NSRoundUpToMultipleOfPageSize }, { "_NSRealMemoryAvailable", f_NSRealMemoryAvailable },
    { "_NSGetSizeAndAlignment", f_NSGetSizeAndAlignment },
    { "_NSCreateMapTable", f_NSCreateMapTable }, { "_NSCreateMapTableWithZone", f_NSCreateMapTable },
    { "_NSMapInsert", f_NSMapInsert }, { "_NSMapInsertKnownAbsent", f_NSMapInsert }, { "_NSMapGet", f_NSMapGet },
    { "_NSMapRemove", f_NSMapRemove }, { "_NSCountMapTable", f_NSCountMapTable }, { "_NSFreeMapTable", f_NSFreeMapTable },
    { "_NSResetMapTable", f_NSResetMapTable },
    { "_NSFoundationVersionNumber", NULL, 8, init_version },
    { "_NSZeroPoint", NULL, 8, init_zero_point }, { "_NSZeroSize", NULL, 8, init_zero_point }, { "_NSZeroRect", NULL, 16, init_zero_point },
    { "_NSIntMapKeyCallBacks", NULL, 32 }, { "_NSNonOwnedPointerMapKeyCallBacks", NULL, 32 },
    { "_NSObjectMapValueCallBacks", NULL, 32 }, { "_NSNonOwnedPointerMapValueCallBacks", NULL, 32 },
    { "_NSIntMapValueCallBacks", NULL, 32 }, { "_NSObjectMapKeyCallBacks", NULL, 32 },
    { "_NSNonRetainedObjectMapValueCallBacks", NULL, 32 }, { "_NSOwnedPointerMapValueCallBacks", NULL, 32 },
    { "_NSIntegerMapKeyCallBacks", NULL, 32 }, { "_NSIntegerMapValueCallBacks", NULL, 32 },
    NSX(NSInternalInconsistencyException), NSX(NSInvalidArgumentException), NSX(NSRangeException), NSX(NSGenericException),
    NSX(NSMallocException), NSX(NSObjectNotAvailableException), NSX(NSDestinationInvalidException),
    NSX(NSFileHandleOperationException), NSX(NSInvalidUnarchiveOperationException),
    NSX(NSDefaultRunLoopMode), NSX(NSRunLoopCommonModes), NSX(NSLocalizedDescriptionKey), NSX(NSLocalizedFailureReasonErrorKey),
    NSX(NSLocalizedRecoverySuggestionErrorKey), NSX(NSUnderlyingErrorKey), NSX(NSFilePathErrorKey),
    NSX(NSErrorFailingURLStringKey), NSX(NSURLErrorFailingURLErrorKey), NSX(NSURLErrorFailingURLStringErrorKey),
    NSX(NSPOSIXErrorDomain), NSX(NSOSStatusErrorDomain), NSX(NSCocoaErrorDomain), NSX(NSMachErrorDomain), NSX(NSURLErrorDomain),
    NSX(NSFileType), NSX(NSFileSize), NSX(NSFileModificationDate), NSX(NSFileCreationDate), NSX(NSFilePosixPermissions),
    NSX(NSFileTypeDirectory), NSX(NSFileTypeRegular), NSX(NSFileTypeSymbolicLink), NSX(NSFileHFSTypeCode),
    NSX(NSFileHFSCreatorCode), NSX(NSFileSystemFreeSize), NSX(NSFileSystemSize), NSX(NSFileExtensionHidden),
    NSX(NSFileOwnerAccountName), NSX(NSFileImmutable), NSX(NSFileBusy),
    NSX(NSUserDefaultsDidChangeNotification), NSX(NSThreadWillExitNotification), NSX(NSWillBecomeMultiThreadedNotification),
    NSX(NSBundleDidLoadNotification), NSX(NSLoadedClasses), NSX(NSGlobalDomain), NSX(NSArgumentDomain), NSX(NSRegistrationDomain),
    NSX(NSTaskDidTerminateNotification), NSX(NSFileHandleDataAvailableNotification),
    NSX(NSFileHandleReadCompletionNotification), NSX(NSFileHandleReadToEndOfFileCompletionNotification),
    NSX(NSFileHandleNotificationDataItem), NSX(NSSystemTimeZoneDidChangeNotification), NSX(NSCurrentLocaleDidChangeNotification),
    NSX(NSHTTPCookieManagerAcceptPolicyChangedNotification), NSX(NSHTTPCookieManagerCookiesChangedNotification),
    NSX(NSURLCredentialStorageChangedNotification), NSX(NSURLAuthenticationMethodDefault),
    NSX(NSURLAuthenticationMethodHTMLForm), NSX(NSURLAuthenticationMethodHTTPBasic), NSX(NSURLAuthenticationMethodHTTPDigest),
    NSX(NSURLAuthenticationMethodNTLM), NSX(NSURLAuthenticationMethodNegotiate),
    NSX(NSURLAuthenticationMethodClientCertificate), NSX(NSURLAuthenticationMethodServerTrust),
    NSX(NSURLProtectionSpaceHTTP), NSX(NSURLProtectionSpaceHTTPS), NSX(NSURLProtectionSpaceFTP),
    NSX(NSURLProtectionSpaceHTTPProxy), NSX(NSURLProtectionSpaceHTTPSProxy), NSX(NSURLProtectionSpaceFTPProxy),
    NSX(NSURLProtectionSpaceSOCKSProxy), NSX(NSGrammarRange), NSX(NSGrammarUserDescription), NSX(NSGrammarCorrections),
    NSX(NSHTTPCookieName), NSX(NSHTTPCookieValue), NSX(NSHTTPCookieDomain), NSX(NSHTTPCookiePath), NSX(NSHTTPCookieExpires),
    NSX(NSHTTPCookieSecure), NSX(NSHTTPCookieDiscard), NSX(NSHTTPCookieVersion), NSX(NSHTTPCookieOriginURL),
    NSX(NSHTTPCookieMaximumAge),
    { NULL }
};
