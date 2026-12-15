/*
 * qrx_syslocale.h - the one language and region of QRX OS One, for every compatibility layer.
 *
 * The source is what the Locale editor (SYS:Prefs/Locale, "Language & Region" in QRX Settings)
 * saves: the IFF file Sys/locale.prefs (FORM PREF, chunk LCLE = struct LocalePrefs, big-endian).
 * Every runner reads it through this header and hands the same choice to its programs in their
 * own terms:
 *   - Windows (qrx-win32, qrx-win64): the LCID (0x0407), the names and separators GetLocaleInfo gives
 *   - Linux (qrx-x64, QRXLinuxRun):   LANG/LC_ALL/LANGUAGE ("de_DE.UTF-8")
 *   - AmigaOS 3/4, MorphOS:           locale.library's Locale and the catalogs ("deutsch")
 *   - Mac OS X (QRXDarwin):           AppleLanguages, AppleLocale, CFLocale ("de", "de_DE")
 *
 * Where the file is looked for, first hit wins:
 *   1. QRX_LOCALE (a POSIX name, "de_DE"): an override for one program or a test
 *   2. QRX_LOCALE_PREFS: the path of a locale.prefs
 *   3. in QRX OS One (AROS): ENV:Sys/locale.prefs, then ENVARC:Sys/locale.prefs
 *      on the host (QRXDarwin): $QRX_SYSROOT/Prefs/Env-Archive/Sys/locale.prefs (QRX_SYSROOT is
 *      the system tree the engine serves as SYS:, on the Pi /data/qrx64)
 *   4. LANG of the host process
 *   5. English, United States
 *
 * Header only, plain C99, no AROS headers: the runners are built for AROS and for Linux hosts.
 * Use: qrx_syslocale_t l; qrx_syslocale_get(&l);
 */
#ifndef QRX_SYSLOCALE_H
#define QRX_SYSLOCALE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    char iso[4];            /* ISO 639-1: "de" */
    char country[4];        /* ISO 3166-1: "DE" */
    char posix[24];         /* "de_DE.UTF-8" */
    char bcp47[12];         /* "de-DE" */
    char amiga[32];         /* the language's own name, the catalog drawer: "deutsch" */
    char english[24];       /* "German" */
    char native[24];        /* "Deutsch" */
    unsigned short lcid;    /* Windows: 0x0407 */
    /* the region, from the file where it has them (else from the country's defaults below) */
    char decimal[4];        /* "," */
    char group[4];          /* "." */
    char currency[8];       /* "EUR" in ISO 4217 */
    char currency_sign[8];  /* the sign in ISO-8859-1/CP1252 bytes: "\x80" for the euro, "$" */
    char date_short[40];    /* locale.library codes: "%d.%m.%Y" */
    char time_fmt[40];      /* "%H:%M:%S" */
    int metric;             /* 1 metric, 0 imperial */
    int monday_first;       /* 1 Monday, 0 Sunday */
    int telephone;          /* 49 */
    int from_prefs;         /* 1 when the choice came from locale.prefs */
} qrx_syslocale_t;

/* ------------------------------------------------------------------ the languages */
typedef struct {
    const char *aros;       /* the .language file of AROS (and lp_PreferredLanguages) */
    const char *amiga;      /* the native name: AmigaOS catalogs live in LOCALE:Catalogs/<this> */
    const char *iso, *english, *native;
    unsigned short primary; /* Windows primary language id */
    const char *country;    /* the default country */
} qrx_lang_t;

