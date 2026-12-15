/* WaitOnAddress / WakeByAddress: immediate-return, timeout, and cross-thread wake. */
#include <windows.h>
#include <stdio.h>

static volatile LONG g_val;

static DWORD WINAPI waker(LPVOID p)
{
    (void)p;
    Sleep(50);
    InterlockedExchange(&g_val, 1);
    WakeByAddressSingle((PVOID)&g_val);
    return 0;
}

int main(void)
{
    LONG cmp, cur;
    BOOL r;
    HANDLE th;

    /* 1: the value already differs from the compare value -> return at once, TRUE */
    cmp = 5; cur = 7;
    r = WaitOnAddress(&cur, &cmp, sizeof(LONG), INFINITE);
    printf("1 immediate r=%d\n", r ? 1 : 0);

    /* 2: equal and no waker -> time out, FALSE, ERROR_TIMEOUT */
    g_val = 0; cmp = 0;
    r = WaitOnAddress((PVOID)&g_val, &cmp, sizeof(LONG), 100);
    printf("2 timeout r=%d err=%lu\n", r ? 1 : 0, (unsigned long)GetLastError());

    /* 3: another thread changes the value and wakes -> TRUE, value seen */
    g_val = 0; cmp = 0;
    th = CreateThread(NULL, 0, waker, NULL, 0, NULL);
    r = WaitOnAddress((PVOID)&g_val, &cmp, sizeof(LONG), INFINITE);
    printf("3 woken r=%d val=%ld\n", r ? 1 : 0, (long)g_val);
    WaitForSingleObject(th, INFINITE);

    printf("DONE\n");
    return 0;
}
