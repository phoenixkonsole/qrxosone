/* QRX OS One - qrx-win32/qrx-win64 HLE: calls of Windows Vista and later that current
 * programs (MSVC 2015+ runtime, installers, Chromium-based programs) make. Only calls whose
 * structures are the same in 32 and 64 bit live here; the x64 bridge has the others. */
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <stdio.h>
#include "qrxwin.h"

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define UNUSED (void)w; (void)a

static uint32_t fwd(qwin *w, const char *dll, const char *name, uint32_t *a)
{
    const qhle *e = qw_find_hle(dll, name);
    return e ? e->fn(w, a) : 0;
}
/* a wide string argument as an ANSI copy in guest memory (freed by the caller) */
static uint32_t to_ansi(qwin *w, uint32_t ws)
{
    wchar16 t[600];
    char s[600];
    uint32_t p, i;
    if (!ws) return 0;
    qw_rd_wstr(w, ws, t, 600); w2a(s, t, 600);
    p = qw_alloc(w, (uint32_t)strlen(s) + 1);
    for (i = 0; i <= strlen(s); i++) x86_wr8(C, p + i, (uint8_t)s[i]);
    return p;
}

FN(m_OpenMutexW) { uint32_t n = to_ansi(w, a[2]), b[3] = { a[0], a[1], n }, r = fwd(w, "kernel32", "OpenMutexA", b); qw_free(w, n); return r; }
FN(m_OpenEventW) { uint32_t n = to_ansi(w, a[2]), b[3] = { a[0], a[1], n }, r = fwd(w, "kernel32", "OpenEventA", b); qw_free(w, n); return r; }
FN(m_MapViewOfFileEx) { return fwd(w, "kernel32", "MapViewOfFile", a); }
FN(m_LCMapStringEx) { uint32_t b[6] = { 0x409, a[1], a[2], a[3], a[4], a[5] }; return fwd(w, "kernel32", "LCMapStringW", b); }
/* GetLocaleInfoEx(name, type, buf, size): NULL (LOCALE_NAME_USER_DEFAULT) and the system's own name
   answer for the system's language, other names as US English */
FN(m_GetLocaleInfoEx) {
    uint32_t b[4] = { 0x409, a[1], a[2], a[3] };
    if (!a[0]) b[0] = w->lang;
    else if (qw_sysloc.iso[0] && qw_sysloc.lcid == w->lang) {
        wchar16 t[16];
        int k, n = qw_rd_wstr(w, a[0], t, 16), same = n == (int)strlen(qw_sysloc.bcp47);
        for (k = 0; same && k < n; k++) same = t[k] == (wchar16)(uint8_t)qw_sysloc.bcp47[k];
        if (same) b[0] = w->lang;
    }
    return fwd(w, "kernel32", "GetLocaleInfoW", b);
}
/* GetUserDefaultLocaleName(buf, size): the system's language ("de-DE"; QRX_LANG/-l: German or English) */
FN(m_GetUserDefaultLocaleName) {
    const char *n = qw_sysloc.iso[0] && qw_sysloc.lcid == w->lang ? qw_sysloc.bcp47 : (w->lang & 0x3FF) == 7 ? "de-DE" : "en-US";
    uint32_t i, len = (uint32_t)strlen(n) + 1;
    if (a[1] < len) return 0;
    for (i = 0; i < len; i++) x86_wr16(C, a[0] + i * 2u, (uint16_t)(uint8_t)n[i]);
    return len;
}
FN(m_one) { UNUSED; return 1; }
FN(m_zero) { UNUSED; return 0; }
FN(m_EnumSystemLocalesW) { UNUSED; return 1; }
/* EnumSystemLocalesA(proc, flags): the one locale, US English, as "00000409" */
FN(m_EnumSystemLocalesA) {
    static uint32_t s;
    static const char id[] = "00000409";
    uint32_t i;
    if (!a[0]) { w->last_error = 87; return 0; }
    if (!s) s = qw_alloc(w, sizeof(id));
    for (i = 0; i < sizeof(id); i++) x86_wr8(C, s + i, (uint8_t)id[i]);
    qw_call(w, a[0], 1, s, 0, 0, 0);
    return 1;
}
FN(m_ShellExecuteW) { UNUSED; return 33; }                           /* > 32: "started" */
FN(m_IsValidLocaleName) { UNUSED; return 1; }
FN(m_GetConsoleMode) { if (a[1]) WR32(a[1], 3); return 1; }
FN(m_ReadConsoleW) { if (a[3]) WR32(a[3], 0); UNUSED; return 0; }
/* SHGetFolderPath(hwnd, csidl, token, flags, path): the user's folders below C:\users\qrx */
static const char *folder_of(uint32_t csidl)
{
    switch (csidl & 0xFF) {
    case 0x1A: return "C:\\users\\qrx\\AppData\\Roaming";                 /* CSIDL_APPDATA */
    case 0x1C: return "C:\\users\\qrx\\AppData\\Local";                   /* CSIDL_LOCAL_APPDATA */
    case 0x23: return "C:\\ProgramData";                                  /* CSIDL_COMMON_APPDATA */
    case 0x05: return "C:\\users\\qrx\\Documents";                        /* CSIDL_PERSONAL */
    case 0x10: return "C:\\users\\qrx\\Desktop";                          /* CSIDL_DESKTOPDIRECTORY */
    case 0x00: return "C:\\users\\qrx\\Desktop";
    case 0x28: return "C:\\users\\qrx";                                   /* CSIDL_PROFILE */
    case 0x24: return "C:\\windows";                                      /* CSIDL_WINDOWS */
    case 0x25: case 0x29: return "C:\\windows\\system32";                 /* CSIDL_SYSTEM(X86) */
    case 0x26: case 0x2A: return "C:\\Program Files";                     /* CSIDL_PROGRAM_FILES(X86) */
    case 0x0D: return "C:\\users\\qrx\\Music";
    case 0x07: return "C:\\users\\qrx\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs\\Startup";
    case 0x02: return "C:\\users\\qrx\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs";
    case 0x0B: return "C:\\users\\qrx\\AppData\\Roaming\\Microsoft\\Windows\\Start Menu";
    case 0x20: return "C:\\users\\qrx\\AppData\\Local\\Microsoft\\Windows\\INetCache";
    /* the all-users folders (NSIS SetShellVarContext all, MSI ALLUSERS=1): the QRX start menu lists these too */
    case 0x16: return "C:\\ProgramData\\Microsoft\\Windows\\Start Menu";          /* CSIDL_COMMON_STARTMENU */
    case 0x17: return "C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs"; /* CSIDL_COMMON_PROGRAMS */
    case 0x18: return "C:\\ProgramData\\Microsoft\\Windows\\Start Menu\\Programs\\Startup"; /* CSIDL_COMMON_STARTUP */
    case 0x19: return "C:\\users\\Public\\Desktop";                               /* CSIDL_COMMON_DESKTOPDIRECTORY */
    case 0x2E: return "C:\\users\\Public\\Documents";                             /* CSIDL_COMMON_DOCUMENTS */
    default: return "C:\\users\\qrx";
    }
}
static void make_dirs(qwin *w, const char *win)
{
    char part[600], host[1200];
    size_t i;
    for (i = 3; win[i - 1]; i++) {
        if (win[i] != '\\' && win[i]) continue;
        memcpy(part, win, i); part[i] = 0;
        qw_fs_map(w, part, host, sizeof(host));
        mkdir(host, 0777);
    }
}
static uint32_t folder_path(qwin *w, uint32_t csidl, uint32_t out, int wide)
{
    const char *p = folder_of(csidl);
    size_t i;
    make_dirs(w, p);
    for (i = 0; i <= strlen(p); i++) { if (wide) x86_wr16(C, out + (uint32_t)i * 2u, (uint8_t)p[i]); else x86_wr8(C, out + (uint32_t)i, (uint8_t)p[i]); }
    return 0;                                                            /* S_OK */
}
/* SHGetKnownFolderPath(rfid, flags, token, PWSTR *path): the known folders on the CSIDL ones; the path from CoTaskMemAlloc */
static const struct { uint32_t d1; uint16_t d2, d3; const char *path; uint32_t csidl; } g_known[] = {
    { 0x3EB685DB, 0x65F9, 0x4CF6, NULL, 0x1A }, { 0xF1B32785, 0x6FBA, 0x4FCF, NULL, 0x1C }, { 0x62AB5D82, 0xFDC1, 0x4DC3, NULL, 0x23 },
    { 0xFDD39AD0, 0x238F, 0x46AF, NULL, 0x05 }, { 0xB4BFCC3A, 0xDB2C, 0x424C, NULL, 0x10 }, { 0x5E6C858F, 0x0E22, 0x4760, NULL, 0x28 },
    { 0xF38BF404, 0x1D43, 0x42F2, NULL, 0x24 }, { 0x1AC14E77, 0x02E7, 0x4E5D, NULL, 0x25 }, { 0xD65231B0, 0xB2F1, 0x4857, NULL, 0x29 },
    { 0x905E63B6, 0xC1BF, 0x494E, NULL, 0x26 }, { 0x7C5A40EF, 0xA0FB, 0x4BFC, NULL, 0x2A }, { 0x4BD8D571, 0x6D19, 0x48D3, NULL, 0x0D },
    { 0xA77F5D77, 0x2E2B, 0x44C3, NULL, 0x02 }, { 0x625B53C3, 0xAB48, 0x4EC1, NULL, 0x0B }, { 0xB97D20BB, 0xF46A, 0x4C97, NULL, 0x07 },
    { 0x352481E8, 0x33BE, 0x4251, NULL, 0x20 },
    { 0xA520A1A4, 0x1780, 0x4FF6, "C:\\users\\qrx\\AppData\\LocalLow", 0 }, { 0x374DE290, 0x123F, 0x4565, "C:\\users\\qrx\\Downloads", 0 },
    { 0x33E28130, 0x4E1E, 0x4676, "C:\\users\\qrx\\Pictures", 0 }, { 0x18989B1D, 0x99B5, 0x455B, "C:\\users\\qrx\\Videos", 0 },
    { 0xFD228CB7, 0xAE11, 0x4AE3, "C:\\windows\\Fonts", 0 }, { 0x5CD7AEE2, 0x2219, 0x4A67, "C:\\users\\qrx\\AppData\\Local\\Programs", 0 },
    { 0x0762D272, 0xC50A, 0x4BB0, "C:\\users\\qrx\\Contacts", 0 }, { 0x1777F761, 0x68AD, 0x4D8A, "C:\\users\\qrx\\Favorites", 0 },
    { 0xDFDF76A2, 0xC82A, 0x4D63, "C:\\users\\Public", 0 }, { 0x8983036C, 0x27C0, 0x404B, "C:\\users\\qrx\\AppData\\Roaming\\Microsoft\\Windows\\SendTo", 0 },
};
FN(m_SHGetKnownFolderPath)
{
    uint32_t d1 = RD32(a[0]), d23 = RD32(a[0] + 4), i, k, n, p;
    const char *path = NULL;
    if (a[3]) WR32(a[3], 0);
    for (i = 0; i < sizeof g_known / sizeof g_known[0]; i++)
        if (g_known[i].d1 == d1 && g_known[i].d2 == (d23 & 0xFFFF) && g_known[i].d3 == (d23 >> 16)) { path = g_known[i].path ? g_known[i].path : folder_of(g_known[i].csidl); break; }
    if (!path) { qw_log(w, "SHGetKnownFolderPath: unknown folder %08x-%04x-%04x", d1, d23 & 0xFFFF, d23 >> 16); return 0x80070002u; }
    make_dirs(w, path);
    n = (uint32_t)strlen(path);
    p = qw_alloc(w, n * 2u + 2u);
    for (k = 0; k <= n; k++) x86_wr16(C, p + k * 2u, (uint8_t)path[k]);
    if (a[3]) WR32(a[3], p);
    return 0;
}
/* CoTaskMemAlloc/Realloc/Free on the HLE heap */
FN(m_CoTaskMemAlloc) { return qw_alloc(w, a[0] ? a[0] : 1); }
FN(m_CoTaskMemFree) { if (a[0]) qw_free(w, a[0]); return 0; }
FN(m_CoTaskMemRealloc)
{
    uint32_t p, old = a[0] ? qw_size(w, a[0]) : 0, i;
    if (!a[1]) { if (a[0]) qw_free(w, a[0]); return 0; }
    p = qw_alloc(w, a[1]);
    for (i = 0; p && i < old && i < a[1]; i++) x86_wr8(C, p + i, x86_rd8(C, a[0] + i));
    if (a[0]) qw_free(w, a[0]);
    return p;
}
FN(m_SHGetFolderPathW) { return folder_path(w, a[1], a[4], 1); }
FN(m_SHGetFolderPathA) { return folder_path(w, a[1], a[4], 0); }
FN(m_SHGetSpecialFolderPathW) { folder_path(w, a[2], a[1], 1); return 1; }
FN(m_SHGetSpecialFolderPathA) { folder_path(w, a[2], a[1], 0); return 1; }
FN(m_SHCreateDirectoryExW) { wchar16 t[600]; char s[600]; qw_rd_wstr(w, a[1], t, 600); w2a(s, t, 600); make_dirs(w, s); return 0; }
FN(m_GetTempPathW) { static const char *p = "C:\\windows\\temp\\"; uint32_t i, n = (uint32_t)strlen(p); make_dirs(w, "C:\\windows\\temp"); if (a[0] <= n) return n + 1; for (i = 0; i <= n; i++) x86_wr16(C, a[1] + i * 2u, (uint8_t)p[i]); return n; }
/* GetDpiForMonitor(monitor, type, dpiX*, dpiY*), GetScaleFactorForMonitor(monitor, scale*): 96 DPI, 100 % */
FN(m_GetDpiForMonitor) { UNUSED; if (a[2]) WR32(a[2], 96); if (a[3]) WR32(a[3], 96); return 0; }
FN(m_GetScaleFactorForMonitor) { UNUSED; if (a[1]) WR32(a[1], 100); return 0; }
FN(m_dpi96) { UNUSED; return 96; }
FN(m_GetAwarenessFromDpiAwarenessContext) { UNUSED; return 2; }       /* DPI_AWARENESS_PER_MONITOR_AWARE */
FN(m_AreDpiAwarenessContextsEqual) { UNUSED; return a[0] == a[1]; }
FN(m_GetProcessDpiAwareness) { UNUSED; if (a[1]) WR32(a[1], 2); return 0; }
FN(m_AdjustWindowRectExForDpi) { uint32_t b[4] = { a[0], a[1], a[2], a[3] }; return fwd(w, "user32", "AdjustWindowRectEx", b); }
FN(m_GetSystemMetricsForDpi) { uint32_t b[1] = { a[0] }; return fwd(w, "user32", "GetSystemMetrics", b); }
FN(m_SystemParametersInfoForDpi) { uint32_t b[4] = { a[0], a[1], a[2], a[3] }; return fwd(w, "user32", "SystemParametersInfoW", b); }
FN(m_GetGuiResources) { UNUSED; return 40; }                         /* GDI/USER objects in use: a few */
FN(m_CoInitializeEx) { UNUSED; return 0; }
FN(m_GetNamedSecurityInfoW) { int i; for (i = 3; i < 8; i++) if (a[i]) WR32(a[i], 0); return 0; }
FN(m_SetEntriesInAclW) { if (a[3]) WR32(a[3], 0); return 0; }