static const qrx_lang_t qrx_langs[] = {
    { "english",    "english",    "en", "English",    "English",    0x09, "US" },
    { "german",     "deutsch",    "de", "German",     "Deutsch",    0x07, "DE" },
    { "french",     "fran\xe7" "ais", "fr", "French", "Fran\xe7" "ais", 0x0C, "FR" },
    { "italian",    "italiano",   "it", "Italian",    "Italiano",   0x10, "IT" },
    { "spanish",    "espa\xf1" "ol", "es", "Spanish", "Espa\xf1" "ol", 0x0A, "ES" },
    { "dutch",      "nederlands", "nl", "Dutch",      "Nederlands", 0x13, "NL" },
    { "danish",     "dansk",      "da", "Danish",     "Dansk",      0x06, "DK" },
    { "swedish",    "svenska",    "sv", "Swedish",    "Svenska",    0x1D, "SE" },
    { "norwegian",  "norsk",      "no", "Norwegian",  "Norsk",      0x14, "NO" },
    { "finnish",    "suomi",      "fi", "Finnish",    "Suomi",      0x0B, "FI" },
    { "portuguese", "portugu\xea" "s", "pt", "Portuguese", "Portugu\xea" "s", 0x16, "PT" },
    { "portuguese-brazil", "portugu\xea" "s-brasil", "pt", "Portuguese", "Portugu\xea" "s", 0x16, "BR" },
    { "polish",     "polski",     "pl", "Polish",     "Polski",     0x15, "PL" },
    { "czech",      "czech",      "cs", "Czech",      "\xc8" "e\x9atina", 0x05, "CZ" },
    { "slovak",     "slovensky",  "sk", "Slovak",     "Sloven\xe8" "ina", 0x1B, "SK" },
    { "slovene",    "slovensko",  "sl", "Slovenian",  "Sloven\xb9" "\xe8" "ina", 0x24, "SI" },
    { "hungarian",  "magyar",     "hu", "Hungarian",  "Magyar",     0x0E, "HU" },
    { "croatian",   "hrvatski",   "hr", "Croatian",   "Hrvatski",   0x1A, "HR" },
    { "serbian",    "srpski",     "sr", "Serbian",    "Srpski",     0x1A, "RS" },
    { "romanian",   "romana",     "ro", "Romanian",   "Rom\xe2" "n\xe3", 0x18, "RO" },
    { "greek",      "greek",      "el", "Greek",      "Greek",      0x08, "GR" },
    { "russian",    "russian",    "ru", "Russian",    "Russian",    0x19, "RU" },
    { "turkish",    "t\xfc" "rk\xe7" "e", "tr", "Turkish", "T\xfc" "rk\xe7" "e", 0x1F, "TR" },
    { "icelandic",  "\xed" "slenska", "is", "Icelandic", "\xcd" "slenska", 0x0F, "IS" },
    { "maltese",    "malti",      "mt", "Maltese",    "Malti",      0x3A, "MT" },
    { "albanian",   "shqip",      "sq", "Albanian",   "Shqip",      0x1C, "AL" },
    { "catalan",    "catal\xe0",  "ca", "Catalan",    "Catal\xe0",  0x03, "ES" },
    { "basque",     "euskara",    "eu", "Basque",     "Euskara",    0x2D, "ES" },
    { "esperanto",  "esperanto",  "eo", "Esperanto",  "Esperanto",  0x8F, "US" },
    { "thai",       "thai",       "th", "Thai",       "Thai",       0x1E, "TH" },
};

/* ------------------------------------------------------------------ the countries */
typedef struct {
    int tel;                    /* cp_TelephoneCode */
    const char *iso, *currency, *sign, *date;
    int metric, monday;
} qrx_country_t;

