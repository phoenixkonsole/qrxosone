/* QRX OS One 22.5.12 - qrx-win32: Unicode ("...W") entry points over the ANSI implementations.
 *
 * Programs of the NT era, and the ReactOS/Wine system DLLs QRX loads as they are (msi.dll and
 * msiexec.exe for Windows Installer packages), call the W functions of advapi32 and kernel32.
 * Most of those exist here only as A functions: a W call copies its strings into temporary guest
 * buffers in code page 1252, calls the A function and widens what comes back.  The registry goes
 * through the A functions as well, so that W and A callers see one registry (QRXREG.TXT).
 *
 * The argument spec has two characters per argument:
 *   ".."  passed as it is
 *   "s."  input string (NULL and ids below 0x10000 pass through)
 *   "bK"  output string, capacity in characters in argument K
 *   "pK"  output string, capacity in characters in the DWORD argument K points to
 *   "mK"  output list of strings ending in an empty one, capacity in argument K
 *   "B."  output string of MAX_PATH characters */
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "qrxwin.h"

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define UNUSED (void)w; (void)a

static uint32_t call_a(qwin *w, const char *dll, const char *name, uint32_t *b)
{
    const qhle *e = qw_find_hle(dll, name);
    if (!e) { qw_log(w, "W bridge: %s!%s missing", dll, name); return 0; }
    return e->fn(w, b);
}

static uint8_t narrow(uint16_t ch) { return ch < 256 ? (uint8_t)ch : '?'; }

/* a guest copy of the UTF-16 string at s as bytes */
static uint32_t in_str(qwin *w, uint32_t s)
{
    uint32_t n = 0, g, i;
    if (s < 0x10000u) return s;
    while (x86_rd16(C, s + n * 2u) && n < 32767u) n++;
    g = qw_alloc(w, n + 1u);
    if (!g) return 0;
    for (i = 0; i < n; i++) x86_wr8(C, g + i, narrow(x86_rd16(C, s + i * 2u)));
    x86_wr8(C, g + n, 0);
    return g;
}
static uint32_t zbuf(qwin *w, uint32_t n)
{
    uint32_t g = qw_alloc(w, n + 2u), i;
    if (g) for (i = 0; i < n + 2u; i++) x86_wr8(C, g + i, 0);
    return g;
}
/* bytes at src -> UTF-16 at dst, at most cap characters; multi: up to the empty string */
static void out_str(qwin *w, uint32_t dst, uint32_t src, uint32_t cap, int multi)
{
    uint32_t i;
    for (i = 0; i < cap; i++) {
        uint8_t ch = x86_rd8(C, src + i);
        x86_wr16(C, dst + i * 2u, ch);
        if (!ch && (!multi || !i || !x86_rd8(C, src + i - 1))) break;
    }
}

static uint32_t wa(qwin *w, uint32_t *a, const char *dll, const char *an, const char *spec)
{
    uint32_t b[16], tmp[8], cap[8], r;
    int n = (int)strlen(spec) / 2, k;
    memcpy(b, a, sizeof(b));
    for (k = 0; k < n && k < 8; k++) {
        char t = spec[k * 2], d = spec[k * 2 + 1];
        tmp[k] = 0; cap[k] = 0;
        if (t == 's') { b[k] = tmp[k] = a[k] >= 0x10000u ? in_str(w, a[k]) : 0; if (a[k] < 0x10000u) b[k] = a[k]; }
        else if ((t == 'b' || t == 'p' || t == 'm' || t == 'B') && a[k]) {
            cap[k] = t == 'B' ? 260u : t == 'p' ? (a[d - '0'] ? RD32(a[d - '0']) : 0u) : a[d - '0'];
            if (cap[k] > 0x10000u) cap[k] = 0x10000u;
            b[k] = tmp[k] = zbuf(w, cap[k]);
        }
    }
    r = call_a(w, dll, an, b);
    for (k = 0; k < n && k < 8; k++) {
        char t = spec[k * 2];
        if ((t == 'b' || t == 'p' || t == 'm' || t == 'B') && tmp[k]) out_str(w, a[k], tmp[k], cap[k], t == 'm');
        if (tmp[k]) qw_free(w, tmp[k]);
    }
    return r;
}
#define WA(fn, dll, an, spec) FN(fn) { return wa(w, a, dll, an, spec); }

