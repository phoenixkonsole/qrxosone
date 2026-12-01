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
FN(m_GetLocaleInfoEx) { uint32_t b[4] = { 0x409, a[1], a[2], a[3] }; return fwd(w, "kernel32", "GetLocaleInfoW", b); }
FN(m_GetUserDefaultLocaleName) { static const char n[] = "en-US"; uint32_t i; if (a[1] < 6) return 0; for (i = 0; i < 6; i++) x86_wr16(C, a[0] + i * 2u, (uint16_t)n[i]); return 6; }
FN(m_one) { UNUSED; return 1; }
FN(m_zero) { UNUSED; return 0; }
FN(m_EnumSystemLocalesW) { UNUSED; return 1; }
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
const qhle qw_modern[] = {
    K("MapViewOfFileEx", m_MapViewOfFileEx, 6),
    K("LCMapStringEx", m_LCMapStringEx, 9), K("GetLocaleInfoEx", m_GetLocaleInfoEx, 4), K("GetUserDefaultLocaleName", m_GetUserDefaultLocaleName, 2),
    K("IsValidLocaleName", m_IsValidLocaleName, 1), K("EnumSystemLocalesW", m_EnumSystemLocalesW, 2), K("EnumSystemLocalesEx", m_EnumSystemLocalesW, 4),
    K("CompareStringEx", m_CompareStringEx, 9), K("LocaleNameToLCID", m_LocaleNameToLCID, 2), K("LCIDToLocaleName", m_LCIDToLocaleName, 4),
    K("GetDateFormatW", m_GetDateFormatW, 6), K("GetTimeFormatW", m_GetTimeFormatW, 6), K("GetDateFormatEx", m_GetDateFormatEx, 7), K("GetTimeFormatEx", m_GetTimeFormatEx, 6),
    K("AreFileApisANSI", m_one, 0), K("ReadConsoleW", m_ReadConsoleW, 5), K("GetConsoleMode", m_GetConsoleMode, 2),
    K("GetConsoleScreenBufferInfo", m_zero, 2), K("SetConsoleTextAttribute", m_one, 2), K("SetConsoleCtrlHandler", m_one, 2),
    K("VerifyVersionInfoW", m_one, 4), K("VerifyVersionInfoA", m_one, 4), K("GetTempPathW", m_GetTempPathW, 2), K("GetTempPath2W", m_GetTempPathW, 2),
    K("SetThreadDescription", m_zero, 2), K("AllocConsole", m_one, 0), K("AttachConsole", m_one, 1), K("FreeConsole", m_one, 0), K("LockFileEx", m_one, 6), K("UnlockFileEx", m_one, 5), K("SetProcessDEPPolicy", m_one, 1), K("HeapSetInformation", m_one, 4),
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
    { "ole32", "CoTaskMemAlloc", 1, m_CoTaskMemAlloc }, { "ole32", "CoTaskMemFree", 1, m_CoTaskMemFree }, { "ole32", "CoTaskMemRealloc", 2, m_CoTaskMemRealloc },
    { "combase", "CoTaskMemAlloc", 1, m_CoTaskMemAlloc }, { "combase", "CoTaskMemFree", 1, m_CoTaskMemFree },
    { "version", "GetFileVersionInfoSizeW", 2, m_GetFileVersionInfoSizeW }, { "version", "GetFileVersionInfoW", 4, m_GetFileVersionInfoW },
    { "version", "GetFileVersionInfoSizeExW", 3, m_GetFileVersionInfoSizeExW }, { "version", "GetFileVersionInfoExW", 5, m_GetFileVersionInfoExW },
    { "advapi32", "GetNamedSecurityInfoW", 8, m_GetNamedSecurityInfoW }, { "advapi32", "SetEntriesInAclW", 4, m_SetEntriesInAclW },
    { "advapi32", "SetNamedSecurityInfoW", 7, m_zero },
    { NULL, NULL, 0, NULL }
};