static const qrx_country_t qrx_countries[] = {
    { 1,   "US", "USD", "$",    "%m/%d/%Y", 0, 0 },
    { 44,  "GB", "GBP", "\xa3", "%d/%m/%Y", 1, 1 },
    { 49,  "DE", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 43,  "AT", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 41,  "CH", "CHF", "CHF",  "%d.%m.%Y", 1, 1 },
    { 423, "LI", "CHF", "CHF",  "%d.%m.%Y", 1, 1 },
    { 352, "LU", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 33,  "FR", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 32,  "BE", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 377, "MC", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 39,  "IT", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 378, "SM", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 34,  "ES", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 376, "AD", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 31,  "NL", "EUR", "\x80", "%d-%m-%Y", 1, 1 },
    { 45,  "DK", "DKK", "kr",   "%d-%m-%Y", 1, 1 },
    { 46,  "SE", "SEK", "kr",   "%Y-%m-%d", 1, 1 },
    { 47,  "NO", "NOK", "kr",   "%d.%m.%Y", 1, 1 },
    { 358, "FI", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 354, "IS", "ISK", "kr",   "%d.%m.%Y", 1, 1 },
    { 351, "PT", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 55,  "BR", "BRL", "R$",   "%d/%m/%Y", 1, 0 },
    { 48,  "PL", "PLN", "z\xb3",  "%d.%m.%Y", 1, 1 },
    { 420, "CZ", "CZK", "K\xe8",  "%d.%m.%Y", 1, 1 },
    { 421, "SK", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 386, "SI", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 36,  "HU", "HUF", "Ft",   "%Y.%m.%d", 1, 1 },
    { 385, "HR", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 381, "RS", "RSD", "din",  "%d.%m.%Y", 1, 1 },
    { 40,  "RO", "RON", "lei",  "%d.%m.%Y", 1, 1 },
    { 30,  "GR", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 7,   "RU", "RUB", "RUB",  "%d.%m.%Y", 1, 1 },
    { 380, "UA", "UAH", "UAH",  "%d.%m.%Y", 1, 1 },
    { 90,  "TR", "TRY", "TL",   "%d.%m.%Y", 1, 1 },
    { 356, "MT", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 353, "IE", "EUR", "\x80", "%d/%m/%Y", 1, 1 },
    { 61,  "AU", "AUD", "$",    "%d/%m/%Y", 1, 1 },
    { 64,  "NZ", "NZD", "$",    "%d/%m/%Y", 1, 1 },
    { 81,  "JP", "JPY", "\xa5", "%Y/%m/%d", 1, 0 },
    { 82,  "KR", "KRW", "KRW",  "%Y.%m.%d", 1, 0 },
    { 86,  "CN", "CNY", "\xa5", "%Y-%m-%d", 1, 1 },
    { 886, "TW", "TWD", "NT$",  "%Y/%m/%d", 1, 0 },
    { 66,  "TH", "THB", "THB",  "%d/%m/%Y", 1, 0 },
    { 54,  "AR", "ARS", "$",    "%d/%m/%Y", 1, 0 },
    { 372, "EE", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 371, "LV", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 370, "LT", "EUR", "\x80", "%Y-%m-%d", 1, 1 },
    { 359, "BG", "BGN", "BGN",  "%d.%m.%Y", 1, 1 },
    { 387, "BA", "BAM", "KM",   "%d.%m.%Y", 1, 1 },
    { 382, "ME", "EUR", "\x80", "%d.%m.%Y", 1, 1 },
    { 373, "MD", "MDL", "MDL",  "%d.%m.%Y", 1, 1 },
    { 62,  "ID", "IDR", "Rp",   "%d/%m/%Y", 1, 0 },
    { 98,  "IR", "IRR", "IRR",  "%Y/%m/%d", 1, 0 },
    { 506, "CR", "CRC", "CRC",  "%d/%m/%Y", 1, 0 },
    { 509, "HT", "HTG", "HTG",  "%d/%m/%Y", 1, 0 },
    { 244, "AO", "AOA", "Kz",   "%d/%m/%Y", 1, 1 },
    { 238, "CV", "CVE", "CVE",  "%d/%m/%Y", 1, 1 },
    { 670, "TL", "USD", "$",    "%d/%m/%Y", 1, 0 },
};

/* Windows sublanguages that differ from the primary's first one (SUBLANG 1) */
static const struct { const char *iso, *country; unsigned short lcid; } qrx_lcids[] = {
    { "en", "GB", 0x0809 }, { "en", "AU", 0x0C09 }, { "en", "CA", 0x1009 }, { "en", "NZ", 0x1409 },
    { "en", "IE", 0x1809 }, { "de", "CH", 0x0807 }, { "de", "AT", 0x0C07 }, { "de", "LU", 0x1007 },
    { "de", "LI", 0x1407 }, { "fr", "BE", 0x080C }, { "fr", "CA", 0x0C0C }, { "fr", "CH", 0x100C },
    { "fr", "LU", 0x140C }, { "fr", "MC", 0x180C }, { "it", "CH", 0x0810 }, { "nl", "BE", 0x0813 },
    { "pt", "PT", 0x0816 }, { "pt", "BR", 0x0416 }, { "es", "ES", 0x0C0A }, { "es", "AR", 0x2C0A },
    { "es", "CR", 0x140A }, { "sv", "FI", 0x081D }, { "sr", "RS", 0x241A }, { "ca", "ES", 0x0403 },
};

static inline const qrx_lang_t *qrx_syslocale_lang(const char *name)
{
    size_t i;
    char n[40];
    if (!name || !*name) return NULL;
    snprintf(n, sizeof n, "%s", name);
    n[strcspn(n, ".")] = 0;                         /* "german.language" */
    for (i = 0; i < sizeof qrx_langs / sizeof qrx_langs[0]; i++)
        if (!strcasecmp(n, qrx_langs[i].aros) || !strcasecmp(n, qrx_langs[i].amiga) ||
            !strcasecmp(n, qrx_langs[i].english) || !strcasecmp(n, qrx_langs[i].native))
            return &qrx_langs[i];
    if (strlen(n) == 2 || (strlen(n) > 2 && (n[2] == '_' || n[2] == '-'))) {   /* "de", "de_DE" */
        for (i = 0; i < sizeof qrx_langs / sizeof qrx_langs[0]; i++)
            if (!strncasecmp(n, qrx_langs[i].iso, 2)) return &qrx_langs[i];
    }
    return NULL;
}