/* ---- advapi32: the registry */
WA(w_RegOpenKeyExW, "advapi32", "RegOpenKeyExA", "..s.........")
WA(w_RegOpenKeyW, "advapi32", "RegOpenKeyA", "..s...")
WA(w_RegCreateKeyW, "advapi32", "RegCreateKeyA", "..s...")
WA(w_RegCreateKeyExW, "advapi32", "RegCreateKeyExA", "..s...s...........")
WA(w_RegDeleteKeyW, "advapi32", "RegDeleteKeyA", "..s.")
WA(w_RegDeleteValueW, "advapi32", "RegDeleteValueA", "..s.")
WA(w_RegEnumKeyW, "advapi32", "RegEnumKeyA", "....b3..")
WA(w_RegEnumKeyExW, "advapi32", "RegEnumKeyExA", "....p3....p6....")
WA(w_RegQueryInfoKeyW, "advapi32", "RegQueryInfoKeyA", "..p2....................")
FN(w_RegDeleteKeyExW) { uint32_t b[2]; b[0] = a[0]; b[1] = a[1]; return wa(w, b, "advapi32", "RegDeleteKeyA", "..s."); }
FN(w_RegDeleteTreeW) {
    /* the A registry deletes a key with what lies below it */
    uint32_t b[2]; b[0] = a[0]; b[1] = a[1];
    if (!a[1]) return 0;
    return wa(w, b, "advapi32", "RegDeleteKeyA", "..s.");
}
static int str_type(uint32_t t) { return t == 1 || t == 2 || t == 7; }     /* REG_SZ, REG_EXPAND_SZ, REG_MULTI_SZ */
/* the value's data as the A function gives it (bytes) -> what the W caller gets */
static uint32_t val_w(qwin *w, uint32_t a_ret, uint32_t data, uint32_t pcb, uint32_t type, uint32_t tmp, uint32_t cap)
{
    uint32_t n, i;
    if (!pcb) return a_ret;
    n = RD32(pcb);
    if (!str_type(type)) {
        if (!a_ret && data && tmp) for (i = 0; i < n; i++) x86_wr8(C, data + i, x86_rd8(C, tmp + i));
        return a_ret;
    }
    WR32(pcb, n * 2u);
    if (a_ret == 234u || !data) return a_ret;                         /* ERROR_MORE_DATA, or a size query */
    if (n * 2u > cap) return 234u;
    for (i = 0; i < n; i++) x86_wr16(C, data + i * 2u, x86_rd8(C, tmp + i));
    return a_ret;
}
/* RegQueryValueExW(hkey, name, reserved, type*, data, cb*) */
FN(w_RegQueryValueExW) {
    uint32_t b[6], t = 0, r, cap = a[5] ? RD32(a[5]) : 0, tmp = 0, typ = qw_alloc(w, 4);
    memcpy(b, a, sizeof(b));
    b[1] = in_str(w, a[1]); b[3] = typ;
    WR32(typ, 0);
    if (a[4] && cap) { tmp = zbuf(w, cap); b[4] = tmp; }
    r = call_a(w, "advapi32", "RegQueryValueExA", b);
    t = RD32(typ);
    if (a[3]) WR32(a[3], t);
    r = val_w(w, r, a[4], a[5], t, tmp, cap);
    if (b[1] && b[1] >= 0x10000u) qw_free(w, b[1]);
    if (tmp) qw_free(w, tmp);
    qw_free(w, typ);
    return r;
}
/* RegEnumValueW(hkey, index, name, cchName*, reserved, type*, data, cb*) */
FN(w_RegEnumValueW) {
    uint32_t b[8], r, cap = a[7] ? RD32(a[7]) : 0, ncap = a[3] ? RD32(a[3]) : 0, tmp = 0, nm = 0, typ = qw_alloc(w, 4), t;
    memcpy(b, a, sizeof(b));
    if (a[2] && ncap) { nm = zbuf(w, ncap); b[2] = nm; }
    if (a[6] && cap) { tmp = zbuf(w, cap); b[6] = tmp; }
    b[5] = typ; WR32(typ, 0);
    r = call_a(w, "advapi32", "RegEnumValueA", b);
    t = RD32(typ);
    if (a[5]) WR32(a[5], t);
    if (nm) { if (!r || r == 234u) out_str(w, a[2], nm, ncap, 0); qw_free(w, nm); }
    r = val_w(w, r, a[6], a[7], t, tmp, cap);
    if (tmp) qw_free(w, tmp);
    qw_free(w, typ);
    return r;
}
/* RegSetValueExW(hkey, name, reserved, type, data, cb) */
FN(w_RegSetValueExW) {
    uint32_t b[6], r, tmp = 0, i;
    memcpy(b, a, sizeof(b));
    b[1] = in_str(w, a[1]);
    if (str_type(a[3]) && a[4]) {
        uint32_t n = a[5] / 2u;
        tmp = zbuf(w, n);
        for (i = 0; i < n; i++) x86_wr8(C, tmp + i, narrow(x86_rd16(C, a[4] + i * 2u)));
        b[4] = tmp; b[5] = n;
    }
    r = call_a(w, "advapi32", "RegSetValueExA", b);
    if (b[1] && b[1] >= 0x10000u) qw_free(w, b[1]);
    if (tmp) qw_free(w, tmp);
    return r;
}
/* RegGetValueW(hkey, subkey, value, flags, type*, data, cb*) */
FN(w_RegGetValueW) {
    uint32_t b[6], hk = a[0], sub = qw_alloc(w, 4), r;
    if (a[1]) {
        uint32_t o[5]; o[0] = a[0]; o[1] = a[1]; o[2] = 0; o[3] = 0x20019; o[4] = sub;
        r = w_RegOpenKeyExW(w, o);
        if (r) { qw_free(w, sub); return r; }
        hk = RD32(sub);
    }
    b[0] = hk; b[1] = a[2]; b[2] = 0; b[3] = a[4]; b[4] = a[5]; b[5] = a[6];
    r = w_RegQueryValueExW(w, b);
    if (a[1]) { uint32_t c[1]; c[0] = hk; call_a(w, "advapi32", "RegCloseKey", c); }
    qw_free(w, sub);
    return r;
}
WA(w_GetUserNameW, "advapi32", "GetUserNameA", "p1..")

/* ---- kernel32 */
WA(w_GetComputerNameW, "kernel32", "GetComputerNameA", "p1..")
WA(w_GetDiskFreeSpaceExW, "kernel32", "GetDiskFreeSpaceExA", "s.......")
WA(w_GetDiskFreeSpaceW, "kernel32", "GetDiskFreeSpaceA", "s.........")
WA(w_GetLogicalDriveStringsW, "kernel32", "GetLogicalDriveStringsA", "..m0")
WA(w_GetPrivateProfileStringW, "kernel32", "GetPrivateProfileStringA", "s.s.s.b4..s.")
WA(w_WritePrivateProfileStringW, "kernel32", "WritePrivateProfileStringA", "s.s.s.s.")
WA(w_GetShortPathNameW, "kernel32", "GetShortPathNameA", "s.b2..")
WA(w_GetSystemDirectoryW, "kernel32", "GetSystemDirectoryA", "b1..")
WA(w_GetWindowsDirectoryW, "kernel32", "GetWindowsDirectoryA", "b1..")
WA(w_GetNumberFormatW, "kernel32", "GetNumberFormatA", "....s...b5..")
WA(w_GetTempFileNameW, "kernel32", "GetTempFileNameA", "s.s...B.")
WA(w_GetVolumeInformationW, "kernel32", "GetVolumeInformationA", "s.b2........b7..")
WA(w_SearchPathW, "kernel32", "SearchPathA", "s.s.s...b3..")
WA(w_CreateFileMappingW, "kernel32", "CreateFileMappingA", "..........s.")
FN(w_GetSystemWow64DirectoryW) { UNUSED; w->last_error = 120; return 0; }   /* not a 64-bit Windows */
FN(w_IsWow64Process) { UNUSED; if (a[1]) WR32(a[1], 0); return 1; }
/* Activation contexts (side-by-side manifests): one context that changes nothing, so that
   MFC 8, which wants the whole set or none of it, gets the whole set */
FN(w_CreateActCtx) { UNUSED; return 0x7E3D0001u; }
FN(w_ActivateActCtx) { UNUSED; if (a[1]) WR32(a[1], 0x7E3D1000u); return 1; }
FN(w_GetCurrentActCtx) { UNUSED; if (a[0]) WR32(a[0], 0); return 1; }
/* FindActCtxSectionString stays missing: the Visual C++ 2005/2008 runtimes check with it that
   they were loaded through a manifest (R6034) only where kernel32 has it */
