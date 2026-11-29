// Checks that C++ exception unwinding on m68k64 restores the callee-saved registers (d2-d7,
// a2-a5) of the frames it passes through: values live across a call that throws and is caught
// further up must be intact after the catch. LibreOffice's PathSettings::impl_updatePath catches
// NoSuchElementException and goes on with its locals.
// Build: m68k64-aros-c++ -O2 ehregs.cpp -o EHRegs; run in the guest, prints PASS or FAIL.
#include <cstdio>
#include <stdexcept>

__attribute__((noinline)) void thrower(int n)
{
    if (n > 0)
        throw std::runtime_error("x");
}

// many values live across the call: the compiler keeps them in callee-saved registers
__attribute__((noinline)) long middle(long a, long b, long c, long d, int n)
{
    long e = a * 3, f = b * 5, g = c * 7, h = d * 11;
    void* p = &e; void* q = &f; void* r = &g; void* s = &h;
    try {
        thrower(n);
    } catch (const std::exception&) {
        // after the catch: every value must still be right
        long sum = e + f + g + h + (long)(p != &e) + (long)(q != &f) + (long)(r != &g) + (long)(s != &h);
        return sum + a + b + c + d;
    }
    return -1;
}

// the caller has its own values in callee-saved registers; middle() must not clobber them,
// also not through the unwinder
__attribute__((noinline)) int outer(int n)
{
    long x1 = n + 101, x2 = n + 202, x3 = n + 303, x4 = n + 404, x5 = n + 505, x6 = n + 606;
    long r = middle(x1, x2, x3, x4, n);
    long want = (x1 * 3 + x2 * 5 + x3 * 7 + x4 * 11) + x1 + x2 + x3 + x4;
    std::printf("middle %ld want %ld; caller values %ld %ld %ld %ld %ld %ld\n", r, want, x1, x2, x3, x4, x5, x6);
    return r == want && x1 == n + 101 && x2 == n + 202 && x3 == n + 303 && x4 == n + 404
        && x5 == n + 505 && x6 == n + 606;
}

int main(int argc, char**)
{
    int ok = outer(argc);           // argc >= 1: thrower throws
    std::printf("%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