FN(m_GetFileVersionInfoSizeW)
{
    uint32_t n = to_ansi(w, a[0]), b[2] = { n, a[1] }, r = fwd(w, "version", "GetFileVersionInfoSizeA", b);
    if (!r && w->verbose) { char t[300]; qw_rd_str(w, n, t, sizeof t); qw_log(w, "GetFileVersionInfoSize(%s): no version", t); }
    qw_free(w, n);
    return r;
}
FN(m_GetFileVersionInfoW) { uint32_t n = to_ansi(w, a[0]), b[4] = { n, a[1], a[2], a[3] }, r = fwd(w, "version", "GetFileVersionInfoA", b); qw_free(w, n); return r; }
FN(m_GetFileVersionInfoSizeExW) { uint32_t n = to_ansi(w, a[1]), b[2] = { n, a[2] }, r = fwd(w, "version", "GetFileVersionInfoSizeA", b); qw_free(w, n); return r; }
FN(m_GetFileVersionInfoExW) { uint32_t n = to_ansi(w, a[1]), b[4] = { n, a[2], a[3], a[4] }, r = fwd(w, "version", "GetFileVersionInfoA", b); qw_free(w, n); return r; }

/* locales by name: one user locale, en-US */
FN(m_CompareStringEx) { uint32_t b[6] = { 0x409, a[1], a[2], a[3], a[4], a[5] }; return fwd(w, "kernel32", "CompareStringW", b); }
FN(m_LocaleNameToLCID) { UNUSED; return 0x409; }
FN(m_LCIDToLocaleName) { static const char n[] = "en-US"; uint32_t i; if (!a[1]) return 6; if (a[2] < 6) return 0; for (i = 0; i < 6; i++) x86_wr16(C, a[1] + i * 2u, (uint16_t)n[i]); return 6; }
/* GetDateFormatW/GetTimeFormatW(lcid, flags, SYSTEMTIME *, format, buffer, size): the short forms */
static uint32_t put_w(qwin *w, uint32_t buf, uint32_t n, const char *s)
{
    uint32_t L = (uint32_t)strlen(s) + 1, i;
    if (!n) return L;
    if (n < L) { w->last_error = 122; return 0; }
    for (i = 0; i < L; i++) x86_wr16(C, buf + i * 2u, (uint8_t)s[i]);
    return L;
}
static void sys_now(qwin *w, uint32_t st, int *y, int *mo, int *d, int *h, int *mi, int *se)
{
    if (st) { *y = x86_rd16(C, st); *mo = x86_rd16(C, st + 2); *d = x86_rd16(C, st + 6); *h = x86_rd16(C, st + 8); *mi = x86_rd16(C, st + 10); *se = x86_rd16(C, st + 12); }
    else { time_t t = time(NULL); struct tm *tm = localtime(&t); *y = tm->tm_year + 1900; *mo = tm->tm_mon + 1; *d = tm->tm_mday; *h = tm->tm_hour; *mi = tm->tm_min; *se = tm->tm_sec; }
}
FN(m_GetDateFormatW) { char t[32]; int y, mo, d, h, mi, se; sys_now(w, a[2], &y, &mo, &d, &h, &mi, &se); snprintf(t, sizeof(t), "%d/%d/%04d", mo, d, y); return put_w(w, a[4], a[5], t); }
FN(m_GetTimeFormatW) { char t[32]; int y, mo, d, h, mi, se; sys_now(w, a[2], &y, &mo, &d, &h, &mi, &se); snprintf(t, sizeof(t), "%d:%02d:%02d %s", h % 12 ? h % 12 : 12, mi, se, h < 12 ? "AM" : "PM"); return put_w(w, a[4], a[5], t); }
FN(m_GetDateFormatEx) { uint32_t b[6] = { 0x409, a[1], a[2], a[3], a[4], a[5] }; return m_GetDateFormatW(w, b); }
FN(m_GetTimeFormatEx) { uint32_t b[6] = { 0x409, a[1], a[2], a[3], a[4], a[5] }; return m_GetTimeFormatW(w, b); }