/* CreateProcessAsUserW(token, ...): the token changes nothing here (msi starts its custom-action helper so) */
FN(w_CreateProcessAsUserW) { const qhle *e = qw_find_hle("kernel32", "CreateProcessW"); return e ? e->fn(w, a + 1) : 0; }
FN(w_Wow64Disable) { UNUSED; if (a[0]) WR32(a[0], 0); return 1; }
FN(w_GetNativeSystemInfo) { return call_a(w, "kernel32", "GetSystemInfo", a); }
FN(w_GlobalMemoryStatusEx) {                       /* MEMORYSTATUSEX: 512 MB, half of it free */
    uint32_t i;
    UNUSED;
    for (i = 4; i < 64; i += 4) WR32(a[0] + i, 0);
    WR32(a[0] + 4, 50);
    WR32(a[0] + 8, 0x20000000u); WR32(a[0] + 16, 0x10000000u);              /* phys */
    WR32(a[0] + 24, 0x40000000u); WR32(a[0] + 32, 0x30000000u);             /* page file */
    WR32(a[0] + 40, 0x7FFE0000u); WR32(a[0] + 48, 0x60000000u);             /* virtual */
    return 1;
}
FN(w_GetTickCount64) { uint32_t b[1] = { 0 }; w->cpu.r[X86_EDX] = 0; (void)a; return call_a(w, "kernel32", "GetTickCount", b); }
FN(w_TzSpecificLocalTimeToSystemTime) { uint32_t i; UNUSED; for (i = 0; i < 16; i += 4) WR32(a[2] + i, RD32(a[1] + i)); return 1; }   /* QRX keeps UTC */
FN(w_fail0) { UNUSED; return 0; }
FN(w_ok1) { UNUSED; return 1; }
FN(w_GetWindowsDirectoryA_fwd) { return call_a(w, "kernel32", "GetWindowsDirectoryA", a); }
FN(w_invalid) { UNUSED; return 0xFFFFFFFFu; }
FN(w_efail) { UNUSED; return 0x80004005u; }
FN(w_rpc_unavailable) { UNUSED; return 1722u; }      /* RPC_S_SERVER_UNAVAILABLE: no custom action server */

