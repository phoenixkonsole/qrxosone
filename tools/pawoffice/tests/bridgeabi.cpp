// Tests the assembler of LibreOffice's m68k64 UNO bridge (gcc3_aros_m68k64/call.s) against the
// code the m68k64 clang generates, in the QRX OS One 64 guest, without the rest of LibreOffice:
// - uno -> C++: qrxM68k64CallVirtual calls real virtual methods with argument slots built the way
//   uno2cpp.cxx builds them (scalars of every size, float, double, a struct result);
// - C++ -> uno: compiled code calls through a vtable of code snippets (the bytes of cpp2uno.cxx)
//   into qrxM68k64VtableSlotCall; this file's qrxM68k64VtableCall decodes the slots and answers;
// - C++ exceptions thrown through both (the CFI of call.s).
// Prints "PASS: m68k64 bridge ABI" at the end, or the first difference.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

extern "C" {
void qrxM68k64CallVirtual(unsigned long function, unsigned long const* slots, unsigned long count,
                          unsigned long* result);
void qrxM68k64VtableSlotCall();
void qrxM68k64FlushCode(void const* begin, std::size_t length);
}

static int failures = 0;
#define CHECK(c)                                                                                 \
    do {                                                                                         \
        if (!(c)) {                                                                              \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                                     \
            ++failures;                                                                          \
        }                                                                                        \
    } while (0)

struct Big { long a, b, c; };

struct I {
    virtual long mix(long a, double d, int i, float f, signed char c, short s, bool b);
    virtual Big big(long x, int y);
    virtual double dbl(double a, float b);
    virtual float flt(float a);
    virtual int neg(int a);
    virtual void boom(int a);
};

// the C++ side
long I::mix(long a, double d, int i, float f, signed char c, short s, bool b)
{
    return a + static_cast<long>(d * 10) + i + static_cast<long>(f * 100) + c * 1000 + s * 10000
           + (b ? 7 : 0);
}
Big I::big(long x, int y) { return Big{ x, x * 2, x * 3 + y }; }
double I::dbl(double a, float b) { return a * 2 + b; }
float I::flt(float a) { return a / 2; }
int I::neg(int a) { return -a; }
void I::boom(int a) { throw std::runtime_error(a == 1 ? "one" : "other"); }

template <typename T> static void put(unsigned long* slot, T v) // as uno2cpp.cxx's pushSlot
{
    *slot = 0;
    std::memcpy(reinterpret_cast<char*>(slot) + (8 - sizeof v), &v, sizeof v);
}

static unsigned long fn(I* p, int index) { return (*reinterpret_cast<unsigned long**>(p))[index]; }

static void unoToCpp()
{
    I obj;
    unsigned long s[10], d0 = 0;
    // mix(5, 1.5, -3, 0.25f, -2, 300, true)
    s[0] = reinterpret_cast<unsigned long>(&obj);
    put(s + 1, 5L); put(s + 2, 1.5); put(s + 3, -3); put(s + 4, 0.25f);
    put(s + 5, static_cast<signed char>(-2)); put(s + 6, static_cast<short>(300)); put(s + 7, true);
    qrxM68k64CallVirtual(fn(&obj, 0), s, 8, &d0);
    CHECK(static_cast<long>(d0) == 5 + 15 - 3 + 25 - 2000 + 3000000 + 7);
    // big(4, 9): hidden result pointer first
    Big r{ 0, 0, 0 };
    s[0] = reinterpret_cast<unsigned long>(&r);
    s[1] = reinterpret_cast<unsigned long>(&obj);
    put(s + 2, 4L); put(s + 3, 9);
    qrxM68k64CallVirtual(fn(&obj, 1), s, 4, &d0);
    CHECK(r.a == 4 && r.b == 8 && r.c == 21);
    CHECK(d0 == reinterpret_cast<unsigned long>(&r));
    // dbl(2.5, 0.5f) -> 5.5 in D0
    s[0] = reinterpret_cast<unsigned long>(&obj);
    put(s + 1, 2.5); put(s + 2, 0.5f);
    qrxM68k64CallVirtual(fn(&obj, 2), s, 3, &d0);
    double dv; std::memcpy(&dv, &d0, 8);
    CHECK(dv == 5.5);
    // flt(3.0f) -> 1.5f in the low half of D0
    put(s + 1, 3.0f);
    qrxM68k64CallVirtual(fn(&obj, 3), s, 2, &d0);
    unsigned int fb = static_cast<unsigned int>(d0); float fv; std::memcpy(&fv, &fb, 4);
    CHECK(fv == 1.5f);
    // neg(42) -> -42 in the low half
    put(s + 1, 42);
    qrxM68k64CallVirtual(fn(&obj, 4), s, 2, &d0);
    CHECK(static_cast<int>(d0) == -42);
    // an exception out of the called method, through call.s
    put(s + 1, 1);
    bool caught = false;
    try {
        qrxM68k64CallVirtual(fn(&obj, 5), s, 2, &d0);
    } catch (std::runtime_error& e) {
        caught = std::strcmp(e.what(), "one") == 0;
    }
    CHECK(caught);
}

// C++ -> uno: what the proxy's methods see
static long lastIndex = -1;
static unsigned long lastSlots[8];

