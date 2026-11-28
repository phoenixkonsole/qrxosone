/* libintl for QRX OS One 64 (qrx/intl/qrxintl.c): reads GNU .mo catalogs. */
#ifndef QRX_LIBINTL_H
#define QRX_LIBINTL_H
#ifdef __cplusplus
extern "C" {
#endif
#define __USE_GNU_GETTEXT 1
#define __GNU_GETTEXT_SUPPORTED_REVISION(major) ((major) == 0 ? 1 : -1)
#define QRX_FA(n) __attribute__((__format_arg__(n)))
char *gettext(const char *msgid) QRX_FA(1);
char *dgettext(const char *domain, const char *msgid) QRX_FA(2);
char *dcgettext(const char *domain, const char *msgid, int category) QRX_FA(2);
char *ngettext(const char *msgid1, const char *msgid2, unsigned long n) QRX_FA(1);
char *dngettext(const char *domain, const char *msgid1, const char *msgid2, unsigned long n) QRX_FA(2);
char *dcngettext(const char *domain, const char *msgid1, const char *msgid2, unsigned long n, int category) QRX_FA(2);
char *textdomain(const char *domain);
char *bindtextdomain(const char *domain, const char *dir);
char *bind_textdomain_codeset(const char *domain, const char *codeset);
#ifdef __cplusplus
}
#endif
#endif