/* ---- ntdll */
FN(w_RtlGetVersion) {                               /* OSVERSIONINFOW: Windows XP SP3 */
    static const char sp[] = "Service Pack 3";
    uint32_t i, sz = RD32(a[0]);
    UNUSED;
    WR32(a[0] + 4, 5); WR32(a[0] + 8, 1); WR32(a[0] + 12, 2600); WR32(a[0] + 16, 2);
    for (i = 0; i < 128; i++) x86_wr16(C, a[0] + 20 + i * 2u, i < sizeof(sp) ? (uint8_t)sp[i] : 0);
    if (sz >= 284) { x86_wr16(C, a[0] + 276, 3); x86_wr16(C, a[0] + 278, 0); x86_wr16(C, a[0] + 280, 0); x86_wr8(C, a[0] + 282, 1); x86_wr8(C, a[0] + 283, 0); }
    return 0;
}
FN(w_RtlFreeHeap) { uint32_t b[3]; b[0] = a[0]; b[1] = a[1]; b[2] = a[2]; return call_a(w, "kernel32", "HeapFree", b); }
/* RtlCreateHeap(flags, base, reserve, commit, lock, params): a heap of kernel32's */
FN(w_RtlCreateHeap) { uint32_t b[3]; b[0] = a[0] & 0x5u; b[1] = a[3]; b[2] = a[1] ? a[2] : 0; return call_a(w, "kernel32", "HeapCreate", b); }
FN(w_RtlDestroyHeap) { uint32_t b[1]; b[0] = a[0]; call_a(w, "kernel32", "HeapDestroy", b); return 0; }
/* UNICODE_STRING / ANSI_STRING: Length, MaximumLength (16 bits each), Buffer */
FN(w_RtlInitUnicodeString) {
    uint32_t n = 0;
    if (a[1]) while (x86_rd16(C, a[1] + n * 2)) n++;
    x86_wr16(C, a[0], (uint16_t)(n * 2)); x86_wr16(C, a[0] + 2, (uint16_t)(a[1] ? n * 2 + 2 : 0)); WR32(a[0] + 4, a[1]);
    return 0;
}
FN(w_RtlInitAnsiString) {
    uint32_t n = 0;
    if (a[1]) while (x86_rd8(C, a[1] + n)) n++;
    x86_wr16(C, a[0], (uint16_t)n); x86_wr16(C, a[0] + 2, (uint16_t)(a[1] ? n + 1 : 0)); WR32(a[0] + 4, a[1]);
    return 0;
}
FN(w_RtlFreeUnicodeString) {
    uint32_t b[3];
    if (RD32(a[0] + 4)) { b[0] = 0x00150000u; b[1] = 0; b[2] = RD32(a[0] + 4); call_a(w, "kernel32", "HeapFree", b); }
    WR32(a[0], 0); WR32(a[0] + 4, 0);
    return 0;
}
/* more of ntdll's string and time helpers (msi.dll of ReactOS) */
static uint32_t us_len(qwin *w, uint32_t u) { return x86_rd16(C, u); }
static uint32_t us_max(qwin *w, uint32_t u) { return x86_rd16(C, u + 2); }
static uint32_t us_buf(qwin *w, uint32_t u) { return RD32(u + 4); }
static uint16_t up16(uint16_t c) { return (c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7) ? (uint16_t)(c - 32) : c; }
static uint32_t us_alloc(qwin *w, uint32_t u, uint32_t bytes)
{
    uint32_t g = qw_alloc(w, bytes + 2u), i;
    if (!g) return 0;
    for (i = 0; i < bytes + 2u; i++) x86_wr8(C, g + i, 0);
    x86_wr16(C, u, 0); x86_wr16(C, u + 2, (uint16_t)(bytes + 2u)); WR32(u + 4, g);
    return g;
}
FN(w_RtlQueryEnvironmentVariable_U) {        /* (env, name, value) -> NTSTATUS */
    uint32_t n = us_len(w, a[1]) / 2u, t = zbuf(w, n * 2u + 2u), b[3], r, i, cap = us_max(w, a[2]) / 2u;
    if (!t) return 0xC0000017u;
    for (i = 0; i < n; i++) x86_wr16(C, t + i * 2u, x86_rd16(C, us_buf(w, a[1]) + i * 2u));
    b[0] = t; b[1] = us_buf(w, a[2]); b[2] = cap;
    r = call_a(w, "kernel32", "GetEnvironmentVariableW", b);
    qw_free(w, t);
    if (!r) return 0xC0000100u;                               /* STATUS_VARIABLE_NOT_FOUND */
    if (r >= cap) { x86_wr16(C, a[2], (uint16_t)(r * 2u)); return 0xC0000023u; }
    x86_wr16(C, a[2], (uint16_t)(r * 2u));
    return 0;
}
FN(w_RtlSetEnvironmentVariable) {            /* (env, name, value) */
    uint32_t n = us_len(w, a[1]) / 2u, v = a[2] ? us_len(w, a[2]) / 2u : 0, t = zbuf(w, n * 2u + 2u), t2 = zbuf(w, v * 2u + 2u), b[2], i;
    for (i = 0; i < n; i++) x86_wr16(C, t + i * 2u, x86_rd16(C, us_buf(w, a[1]) + i * 2u));
    for (i = 0; i < v; i++) x86_wr16(C, t2 + i * 2u, x86_rd16(C, us_buf(w, a[2]) + i * 2u));
    b[0] = t; b[1] = a[2] ? t2 : 0;
    call_a(w, "kernel32", "SetEnvironmentVariableW", b);
    qw_free(w, t); qw_free(w, t2);
    return 0;
}
FN(w_RtlEqualUnicodeString) {                /* (s1, s2, case-insensitive) */
    uint32_t n = us_len(w, a[0]), i;
    if (n != us_len(w, a[1])) return 0;
    for (i = 0; i < n; i += 2) {
        uint16_t x = x86_rd16(C, us_buf(w, a[0]) + i), y = x86_rd16(C, us_buf(w, a[1]) + i);
        if (a[2]) { x = up16(x); y = up16(y); }
        if (x != y) return 0;
    }
    return 1;
}
FN(w_RtlPrefixUnicodeString) {               /* (prefix, s, case-insensitive) */
    uint32_t n = us_len(w, a[0]), i;
    if (n > us_len(w, a[1])) return 0;
    for (i = 0; i < n; i += 2) {
        uint16_t x = x86_rd16(C, us_buf(w, a[0]) + i), y = x86_rd16(C, us_buf(w, a[1]) + i);
        if (a[2]) { x = up16(x); y = up16(y); }
        if (x != y) return 0;
    }
    return 1;
}
FN(w_RtlCopyUnicodeString) {                 /* (dst, src) */
    uint32_t n = a[1] ? us_len(w, a[1]) : 0, m = us_max(w, a[0]), i;
    if (n > m) n = m & ~1u;
    for (i = 0; i < n; i++) x86_wr8(C, us_buf(w, a[0]) + i, x86_rd8(C, us_buf(w, a[1]) + i));
    if (n + 2 <= m) x86_wr16(C, us_buf(w, a[0]) + n, 0);
    x86_wr16(C, a[0], (uint16_t)n);
    return 0;
}
static uint32_t us_append(qwin *w, uint32_t dst, uint32_t src, uint32_t n)
{
    uint32_t L = us_len(w, dst), m = us_max(w, dst), i;
    if (L + n > m) return 0xC0000023u;
    for (i = 0; i < n; i++) x86_wr8(C, us_buf(w, dst) + L + i, x86_rd8(C, src + i));
    if (L + n + 2 <= m) x86_wr16(C, us_buf(w, dst) + L + n, 0);
    x86_wr16(C, dst, (uint16_t)(L + n));
    return 0;
}
FN(w_RtlAppendUnicodeStringToString) { return a[1] ? us_append(w, a[0], us_buf(w, a[1]), us_len(w, a[1])) : 0; }
FN(w_RtlAppendUnicodeToString) {
    uint32_t n = 0;
    if (!a[1]) return 0;
    while (x86_rd16(C, a[1] + n)) n += 2;
    return us_append(w, a[0], a[1], n);
}
FN(w_RtlCreateUnicodeString) {               /* (dst, PCWSTR) -> BOOLEAN */
    uint32_t n = 0, g, i;
    while (x86_rd16(C, a[1] + n)) n += 2;
    if (!(g = us_alloc(w, a[0], n))) return 0;
    for (i = 0; i < n; i++) x86_wr8(C, g + i, x86_rd8(C, a[1] + i));
    x86_wr16(C, a[0], (uint16_t)n);
    return 1;
}
FN(w_RtlCreateUnicodeStringFromAsciiz) {     /* (dst, PCSTR) -> BOOLEAN */
    uint32_t n = 0, g, i;
    while (x86_rd8(C, a[1] + n)) n++;
    if (!(g = us_alloc(w, a[0], n * 2u))) return 0;
    for (i = 0; i < n; i++) x86_wr16(C, g + i * 2u, x86_rd8(C, a[1] + i));
    x86_wr16(C, a[0], (uint16_t)(n * 2u));
    return 1;
}
FN(w_RtlAnsiStringToUnicodeString) {         /* (dst, ANSI_STRING src, allocate) */
    uint32_t n = us_len(w, a[1]), g, i;
    if (a[2]) { if (!(g = us_alloc(w, a[0], n * 2u))) return 0xC0000017u; }
    else { g = us_buf(w, a[0]); if (n * 2u > us_max(w, a[0])) return 0xC0000023u; }
    for (i = 0; i < n; i++) x86_wr16(C, g + i * 2u, x86_rd8(C, us_buf(w, a[1]) + i));
    if (n * 2u + 2u <= us_max(w, a[0])) x86_wr16(C, g + n * 2u, 0);
    x86_wr16(C, a[0], (uint16_t)(n * 2u));
    return 0;
}
FN(w_RtlUnicodeStringToAnsiString) {         /* (dst ANSI_STRING, src, allocate) */
    uint32_t n = us_len(w, a[1]) / 2u, g, i;
    if (a[2]) { if (!(g = qw_alloc(w, n + 1u))) return 0xC0000017u; x86_wr16(C, a[0] + 2, (uint16_t)(n + 1u)); WR32(a[0] + 4, g); }
    else { g = us_buf(w, a[0]); if (n + 1u > us_max(w, a[0])) return 0x80000005u; }
    for (i = 0; i < n; i++) x86_wr8(C, g + i, narrow(x86_rd16(C, us_buf(w, a[1]) + i * 2u)));
    x86_wr8(C, g + n, 0);
    x86_wr16(C, a[0], (uint16_t)n);
    return 0;
}
FN(w_RtlUnicodeToMultiByteN) {               /* (out, max, *written, in, bytes) */
    uint32_t n = a[4] / 2u, i;
    if (n > a[1]) n = a[1];
    for (i = 0; i < n; i++) x86_wr8(C, a[0] + i, narrow(x86_rd16(C, a[3] + i * 2u)));
    if (a[2]) WR32(a[2], n);
    return 0;
}
FN(w_RtlUnicodeToMultiByteSize) { UNUSED; if (a[0]) WR32(a[0], a[2] / 2u); return 0; }
FN(w_RtlTimeToSecondsSince1970) {            /* (LARGE_INTEGER *, ULONG *) -> BOOLEAN */
    uint64_t t = (uint64_t)RD32(a[0]) | (uint64_t)RD32(a[0] + 4) << 32, e = 116444736000000000ull;
    if (t < e) return 0;
    t = (t - e) / 10000000ull;
    if (t > 0xFFFFFFFFull) return 0;
    WR32(a[1], (uint32_t)t);
    return 1;
}
FN(w_RtlSecondsSince1970ToTime) {
    uint64_t t = (uint64_t)a[0] * 10000000ull + 116444736000000000ull;
    WR32(a[1], (uint32_t)t); WR32(a[1] + 4, (uint32_t)(t >> 32));
    return 0;
}
/* RTL_BITMAP: SizeOfBitMap, Buffer */
FN(w_RtlInitializeBitMap) { UNUSED; WR32(a[0], a[2]); WR32(a[0] + 4, a[1]); return 0; }
static int bm_get(qwin *w, uint32_t bm, uint32_t i) { return (x86_rd8(C, RD32(bm + 4) + (i >> 3)) >> (i & 7)) & 1; }
FN(w_RtlSetBits) {
    uint32_t i, p;
    for (i = a[1]; i < a[1] + a[2]; i++) { p = RD32(a[0] + 4) + (i >> 3); x86_wr8(C, p, (uint8_t)(x86_rd8(C, p) | (1u << (i & 7)))); }
    return 0;
}
FN(w_RtlAreBitsSet) { uint32_t i; for (i = a[1]; i < a[1] + a[2]; i++) if (!bm_get(w, a[0], i)) return 0; return 1; }
FN(w_RtlAreBitsClear) { uint32_t i; for (i = a[1]; i < a[1] + a[2]; i++) if (bm_get(w, a[0], i)) return 0; return 1; }
FN(w_RtlComputeCrc32) {
    uint32_t crc = ~a[0], i;
    int k;
    for (i = 0; i < a[2]; i++) { crc ^= x86_rd8(C, a[1] + i); for (k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u))); }
    return ~crc;
}
FN(w_RtlImageNtHeader) {
    uint32_t e;
    UNUSED;
    if (!a[0] || x86_rd16(C, a[0]) != 0x5A4D) return 0;
    e = a[0] + RD32(a[0] + 0x3C);
    return RD32(e) == 0x4550 ? e : 0;
}
/* (base, mapped as image, directory, size*) */
FN(w_RtlImageDirectoryEntryToData) {
    uint32_t b[1], nt, rva;
    b[0] = a[0];
    nt = w_RtlImageNtHeader(w, b);
    if (!nt || a[2] >= 16) return 0;
    rva = RD32(nt + 0x78 + a[2] * 8u);
    if (a[3]) WR32(a[3], RD32(nt + 0x7C + a[2] * 8u));
    return rva ? a[0] + rva : 0;
}
/* dbghelp/imagehlp ImageRvaToVa(nt headers, base, rva, last section*): an image as it lies in a file */
FN(w_ImageRvaToVa) {
    uint32_t nt = a[0], n = x86_rd16(C, nt + 6), sec = nt + 24 + x86_rd16(C, nt + 20), i;
    UNUSED;
    for (i = 0; i < n; i++, sec += 40) {
        uint32_t va = RD32(sec + 12), sz = RD32(sec + 16) > RD32(sec + 8) ? RD32(sec + 16) : RD32(sec + 8);
        if (a[2] >= va && a[2] < va + sz) return a[1] + RD32(sec + 20) + (a[2] - va);
    }
    return 0;
}