extern "C" unsigned long qrxM68k64VtableCall(unsigned long packed, unsigned long* slots,
                                             unsigned long* result)
{
    long const index = static_cast<long>(packed >> 32);
    bool const indirect = (packed & 0x80000000) != 0;
    lastIndex = index;
    std::memcpy(lastSlots, slots, sizeof lastSlots);
    auto get4 = [](unsigned long* s) { int v; std::memcpy(&v, reinterpret_cast<char*>(s) + 4, 4); return v; };
    switch (index) {
    case 0: { // mix: this a d i f c s b
        double d; std::memcpy(&d, slots + 2, 8);
        float f; std::memcpy(&f, reinterpret_cast<char*>(slots + 4) + 4, 4);
        signed char c = *(reinterpret_cast<signed char*>(slots + 5) + 7);
        short sh; std::memcpy(&sh, reinterpret_cast<char*>(slots + 6) + 6, 2);
        bool b = *(reinterpret_cast<char*>(slots + 7) + 7) != 0;
        *result = static_cast<unsigned long>(static_cast<long>(slots[1]) + static_cast<long>(d * 10)
            + get4(slots + 3) + static_cast<long>(f * 100) + c * 1000 + sh * 10000 + (b ? 7 : 0));
        break;
    }
    case 1: { // big: [ret] this x y
        Big* r = reinterpret_cast<Big*>(slots[0]);
        r->a = static_cast<long>(slots[2]); r->b = 77; r->c = get4(slots + 3);
        *result = slots[0];
        break;
    }
    case 2: { // dbl: this a b
        double a; std::memcpy(&a, slots + 1, 8);
        float b; std::memcpy(&b, reinterpret_cast<char*>(slots + 2) + 4, 4);
        double r = a + b;
        std::memcpy(result, &r, 8);
        break;
    }
    case 3: { // flt
        float a; std::memcpy(&a, reinterpret_cast<char*>(slots + 1) + 4, 4);
        float r = a * 4; unsigned int u; std::memcpy(&u, &r, 4);
        *result = u;
        break;
    }
    case 4: // neg: sign-extended, as cpp2uno.cxx does
        *result = static_cast<unsigned long>(static_cast<long>(-get4(slots + 1)));
        break;
    case 5:
        throw std::runtime_error("from the bridge");
    }
    return indirect ? 1 : 0;
}

static void cppToUno()
{
    // a proxy: its vtable points at code snippets, as cpp2uno.cxx makes them
    constexpr int n = 6;
    unsigned char* code = static_cast<unsigned char*>(std::malloc(n * 32));
    unsigned long* vtable = static_cast<unsigned long*>(std::malloc((n + 2) * 8));
    vtable += 2;
    for (int i = 0; i != n; ++i) {
        unsigned long packed = (static_cast<unsigned long>(i) << 32) | (i == 1 ? 0x80000000UL : 0);
        unsigned long target = reinterpret_cast<unsigned long>(&qrxM68k64VtableSlotCall);
        unsigned char* p = code + i * 32;
        *p++ = 0xA0; *p++ = 0x08; *p++ = 0x20; *p++ = 0x3C;
        for (int b = 56; b >= 0; b -= 8) *p++ = static_cast<unsigned char>(packed >> b);
        *p++ = 0xA0; *p++ = 0x08; *p++ = 0x22; *p++ = 0x7C;
        for (int b = 56; b >= 0; b -= 8) *p++ = static_cast<unsigned char>(target >> b);
        *p++ = 0x4E; *p++ = 0xD1;
        while (p != code + (i + 1) * 32) { *p++ = 0x4E; *p++ = 0x71; }
        vtable[i] = reinterpret_cast<unsigned long>(code + i * 32);
    }
    qrxM68k64FlushCode(code, n * 32);
    unsigned long object[2] = { reinterpret_cast<unsigned long>(vtable), 0 };
    I* volatile proxy = reinterpret_cast<I*>(object);

    long m = proxy->mix(5, 1.5, -3, 0.25f, -2, 300, true);
    CHECK(lastIndex == 0);
    CHECK(lastSlots[0] == reinterpret_cast<unsigned long>(object));
    CHECK(m == 5 + 15 - 3 + 25 - 2000 + 3000000 + 7);
    Big r = proxy->big(11, 13);
    CHECK(lastIndex == 1);
    CHECK(lastSlots[1] == reinterpret_cast<unsigned long>(object));
    CHECK(r.a == 11 && r.b == 77 && r.c == 13);
    CHECK(proxy->dbl(2.25, 0.5f) == 2.75);
    CHECK(proxy->flt(1.5f) == 6.0f);
    CHECK(proxy->neg(-9) == 9);
    // a struct result in a deeper call with locals around it: the 4-byte pop must be right
    long before = 123456789;
    Big r2 = proxy->big(-1, -2);
    long after = before + r2.a;
    CHECK(after == 123456788 && r2.c == -2);
    bool caught = false;
    try {
        proxy->boom(0);
    } catch (std::runtime_error& e) {
        caught = std::strcmp(e.what(), "from the bridge") == 0;
    }
    CHECK(caught);
}

int main()
{
    unoToCpp();
    std::printf("uno->C++ done, %d failures\n", failures);
    cppToUno();
    std::printf("C++->uno done, %d failures\n", failures);
    if (failures == 0)
        std::printf("PASS: m68k64 bridge ABI\n");
    return failures == 0 ? 0 : 20;
}