static inline const qrx_country_t *qrx_syslocale_country(const char *iso, int tel)
{
    size_t i;
    for (i = 0; i < sizeof qrx_countries / sizeof qrx_countries[0]; i++)
        if ((iso && !strcasecmp(iso, qrx_countries[i].iso)) || (!iso && tel && tel == qrx_countries[i].tel))
            return &qrx_countries[i];
    return NULL;
}

/* fills the fields that follow from language and country (the region fields only where empty) */
static inline void qrx_syslocale_finish(qrx_syslocale_t *l, const qrx_lang_t *g, const qrx_country_t *c)
{
    size_t i;
    if (!g) g = &qrx_langs[0];
    if (!c) c = qrx_syslocale_country(g->country, 0);
    snprintf(l->iso, sizeof l->iso, "%s", g->iso);
    snprintf(l->country, sizeof l->country, "%s", c ? c->iso : g->country);
    snprintf(l->amiga, sizeof l->amiga, "%s", g->amiga);
    snprintf(l->english, sizeof l->english, "%s", g->english);
    snprintf(l->native, sizeof l->native, "%s", g->native);
    snprintf(l->posix, sizeof l->posix, "%s_%s.UTF-8", l->iso, l->country);
    snprintf(l->bcp47, sizeof l->bcp47, "%s-%s", l->iso, l->country);
    l->lcid = (unsigned short)(0x0400 | g->primary);
    for (i = 0; i < sizeof qrx_lcids / sizeof qrx_lcids[0]; i++)
        if (!strcmp(qrx_lcids[i].iso, l->iso) && !strcmp(qrx_lcids[i].country, l->country)) l->lcid = qrx_lcids[i].lcid;
    if (c) {
        if (!l->currency[0]) snprintf(l->currency, sizeof l->currency, "%s", c->currency);
        if (!l->currency_sign[0]) snprintf(l->currency_sign, sizeof l->currency_sign, "%s", c->sign);
        if (!l->date_short[0]) snprintf(l->date_short, sizeof l->date_short, "%s", c->date);
        if (l->metric < 0) l->metric = c->metric;
        if (l->monday_first < 0) l->monday_first = c->monday;
        if (!l->telephone) l->telephone = c->tel;
    }
    if (!l->decimal[0]) {   /* the countries of the comma */
        int dot = !strcmp(l->country, "US") || !strcmp(l->country, "GB") || !strcmp(l->country, "AU") ||
                  !strcmp(l->country, "NZ") || !strcmp(l->country, "IE") || !strcmp(l->country, "JP") ||
                  !strcmp(l->country, "KR") || !strcmp(l->country, "CN") || !strcmp(l->country, "TW") ||
                  !strcmp(l->country, "TH") || !strcmp(l->country, "MT") || !strcmp(l->country, "CH") ||
                  !strcmp(l->country, "LI");
        strcpy(l->decimal, dot ? "." : ",");
        strcpy(l->group, !strcmp(l->country, "CH") || !strcmp(l->country, "LI") ? "'" : dot ? "," : ".");
    }
    if (!l->time_fmt[0]) strcpy(l->time_fmt, !strcmp(l->country, "US") ? "%I:%M:%S %p" : "%H:%M:%S");
    if (l->metric < 0) l->metric = 1;
    if (l->monday_first < 0) l->monday_first = 1;
}

/* a POSIX name ("de_DE.UTF-8", "de", "C"): 0 when it says nothing */
static inline int qrx_syslocale_from_posix(qrx_syslocale_t *l, const char *s)
{
    char cc[4] = "";
    const qrx_lang_t *g;
    if (!s || !*s || !strcmp(s, "C") || !strcmp(s, "POSIX") || !strncmp(s, "C.", 2)) return 0;
    g = qrx_syslocale_lang(s);
    if (!g) return 0;
    if (strlen(s) >= 5 && (s[2] == '_' || s[2] == '-')) { cc[0] = (char)(s[3] & ~0x20); cc[1] = (char)(s[4] & ~0x20); cc[2] = 0; }
    qrx_syslocale_finish(l, g, cc[0] ? qrx_syslocale_country(cc, 0) : NULL);
    if (cc[0] && !qrx_syslocale_country(cc, 0)) {   /* a country without a row: its name all the same */
        snprintf(l->country, sizeof l->country, "%s", cc);
        snprintf(l->posix, sizeof l->posix, "%s_%s.UTF-8", l->iso, l->country);
        snprintf(l->bcp47, sizeof l->bcp47, "%s-%s", l->iso, l->country);
    }
    return 1;
}