/* ---- advapi32: the user */
FN(w_ConvertSidToStringSidW) {                      /* the one user QRX has, as a LocalAlloc'd string */
    static const char s[] = "S-1-5-21-1004336348-1177238915-682003330-1000";
    uint32_t b[2], g, i;
    b[0] = 0x40; b[1] = sizeof(s) * 2u;
    g = call_a(w, "kernel32", "LocalAlloc", b);
    if (!g) return 0;
    for (i = 0; i < sizeof(s); i++) x86_wr16(C, g + i * 2u, (uint8_t)s[i]);
    WR32(a[1], g);
    return 1;
}

/* ---- user32 */
FN(w_CharLowerW) {
    uint32_t p;
    UNUSED;
    if (a[0] < 0x10000u) return a[0] < 128 ? (uint32_t)tolower((int)a[0]) : a[0] >= 0xC0 && a[0] <= 0xDE && a[0] != 0xD7 ? a[0] + 32 : a[0];
    for (p = a[0]; ; p += 2) {
        uint16_t ch = x86_rd16(C, p);
        if (!ch) break;
        if (ch < 128) ch = (uint16_t)tolower(ch); else if (ch >= 0xC0 && ch <= 0xDE && ch != 0xD7) ch += 32;
        x86_wr16(C, p, ch);
    }
    return a[0];
}
FN(w_MessageBoxExW) { uint32_t b[4]; memcpy(b, a, sizeof(b)); return call_a(w, "user32", "MessageBoxW", b); }
/* MsgWaitForMultipleObjectsEx(n, handles, ms, wake mask, flags) */
FN(w_MsgWaitForMultipleObjectsEx) {
    uint32_t b[5];
    b[0] = a[0]; b[1] = a[1]; b[2] = (a[4] & 1u) ? 1u : 0u; b[3] = a[2]; b[4] = a[3];   /* MWMO_WAITALL */
    return call_a(w, "user32", "MsgWaitForMultipleObjects", b);
}

