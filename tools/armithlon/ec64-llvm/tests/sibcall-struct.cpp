// A tail call that forwards a 4-byte struct argument as an int (LibreOffice's SwNodes::InsertNode:
// BigPtrArray::Insert(pNode, sal_Int32(nPos)) with nPos an o3tl::strong_int<int>). The struct comes
// byval at the start of its 8-byte stack slot, the int goes to the slot's high half (big endian):
// the sibling call must store it there, not take the slot as already in place.
// Checked by sibcall-struct.sh on the assembly and, with a guest, by the program's output.
#ifndef SIBCALL_ASM_ONLY   // sibcall-struct.sh: the functions only, without a C library
#include <cstdio>
#endif
struct Off { int v; constexpr explicit Off(int x) : v(x) {} };
__attribute__((noinline)) int sink(void *p, int pos) { return pos + (p ? 0 : 1); }
__attribute__((noinline)) int forward(void *p, Off o) { return sink(p, o.v); }
#ifndef SIBCALL_ASM_ONLY
int main()
{
    volatile int x = 7;
    int r = forward(&r, Off(x));
    std::printf("forward(7) = %d\n%s\n", r, r == 7 ? "PASS" : "FAIL");
    return r == 7 ? 0 : 1;
}
#endif
