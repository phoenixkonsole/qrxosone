/* RegisterWaitForSingleObject / UnregisterWaitEx: a wait handle stays the same wait until it is unregistered.
 * Chromium's ObjectWatcher (socket reads) registers a once-only wait, lets it fire and unregisters it only
 * later; by then the next read has registered a new wait. Unregistering the old handle must not cancel the
 * new one, or the socket is never watched again (Spotify stalled 30-90 s after a TLS handshake). */
#include <windows.h>
#include <stdio.h>

static volatile LONG fired_a, fired_b;
static void CALLBACK cb_a(PVOID p, BOOLEAN t) { InterlockedIncrement(&fired_a); }
static void CALLBACK cb_b(PVOID p, BOOLEAN t) { InterlockedIncrement(&fired_b); }

int main(void)
{
    HANDLE ea = CreateEventW(NULL, FALSE, FALSE, NULL), eb = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE wa = NULL, wb = NULL;
    BOOL r;
    int i;
    r = RegisterWaitForSingleObject(&wa, ea, cb_a, NULL, INFINITE, WT_EXECUTEONLYONCE | WT_EXECUTEINWAITTHREAD);
    SetEvent(ea);
    for (i = 0; i < 200 && !fired_a; i++) Sleep(5);
    printf("1 a reg=%d fired=%ld\n", r, fired_a);
    r = RegisterWaitForSingleObject(&wb, eb, cb_b, NULL, INFINITE, WT_EXECUTEONLYONCE | WT_EXECUTEINWAITTHREAD);
    printf("2 b reg=%d distinct=%d\n", r, wa != wb);
    UnregisterWaitEx(wa, INVALID_HANDLE_VALUE);               /* the late unregister of the fired wait */
    SetEvent(eb);
    for (i = 0; i < 200 && !fired_b; i++) Sleep(5);
    printf("3 b fired=%ld\n", fired_b);
    UnregisterWaitEx(wb, INVALID_HANDLE_VALUE);
    printf("DONE\n");
    return 0;
}