/* ---- msvcrt: wide string functions */
static uint16_t wlow(uint16_t c) { return c < 128 ? (uint16_t)tolower(c) : (c >= 0xC0 && c <= 0xDE && c != 0xD7) ? (uint16_t)(c + 32) : c; }
static uint16_t wup(uint16_t c) { return c < 128 ? (uint16_t)toupper(c) : (c >= 0xE0 && c <= 0xFE && c != 0xF7) ? (uint16_t)(c - 32) : c; }
FN(w_wcslwr) { uint32_t p; uint16_t c; UNUSED; for (p = a[0]; (c = x86_rd16(C, p)) != 0; p += 2) x86_wr16(C, p, wlow(c)); return a[0]; }
FN(w_wcsupr) { uint32_t p; uint16_t c; UNUSED; for (p = a[0]; (c = x86_rd16(C, p)) != 0; p += 2) x86_wr16(C, p, wup(c)); return a[0]; }
FN(w_wcsnicmp) {
    uint32_t i;
    UNUSED;
    for (i = 0; i < a[2]; i++) {
        uint16_t x = wlow(x86_rd16(C, a[0] + i * 2u)), y = wlow(x86_rd16(C, a[1] + i * 2u));
        if (x != y) return (uint32_t)((int)x - (int)y);
        if (!x) break;
    }
    return 0;
}
FN(w_wcsstr) {
    uint32_t p, i;
    UNUSED;
    if (!x86_rd16(C, a[1])) return a[0];
    for (p = a[0]; x86_rd16(C, p); p += 2) {
        for (i = 0; ; i++) {
            uint16_t n = x86_rd16(C, a[1] + i * 2u);
            if (!n) return p;
            if (x86_rd16(C, p + i * 2u) != n) break;
        }
    }
    return 0;
}
FN(w_wcstol) {
    char b[64];
    uint32_t i;
    char *end;
    long v;
    UNUSED;
    for (i = 0; i < 63; i++) { uint16_t c = x86_rd16(C, a[0] + i * 2u); b[i] = c < 128 ? (char)c : '?'; if (!c) break; }
    b[63] = 0;
    v = strtol(b, &end, (int)a[2]);
    if (a[1]) WR32(a[1], a[0] + (uint32_t)(end - b) * 2u);
    return (uint32_t)v;
}
uint32_t qw_enum_res_names(qwin *w, uint32_t hmod, uint32_t type, uint32_t cb_type, uint32_t proc, uint32_t lp, int wide);
FN(w_EnumResourceNamesW) { return qw_enum_res_names(w, a[0], a[1], a[1], a[2], a[3], 1); }
FN(w_EnumResourceNamesA) {                      /* the type name as a wide string for the lookup */
    uint32_t t = a[1], r, i;
    if (a[1] >= 0x10000u) {
        t = qw_alloc(w, 128);
        for (i = 0; i < 63; i++) { uint8_t ch = x86_rd8(C, a[1] + i); x86_wr16(C, t + i * 2, ch); if (!ch) break; }
        x86_wr16(C, t + 126, 0);
    }
    r = qw_enum_res_names(w, a[0], t, a[1], a[2], a[3], 0);
    if (t != a[1]) qw_free(w, t);
    return r;
}
FN(w_wcstoul) {
    char b[64];
    uint32_t i;
    char *end;
    unsigned long v;
    UNUSED;
    for (i = 0; i < 63; i++) { uint16_t c = x86_rd16(C, a[0] + i * 2u); b[i] = c < 128 ? (char)c : '?'; if (!c) break; }
    b[63] = 0;
    v = strtoul(b, &end, (int)a[2]);
    if (a[1]) WR32(a[1], a[0] + (uint32_t)(end - b) * 2u);
    return (uint32_t)v;
}
FN(w_wcsspn) {                                  /* the length of the start made only of the set's characters */
    uint32_t n = 0, k;
    UNUSED;
    for (;; n++) {
        uint16_t c = x86_rd16(C, a[0] + n * 2u), s;
        if (!c) break;
        for (k = 0; (s = x86_rd16(C, a[1] + k * 2u)) && s != c; k++) {}
        if (!s) break;
    }
    return n;
}
FN(w_iswctype) {
    uint16_t c = (uint16_t)a[0], m = (uint16_t)a[1], r = 0;
    UNUSED;
    if (c < 128) {
        r = (uint16_t)((isupper(c) ? 1 : 0) | (islower(c) ? 2 : 0) | (isdigit(c) ? 4 : 0) | (isspace(c) ? 8 : 0) | (ispunct(c) ? 0x10 : 0) |
                       (iscntrl(c) ? 0x20 : 0) | (c == ' ' ? 0x40 : 0) | (isxdigit(c) ? 0x80 : 0) | (isalpha(c) ? 0x100 : 0));
    } else if (c >= 0xC0 && c <= 0xFF && c != 0xD7 && c != 0xF7) r |= 0x100 | (c < 0xDF ? 1 : 2);
    return r & m;
}

/* _makepath(path, drive, dir, fname, ext) */
FN(w_makepath) {
    char out[260], t[260];
    size_t L = 0;
    UNUSED;
    out[0] = 0;
    if (a[1]) { qw_rd_str(w, a[1], t, sizeof(t)); if (t[0]) { out[0] = t[0]; out[1] = ':'; out[2] = 0; L = 2; } }
    if (a[2]) {
        qw_rd_str(w, a[2], t, sizeof(t));
        if (t[0]) {
            size_t k = strlen(t);
            L += (size_t)snprintf(out + L, sizeof(out) - L, "%s%s", t, (t[k - 1] == '\\' || t[k - 1] == '/') ? "" : "\\");
        }
    }
    if (a[3] && L < sizeof(out)) { qw_rd_str(w, a[3], t, sizeof(t)); L += (size_t)snprintf(out + L, sizeof(out) - L, "%s", t); }
    if (a[4] && L < sizeof(out)) {
        qw_rd_str(w, a[4], t, sizeof(t));
        if (t[0]) snprintf(out + L, sizeof(out) - L, "%s%s", t[0] == '.' ? "" : ".", t);
    }
    { uint32_t i; for (i = 0; i <= strlen(out); i++) x86_wr8(C, a[0] + i, (uint8_t)out[i]); }
    return 0;
}

/* ---- shlwapi */
FN(w_PathStripToRootW) {
    UNUSED;
    if (x86_rd16(C, a[0]) && x86_rd16(C, a[0] + 2) == ':') { x86_wr16(C, a[0] + 4, x86_rd16(C, a[0] + 4) == '\\' ? '\\' : 0); x86_wr16(C, a[0] + 6, 0); return 1; }
    if (x86_rd16(C, a[0]) == '\\') { x86_wr16(C, a[0] + 2, 0); return 1; }
    return 0;
}
/* StrFormatByteSizeW(LONGLONG size, buffer, cch): the low half suffices for installers */
FN(w_StrFormatByteSizeW) {
    char b[32];
    uint32_t v = a[0], i;
    UNUSED;
    if (a[1]) snprintf(b, sizeof(b), "%u GB", (unsigned)(((uint64_t)a[1] << 32 | v) >> 30));
    else if (v >= 1048576u) snprintf(b, sizeof(b), "%u.%u MB", v >> 20, ((v & 0xFFFFFu) * 10u) >> 20);
    else if (v >= 1024u) snprintf(b, sizeof(b), "%u KB", v >> 10);
    else snprintf(b, sizeof(b), "%u bytes", v);
    for (i = 0; i < a[3] && i < sizeof(b); i++) { x86_wr16(C, a[2] + i * 2u, (uint8_t)b[i]); if (!b[i]) break; }
    return a[2];
}

/* ---- shell32 (wide) */
/* SHGetFileInfoW(pszPath, dwFileAttributes, psfi, cbFileInfo, uFlags): NSIS asks for the
 * display name while laying out the install; QRX has no icons, so icon requests report none. */