#define K(n, f, c) { "kernel32", n, c, f }
/* ---- the shell namespace over the drive: IShellFolder, IEnumIDList, IMalloc and ID lists.
 * An item ID is [u16 cb]['Q'][name\0]; an absolute list starts with the drive ("C:\"). Setup
 * programs list drives and folders with it (Diablo's folder picker) and turn the choice back
 * into a path with SHGetPathFromIDList. */
#include <dirent.h>
#include <strings.h>
#define SH_PATH 264
static void sh_wrs(qwin *w, uint32_t p, const char *s, uint32_t max) { uint32_t i; for (i = 0; i + 1 < max && s[i]; i++) x86_wr8(C, p + i, (uint8_t)s[i]); x86_wr8(C, p + i, 0); }
static void sh_join(char *out, size_t n, const char *base, const char *name)
{
    size_t L = strlen(base);
    if (!L) snprintf(out, n, "%s", name);
    else snprintf(out, n, "%s%s%s", base, base[L - 1] == '\\' ? "" : "\\", name);
}
/* the path an ID list names below base */
static void sh_pidl_path(qwin *w, uint32_t pidl, const char *base, char *out, size_t n)
{
    char cur[SH_PATH];
    int guard = 0;
    snprintf(cur, sizeof(cur), "%s", base);
    while (pidl && guard++ < 64) {
        uint16_t cb = x86_rd16(C, pidl);
        char name[SH_PATH], t[SH_PATH];
        if (cb < 4) break;
        if (x86_rd8(C, pidl + 2) == 'Q') { qw_rd_str(w, pidl + 3, name, (int)(cb - 3 < SH_PATH ? cb - 3 : SH_PATH)); sh_join(t, sizeof(t), cur, name); snprintf(cur, sizeof(cur), "%s", t); }
        pidl += cb;
    }
    snprintf(out, n, "%s", cur);
}
/* an ID list for a path (relative items, split at backslashes; a drive keeps its "\") */
static uint32_t sh_make_pidl(qwin *w, const char *path)
{
    char parts[32][SH_PATH];
    int np = 0, i;
    uint32_t total = 2, p, o;
    const char *s = path;
    while (*s && np < 32) {
        const char *e = strchr(s, '\\');
        size_t L = e ? (size_t)(e - s) : strlen(s);
        if (L) {
            snprintf(parts[np], SH_PATH, "%.*s", (int)L, s);
            if (L == 2 && s[1] == ':') strcat(parts[np], "\\");
            np++;
        }
        if (!e) break;
        s = e + 1;
    }
    for (i = 0; i < np; i++) total += 3u + (uint32_t)strlen(parts[i]) + 1u;
    p = qw_alloc(w, total);
    for (o = p, i = 0; i < np; i++) {
        uint16_t cb = (uint16_t)(3 + strlen(parts[i]) + 1);
        x86_wr16(C, o, cb); x86_wr8(C, o + 2, 'Q'); sh_wrs(w, o + 3, parts[i], cb - 3u);
        o += cb;
    }
    x86_wr16(C, o, 0);
    return p;
}
static uint32_t g_sf_vt, g_en_vt, g_ma_vt, g_malloc;
static void sh_vtables(qwin *w);
static uint32_t sh_new_folder(qwin *w, const char *path)
{
    uint32_t o;
    sh_vtables(w);
    o = qw_alloc(w, 8 + SH_PATH);
    WR32(o, g_sf_vt); WR32(o + 4, 1); sh_wrs(w, o + 8, path, SH_PATH);
    return o;
}
static void sh_folder_path(qwin *w, uint32_t o, char *out, size_t n) { qw_rd_str(w, o + 8, out, (int)n); }
/* the entries of a folder: the drive at the top, its folders (and files) below */
static int sh_list(qwin *w, const char *path, uint32_t flags, char names[][SH_PATH], int max)
{
    char host[1200];
    DIR *d;
    struct dirent *e;
    int n = 0, i, k;
    if (!path[0]) { if (max > 0) snprintf(names[n++], SH_PATH, "C:\\"); return n; }
    qw_fs_map(w, path, host, sizeof(host));
    if (!(d = opendir(host))) return 0;
    while ((e = readdir(d)) != NULL && n < max) {
        char full[1400];
        struct stat st;
        int dir;
        if (e->d_name[0] == '.') continue;
        snprintf(full, sizeof(full), "%s/%s", host, e->d_name);
        if (stat(full, &st)) continue;
        dir = S_ISDIR(st.st_mode);
        if ((dir && !(flags & 0x20u)) || (!dir && !(flags & 0x40u))) continue;
        snprintf(names[n++], SH_PATH, "%s", e->d_name);
    }
    closedir(d);
    for (i = 1; i < n; i++) for (k = i; k > 0 && strcasecmp(names[k - 1], names[k]) > 0; k--) { char t[SH_PATH]; memcpy(t, names[k], SH_PATH); memcpy(names[k], names[k - 1], SH_PATH); memcpy(names[k - 1], t, SH_PATH); }
    return n;
}
static int sh_is_dir(qwin *w, const char *path)
{
    char host[1200];
    struct stat st;
    if (!path[0]) return 1;
    qw_fs_map(w, path, host, sizeof(host));
    return !stat(host, &st) && S_ISDIR(st.st_mode);
}
FN(sf_QI) { WR32(a[2], a[0]); WR32(a[0] + 4, RD32(a[0] + 4) + 1); return 0; }
FN(sf_AddRef) { uint32_t r = RD32(a[0] + 4) + 1; WR32(a[0] + 4, r); return r; }
FN(sf_Release) { uint32_t r = RD32(a[0] + 4); if (r) r--; WR32(a[0] + 4, r); if (!r) qw_free(w, a[0]); return r; }
/* ParseDisplayName(this, hwnd, pbc, name, eaten, ppidl, attributes) */
FN(sf_ParseDisplayName) {
    wchar16 t[SH_PATH];
    char s[SH_PATH];
    qw_rd_wstr(w, a[3], t, SH_PATH); w2a(s, t, SH_PATH);
    if (a[4]) WR32(a[4], (uint32_t)strlen(s));
    if (a[6]) WR32(a[6], sh_is_dir(w, s) ? 0xF0000000u & RD32(a[6]) : 0);
    WR32(a[5], sh_make_pidl(w, s));
    return 0;
}
/* EnumObjects(this, hwnd, flags, ppenum) */
FN(sf_EnumObjects) {
    char path[SH_PATH];
    uint32_t e;
    sh_folder_path(w, a[0], path, sizeof(path));
    e = qw_alloc(w, 16 + SH_PATH);
    WR32(e, g_en_vt); WR32(e + 4, 1); WR32(e + 8, 0); WR32(e + 12, a[2] ? a[2] : 0x60u);
    sh_wrs(w, e + 16, path, SH_PATH);
    WR32(a[3], e);
    return 0;
}
/* BindToObject(this, pidl, pbc, riid, ppv) */
FN(sf_BindToObject) {
    char base[SH_PATH], path[SH_PATH];
    sh_folder_path(w, a[0], base, sizeof(base));
    sh_pidl_path(w, a[1], base, path, sizeof(path));
    if (!sh_is_dir(w, path)) { WR32(a[4], 0); return 0x80004005u; }
    WR32(a[4], sh_new_folder(w, path));
    return 0;
}
FN(sf_notimpl) { UNUSED; return 0x80004001u; }
/* CompareIDs(this, lparam, pidl1, pidl2): the order in the low word */
FN(sf_CompareIDs) {
    char p1[SH_PATH], p2[SH_PATH];
    int r;
    sh_pidl_path(w, a[2], "", p1, sizeof(p1));
    sh_pidl_path(w, a[3], "", p2, sizeof(p2));
    r = strcasecmp(p1, p2);
    return (uint32_t)(uint16_t)(int16_t)(r < 0 ? -1 : r > 0 ? 1 : 0);
}
/* GetAttributesOf(this, cidl, apidl, rgfInOut) */
FN(sf_GetAttributesOf) {
    char base[SH_PATH], path[SH_PATH];
    uint32_t want = RD32(a[3]), have = 0, i;
    sh_folder_path(w, a[0], base, sizeof(base));
    for (i = 0; i < a[1] || (!a[1] && i == 0); i++) {
        uint32_t at;
        sh_pidl_path(w, a[1] ? RD32(a[2] + i * 4u) : 0, base, path, sizeof(path));
        at = 0x40000000u | 0x00000004u;                                  /* SFGAO_FILESYSTEM | CANLINK */
        if (sh_is_dir(w, path)) at |= 0x20000000u | 0x80000000u | 0x10000000u;  /* FOLDER | HASSUBFOLDER | FILESYSANCESTOR */
        have = i ? (have & at) : at;
    }
    WR32(a[3], want & have);
    return 0;
}
FN(sf_GetUIObjectOf) { if (a[6]) WR32(a[6], 0); (void)w; return 0x80004001u; }
/* GetDisplayNameOf(this, pidl, flags, STRRET *): a plain string (STRRET_CSTR) */
FN(sf_GetDisplayNameOf) {
    char base[SH_PATH], path[SH_PATH];
    const char *s = path;
    sh_folder_path(w, a[0], base, sizeof(base));
    sh_pidl_path(w, a[1], base, path, sizeof(path));
    if (!(a[2] & 0x8000u)) {                                             /* not SHGDN_FORPARSING: the item's own name */
        size_t L = strlen(path);
        const char *b;
        if (L == 3 && path[1] == ':') { static char dn[16]; snprintf(dn, sizeof(dn), "(%c:)", path[0]); s = dn; }
        else if ((b = strrchr(path, '\\')) != NULL && b[1]) s = b + 1;
    }
    WR32(a[3], 2);
    sh_wrs(w, a[3] + 4, s, 260);
    return 0;
}
/* IEnumIDList::Next(this, celt, rgelt, fetched) */
FN(en_Next) {
    static char names[1024][SH_PATH];
    char path[SH_PATH];
    uint32_t idx = RD32(a[0] + 8), got = 0;
    int n;
    qw_rd_str(w, a[0] + 16, path, SH_PATH);
    n = sh_list(w, path, RD32(a[0] + 12), names, 1024);
    while (got < a[1] && (int)idx < n) {
        uint32_t L = (uint32_t)strlen(names[idx]), p = qw_alloc(w, 3u + L + 1u + 2u);
        x86_wr16(C, p, (uint16_t)(3u + L + 1u)); x86_wr8(C, p + 2, 'Q'); sh_wrs(w, p + 3, names[idx], L + 1u);
        x86_wr16(C, p + 3u + L + 1u, 0);
        WR32(a[2] + got * 4u, p);
        got++; idx++;
    }
    WR32(a[0] + 8, idx);
    if (a[3]) WR32(a[3], got);
    return got == a[1] ? 0u : 1u;
}
FN(en_Skip) { WR32(a[0] + 8, RD32(a[0] + 8) + a[1]); (void)w; return 0; }
FN(en_Reset) { WR32(a[0] + 8, 0); (void)w; return 0; }
FN(ma_Alloc) { (void)a; return qw_alloc(w, a[1] ? a[1] : 1); }
FN(ma_Realloc) {
    uint32_t p, old = a[1] ? qw_size(w, a[1]) : 0, i;
    if (!a[2]) { if (a[1]) qw_free(w, a[1]); return 0; }
    p = qw_alloc(w, a[2]);
    for (i = 0; p && i < old && i < a[2]; i++) x86_wr8(C, p + i, x86_rd8(C, a[1] + i));
    if (a[1]) qw_free(w, a[1]);
    return p;
}
FN(ma_Free) { if (a[1]) qw_free(w, a[1]); return 0; }
FN(ma_GetSize) { return a[1] ? qw_size(w, a[1]) : 0xFFFFFFFFu; }
FN(ma_DidAlloc) { UNUSED; return 1; }
FN(ma_one) { UNUSED; return 1; }
FN(ma_zero) { UNUSED; return 0; }
static void sh_vtables(qwin *w)
{
    static const char *sf[] = { "QI", "AddRef", "Release", "ParseDisplayName", "EnumObjects", "BindToObject", "BindToStorage", "CompareIDs",
                                "CreateViewObject", "GetAttributesOf", "GetUIObjectOf", "GetDisplayNameOf", "SetNameOf" };
    static const char *en[] = { "QI", "AddRef", "Release", "Next", "Skip", "Reset", "Clone" };
    static const char *ma[] = { "QI", "AddRef", "Release", "Alloc", "Realloc", "Free", "GetSize", "DidAlloc", "HeapMinimize" };
    char n[64];
    unsigned i;
    if (g_sf_vt) return;
    g_sf_vt = qw_alloc(w, 13 * 4); g_en_vt = qw_alloc(w, 7 * 4); g_ma_vt = qw_alloc(w, 9 * 4);
    for (i = 0; i < 13; i++) { snprintf(n, sizeof(n), "QrxShellFolder::%s", sf[i]); WR32(g_sf_vt + i * 4u, qw_thunk(w, "shell32", n)); }
    for (i = 0; i < 7; i++) { snprintf(n, sizeof(n), "QrxEnumIDList::%s", en[i]); WR32(g_en_vt + i * 4u, qw_thunk(w, "shell32", n)); }
    for (i = 0; i < 9; i++) { snprintf(n, sizeof(n), "QrxMalloc::%s", ma[i]); WR32(g_ma_vt + i * 4u, qw_thunk(w, "shell32", n)); }
    g_malloc = qw_alloc(w, 8); WR32(g_malloc, g_ma_vt); WR32(g_malloc + 4, 1);
}
FN(m_SHGetMalloc) { sh_vtables(w); WR32(a[0], g_malloc); return 0; }
/* CoGetMalloc(MEMCTX_TASK, IMalloc **): the same task allocator */
FN(m_CoGetMalloc) { sh_vtables(w); WR32(a[1], g_malloc); return 0; }
FN(m_SHGetDesktopFolder) { WR32(a[0], sh_new_folder(w, "")); return 0; }
/* SHGetSpecialFolderLocation(hwnd, csidl, ppidl): the desktop and My Computer are the root */
FN(m_SHGetSpecialFolderLocation) {
    uint32_t c = a[1] & 0xFF;
    if (c == 0 || c == 0x11) { uint32_t p = qw_alloc(w, 2); x86_wr16(C, p, 0); WR32(a[2], p); return 0; }
    make_dirs(w, folder_of(c));
    WR32(a[2], sh_make_pidl(w, folder_of(c)));
    return 0;
}
FN(m_SHGetPathFromIDListA) {
    char p[SH_PATH];
    sh_pidl_path(w, a[0], "", p, sizeof(p));
    if (!p[0]) { if (a[1]) x86_wr8(C, a[1], 0); return 0; }
    sh_wrs(w, a[1], p, 260);
    return 1;
}
FN(m_SHGetPathFromIDListW) {
    char p[SH_PATH];
    uint32_t i;
    sh_pidl_path(w, a[0], "", p, sizeof(p));
    for (i = 0; p[i] && i < 259; i++) x86_wr16(C, a[1] + i * 2u, (uint8_t)p[i]);
    x86_wr16(C, a[1] + i * 2u, 0);
    return p[0] != 0;
}
/* SHBrowseForFolder(BROWSEINFO *): no folder picker yet; answer as if the user cancelled */
FN(m_SHBrowseForFolder) { UNUSED; return 0; }
uint32_t qw_sh_fileop(qwin *w, uint32_t op, int wide);
FN(m_SHFileOperationA) { return qw_sh_fileop(w, a[0], 0); }
FN(m_SHFileOperationW) { return qw_sh_fileop(w, a[0], 1); }
FN(m_ILFree) { if (a[0]) qw_free(w, a[0]); return 0; }