static inline unsigned qrx_be32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }

/* the date codes of the Locale editor that this header passes on as they are, %d.%m.%Y style */
static inline void qrx_syslocale_str(char *dst, size_t n, const unsigned char *src, size_t max)
{
    size_t k = 0;
    while (k < max && src[k]) k++;
    if (k >= n) k = n - 1;
    memcpy(dst, src, k);
    dst[k] = 0;
}

/* locale.prefs: 1 when it held a language */
static inline int qrx_syslocale_from_prefs(qrx_syslocale_t *l, const char *path)
{
    unsigned char buf[2048], *lcle = NULL;
    size_t n, pos;
    FILE *f = path ? fopen(path, "rb") : NULL;
    const qrx_lang_t *g = NULL;
    const qrx_country_t *c;
    int i;
    if (!f) return 0;
    n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (n < 12 || memcmp(buf, "FORM", 4) || memcmp(buf + 8, "PREF", 4)) return 0;
    for (pos = 12; pos + 8 <= n; ) {
        unsigned len = qrx_be32(buf + pos + 4);
        if (!memcmp(buf + pos, "LCLE", 4) && pos + 8 + 860 <= n && len >= 860) { lcle = buf + pos + 8; break; }
        pos += 8 + len + (len & 1);
    }
    if (!lcle) return 0;
    for (i = 0; i < 10 && !g; i++) {                 /* lp_PreferredLanguages[10][30] at 48 */
        char name[31];
        memcpy(name, lcle + 48 + i * 30, 30);
        name[30] = 0;
        g = qrx_syslocale_lang(name);
    }
    if (!g) g = &qrx_langs[0];                       /* only a region: English in it */
    {
        const unsigned char *r = lcle + 356;          /* lp_RegionData */
        int tel = (int)qrx_be32(r + 20);
        c = qrx_syslocale_country(NULL, tel);
        l->telephone = tel;
        l->metric = r[24] == 0 ? 1 : 0;              /* MS_ISO 0, MS_AMERICAN 1, MS_IMPERIAL 2 */
        qrx_syslocale_str(l->date_short, sizeof l->date_short, r + 265, 40);   /* cp_ShortDateFormat */
        qrx_syslocale_str(l->time_fmt, sizeof l->time_fmt, r + 145, 40);       /* cp_TimeFormat */
        qrx_syslocale_str(l->decimal, sizeof l->decimal, r + 345, 10);
        qrx_syslocale_str(l->group, sizeof l->group, r + 355, 10);
        qrx_syslocale_str(l->currency_sign, sizeof l->currency_sign, r + 447, 10);   /* cp_MonCS */
        qrx_syslocale_str(l->currency, sizeof l->currency, r + 467, 10);             /* cp_MonIntCS "EUR " */
        l->currency[strcspn(l->currency, " ")] = 0;
        l->monday_first = r[503] == 1 ? 1 : r[503] == 0 ? 0 : -1;   /* CT_7SUN 0, CT_7MON 1 */
    }
    qrx_syslocale_finish(l, g, c);
    l->from_prefs = 1;
    return 1;
}

static inline void qrx_syslocale_get(qrx_syslocale_t *l)
{
    const char *e;
    char path[512];
    memset(l, 0, sizeof *l);
    l->metric = l->monday_first = -1;
    if ((e = getenv("QRX_LOCALE")) && qrx_syslocale_from_posix(l, e)) return;
    if ((e = getenv("QRX_LOCALE_PREFS")) && qrx_syslocale_from_prefs(l, e)) return;
#ifdef __AROS__
    if (qrx_syslocale_from_prefs(l, "ENV:Sys/locale.prefs")) return;
    if (qrx_syslocale_from_prefs(l, "ENVARC:Sys/locale.prefs")) return;
#else
    e = getenv("QRX_SYSROOT");
    snprintf(path, sizeof path, "%s/Prefs/Env-Archive/Sys/locale.prefs", e && *e ? e : "/data/qrx64");
    if (qrx_syslocale_from_prefs(l, path)) return;
#endif
    (void)path;
    memset(l, 0, sizeof *l);
    l->metric = l->monday_first = -1;
    if ((e = getenv("LANG")) && qrx_syslocale_from_posix(l, e)) return;
    memset(l, 0, sizeof *l);
    l->metric = l->monday_first = -1;
    qrx_syslocale_finish(l, &qrx_langs[0], NULL);
}

#endif