FN(w_SHGetFileInfoW) {
    uint32_t path = a[0], psfi = a[2], flags = a[4], p, start, i;
    UNUSED;
    if (psfi) {
        if (flags & 0x200u) {                                 /* SHGFI_DISPLAYNAME: the base name */
            start = path;
            if (path >= 0x10000u)
                for (p = path; x86_rd16(C, p); p += 2) { uint16_t c = x86_rd16(C, p); if (c == '\\' || c == '/') start = p + 2u; }
            for (i = 0; i < 259u; i++) { uint16_t c = start >= 0x10000u ? x86_rd16(C, start + i * 2u) : 0; x86_wr16(C, psfi + 12u + i * 2u, c); if (!c) break; }
            x86_wr16(C, psfi + 12u + 259u * 2u, 0);
        }
        if (flags & 0x400u) {                                 /* SHGFI_TYPENAME */
            static const char ty[] = "File";
            for (i = 0; i < sizeof(ty); i++) x86_wr16(C, psfi + 532u + i * 2u, (uint8_t)ty[i]);
        }
        if (flags & 0x800u) x86_wr32(C, psfi + 8u, a[1] ? a[1] : 0x80u);   /* SHGFI_ATTRIBUTES */
    }
    if (flags & (0x100u | 0x4000u)) return 0;                 /* SHGFI_ICON / SHGFI_SYSICONINDEX: none */
    return 1;
}
/* CharPrevW(lpszStart, lpszCurrent): the previous character, never before the start */
FN(w_CharPrevW) { UNUSED; return a[1] > a[0] ? a[1] - 2u : a[0]; }

