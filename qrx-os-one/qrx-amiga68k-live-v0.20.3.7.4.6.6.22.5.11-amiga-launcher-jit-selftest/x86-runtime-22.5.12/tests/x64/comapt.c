/* COM apartments: CoInitializeEx / RoInitialize must fill TEB->ReservedForOle (TEB+0x1758) the way
 * Windows does, because Chromium reads the OLE TLS flags directly (base::win::GetComApartmentTypeForThread)
 * and CHECKs them. Flags at +0x14: 0x80 = apartment-threaded, 0x140 = multithreaded. */
#include <windows.h>
#include <objbase.h>
#include <intrin.h>
#include <stdio.h>

typedef HRESULT (WINAPI *RoInit_t)(int);
typedef void (WINAPI *RoUninit_t)(void);

static int apt(void)                              /* 0 none, 1 STA, 2 MTA (Chromium's reading) */
{
    unsigned char *ole = (unsigned char *)__readgsqword(0x1758);
    DWORD f;
    if (!ole) return 0;
    f = *(DWORD *)(ole + 0x14);
    if (f & 0x80) return 1;
    return (f & 0x140) == 0x140 ? 2 : 0;
}

static DWORD WINAPI mta_thread(LPVOID p)
{
    HRESULT h1 = CoInitializeEx(NULL, COINIT_MULTITHREADED), h2;
    int a = apt();
    h2 = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    printf("2 mta hr=%lx apt=%d again=%lx\n", (unsigned long)h1, a, (unsigned long)h2);
    CoUninitialize();
    printf("3 uninit apt=%d\n", apt());
    return 0;
}

static DWORD WINAPI ro_thread(LPVOID p)
{
    HMODULE m = LoadLibraryA("combase.dll");
    RoInit_t ri = m ? (RoInit_t)GetProcAddress(m, "RoInitialize") : NULL;
    RoUninit_t ru = m ? (RoUninit_t)GetProcAddress(m, "RoUninitialize") : NULL;
    if (!ri || !ru) { printf("4 ro missing\n"); return 0; }
    printf("4 ro hr=%lx apt=%d\n", (unsigned long)ri(1), apt());
    ru();
    return 0;
}

int main(void)
{
    HANDLE t;
    printf("1 sta hr=%lx apt=%d\n", (unsigned long)CoInitializeEx(NULL, COINIT_APARTMENTTHREADED), apt());
    t = CreateThread(NULL, 0, mta_thread, NULL, 0, NULL); WaitForSingleObject(t, INFINITE); CloseHandle(t);
    t = CreateThread(NULL, 0, ro_thread, NULL, 0, NULL); WaitForSingleObject(t, INFINITE); CloseHandle(t);
    CoUninitialize();
    printf("DONE\n");
    return 0;
}