/* ---- CLSID_ShellLink: IShellLinkA and IPersistFile. Setups make their Start menu entries
 * with it; Save writes a .lnk (MS-SHLLINK header with the target as relative path, the
 * working folder, arguments, description and icon as StringData). */
enum { SL_AVT = 0, SL_PFVT = 4, SL_WVT = 8, SL_REF = 12,   /* three interface vtables, then the shared state */
       SL_PATH = 16, SL_ARGS = SL_PATH + 260, SL_DIR = SL_ARGS + 260, SL_DESC = SL_DIR + 260, SL_ICON = SL_DESC + 260,
       SL_ICONIDX = SL_ICON + 260, SL_SHOW = SL_ICONIDX + 4, SL_HOTKEY = SL_SHOW + 4, SL_SIZE = SL_HOTKEY + 4 };
static uint32_t g_sl_vt, g_pf_vt, g_slw_vt;
static uint32_t sl_base(qwin *w, uint32_t this_)   /* IPersistFile sits 4 bytes in, IShellLinkW 8 */
{
    uint32_t v = RD32(this_);
    if (v == g_pf_vt) return this_ - 4u;
    if (v == g_slw_vt) return this_ - 8u;
    return this_;
}
/* a wide string into guest memory (at most max chars incl. the terminator) */
static void sh_wrws(qwin *w, uint32_t p, const char *s, uint32_t max) { uint32_t i; for (i = 0; i + 1 < max && s[i]; i++) x86_wr16(C, p + i * 2u, (uint8_t)s[i]); if (max) x86_wr16(C, p + i * 2u, 0); }
static int sl_guid(qwin *w, uint32_t g, uint32_t d1) { return RD32(g) == d1 && RD32(g + 4) == 0 && RD32(g + 8) == 0xC0u && RD32(g + 12) == 0x46000000u; }
FN(sl_QI) {
    uint32_t b = sl_base(w, a[0]);
    WR32(a[2], 0);
    if (sl_guid(w, a[1], 0) || sl_guid(w, a[1], 0x000214EEu)) WR32(a[2], b);           /* IUnknown, IShellLinkA */
    else if (sl_guid(w, a[1], 0x000214F9u)) WR32(a[2], b + 8u);                        /* IShellLinkW */
    else if (sl_guid(w, a[1], 0x0000010Bu) || sl_guid(w, a[1], 0x0000010Cu)) WR32(a[2], b + 4u);   /* IPersistFile, IPersist */
    else return 0x80004002u;
    WR32(b + SL_REF, RD32(b + SL_REF) + 1);
    return 0;
}
FN(sl_AddRef) { uint32_t b = sl_base(w, a[0]), r = RD32(b + SL_REF) + 1; WR32(b + SL_REF, r); return r; }
FN(sl_Release) { uint32_t b = sl_base(w, a[0]), r = RD32(b + SL_REF); if (r) r--; WR32(b + SL_REF, r); if (!r) qw_free(w, b); return r; }
static uint32_t sl_get(qwin *w, uint32_t b, int off, uint32_t out, uint32_t max)
{
    char s[260];
    b = sl_base(w, b);
    qw_rd_str(w, b + (uint32_t)off, s, sizeof(s));
    if (out && max) sh_wrs(w, out, s, max);
    return 0;
}
static uint32_t sl_put(qwin *w, uint32_t b, int off, uint32_t in)
{
    char s[260] = "";
    b = sl_base(w, b);
    if (in) qw_rd_str(w, in, s, sizeof(s));
    sh_wrs(w, b + (uint32_t)off, s, 260);
    return 0;
}
FN(sl_GetPath) { if (a[4] & 0) (void)0; if (a[3]) { uint32_t k; for (k = 0; k < 320; k += 4) WR32(a[3] + k, 0); } return sl_get(w, a[0], SL_PATH, a[1], a[2]); }
FN(sl_GetIDList) { uint32_t b = sl_base(w, a[0]); char s[260]; qw_rd_str(w, b + SL_PATH, s, sizeof(s)); WR32(a[1], sh_make_pidl(w, s)); return 0; }
FN(sl_SetIDList) { uint32_t b = sl_base(w, a[0]); char s[SH_PATH]; sh_pidl_path(w, a[1], "", s, sizeof(s)); sh_wrs(w, b + SL_PATH, s, 260); return 0; }
FN(sl_GetDescription) { return sl_get(w, a[0], SL_DESC, a[1], a[2]); }
FN(sl_SetDescription) { return sl_put(w, a[0], SL_DESC, a[1]); }
FN(sl_GetWorkingDirectory) { return sl_get(w, a[0], SL_DIR, a[1], a[2]); }
FN(sl_SetWorkingDirectory) { return sl_put(w, a[0], SL_DIR, a[1]); }
FN(sl_GetArguments) { return sl_get(w, a[0], SL_ARGS, a[1], a[2]); }
FN(sl_SetArguments) { return sl_put(w, a[0], SL_ARGS, a[1]); }
FN(sl_GetHotkey) { uint32_t b = sl_base(w, a[0]); x86_wr16(C, a[1], (uint16_t)RD32(b + SL_HOTKEY)); return 0; }
FN(sl_SetHotkey) { uint32_t b = sl_base(w, a[0]); WR32(b + SL_HOTKEY, a[1] & 0xFFFF); return 0; }
FN(sl_GetShowCmd) { uint32_t b = sl_base(w, a[0]); WR32(a[1], RD32(b + SL_SHOW)); return 0; }
FN(sl_SetShowCmd) { uint32_t b = sl_base(w, a[0]); WR32(b + SL_SHOW, a[1]); return 0; }
FN(sl_GetIconLocation) { uint32_t b = sl_base(w, a[0]); WR32(a[3], RD32(b + SL_ICONIDX)); return sl_get(w, a[0], SL_ICON, a[1], a[2]); }
FN(sl_SetIconLocation) { uint32_t b = sl_base(w, a[0]); WR32(b + SL_ICONIDX, a[2]); return sl_put(w, a[0], SL_ICON, a[1]); }
FN(sl_SetRelativePath) { UNUSED; return 0; }
FN(sl_Resolve) { UNUSED; return 0; }
FN(sl_SetPath) { return sl_put(w, a[0], SL_PATH, a[1]); }
/* IShellLinkW: the same object and state, strings as wide */
static uint32_t slw_get(qwin *w, uint32_t b, int off, uint32_t out, uint32_t cch)
{
    char s[260];
    b = sl_base(w, b);
    qw_rd_str(w, b + (uint32_t)off, s, sizeof(s));
    if (out && cch) sh_wrws(w, out, s, cch);
    return 0;
}
static uint32_t slw_put(qwin *w, uint32_t b, int off, uint32_t in)
{
    wchar16 t[260]; char s[260] = "";
    b = sl_base(w, b);
    if (in) { qw_rd_wstr(w, in, t, 260); w2a(s, t, 260); }
    sh_wrs(w, b + (uint32_t)off, s, 260);
    return 0;
}
FN(slw_GetPath) { if (a[3]) { uint32_t k; for (k = 0; k < 592; k += 4) WR32(a[3] + k, 0); } return slw_get(w, a[0], SL_PATH, a[1], a[2]); }
FN(slw_SetPath) { return slw_put(w, a[0], SL_PATH, a[1]); }
FN(slw_GetDescription) { return slw_get(w, a[0], SL_DESC, a[1], a[2]); }
FN(slw_SetDescription) { return slw_put(w, a[0], SL_DESC, a[1]); }
FN(slw_GetWorkingDirectory) { return slw_get(w, a[0], SL_DIR, a[1], a[2]); }
FN(slw_SetWorkingDirectory) { return slw_put(w, a[0], SL_DIR, a[1]); }
FN(slw_GetArguments) { return slw_get(w, a[0], SL_ARGS, a[1], a[2]); }
FN(slw_SetArguments) { return slw_put(w, a[0], SL_ARGS, a[1]); }
FN(slw_GetIconLocation) { uint32_t b = sl_base(w, a[0]); WR32(a[3], RD32(b + SL_ICONIDX)); return slw_get(w, a[0], SL_ICON, a[1], a[2]); }
FN(slw_SetIconLocation) { uint32_t b = sl_base(w, a[0]); WR32(b + SL_ICONIDX, a[2]); return slw_put(w, a[0], SL_ICON, a[1]); }
FN(slw_SetRelativePath) { UNUSED; return 0; }
FN(pf_GetClassID) { WR32(a[1], 0x00021401u); WR32(a[1] + 4, 0); WR32(a[1] + 8, 0xC0u); WR32(a[1] + 12, 0x46000000u); return 0; }
FN(pf_IsDirty) { UNUSED; return 0; }
/* .lnk files are little-endian whatever the host is (m68k64 is big-endian) */
static void le_put(uint8_t *p, uint32_t v, int n) { int i; for (i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t le_get(const uint8_t *p, int n) { uint32_t v = 0; int i; for (i = n - 1; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static void lnk_str(FILE *f, const char *s) { uint8_t n[2]; size_t L = strlen(s); le_put(n, (uint32_t)L, 2); fwrite(n, 2, 1, f); fwrite(s, 1, L, f); }
/* IPersistFile::Save(this, file (wide), remember) */
FN(pf_Save) {
    uint32_t b = sl_base(w, a[0]);
    wchar16 t[600];
    char win[600], host[1200], path[260], args[260], dir[260], desc[260], icon[260];
    FILE *f;
    uint8_t hdr[76];
    uint32_t flags = 0;
    if (!a[1]) return 0x80070057u;
    qw_rd_wstr(w, a[1], t, 600); w2a(win, t, 600);
    qw_rd_str(w, b + SL_PATH, path, 260); qw_rd_str(w, b + SL_ARGS, args, 260); qw_rd_str(w, b + SL_DIR, dir, 260);
    qw_rd_str(w, b + SL_DESC, desc, 260); qw_rd_str(w, b + SL_ICON, icon, 260);
    { char *s = strrchr(win, '\\'); if (s) { *s = 0; make_dirs(w, win); *s = '\\'; } }
    qw_fs_map(w, win, host, sizeof(host));
    if (!(f = fopen(host, "wb"))) { qw_log(w, "ShellLink: cannot write %s", win); return 0x80070005u; }
    if (desc[0]) flags |= 0x04u;                          /* HasName */
    if (path[0]) flags |= 0x08u;                          /* HasRelativePath */
    if (dir[0]) flags |= 0x10u;                           /* HasWorkingDir */
    if (args[0]) flags |= 0x20u;                          /* HasArguments */
    if (icon[0]) flags |= 0x40u;                          /* HasIconLocation */
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 0x4C;                                        /* HeaderSize, then LinkCLSID 00021401-0000-0000-C000-000000000046 */
    hdr[4] = 0x01; hdr[5] = 0x14; hdr[6] = 0x02; hdr[16] = 0xC0; hdr[23] = 0x46;
    le_put(hdr + 20, flags, 4);
    hdr[24] = 0x20;                                       /* FILE_ATTRIBUTE_ARCHIVE */
    { uint32_t v = RD32(b + SL_ICONIDX), sc = RD32(b + SL_SHOW) ? RD32(b + SL_SHOW) : 1, hk = RD32(b + SL_HOTKEY); le_put(hdr + 56, v, 4); le_put(hdr + 60, sc, 4); le_put(hdr + 64, hk, 2); }
    fwrite(hdr, 1, 76, f);
    if (desc[0]) lnk_str(f, desc);
    if (path[0]) lnk_str(f, path);
    if (dir[0]) lnk_str(f, dir);
    if (args[0]) lnk_str(f, args);
    if (icon[0]) lnk_str(f, icon);
    { uint8_t z[4] = { 0, 0, 0, 0 }; fwrite(z, 4, 1, f); }   /* TerminalBlock */
    fclose(f);
    if (w->verbose) qw_log(w, "ShellLink: %s -> %s %s", win, path, args);
    return 0;
}
/* Load reads our own links back (the target and arguments) */
FN(pf_Load) {
    uint32_t b = sl_base(w, a[0]);
    wchar16 t[600];
    char win[600], host[1200];
    uint8_t hdr[76];
    uint32_t flags;
    FILE *f;
    int k;
    static const int bit[5] = { 0x04, 0x08, 0x10, 0x20, 0x40 }, off[5] = { SL_DESC, SL_PATH, SL_DIR, SL_ARGS, SL_ICON };
    qw_rd_wstr(w, a[1], t, 600); w2a(win, t, 600);
    qw_fs_map(w, win, host, sizeof(host));
    if (!(f = fopen(host, "rb"))) return 0x80070002u;
    if (fread(hdr, 1, 76, f) != 76 || hdr[0] != 0x4C) { fclose(f); return 0x80004005u; }
    flags = le_get(hdr + 20, 4);
    if (flags & 1u) { uint8_t n[2]; if (fread(n, 2, 1, f) == 1) fseek(f, (long)le_get(n, 2), SEEK_CUR); }       /* LinkTargetIDList */
    if (flags & 2u) { uint8_t n[4]; if (fread(n, 4, 1, f) == 1 && le_get(n, 4) >= 4) fseek(f, (long)le_get(n, 4) - 4, SEEK_CUR); }   /* LinkInfo */
    for (k = 0; k < 5; k++) if (flags & (uint32_t)bit[k]) {
        uint8_t n2[2];
        uint16_t n;
        char s[260];
        size_t L;
        if (fread(n2, 2, 1, f) != 1) break;
        n = (uint16_t)le_get(n2, 2);
        L = (flags & 0x80u) ? 0 : n;
        if (flags & 0x80u) { uint16_t i; uint8_t ch[2]; for (i = 0; i < n; i++) { if (fread(ch, 2, 1, f) != 1) break; if (L < 259) s[L++] = (char)ch[0]; } }
        else { if (L > 259) { fseek(f, (long)(L - 259), SEEK_CUR); L = 259; } if (fread(s, 1, L, f) != L) L = 0; }
        s[L] = 0;
        sh_wrs(w, b + (uint32_t)off[k], s, 260);
    }
    fclose(f);
    return 0;
}
FN(pf_SaveCompleted) { UNUSED; return 0; }
FN(pf_GetCurFile) { if (a[1]) WR32(a[1], 0); (void)w; return 1; }
uint32_t qw_shelllink_new(qwin *w, uint32_t iid, uint32_t ppv)
{
    static const char *sl[] = { "QueryInterface", "AddRef", "Release", "GetPath", "GetIDList", "SetIDList", "GetDescription", "SetDescription",
                                "GetWorkingDirectory", "SetWorkingDirectory", "GetArguments", "SetArguments", "GetHotkey", "SetHotkey",
                                "GetShowCmd", "SetShowCmd", "GetIconLocation", "SetIconLocation", "SetRelativePath", "Resolve", "SetPath" };
    static const char *pf[] = { "QueryInterface", "AddRef", "Release", "GetClassID", "IsDirty", "Load", "Save", "SaveCompleted", "GetCurFile" };
    uint32_t o, k, q[3];
    char n[64];
    static const int wstr[11] = { 3, 6, 7, 8, 9, 10, 11, 16, 17, 18, 20 };   /* the W methods that differ from A: the string ones */
    if (!g_sl_vt) {
        g_sl_vt = qw_alloc(w, 21 * 4); g_pf_vt = qw_alloc(w, 9 * 4); g_slw_vt = qw_alloc(w, 21 * 4);
        for (k = 0; k < 21; k++) { snprintf(n, sizeof(n), "QrxShellLinkA::%s", sl[k]); WR32(g_sl_vt + k * 4u, qw_thunk(w, "shell32", n)); }
        for (k = 0; k < 9; k++) { snprintf(n, sizeof(n), "QrxPersistFile::%s", pf[k]); WR32(g_pf_vt + k * 4u, qw_thunk(w, "shell32", n)); }
        for (k = 0; k < 21; k++) { int wi = 0, z; for (z = 0; z < 11; z++) if (wstr[z] == (int)k) wi = 1;
            if (wi) { snprintf(n, sizeof(n), "QrxShellLinkW::%s", sl[k]); WR32(g_slw_vt + k * 4u, qw_thunk(w, "shell32", n)); }
            else WR32(g_slw_vt + k * 4u, RD32(g_sl_vt + k * 4u)); }   /* the rest are the same as A */
    }
    o = qw_alloc(w, SL_SIZE);
    for (k = 0; k < SL_SIZE; k += 4) WR32(o + k, 0);
    WR32(o + SL_AVT, g_sl_vt); WR32(o + SL_PFVT, g_pf_vt); WR32(o + SL_WVT, g_slw_vt); WR32(o + SL_REF, 0); WR32(o + SL_SHOW, 1);
    q[0] = o; q[1] = iid; q[2] = ppv;
    k = sl_QI(w, q);
    if (k) qw_free(w, o);
    return k;
}

/* ---- shlwapi Path functions, ANSI and wide: cw is the character size ---- */
static uint32_t ch_at(qwin *w, uint32_t p, uint32_t i, int cw) { return cw == 2 ? x86_rd16(C, p + i * 2u) : x86_rd8(C, p + i); }
static void ch_put(qwin *w, uint32_t p, uint32_t i, uint32_t c, int cw) { if (cw == 2) x86_wr16(C, p + i * 2u, (uint16_t)c); else x86_wr8(C, p + i, (uint8_t)c); }
static uint32_t slen(qwin *w, uint32_t p, int cw) { uint32_t n = 0; if (!p) return 0; while (n < 4096 && ch_at(w, p, n, cw)) n++; return n; }
static uint32_t p_name(qwin *w, uint32_t p, int cw)      /* start of the last component */
{
    uint32_t n = slen(w, p, cw), i, st = 0;
    for (i = 0; i < n; i++) { uint32_t c = ch_at(w, p, i, cw); if ((c == '\\' || c == '/' || c == ':') && i + 1 < n) st = i + 1; }
    return st;
}
static uint32_t p_ext(qwin *w, uint32_t p, int cw)       /* index of the '.', or the length */
{
    uint32_t n = slen(w, p, cw), i, e = n;
    for (i = p_name(w, p, cw); i < n; i++) { uint32_t c = ch_at(w, p, i, cw); if (c == '.') e = i; else if (c == ' ') e = n; }
    return e;
}
static uint32_t pfx(int cw, uint32_t p, uint32_t i) { return p + i * (uint32_t)cw; }
static uint32_t path_FindExtension(qwin *w, uint32_t *a, int cw) { return a[0] ? pfx(cw, a[0], p_ext(w, a[0], cw)) : 0; }
static uint32_t path_FindFileName(qwin *w, uint32_t *a, int cw) { return a[0] ? pfx(cw, a[0], p_name(w, a[0], cw)) : 0; }
static uint32_t path_RemoveExtension(qwin *w, uint32_t *a, int cw) { uint32_t e = p_ext(w, a[0], cw); if (e < slen(w, a[0], cw)) ch_put(w, a[0], e, 0, cw); return 1; }
static uint32_t path_RemoveFileSpec(qwin *w, uint32_t *a, int cw)
{
    uint32_t n = slen(w, a[0], cw), i, cut = 0;
    int found = 0;
    for (i = 0; i < n; i++) { uint32_t c = ch_at(w, a[0], i, cw); if (c == '\\' || c == '/') { cut = i; found = 1; } }
    if (!found) { if (n) { ch_put(w, a[0], 0, 0, cw); return 1; } return 0; }
    if (cut == 2 && ch_at(w, a[0], 1, cw) == ':') cut = 3;      /* "C:\" stays */
    else if (cut == 0) cut = 1;
    if (cut >= n) return 0;
    ch_put(w, a[0], cut, 0, cw);
    return 1;
}
static uint32_t path_AddBackslash(qwin *w, uint32_t *a, int cw)
{
    uint32_t n = slen(w, a[0], cw), c = n ? ch_at(w, a[0], n - 1, cw) : 0;
    if (n && c != '\\' && n < 259) { ch_put(w, a[0], n, '\\', cw); ch_put(w, a[0], n + 1, 0, cw); n++; }
    return pfx(cw, a[0], n);
}
static uint32_t path_RemoveBackslash(qwin *w, uint32_t *a, int cw)
{
    uint32_t n = slen(w, a[0], cw);
    if (n > 1 && ch_at(w, a[0], n - 1, cw) == '\\' && !(n == 3 && ch_at(w, a[0], 1, cw) == ':')) { ch_put(w, a[0], n - 1, 0, cw); n--; }
    return pfx(cw, a[0], n ? n - 1 : 0);
}
static uint32_t path_Append(qwin *w, uint32_t *a, int cw)   /* (path, more) */
{
    uint32_t n = slen(w, a[0], cw), m = slen(w, a[1], cw), i = 0;
    if (m && (ch_at(w, a[1], 0, cw) == '\\')) i = 1;
    if (n && ch_at(w, a[0], n - 1, cw) != '\\' && m > i) ch_put(w, a[0], n++, '\\', cw);
    for (; i < m && n < 259; i++) ch_put(w, a[0], n++, ch_at(w, a[1], i, cw), cw);
    ch_put(w, a[0], n, 0, cw);
    return 1;
}
static uint32_t path_Combine(qwin *w, uint32_t *a, int cw)  /* (out, dir, file) */
{
    uint32_t n = 0, i, m = slen(w, a[2], cw), b[2];
    if (m >= 2 && (ch_at(w, a[2], 1, cw) == ':' || (ch_at(w, a[2], 0, cw) == '\\' && ch_at(w, a[2], 1, cw) == '\\'))) {
        for (i = 0; i <= m; i++) ch_put(w, a[0], i, ch_at(w, a[2], i, cw), cw);
        return a[0];
    }
    if (a[1]) { n = slen(w, a[1], cw); for (i = 0; i < n && i < 259; i++) ch_put(w, a[0], i, ch_at(w, a[1], i, cw), cw); }
    ch_put(w, a[0], n < 259 ? n : 259, 0, cw);
    if (a[2]) { b[0] = a[0]; b[1] = a[2]; path_Append(w, b, cw); }
    return a[0];
}
static uint32_t path_IsRelative(qwin *w, uint32_t *a, int cw)
{
    uint32_t n = slen(w, a[0], cw);
    if (!n) return 1;
    if (ch_at(w, a[0], 0, cw) == '\\' || ch_at(w, a[0], 0, cw) == '/') return 0;
    return !(n >= 2 && ch_at(w, a[0], 1, cw) == ':');
}
static uint32_t path_StripPath(qwin *w, uint32_t *a, int cw)
{
    uint32_t st = p_name(w, a[0], cw), n = slen(w, a[0], cw), i;
    for (i = st; i <= n; i++) ch_put(w, a[0], i - st, ch_at(w, a[0], i, cw), cw);
    return 0;
}
static uint32_t path_RenameExtension(qwin *w, uint32_t *a, int cw)
{
    uint32_t e = p_ext(w, a[0], cw), m = slen(w, a[1], cw), i;
    if (e + m >= 260) return 0;
    for (i = 0; i <= m; i++) ch_put(w, a[0], e + i, ch_at(w, a[1], i, cw), cw);
    return 1;
}
static uint32_t path_attr(qwin *w, uint32_t *a, int cw)
{
    uint32_t b[1] = { a[0] };
    return fwd(w, "kernel32", cw == 2 ? "GetFileAttributesW" : "GetFileAttributesA", b);
}
static uint32_t path_FileExists(qwin *w, uint32_t *a, int cw) { return a[0] && path_attr(w, a, cw) != 0xFFFFFFFFu; }
static uint32_t path_IsDirectory(qwin *w, uint32_t *a, int cw) { uint32_t t = a[0] ? path_attr(w, a, cw) : 0xFFFFFFFFu; return t != 0xFFFFFFFFu && (t & 0x10u) ? 0x10u : 0; }
static uint32_t path_UnquoteSpaces(qwin *w, uint32_t *a, int cw)
{
    uint32_t n = slen(w, a[0], cw), i;
    if (n >= 2 && ch_at(w, a[0], 0, cw) == '"' && ch_at(w, a[0], n - 1, cw) == '"') {
        for (i = 1; i < n - 1; i++) ch_put(w, a[0], i - 1, ch_at(w, a[0], i, cw), cw);
        ch_put(w, a[0], n - 2, 0, cw);
    }
    return 0;
}
static uint32_t path_QuoteSpaces(qwin *w, uint32_t *a, int cw)
{
    uint32_t n = slen(w, a[0], cw), i, sp = 0;
    for (i = 0; i < n; i++) if (ch_at(w, a[0], i, cw) == ' ') sp = 1;
    if (!sp || n + 3 > 260) return 0;
    for (i = n; i > 0; i--) ch_put(w, a[0], i, ch_at(w, a[0], i - 1, cw), cw);
    ch_put(w, a[0], 0, '"', cw); ch_put(w, a[0], n + 1, '"', cw); ch_put(w, a[0], n + 2, 0, cw);
    return 1;
}
#define PATHFN(nm) FN(m_Path##nm##A) { return path_##nm(w, a, 1); } FN(m_Path##nm##W) { return path_##nm(w, a, 2); }
PATHFN(FindExtension) PATHFN(FindFileName) PATHFN(RemoveExtension) PATHFN(RemoveFileSpec) PATHFN(AddBackslash)
PATHFN(RemoveBackslash) PATHFN(Append) PATHFN(Combine) PATHFN(IsRelative) PATHFN(StripPath) PATHFN(RenameExtension)
PATHFN(FileExists) PATHFN(IsDirectory) PATHFN(UnquoteSpaces) PATHFN(QuoteSpaces)

const qhle qw_modern[] = {
    { "shlwapi", "PathFindExtensionA", 1, m_PathFindExtensionA }, { "shlwapi", "PathFindExtensionW", 1, m_PathFindExtensionW },
    { "shlwapi", "PathFindFileNameA", 1, m_PathFindFileNameA }, { "shlwapi", "PathFindFileNameW", 1, m_PathFindFileNameW },
    { "shlwapi", "PathRemoveExtensionA", 1, m_PathRemoveExtensionA }, { "shlwapi", "PathRemoveExtensionW", 1, m_PathRemoveExtensionW },
    { "shlwapi", "PathRemoveFileSpecA", 1, m_PathRemoveFileSpecA }, { "shlwapi", "PathRemoveFileSpecW", 1, m_PathRemoveFileSpecW },
    { "shlwapi", "PathAddBackslashA", 1, m_PathAddBackslashA }, { "shlwapi", "PathAddBackslashW", 1, m_PathAddBackslashW },
    { "shlwapi", "PathRemoveBackslashA", 1, m_PathRemoveBackslashA }, { "shlwapi", "PathRemoveBackslashW", 1, m_PathRemoveBackslashW },
    { "shlwapi", "PathAppendA", 2, m_PathAppendA }, { "shlwapi", "PathAppendW", 2, m_PathAppendW },
    { "shlwapi", "PathCombineA", 3, m_PathCombineA }, { "shlwapi", "PathCombineW", 3, m_PathCombineW },
    { "shlwapi", "PathIsRelativeA", 1, m_PathIsRelativeA }, { "shlwapi", "PathIsRelativeW", 1, m_PathIsRelativeW },
    { "shlwapi", "PathStripPathA", 1, m_PathStripPathA }, { "shlwapi", "PathStripPathW", 1, m_PathStripPathW },
    { "shlwapi", "PathRenameExtensionA", 2, m_PathRenameExtensionA }, { "shlwapi", "PathRenameExtensionW", 2, m_PathRenameExtensionW },
    { "shlwapi", "PathFileExistsA", 1, m_PathFileExistsA }, { "shlwapi", "PathFileExistsW", 1, m_PathFileExistsW },
    { "shlwapi", "PathIsDirectoryA", 1, m_PathIsDirectoryA }, { "shlwapi", "PathIsDirectoryW", 1, m_PathIsDirectoryW },
    { "shlwapi", "PathUnquoteSpacesA", 1, m_PathUnquoteSpacesA }, { "shlwapi", "PathUnquoteSpacesW", 1, m_PathUnquoteSpacesW },
    { "shlwapi", "PathQuoteSpacesA", 1, m_PathQuoteSpacesA }, { "shlwapi", "PathQuoteSpacesW", 1, m_PathQuoteSpacesW },
    K("MapViewOfFileEx", m_MapViewOfFileEx, 6),
    K("LCMapStringEx", m_LCMapStringEx, 9), K("GetLocaleInfoEx", m_GetLocaleInfoEx, 4), K("GetUserDefaultLocaleName", m_GetUserDefaultLocaleName, 2),
    K("IsValidLocaleName", m_IsValidLocaleName, 1), K("EnumSystemLocalesW", m_EnumSystemLocalesW, 2), K("EnumSystemLocalesA", m_EnumSystemLocalesA, 2), K("EnumCalendarInfoA", m_EnumSystemLocalesW, 4), K("EnumCalendarInfoW", m_EnumSystemLocalesW, 4), K("EnumSystemLocalesEx", m_EnumSystemLocalesW, 4),
    K("CompareStringEx", m_CompareStringEx, 9), K("LocaleNameToLCID", m_LocaleNameToLCID, 2), K("LCIDToLocaleName", m_LCIDToLocaleName, 4),
    K("GetDateFormatW", m_GetDateFormatW, 6), K("GetTimeFormatW", m_GetTimeFormatW, 6), K("GetDateFormatEx", m_GetDateFormatEx, 7), K("GetTimeFormatEx", m_GetTimeFormatEx, 6),
    K("AreFileApisANSI", m_one, 0), K("ReadConsoleW", m_ReadConsoleW, 5), K("GetConsoleMode", m_GetConsoleMode, 2),
    K("GetConsoleScreenBufferInfo", m_zero, 2), K("SetConsoleTextAttribute", m_one, 2), K("SetConsoleCtrlHandler", m_one, 2),
    K("VerifyVersionInfoW", m_one, 4), K("VerifyVersionInfoA", m_one, 4), K("GetTempPathW", m_GetTempPathW, 2), K("GetTempPath2W", m_GetTempPathW, 2),
    K("SetThreadDescription", m_zero, 2), K("AllocConsole", m_one, 0), K("AttachConsole", m_one, 1), K("FreeConsole", m_one, 0), K("LockFileEx", m_one, 6), K("UnlockFileEx", m_one, 5), K("SetProcessDEPPolicy", m_one, 1), K("HeapSetInformation", m_one, 4),
    { "shell32", "SHGetMalloc", 1, m_SHGetMalloc }, { "shell32", "SHGetDesktopFolder", 1, m_SHGetDesktopFolder },
    { "shell32", "SHGetSpecialFolderLocation", 3, m_SHGetSpecialFolderLocation }, { "shell32", "SHGetPathFromIDList", 2, m_SHGetPathFromIDListA },
    { "shell32", "SHGetPathFromIDListA", 2, m_SHGetPathFromIDListA }, { "shell32", "SHBrowseForFolderA", 1, m_SHBrowseForFolder }, { "shell32", "SHFileOperationA", 1, m_SHFileOperationA }, { "shell32", "SHFileOperationW", 1, m_SHFileOperationW }, { "shell32", "SHBrowseForFolderW", 1, m_SHBrowseForFolder }, { "shell32", "SHGetPathFromIDListW", 2, m_SHGetPathFromIDListW },
    { "shell32", "ILFree", 1, m_ILFree }, { "shell32", "SHFree", 1, m_ILFree },
    { "shell32", "QrxShellFolder::QI", 3, sf_QI }, { "shell32", "QrxShellFolder::AddRef", 1, sf_AddRef }, { "shell32", "QrxShellFolder::Release", 1, sf_Release },
    { "shell32", "QrxShellFolder::ParseDisplayName", 7, sf_ParseDisplayName }, { "shell32", "QrxShellFolder::EnumObjects", 4, sf_EnumObjects },
    { "shell32", "QrxShellFolder::BindToObject", 5, sf_BindToObject }, { "shell32", "QrxShellFolder::BindToStorage", 5, sf_notimpl },
    { "shell32", "QrxShellFolder::CompareIDs", 4, sf_CompareIDs }, { "shell32", "QrxShellFolder::CreateViewObject", 4, sf_notimpl },
    { "shell32", "QrxShellFolder::GetAttributesOf", 4, sf_GetAttributesOf }, { "shell32", "QrxShellFolder::GetUIObjectOf", 7, sf_GetUIObjectOf },
    { "shell32", "QrxShellFolder::GetDisplayNameOf", 4, sf_GetDisplayNameOf }, { "shell32", "QrxShellFolder::SetNameOf", 6, sf_notimpl },
    { "shell32", "QrxEnumIDList::QI", 3, sf_QI }, { "shell32", "QrxEnumIDList::AddRef", 1, sf_AddRef }, { "shell32", "QrxEnumIDList::Release", 1, sf_Release },
    { "shell32", "QrxEnumIDList::Next", 4, en_Next }, { "shell32", "QrxEnumIDList::Skip", 2, en_Skip }, { "shell32", "QrxEnumIDList::Reset", 1, en_Reset },
    { "shell32", "QrxEnumIDList::Clone", 2, sf_notimpl },
    { "shell32", "QrxMalloc::QI", 3, sf_QI }, { "shell32", "QrxMalloc::AddRef", 1, ma_one }, { "shell32", "QrxMalloc::Release", 1, ma_one },
    { "shell32", "QrxMalloc::Alloc", 2, ma_Alloc }, { "shell32", "QrxMalloc::Realloc", 3, ma_Realloc }, { "shell32", "QrxMalloc::Free", 2, ma_Free },
    { "shell32", "QrxMalloc::GetSize", 2, ma_GetSize }, { "shell32", "QrxMalloc::DidAlloc", 2, ma_DidAlloc }, { "shell32", "QrxMalloc::HeapMinimize", 1, ma_zero },
    { "shell32", "QrxShellLinkA::QueryInterface", 3, sl_QI }, { "shell32", "QrxShellLinkA::AddRef", 1, sl_AddRef }, { "shell32", "QrxShellLinkA::Release", 1, sl_Release },
    { "shell32", "QrxShellLinkA::GetPath", 5, sl_GetPath }, { "shell32", "QrxShellLinkA::GetIDList", 2, sl_GetIDList }, { "shell32", "QrxShellLinkA::SetIDList", 2, sl_SetIDList },
    { "shell32", "QrxShellLinkA::GetDescription", 3, sl_GetDescription }, { "shell32", "QrxShellLinkA::SetDescription", 2, sl_SetDescription }, { "shell32", "QrxShellLinkA::GetWorkingDirectory", 3, sl_GetWorkingDirectory },
    { "shell32", "QrxShellLinkA::SetWorkingDirectory", 2, sl_SetWorkingDirectory }, { "shell32", "QrxShellLinkA::GetArguments", 3, sl_GetArguments }, { "shell32", "QrxShellLinkA::SetArguments", 2, sl_SetArguments },
    { "shell32", "QrxShellLinkA::GetHotkey", 2, sl_GetHotkey }, { "shell32", "QrxShellLinkA::SetHotkey", 2, sl_SetHotkey }, { "shell32", "QrxShellLinkA::GetShowCmd", 2, sl_GetShowCmd },
    { "shell32", "QrxShellLinkA::SetShowCmd", 2, sl_SetShowCmd }, { "shell32", "QrxShellLinkA::GetIconLocation", 4, sl_GetIconLocation }, { "shell32", "QrxShellLinkA::SetIconLocation", 3, sl_SetIconLocation },
    { "shell32", "QrxShellLinkA::SetRelativePath", 3, sl_SetRelativePath }, { "shell32", "QrxShellLinkA::Resolve", 3, sl_Resolve }, { "shell32", "QrxShellLinkA::SetPath", 2, sl_SetPath },
    { "shell32", "QrxShellLinkW::GetPath", 5, slw_GetPath }, { "shell32", "QrxShellLinkW::GetDescription", 3, slw_GetDescription }, { "shell32", "QrxShellLinkW::SetDescription", 2, slw_SetDescription },
    { "shell32", "QrxShellLinkW::GetWorkingDirectory", 3, slw_GetWorkingDirectory }, { "shell32", "QrxShellLinkW::SetWorkingDirectory", 2, slw_SetWorkingDirectory },
    { "shell32", "QrxShellLinkW::GetArguments", 3, slw_GetArguments }, { "shell32", "QrxShellLinkW::SetArguments", 2, slw_SetArguments },
    { "shell32", "QrxShellLinkW::GetIconLocation", 4, slw_GetIconLocation }, { "shell32", "QrxShellLinkW::SetIconLocation", 3, slw_SetIconLocation },
    { "shell32", "QrxShellLinkW::SetRelativePath", 3, slw_SetRelativePath }, { "shell32", "QrxShellLinkW::SetPath", 2, slw_SetPath },
    { "shell32", "QrxPersistFile::QueryInterface", 3, sl_QI }, { "shell32", "QrxPersistFile::AddRef", 1, sl_AddRef }, { "shell32", "QrxPersistFile::Release", 1, sl_Release },
    { "shell32", "QrxPersistFile::GetClassID", 2, pf_GetClassID }, { "shell32", "QrxPersistFile::IsDirty", 1, pf_IsDirty }, { "shell32", "QrxPersistFile::Load", 3, pf_Load },
    { "shell32", "QrxPersistFile::Save", 3, pf_Save }, { "shell32", "QrxPersistFile::SaveCompleted", 2, pf_SaveCompleted }, { "shell32", "QrxPersistFile::GetCurFile", 2, pf_GetCurFile },
    { "shell32", "SHGetFolderPathW", 5, m_SHGetFolderPathW }, { "shell32", "SHGetFolderPathA", 5, m_SHGetFolderPathA },
    { "shell32", "SHGetSpecialFolderPathW", 4, m_SHGetSpecialFolderPathW }, { "shell32", "SHGetSpecialFolderPathA", 4, m_SHGetSpecialFolderPathA },
    { "shell32", "SHCreateDirectoryExW", 3, m_SHCreateDirectoryExW }, { "shell32", "ShellExecuteW", 6, m_ShellExecuteW },
    { "user32", "GetGuiResources", 2, m_GetGuiResources },
    { "shcore", "GetDpiForMonitor", 4, m_GetDpiForMonitor },
    { "user32", "GetDpiForWindow", 1, m_dpi96 }, { "user32", "GetDpiForSystem", 0, m_dpi96 }, { "user32", "GetSystemDpiForProcess", 1, m_dpi96 },
    { "user32", "GetDpiFromDpiAwarenessContext", 1, m_dpi96 }, { "user32", "GetAwarenessFromDpiAwarenessContext", 1, m_GetAwarenessFromDpiAwarenessContext },
    { "user32", "AreDpiAwarenessContextsEqual", 2, m_AreDpiAwarenessContextsEqual }, { "user32", "IsValidDpiAwarenessContext", 1, m_one },
    { "user32", "EnableNonClientDpiScaling", 1, m_one }, { "user32", "AdjustWindowRectExForDpi", 5, m_AdjustWindowRectExForDpi },
    { "user32", "GetSystemMetricsForDpi", 2, m_GetSystemMetricsForDpi }, { "user32", "SystemParametersInfoForDpi", 5, m_SystemParametersInfoForDpi },
    { "user32", "LogicalToPhysicalPointForPerMonitorDPI", 2, m_one }, { "user32", "PhysicalToLogicalPointForPerMonitorDPI", 2, m_one },
    { "shcore", "GetProcessDpiAwareness", 2, m_GetProcessDpiAwareness }, { "shcore", "GetScaleFactorForMonitor", 2, m_GetScaleFactorForMonitor }, { "ole32", "CoInitializeEx", 2, m_CoInitializeEx }, { "shell32", "SHGetKnownFolderPath", 4, m_SHGetKnownFolderPath },
    { "ole32", "CoGetMalloc", 2, m_CoGetMalloc }, { "ole32", "CoTaskMemAlloc", 1, m_CoTaskMemAlloc }, { "ole32", "CoTaskMemFree", 1, m_CoTaskMemFree }, { "ole32", "CoTaskMemRealloc", 2, m_CoTaskMemRealloc },
    { "combase", "CoTaskMemAlloc", 1, m_CoTaskMemAlloc }, { "combase", "CoTaskMemFree", 1, m_CoTaskMemFree },
    { "version", "GetFileVersionInfoSizeW", 2, m_GetFileVersionInfoSizeW }, { "version", "GetFileVersionInfoW", 4, m_GetFileVersionInfoW },
    { "version", "GetFileVersionInfoSizeExW", 3, m_GetFileVersionInfoSizeExW }, { "version", "GetFileVersionInfoExW", 5, m_GetFileVersionInfoExW },
    { "advapi32", "GetNamedSecurityInfoW", 8, m_GetNamedSecurityInfoW }, { "advapi32", "SetEntriesInAclW", 4, m_SetEntriesInAclW },
    { "advapi32", "SetNamedSecurityInfoW", 7, m_zero },
    { NULL, NULL, 0, NULL }
};