#define ADV(n, f, c) { "advapi32", n, c, f }
#define K(n, f, c) { "kernel32", n, c, f }
const qhle qw_wbridge[] = {
    ADV("RegOpenKeyExW", w_RegOpenKeyExW, 5), ADV("RegOpenKeyW", w_RegOpenKeyW, 3), ADV("RegCreateKeyW", w_RegCreateKeyW, 3),
    ADV("RegCreateKeyExW", w_RegCreateKeyExW, 9), ADV("RegDeleteKeyW", w_RegDeleteKeyW, 2), ADV("RegDeleteKeyExW", w_RegDeleteKeyExW, 4),
    ADV("RegDeleteValueW", w_RegDeleteValueW, 2), ADV("RegEnumKeyW", w_RegEnumKeyW, 4), ADV("RegEnumKeyExW", w_RegEnumKeyExW, 8),
    ADV("RegQueryInfoKeyW", w_RegQueryInfoKeyW, 12), ADV("RegQueryValueExW", w_RegQueryValueExW, 6), ADV("RegEnumValueW", w_RegEnumValueW, 8),
    ADV("RegSetValueExW", w_RegSetValueExW, 6), ADV("RegGetValueW", w_RegGetValueW, 7), ADV("GetUserNameW", w_GetUserNameW, 2),
    { "advapi32_vista", "RegDeleteTreeW", 2, w_RegDeleteTreeW }, ADV("RegDeleteTreeW", w_RegDeleteTreeW, 2),
    ADV("ConvertSidToStringSidW", w_ConvertSidToStringSidW, 2), ADV("LookupAccountNameW", w_fail0, 7),
    ADV("CreateServiceW", w_fail0, 13), ADV("StartServiceW", w_fail0, 3), ADV("QueryServiceStatusEx", w_fail0, 5),
    ADV("ChangeServiceConfig2W", w_fail0, 3), ADV("EnumDependentServicesW", w_fail0, 6), ADV("GetServiceDisplayNameW", w_fail0, 4),
    ADV("CreateProcessAsUserW", w_CreateProcessAsUserW, 11),
    K("GetComputerNameW", w_GetComputerNameW, 2), K("GetDiskFreeSpaceExW", w_GetDiskFreeSpaceExW, 4), K("GetDiskFreeSpaceW", w_GetDiskFreeSpaceW, 5), K("OpenProcess", w_fail0, 3), { "user32", "FindWindowExW", 4, w_fail0 },
    K("GetLogicalDriveStringsW", w_GetLogicalDriveStringsW, 2), K("GetPrivateProfileStringW", w_GetPrivateProfileStringW, 6),
    K("WritePrivateProfileStringW", w_WritePrivateProfileStringW, 4), K("GetShortPathNameW", w_GetShortPathNameW, 3), K("GetLongPathNameW", w_GetShortPathNameW, 3),
    K("GetSystemDirectoryW", w_GetSystemDirectoryW, 2), K("GetWindowsDirectoryW", w_GetWindowsDirectoryW, 2),
    K("GetSystemWindowsDirectoryW", w_GetWindowsDirectoryW, 2), K("GetSystemWindowsDirectoryA", w_GetWindowsDirectoryA_fwd, 2), K("GetNumberFormatW", w_GetNumberFormatW, 6),
    K("GetTempFileNameW", w_GetTempFileNameW, 4), K("GetVolumeInformationW", w_GetVolumeInformationW, 8), K("SearchPathW", w_SearchPathW, 6),
    K("CreateFileMappingW", w_CreateFileMappingW, 6), K("GetSystemWow64DirectoryW", w_GetSystemWow64DirectoryW, 2),
    K("IsWow64Process", w_IsWow64Process, 2), K("Wow64DisableWow64FsRedirection", w_Wow64Disable, 1), K("Wow64RevertWow64FsRedirection", w_ok1, 1),
    K("GetNativeSystemInfo", w_GetNativeSystemInfo, 1), K("GlobalMemoryStatusEx", w_GlobalMemoryStatusEx, 1),
    K("GetTickCount64", w_GetTickCount64, 0), { "kernel32_vista", "GetTickCount64", 0, w_GetTickCount64 },
    K("TzSpecificLocalTimeToSystemTime", w_TzSpecificLocalTimeToSystemTime, 3), K("EnumResourceNamesW", w_EnumResourceNamesW, 4), K("EnumResourceNamesA", w_EnumResourceNamesA, 4),
    K("FindActCtxSectionGuid", w_fail0, 5), K("QueryActCtxW", w_fail0, 7), K("ReleaseActCtx", w_ok1, 1), K("CreateActCtxA", w_CreateActCtx, 1), K("CreateActCtxW", w_CreateActCtx, 1),
    K("ActivateActCtx", w_ActivateActCtx, 2), K("DeactivateActCtx", w_ok1, 2), K("GetCurrentActCtx", w_GetCurrentActCtx, 1),
    K("AddRefActCtx", w_ok1, 1), K("ZombifyActCtx", w_ok1, 1),
    /* CreateNamedPipeW / ConnectNamedPipe: real implementations live in files.c
       (AF_UNIX-backed named pipes, with the handle + ReadFile/WriteFile plumbing). */
    { "ntdll", "RtlGetVersion", 1, w_RtlGetVersion }, { "ntdll", "RtlFreeHeap", 3, w_RtlFreeHeap },
    { "ntdll", "RtlQueryEnvironmentVariable_U", 3, w_RtlQueryEnvironmentVariable_U }, { "ntdll", "RtlSetEnvironmentVariable", 3, w_RtlSetEnvironmentVariable },
    { "ntdll", "RtlEqualUnicodeString", 3, w_RtlEqualUnicodeString }, { "ntdll", "RtlPrefixUnicodeString", 3, w_RtlPrefixUnicodeString },
    { "ntdll", "RtlCopyUnicodeString", 2, w_RtlCopyUnicodeString }, { "ntdll", "RtlAppendUnicodeStringToString", 2, w_RtlAppendUnicodeStringToString },
    { "ntdll", "RtlAppendUnicodeToString", 2, w_RtlAppendUnicodeToString }, { "ntdll", "RtlCreateUnicodeString", 2, w_RtlCreateUnicodeString },
    { "ntdll", "RtlCreateUnicodeStringFromAsciiz", 2, w_RtlCreateUnicodeStringFromAsciiz }, { "ntdll", "RtlAnsiStringToUnicodeString", 3, w_RtlAnsiStringToUnicodeString },
    { "ntdll", "RtlUnicodeStringToAnsiString", 3, w_RtlUnicodeStringToAnsiString }, { "ntdll", "RtlUnicodeToMultiByteN", 5, w_RtlUnicodeToMultiByteN },
    { "ntdll", "RtlUnicodeToMultiByteSize", 3, w_RtlUnicodeToMultiByteSize }, { "ntdll", "RtlTimeToSecondsSince1970", 2, w_RtlTimeToSecondsSince1970 },
    { "ntdll", "RtlSecondsSince1970ToTime", 2, w_RtlSecondsSince1970ToTime }, { "ntdll", "RtlInitializeBitMap", 3, w_RtlInitializeBitMap },
    { "ntdll", "RtlSetBits", 3, w_RtlSetBits }, { "ntdll", "RtlAreBitsSet", 3, w_RtlAreBitsSet }, { "ntdll", "RtlAreBitsClear", 3, w_RtlAreBitsClear },
    /* apphelp.dll, the shim engine: no compatibility database, every program runs as it is */
    { "apphelp", "SdbInitDatabase", 2, w_fail0 }, { "apphelp", "SdbReleaseDatabase", 1, w_fail0 }, { "apphelp", "SE_DynamicShim", 4, w_fail0 },
    { "apphelp", "ApphelpCheckRunAppEx", 14, w_ok1 }, { "apphelp", "ApphelpCheckRunApp", 9, w_ok1 },
    { "ntdll", "RtlCreateHeap", 6, w_RtlCreateHeap }, { "ntdll", "RtlDestroyHeap", 1, w_RtlDestroyHeap }, { "ntdll", "RtlInitUnicodeString", 2, w_RtlInitUnicodeString },
    { "ntdll", "RtlInitAnsiString", 2, w_RtlInitAnsiString }, { "ntdll", "RtlFreeUnicodeString", 1, w_RtlFreeUnicodeString }, { "ntdll", "RtlFreeAnsiString", 1, w_RtlFreeUnicodeString },
    { "ntdll", "RtlComputeCrc32", 3, w_RtlComputeCrc32 }, { "ntdll", "RtlImageNtHeader", 1, w_RtlImageNtHeader },
    { "ntdll", "RtlImageDirectoryEntryToData", 4, w_RtlImageDirectoryEntryToData },
    { "ntdll", "NtCreateSection", 7, w_efail }, { "ntdll", "NtQuerySection", 5, w_efail },
    { "dbghelp", "ImageRvaToVa", 4, w_ImageRvaToVa }, { "imagehlp", "ImageRvaToVa", 4, w_ImageRvaToVa },
    { "user32", "CharLowerW", 1, w_CharLowerW }, { "user32", "FlashWindow", 2, w_fail0 }, { "user32", "FlashWindowEx", 1, w_fail0 }, { "user32", "MessageBoxExW", 5, w_MessageBoxExW },
    { "user32", "MsgWaitForMultipleObjectsEx", 5, w_MsgWaitForMultipleObjectsEx },
    { "msvcrt", "_makepath", -1, w_makepath }, { "msvcrt", "_wcslwr", -1, w_wcslwr }, { "msvcrt", "_wcsupr", -1, w_wcsupr }, { "msvcrt", "_wcsnicmp", -1, w_wcsnicmp },
    { "msvcrt", "wcsstr", -1, w_wcsstr }, { "msvcrt", "wcstol", -1, w_wcstol }, { "msvcrt", "wcstoul", -1, w_wcstoul }, { "msvcrt", "wcsspn", -1, w_wcsspn }, { "msvcrt", "iswctype", -1, w_iswctype },
    { "shell32", "SHGetFileInfoW", 5, w_SHGetFileInfoW },
    { "user32", "CharPrevW", 2, w_CharPrevW }, { "kernel32", "SetDefaultDllDirectories", 1, w_ok1 }, { "kernel32", "AddDllDirectory", 1, w_ok1 },
    { "shlwapi", "PathStripToRootW", 1, w_PathStripToRootW }, { "shlwapi", "StrFormatByteSizeW", 4, w_StrFormatByteSizeW },
    { "shlwapi", "UrlIsW", 2, w_fail0 }, { "shlwapi", "SHCreateStreamOnFileW", 3, w_efail },
    { "urlmon", "URLDownloadToCacheFileW", 6, w_efail }, { "wininet", "GetUrlCacheEntryInfoW", 3, w_fail0 },
    { "oleaut32", "OleLoadPicture", 5, w_efail },
    /* Windows Installer runs custom actions in a server process it reaches over RPC; there is none */
    { "rpcrt4", "RpcStringBindingComposeW", 6, w_rpc_unavailable }, { "rpcrt4", "RpcBindingFromStringBindingW", 2, w_rpc_unavailable },
    { "rpcrt4", "RpcServerUseProtseqEpW", 4, w_rpc_unavailable }, { "rpcrt4", "RpcServerRegisterIfEx", 6, w_rpc_unavailable },
    { "rpcrt4", "RpcStringFreeW", 1, w_fail0 }, { "rpcrt4", "RpcBindingFree", 1, w_fail0 }, { "rpcrt4", "RpcServerUnregisterIf", 3, w_fail0 },
    { "rpcrt4", "I_RpcExceptionFilter", 1, w_ok1 },
    { NULL, NULL, 0, NULL }
};
