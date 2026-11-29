// Regression test for llvm-22.1.2-m68k64-dual-return-ssp.patch: a function with a stack
// protector must return a pointer in A0 as well as in D0. Before the fix the copy to the second
// register was deleted when the stack protector split the return block, and a caller that reads
// A0 got a stale value (LibreOffice: unordered_map::operator[] in PathSettings).
// Build: m68k64-aros-c++ -O2 -fstack-protector-all dual_return_ssp.cpp <__stack_chk_guard and
// __stack_chk_fail: the object of tools/libreoffice/compat/qrxlocompat.c, built as C> -o DualRetSSP
// In the guest: prints "PASS" (before the fix: "FAIL", with the stale address).
// The assembly shows it as well: m68k64-aros-c++ -O2 -fstack-protector-all -S -o - this file;
// get() must end with a move of the result into %a0 before "rts".
#include <cstdio>

struct M { long a, b, c; long* p; };
static long slot[4];

// noinline: the call goes through the return registers; c++ leaves A0 pointing at m->c
__attribute__((noinline)) long* get(M* m) { m->c++; return m->p + 3; }

int main()
{
    M m = { 0, 0, 0, slot };
    long* r = get(&m);          // pointer result: the caller reads A0
    bool ok = r == slot + 3;
    std::printf("got %p want %p\n%s\n", (void*)r, (void*)(slot + 3), ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
