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
FN(m_SHGetFolderPathW) { return folder_path(w, a[1], a[4], 1); }
FN(m_SHGetFolderPathA) { return folder_path(w, a[1], a[4], 0); }
FN(m_SHGetSpecialFolderPathW) { folder_path(w, a[2], a[1], 1); return 1; }
FN(m_SHGetSpecialFolderPathA) { folder_path(w, a[2], a[1], 0); return 1; }
FN(m_SHCreateDirectoryExW) { wchar16 t[600]; char s[600]; qw_rd_wstr(w, a[1], t, 600); w2a(s, t, 600); make_dirs(w, s); return 0; }
FN(m_GetTempPathW) { static const char *p = "C:\\windows\\temp\\"; uint32_t i, n = (uint32_t)strlen(p); make_dirs(w, "C:\\windows\\temp"); if (a[0] <= n) return n + 1; for (i = 0; i <= n; i++) x86_wr16(C, a[1] + i * 2u, (uint8_t)p[i]); return n; }
FN(m_CoInitializeEx) { UNUSED; return 0; }
FN(m_GetNamedSecurityInfoW) { int i; for (i = 3; i < 8; i++) if (a[i]) WR32(a[i], 0); return 0; }
FN(m_SetEntriesInAclW) { if (a[3]) WR32(a[3], 0); return 0; }

FN(m_GetFileVersionInfoSizeW) { uint32_t n = to_ansi(w, a[0]), b[2] = { n, a[1] }, r = fwd(w, "version", "GetFileVersionInfoSizeA", b); qw_free(w, n); return r; }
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
    K("OpenMutexW", m_OpenMutexW, 3), K("OpenEventW", m_OpenEventW, 3), K("MapViewOfFileEx", m_MapViewOfFileEx, 6),
    K("LCMapStringEx", m_LCMapStringEx, 9), K("GetLocaleInfoEx", m_GetLocaleInfoEx, 4), K("GetUserDefaultLocaleName", m_GetUserDefaultLocaleName, 2),
    K("IsValidLocaleName", m_IsValidLocaleName, 1), K("EnumSystemLocalesW", m_EnumSystemLocalesW, 2), K("EnumSystemLocalesEx", m_EnumSystemLocalesW, 4),
    K("CompareStringEx", m_CompareStringEx, 9), K("LocaleNameToLCID", m_LocaleNameToLCID, 2), K("LCIDToLocaleName", m_LCIDToLocaleName, 4),
    K("GetDateFormatW", m_GetDateFormatW, 6), K("GetTimeFormatW", m_GetTimeFormatW, 6), K("GetDateFormatEx", m_GetDateFormatEx, 7), K("GetTimeFormatEx", m_GetTimeFormatEx, 6),
    K("AreFileApisANSI", m_one, 0), K("ReadConsoleW", m_ReadConsoleW, 5), K("GetConsoleMode", m_GetConsoleMode, 2),
    K("GetConsoleScreenBufferInfo", m_zero, 2), K("SetConsoleTextAttribute", m_one, 2), K("SetConsoleCtrlHandler", m_one, 2),
    K("VerifyVersionInfoW", m_one, 4), K("VerifyVersionInfoA", m_one, 4), K("GetTempPathW", m_GetTempPathW, 2),
    K("SetThreadDescription", m_zero, 2), K("SetProcessDEPPolicy", m_one, 1), K("HeapSetInformation", m_one, 4),
    { "shell32", "SHGetFolderPathW", 5, m_SHGetFolderPathW }, { "shell32", "SHGetFolderPathA", 5, m_SHGetFolderPathA },
    { "shell32", "SHGetSpecialFolderPathW", 4, m_SHGetSpecialFolderPathW }, { "shell32", "SHGetSpecialFolderPathA", 4, m_SHGetSpecialFolderPathA },
    { "shell32", "SHCreateDirectoryExW", 3, m_SHCreateDirectoryExW }, { "shell32", "ShellExecuteW", 6, m_ShellExecuteW },
    { "ole32", "CoInitializeEx", 2, m_CoInitializeEx },
    { "version", "GetFileVersionInfoSizeW", 2, m_GetFileVersionInfoSizeW }, { "version", "GetFileVersionInfoW", 4, m_GetFileVersionInfoW },
    { "version", "GetFileVersionInfoSizeExW", 3, m_GetFileVersionInfoSizeExW }, { "version", "GetFileVersionInfoExW", 5, m_GetFileVersionInfoExW },
    { "advapi32", "GetNamedSecurityInfoW", 8, m_GetNamedSecurityInfoW }, { "advapi32", "SetEntriesInAclW", 4, m_SetEntriesInAclW },
    { "advapi32", "SetNamedSecurityInfoW", 7, m_zero },
    { NULL, NULL, 0, NULL }
};
