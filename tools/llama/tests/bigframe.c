/* A frame over 32 KB (the m68k64 backend reaches it with LEA64far since its fix): the arguments and a
 * local array at the far end of a 40 KB frame must come back right. Prints "bigframe ok". */
#include <stdio.h>
#include <string.h>
__attribute__((noinline)) static long far_frame(long a, long b, const char *s)
{
    volatile char big[40000];
    memset((char *)big, (int)(a & 0x7F), sizeof big);
    big[39999] = (char)b;
    long sum = 0;
    for (int i = 0; i < 40000; i += 1000) sum += big[i];
    return sum + big[39999] + (long)strlen(s) + a * 1000 + b;
}
int main(void)
{
    long r = far_frame(3, 5, "abc");
    long want = 40 * 3 + 5 + 3 + 3000 + 5;
    printf(r == want ? "bigframe ok\n" : "bigframe WRONG: %ld, want %ld\n", r, want);
    return r != want;
}
