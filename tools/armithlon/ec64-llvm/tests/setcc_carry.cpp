// Regression test for llvm-22.1.2-m68k64-setcc-carry.patch, run in the QRX OS One 64 guest.
// "select (x == 0), -1, y" became "cmpi.q #1, x; subx.l d0, d0; or.l y, d0": the 68k's CMP leaves
// the X flag alone, so SUBX used whatever an earlier instruction left in X. libc++'s
// u16string_view::find returned (nullptr - data) / 2 instead of npos, and LibreOffice's
// OUString::indexOf with it (every file URL was rejected). Expected output:
//   idx16 '?' -1  '/' 5  'A' 15
//   idx8  '?' -1  '/' 5
//   raw16 '?' 0000000000000000 (null? 1) ...
// Before the fix (2026-11-29): idx16 '?' -501708.
#include <cstdio>
#include <string_view>
#include <cstring>
__attribute__((noinline)) int idx16(const char16_t* s, int n, char16_t c)
{ std::u16string_view v(s, n); auto i = v.find(c); return i == v.npos ? -1 : i; }
__attribute__((noinline)) int idx8(const char* s, int n, char c)
{ std::string_view v(s, n); auto i = v.find(c); return i == v.npos ? -1 : i; }
__attribute__((noinline)) const char16_t* raw16(const char16_t* s, std::size_t n, char16_t c)
{ return std::char_traits<char16_t>::find(s, n, c); }
int main()
{
    const char16_t* u = u"file:///QRXSYS/Apps";
    int n = (int)std::char_traits<char16_t>::length(u);
    std::printf("idx16 '?' %d  '/' %d  'A' %d\n", idx16(u, n, u'?'), idx16(u, n, u'/'), idx16(u, n, u'A'));
    std::printf("idx8  '?' %d  '/' %d\n", idx8("file:///x", 9, '?'), idx8("file:///x", 9, '/'));
    const char16_t* r = raw16(u, n, u'?');
    std::printf("raw16 '?' %p (null? %d) data %p\n", (const void*)r, r == nullptr, (const void*)u);
    return 0;
}
