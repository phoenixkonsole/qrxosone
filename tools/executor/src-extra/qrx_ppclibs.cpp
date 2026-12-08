/* QRX OS One: PowerPC shared-library entry points Executor 2000 does not have.
 *
 * Classic PowerPC applications import from MathLib, StdCLib and InterfaceLib by name.  Executor
 * generates InterfaceLib entries from its trap definitions; MathLib and StdCLib do not exist at
 * all, and some InterfaceLib functions that are inline glue on 68k (p2cstr, GetDblTime, ...)
 * have no PowerPC entry.  An unresolved import becomes a stub that aborts the emulator at its
 * first call ("Unimplemented PPC entrypoint").
 *
 * The functions here follow the PowerPC calling conventions of "Mac OS Runtime Architectures":
 * integer and pointer arguments in r3..r10, floating-point ones in f1..f13 (a double also takes
 * up two GPR slots), results in r3 or f1; the entry returns the address to continue at (lr).
 * Guest addresses are translated with SYN68K_TO_US.  Registered from traps::init()
 * (qrx_register_ppc_libs), before any fragment is prepared.
 *
 * The set is driven by real applications (docs/MACOS_APPS_CHECKLIST.md): StarCraft and Diablo
 * (p2cstr, FPDebugLib), Escape Velocity and Unreal Tournament (MathLib), Marathon (StdCLib),
 * Warcraft II (GetCaretTime). */
#include <base/common.h>
#include <base/builtinlibs.h>
#include <OSUtil.h>
#include <ToolboxEvent.h>
#include <SegmentLdr.h>
#include <DialogMgr.h>
#include <ToolboxUtil.h>
#include <IntlUtil.h>
#include <SoundDvr.h>
#include <TimeMgr.h>
#include <FileMgr.h>
#include <OSEvent.h>
#include <CQuickDraw.h>
#include <MemoryMgr.h>
#include <PowerCore.h>
#include <Components.h>
#include <base/cpu.h>

#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

using namespace Executor;

namespace
{
uint8_t *G(uint32_t addr)
{
    return addr ? (uint8_t *)SYN68K_TO_US(addr) : nullptr;
}

void put32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

/* r3 = value, continue at lr */
uint32_t ret(PowerCore &cpu, uint32_t v)
{
    cpu.r[3] = v;
    return cpu.lr;
}

uint32_t retf(PowerCore &cpu, double v)
{
    cpu.f[1] = v;
    return cpu.lr;
}

using D1 = double (*)(double);
void math1(const char *name, D1 f)
{
    builtinlibs::addPPCEntrypoint("MathLib", name, [f](PowerCore &cpu) { return retf(cpu, f(cpu.f[1])); });
}
void math2(const char *name, double (*f)(double, double))
{
    builtinlibs::addPPCEntrypoint("MathLib", name, [f](PowerCore &cpu) { return retf(cpu, f(cpu.f[1], cpu.f[2])); });
}

void lib(const char *library, const char *name, std::function<uint32_t(PowerCore &)> f)
{
    builtinlibs::addPPCEntrypoint(library, name, std::move(f));
}

uint32_t pstrToC(uint32_t s)
{
    /* in place, like the Toolbox's p2cstr: the length byte goes, a NUL ends the text */
    uint8_t *p = G(s);
    if(!p)
        return 0;
    unsigned n = p[0];
    std::memmove(p, p + 1, n);
    p[n] = 0;
    return s;
}

uint32_t cstrToP(uint32_t s)
{
    uint8_t *p = G(s);
    if(!p)
        return 0;
    size_t n = std::strlen((char *)p);
    if(n > 255)
        n = 255;
    std::memmove(p + 1, p, n);
    p[0] = (uint8_t)n;
    return s;
}

uint32_t randState = 1;

template<typename T> T P(uint32_t addr) { return (T)G(addr); }   /* guest address -> host pointer type */
int16_t S16(uint32_t r) { return (int16_t)(r & 0xFFFF); }

void put16(uint8_t *p, uint16_t v)
{
    p[0] = v >> 8; p[1] = v;
}

/* High-level HFS glue of InterfaceLib on top of Executor's parameter-block calls */
OSErr hsetFInfo(int16_t vref, int32_t dirid, uint32_t name, uint32_t finfo)
{
    HParamBlockRec hpb;
    std::memset(&hpb, 0, sizeof hpb);
    hpb.fileParam.ioVRefNum = vref;
    hpb.fileParam.ioDirID = dirid;
    hpb.fileParam.ioNamePtr = P<StringPtr>(name);
    hpb.fileParam.ioFDirIndex = 0;
    OSErr err = PBHGetFInfo(&hpb, false);
    if(err == noErr)
    {
        hpb.fileParam.ioDirID = dirid;
        hpb.fileParam.ioFlFndrInfo = *P<FInfo *>(finfo);
        err = PBHSetFInfo(&hpb, false);
    }
    return err;
}
}

/* ------------------------------------------------------------------ Component Manager
 * No components are registered.  68k: _ComponentDispatch (A82A) with the routine selector in D0
 * and Pascal arguments; the handler pops the arguments and writes the result into the slot the
 * caller reserved.  {argument bytes, result bytes, result value} per selector. */
namespace
{
struct CompSel { int args, res; int32_t value; };
CompSel compSel(unsigned sel)
{
    const int32_t invalid = -3000;      /* invalidComponentID */
    switch(sel)
    {
        case 0x01: return {22, 4, 0};       /* RegisterComponent -> 0 */
        case 0x02: return {4, 2, invalid};  /* UnregisterComponent */
        case 0x03: return {4, 4, 0};        /* CountComponents -> 0 */
        case 0x04: return {8, 4, 0};        /* FindNextComponent -> none */
        case 0x05: return {20, 2, invalid}; /* GetComponentInfo */
        case 0x06: return {0, 4, 1};        /* GetComponentListModSeed */
        case 0x07: return {4, 4, 0};        /* OpenComponent -> no instance */
        case 0x08: return {4, 2, 0};        /* CloseComponent */
        case 0x0A: return {4, 2, invalid};  /* GetComponentInstanceError */
        case 0x0B: return {6, 0, 0};        /* SetComponentInstanceError */
        case 0x0C: return {4, 4, 0};        /* GetComponentInstanceStorage */
        case 0x0D: return {8, 0, 0};        /* SetComponentInstanceStorage */
        case 0x0E: return {4, 4, 0};        /* GetComponentInstanceA5 */
        case 0x0F: return {8, 0, 0};        /* SetComponentInstanceA5 */
        case 0x10: return {4, 4, 0};        /* GetComponentRefcon */
        case 0x11: return {8, 0, 0};        /* SetComponentRefcon */
        case 0x12: return {6, 4, 0};        /* RegisterComponentResource -> 0 */
        case 0x13: return {4, 4, 0};        /* CountComponentInstances */
        case 0x15: return {4, 2, -1};       /* OpenComponentResFile */
        case 0x18: return {6, 2, 0};        /* CloseComponentResFile */
        case 0x21: return {8, 4, 0};        /* OpenDefaultComponent -> no instance */
        case 0x2D: return {8, 2, invalid};  /* OpenAComponent */
        case 0x2E: return {12, 2, invalid}; /* OpenADefaultComponent */
        default:   return {-1, 0, 0};
    }
}
}

RAW_68K_IMPLEMENTATION(ComponentDispatch)
{
    syn68k_addr_t retaddr = POPADDR();
    unsigned sel = EM_D0 & 0xFF;
    CompSel c = compSel(sel);
    if(c.args < 0)
    {
        /* selector 0 (a call into a component instance) or an unknown routine: without
           components there is no instance to call; badComponentSelector */
        EM_D0 = (uint32_t)(int32_t)-2002;
        return retaddr;
    }
    if(sel == 0x2D || sel == 0x2E)          /* the ComponentInstance* out-parameter: 0 */
        if(uint8_t *out = G(*(GUEST<uint32_t> *)SYN68K_TO_US(EM_A7)))
            put32(out, 0);
    EM_A7 += c.args;
    if(c.res == 4)
        *(GUEST<uint32_t> *)SYN68K_TO_US(EM_A7) = (uint32_t)c.value;
    else if(c.res == 2)
        *(GUEST<uint16_t> *)SYN68K_TO_US(EM_A7) = (uint16_t)c.value;
    return retaddr;
}

namespace Executor
{
void qrx_register_quicktime();
void qrx_register_sprockets();

void qrx_register_ppc_libs()
{
    /* ---------------------------------------------------------------- MathLib */
    math1("sin", ::sin); math1("cos", ::cos); math1("tan", ::tan);
    math1("asin", ::asin); math1("acos", ::acos); math1("atan", ::atan);
    math1("sinh", ::sinh); math1("cosh", ::cosh); math1("tanh", ::tanh);
    math1("sqrt", ::sqrt); math1("exp", ::exp); math1("log", ::log); math1("log10", ::log10);
    math1("fabs", ::fabs); math1("floor", ::floor); math1("ceil", ::ceil);
    math1("rint", ::rint); math1("trunc", ::trunc); math1("exp2", ::exp2); math1("log2", ::log2);
    math1("expm1", ::expm1); math1("log1p", ::log1p); math1("logb", ::logb);
    math2("atan2", ::atan2); math2("pow", ::pow); math2("fmod", ::fmod);
    math2("hypot", ::hypot); math2("copysign", ::copysign); math2("remainder", ::remainder);
    math2("fdim", ::fdim); math2("fmax", ::fmax); math2("fmin", ::fmin);
    lib("MathLib", "ldexp", [](PowerCore &cpu) { return retf(cpu, std::ldexp(cpu.f[1], (int32_t)cpu.r[5])); });
    lib("MathLib", "scalb", [](PowerCore &cpu) { return retf(cpu, std::ldexp(cpu.f[1], (int32_t)cpu.r[5])); });
    lib("MathLib", "frexp", [](PowerCore &cpu) {
        int e = 0;
        double m = std::frexp(cpu.f[1], &e);
        if(uint8_t *p = G(cpu.r[5])) put32(p, (uint32_t)e);
        return retf(cpu, m);
    });
    lib("MathLib", "modf", [](PowerCore &cpu) {
        double ip = 0;
        double fp = std::modf(cpu.f[1], &ip);
        if(uint8_t *p = G(cpu.r[5]))
        {
            uint64_t b;
            std::memcpy(&b, &ip, 8);
            put32(p, (uint32_t)(b >> 32));
            put32(p + 4, (uint32_t)b);
        }
        return retf(cpu, fp);
    });

    /* ---------------------------------------------------------------- StdCLib (the simple part) */
    lib("StdCLib", "_BreakPoint", [](PowerCore &cpu) { return cpu.lr; });   /* debugger break: ignored */
    lib("StdCLib", "memcpy", [](PowerCore &cpu) {
        std::memcpy(G(cpu.r[3]), G(cpu.r[4]), cpu.r[5]); return ret(cpu, cpu.r[3]); });
    lib("StdCLib", "memmove", [](PowerCore &cpu) {
        std::memmove(G(cpu.r[3]), G(cpu.r[4]), cpu.r[5]); return ret(cpu, cpu.r[3]); });
    lib("StdCLib", "memset", [](PowerCore &cpu) {
        std::memset(G(cpu.r[3]), (int)cpu.r[4], cpu.r[5]); return ret(cpu, cpu.r[3]); });
    lib("StdCLib", "memcmp", [](PowerCore &cpu) {
        return ret(cpu, (uint32_t)std::memcmp(G(cpu.r[3]), G(cpu.r[4]), cpu.r[5])); });
    lib("StdCLib", "strlen", [](PowerCore &cpu) {
        return ret(cpu, (uint32_t)std::strlen((char *)G(cpu.r[3]))); });
    lib("StdCLib", "strcmp", [](PowerCore &cpu) {
        return ret(cpu, (uint32_t)std::strcmp((char *)G(cpu.r[3]), (char *)G(cpu.r[4]))); });
    lib("StdCLib", "strncmp", [](PowerCore &cpu) {
        return ret(cpu, (uint32_t)std::strncmp((char *)G(cpu.r[3]), (char *)G(cpu.r[4]), cpu.r[5])); });
    lib("StdCLib", "strcpy", [](PowerCore &cpu) {
        std::strcpy((char *)G(cpu.r[3]), (char *)G(cpu.r[4])); return ret(cpu, cpu.r[3]); });
    lib("StdCLib", "strncpy", [](PowerCore &cpu) {
        std::strncpy((char *)G(cpu.r[3]), (char *)G(cpu.r[4]), cpu.r[5]); return ret(cpu, cpu.r[3]); });
    lib("StdCLib", "strcat", [](PowerCore &cpu) {
        std::strcat((char *)G(cpu.r[3]), (char *)G(cpu.r[4])); return ret(cpu, cpu.r[3]); });
    lib("StdCLib", "abs", [](PowerCore &cpu) { return ret(cpu, (uint32_t)std::abs((int32_t)cpu.r[3])); });
    lib("StdCLib", "labs", [](PowerCore &cpu) { return ret(cpu, (uint32_t)std::abs((int32_t)cpu.r[3])); });
    lib("StdCLib", "toupper", [](PowerCore &cpu) { return ret(cpu, (uint32_t)std::toupper((int32_t)cpu.r[3])); });
    lib("StdCLib", "tolower", [](PowerCore &cpu) { return ret(cpu, (uint32_t)std::tolower((int32_t)cpu.r[3])); });
    lib("StdCLib", "srand", [](PowerCore &cpu) { randState = cpu.r[3]; return cpu.lr; });
    lib("StdCLib", "rand", [](PowerCore &cpu) {
        /* the ANSI example generator, as MPW's StdCLib: 0..32767 */
        randState = randState * 1103515245u + 12345u;
        return ret(cpu, (randState / 65536u) % 32768u);
    });
    lib("StdCLib", "clock", [](PowerCore &cpu) {
        /* CLOCKS_PER_SEC is 60 on the Mac */
        return ret(cpu, (uint32_t)TickCount());
    });
    /* setjmp/longjmp: the buffer keeps what the callee must preserve under the PowerPC ABI
     * (r1, r2, lr, cr, r13-r31, f14-f31); 64 words fit the 70-word MPW jmp_buf */
    auto setjmpFn = [](PowerCore &cpu) {
        uint8_t *b = G(cpu.r[3]);
        if(b)
        {
            put32(b, cpu.r[1]); put32(b + 4, cpu.r[2]); put32(b + 8, cpu.lr); put32(b + 12, cpu.cr);
            for(int i = 13; i < 32; i++)
                put32(b + 16 + (i - 13) * 4, cpu.r[i]);
            for(int i = 14; i < 32; i++)
            {
                uint64_t v;
                std::memcpy(&v, &cpu.f[i], 8);
                put32(b + 92 + (i - 14) * 8, (uint32_t)(v >> 32));
                put32(b + 96 + (i - 14) * 8, (uint32_t)v);
            }
        }
        return ret(cpu, 0);
    };
    lib("StdCLib", "__setjmp", setjmpFn);
    lib("StdCLib", "setjmp", setjmpFn);
    lib("StdCLib", "longjmp", [](PowerCore &cpu) {
        const uint8_t *b = G(cpu.r[3]);
        uint32_t val = cpu.r[4] ? cpu.r[4] : 1;
        auto get32 = [](const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; };
        if(!b)
            return ret(cpu, val);
        cpu.r[1] = get32(b); cpu.r[2] = get32(b + 4); cpu.lr = get32(b + 8); cpu.cr = get32(b + 12);
        for(int i = 13; i < 32; i++)
            cpu.r[i] = get32(b + 16 + (i - 13) * 4);
        for(int i = 14; i < 32; i++)
        {
            uint64_t v = (uint64_t)get32(b + 92 + (i - 14) * 8) << 32 | get32(b + 96 + (i - 14) * 8);
            std::memcpy(&cpu.f[i], &v, 8);
        }
        return ret(cpu, val);
    });
    lib("StdCLib", "atexit", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("StdCLib", "exit", [](PowerCore &cpu) -> uint32_t { ExitToShell(); return cpu.lr; });

    /* ---------------------------------------------------------------- InterfaceLib gaps */
    lib("InterfaceLib", "p2cstr", [](PowerCore &cpu) { return ret(cpu, pstrToC(cpu.r[3])); });
    lib("InterfaceLib", "c2pstr", [](PowerCore &cpu) { return ret(cpu, cstrToP(cpu.r[3])); });
    lib("InterfaceLib", "P2CStr", [](PowerCore &cpu) { return ret(cpu, pstrToC(cpu.r[3])); });
    lib("InterfaceLib", "C2PStr", [](PowerCore &cpu) { return ret(cpu, cstrToP(cpu.r[3])); });
    lib("InterfaceLib", "GetDblTime", [](PowerCore &cpu) { return ret(cpu, (uint32_t)GetDblTime()); });
    lib("InterfaceLib", "GetCaretTime", [](PowerCore &cpu) { return ret(cpu, (uint32_t)GetCaretTime()); });
    lib("InterfaceLib", "GetDateTime", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[3]))
            put32(p, (uint32_t)LM(Time));
        return cpu.lr;
    });
    lib("InterfaceLib", "GetTime", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[3]))
            SecondsToDate(LM(Time), (DateTimeRec *)p);
        return cpu.lr;
    });
    lib("InterfaceLib", "Microseconds", [](PowerCore &cpu) {
        static const auto t0 = std::chrono::steady_clock::now();
        uint64_t us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - t0).count();
        if(uint8_t *p = G(cpu.r[3]))
        {
            put32(p, (uint32_t)(us >> 32));
            put32(p + 4, (uint32_t)us);
        }
        return cpu.lr;
    });
    lib("InterfaceLib", "EqualString", [](PowerCore &cpu) {
        const uint8_t *a = G(cpu.r[3]), *b = G(cpu.r[4]);
        bool caseSens = (cpu.r[5] & 0xFF) != 0;
        if(!a || !b || a[0] != b[0])
            return ret(cpu, 0);
        for(unsigned i = 1; i <= a[0]; i++)
        {
            uint8_t x = a[i], y = b[i];
            if(!caseSens)
            {
                x = (uint8_t)std::toupper(x);
                y = (uint8_t)std::toupper(y);
            }
            if(x != y)
                return ret(cpu, 0);
        }
        return ret(cpu, 1);
    });
    /* A5 worlds do not exist for PowerPC code; the 68k A5 stays as it is */
    lib("InterfaceLib", "SetA5", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "SetCurrentA5", [](PowerCore &cpu) { return ret(cpu, 0); });


    /* ---------------------------------------------------------------- wave 2: Executor has the C code */
    lib("InterfaceLib", "HSetFInfo", [](PowerCore &cpu) {
        return ret(cpu, (uint16_t)hsetFInfo(S16(cpu.r[3]), (int32_t)cpu.r[4], cpu.r[5], cpu.r[6])); });
    lib("InterfaceLib", "HGetVol", [](PowerCore &cpu) {
        WDPBRec wpb;
        std::memset(&wpb, 0, sizeof wpb);
        wpb.ioNamePtr = P<StringPtr>(cpu.r[3]);
        OSErr err = PBHGetVol(&wpb, false);
        if(uint8_t *v = G(cpu.r[4])) put16(v, (uint16_t)(int16_t)wpb.ioVRefNum);
        if(uint8_t *d = G(cpu.r[5])) put32(d, (uint32_t)(int32_t)wpb.ioWDDirID);
        return ret(cpu, (uint16_t)err);
    });
    lib("InterfaceLib", "HDelete", [](PowerCore &cpu) {
        HParamBlockRec hpb;
        std::memset(&hpb, 0, sizeof hpb);
        hpb.fileParam.ioVRefNum = S16(cpu.r[3]);
        hpb.fileParam.ioDirID = (int32_t)cpu.r[4];
        hpb.fileParam.ioNamePtr = P<StringPtr>(cpu.r[5]);
        return ret(cpu, (uint16_t)PBHDelete(&hpb, false));
    });
    lib("InterfaceLib", "HRstFLock", [](PowerCore &cpu) {
        HParamBlockRec hpb;
        std::memset(&hpb, 0, sizeof hpb);
        hpb.fileParam.ioVRefNum = S16(cpu.r[3]);
        hpb.fileParam.ioDirID = (int32_t)cpu.r[4];
        hpb.fileParam.ioNamePtr = P<StringPtr>(cpu.r[5]);
        return ret(cpu, (uint16_t)PBHRstFLock(&hpb, false));
    });
    lib("InterfaceLib", "DirCreate", [](PowerCore &cpu) {
        HParamBlockRec hpb;
        std::memset(&hpb, 0, sizeof hpb);
        hpb.fileParam.ioVRefNum = S16(cpu.r[3]);
        hpb.fileParam.ioDirID = (int32_t)cpu.r[4];
        hpb.fileParam.ioNamePtr = P<StringPtr>(cpu.r[5]);
        OSErr err = PBDirCreate(&hpb, false);
        if(uint8_t *d = G(cpu.r[6])) put32(d, (uint32_t)(int32_t)hpb.fileParam.ioDirID);
        return ret(cpu, (uint16_t)err);
    });
    lib("InterfaceLib", "GetVInfo", [](PowerCore &cpu) {
        return ret(cpu, (uint16_t)GetVInfo(S16(cpu.r[3]), P<StringPtr>(cpu.r[4]),
                                           P<GUEST<INTEGER> *>(cpu.r[5]), P<GUEST<LONGINT> *>(cpu.r[6])));
    });
    lib("InterfaceLib", "GetWDInfo", [](PowerCore &cpu) {
        return ret(cpu, (uint16_t)GetWDInfo(S16(cpu.r[3]), P<GUEST<INTEGER> *>(cpu.r[4]),
                                            P<GUEST<LONGINT> *>(cpu.r[5]), P<GUEST<LONGINT> *>(cpu.r[6])));
    });
    lib("InterfaceLib", "CountDITL", [](PowerCore &cpu) { return ret(cpu, (uint16_t)CountDITL(P<DialogPtr>(cpu.r[3]))); });
    lib("InterfaceLib", "AppendDITL", [](PowerCore &cpu) {
        AppendDITL(P<DialogPtr>(cpu.r[3]), P<Handle>(cpu.r[4]), (DITLMethod)S16(cpu.r[5])); return cpu.lr; });
    lib("InterfaceLib", "ShortenDITL", [](PowerCore &cpu) {
        ShortenDITL(P<DialogPtr>(cpu.r[3]), S16(cpu.r[4])); return cpu.lr; });
    lib("InterfaceLib", "DialogCut", [](PowerCore &cpu) { DialogCut(P<DialogPtr>(cpu.r[3])); return cpu.lr; });
    lib("InterfaceLib", "DialogCopy", [](PowerCore &cpu) { DialogCopy(P<DialogPtr>(cpu.r[3])); return cpu.lr; });
    lib("InterfaceLib", "DialogPaste", [](PowerCore &cpu) { DialogPaste(P<DialogPtr>(cpu.r[3])); return cpu.lr; });
    lib("InterfaceLib", "DialogDelete", [](PowerCore &cpu) { DialogDelete(P<DialogPtr>(cpu.r[3])); return cpu.lr; });
    lib("InterfaceLib", "GetIndPattern", [](PowerCore &cpu) {
        GetIndPattern(P<Byte *>(cpu.r[3]), S16(cpu.r[4]), S16(cpu.r[5])); return cpu.lr; });
    lib("InterfaceLib", "IUCompString", [](PowerCore &cpu) {
        return ret(cpu, (uint16_t)IUCompString(P<ConstStringPtr>(cpu.r[3]), P<ConstStringPtr>(cpu.r[4]))); });
    lib("InterfaceLib", "IUEqualPString", [](PowerCore &cpu) {
        return ret(cpu, (uint16_t)IUEqualString(P<ConstStringPtr>(cpu.r[3]), P<ConstStringPtr>(cpu.r[4]))); });
    lib("InterfaceLib", "RelString", [](PowerCore &cpu) {
        return ret(cpu, (uint16_t)RelString(P<ConstStringPtr>(cpu.r[3]), P<ConstStringPtr>(cpu.r[4]),
                                            (cpu.r[5] & 0xFF) != 0, (cpu.r[6] & 0xFF) != 0)); });
    lib("InterfaceLib", "UpperString", [](PowerCore &cpu) {
        UpperString(P<StringPtr>(cpu.r[3]), (cpu.r[4] & 0xFF) != 0); return cpu.lr; });
    lib("InterfaceLib", "SetEventMask", [](PowerCore &cpu) { SetEventMask(S16(cpu.r[3])); return cpu.lr; });
    lib("InterfaceLib", "PostEvent", [](PowerCore &cpu) {
        return ret(cpu, (uint16_t)PostEvent(S16(cpu.r[3]), (int32_t)cpu.r[4])); });
    lib("InterfaceLib", "GetSoundVol", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[3])) put16(p, 7);       /* full volume */
        return cpu.lr;
    });
    lib("InterfaceLib", "SetSoundVol", [](PowerCore &cpu) { return cpu.lr; });
    /* InsXTime: the drift-free variant; Executor's InsTime serves both */
    lib("InterfaceLib", "InsXTime", [](PowerCore &cpu) { InsTime(P<QElemPtr>(cpu.r[3])); return cpu.lr; });
    lib("InterfaceLib", "InlineGetHandleSize", [](PowerCore &cpu) {
        return ret(cpu, (uint32_t)GetHandleSize(P<Handle>(cpu.r[3]))); });
    lib("InterfaceLib", "HoldMemory", [](PowerCore &cpu) { return ret(cpu, 0); });     /* no virtual memory */
    lib("InterfaceLib", "UnholdMemory", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "BlockMoveDataUncached", [](PowerCore &cpu) {
        std::memmove(G(cpu.r[4]), G(cpu.r[3]), cpu.r[5]); return cpu.lr; });
    lib("InterfaceLib", "SysBreak", [](PowerCore &cpu) { return cpu.lr; });
    lib("InterfaceLib", "GetSysFont", [](PowerCore &cpu) { return ret(cpu, 0); });     /* Chicago */
    lib("InterfaceLib", "GetAppFont", [](PowerCore &cpu) { return ret(cpu, 1); });     /* Geneva */
    lib("InterfaceLib", "GetSysDirection", [](PowerCore &cpu) { return ret(cpu, 0); }); /* left to right */
    lib("InterfaceLib", "GetScript", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "ReadLocation", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[3])) std::memset(p, 0, 12);     /* MachineLocation: 0,0, GMT */
        return cpu.lr;
    });
    /* 64-bit "wide" arithmetic (Math64 in InterfaceLib): wide = { SInt32 hi; UInt32 lo } */
    auto wget = [](const uint8_t *p) {
        return (int64_t)((uint64_t)((uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]) << 32 |
                         (uint32_t)((uint32_t)p[4] << 24 | p[5] << 16 | p[6] << 8 | p[7]));
    };
    auto wset = [](uint8_t *p, int64_t v) { put32(p, (uint32_t)((uint64_t)v >> 32)); put32(p + 4, (uint32_t)v); };
    lib("InterfaceLib", "WideSubtract", [wget, wset](PowerCore &cpu) {
        uint8_t *a = G(cpu.r[3]);
        wset(a, wget(a) - wget(G(cpu.r[4])));
        return ret(cpu, cpu.r[3]);
    });
    lib("InterfaceLib", "WideAdd", [wget, wset](PowerCore &cpu) {
        uint8_t *a = G(cpu.r[3]);
        wset(a, wget(a) + wget(G(cpu.r[4])));
        return ret(cpu, cpu.r[3]);
    });
    lib("InterfaceLib", "WideMultiply", [wset](PowerCore &cpu) {
        wset(G(cpu.r[5]), (int64_t)(int32_t)cpu.r[3] * (int32_t)cpu.r[4]);
        return ret(cpu, cpu.r[5]);
    });
    lib("InterfaceLib", "WideDivide", [wget](PowerCore &cpu) {
        /* long WideDivide(const wide *dividend, long divisor, long *remainder) */
        int64_t n = wget(G(cpu.r[3]));
        int32_t d = (int32_t)cpu.r[4];
        if(d == 0)
            return ret(cpu, 0x7FFFFFFF);
        if(uint8_t *r = G(cpu.r[5])) put32(r, (uint32_t)(int32_t)(n % d));
        return ret(cpu, (uint32_t)(int32_t)(n / d));
    });
    /* Display Manager: one screen, Executor's main device, modes are not switched */
    lib("DisplayLib", "DMGetFirstScreenDevice", [](PowerCore &cpu) { return ret(cpu, US_TO_SYN68K((void *)C_GetMainDevice())); });
    lib("InterfaceLib", "DMGetFirstScreenDevice", [](PowerCore &cpu) { return ret(cpu, US_TO_SYN68K((void *)C_GetMainDevice())); });
    lib("InterfaceLib", "DMGetNextScreenDevice", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "DMGetDisplayIDByGDevice", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) put32(p, 1);
        return ret(cpu, 0);
    });
    lib("InterfaceLib", "DMGetGDeviceByDisplayID", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) put32(p, US_TO_SYN68K((void *)C_GetMainDevice()));
        return ret(cpu, 0);
    });
    for(const char *n : {"DMBeginConfigureDisplays", "DMEndConfigureDisplays", "DMDisposeList",
                         "DMRemoveNotifyProc", "DMEnableDisplay", "DMDisableDisplay"})
        lib("InterfaceLib", n, [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "DMSetDisplayMode", [](PowerCore &cpu) { return ret(cpu, (uint32_t)(int32_t)-6221); }); /* kDMDriverNotDisplayMgrAwareErr */
    lib("InterfaceLib", "DMCheckDisplayMode", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[6])) put32(p, 0);       /* not switchable */
        return ret(cpu, 0);
    });

    /* ---------------------------------------------------------------- NumVersion results
     * Executor declares NumVersion as a LONGINT and returns it in r3; on PowerPC it is a struct,
     * so the caller passes a pointer to it in r3 (Bugdom, Nanosaur: "requires Sound Manager 3.1"). */
    lib("InterfaceLib", "SndSoundManagerVersion", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[3])) put32(p, 0x03308000);    /* 3.3.0 final */
        return ret(cpu, cpu.r[3]);
    });
    lib("SoundLib", "SndSoundManagerVersion", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[3])) put32(p, 0x03308000);
        return ret(cpu, cpu.r[3]);
    });


    /* ---------------------------------------------------------------- Component Manager, PowerPC */
    lib("InterfaceLib", "FindNextComponent", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "CountComponents", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "OpenDefaultComponent", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "OpenComponent", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "CloseComponent", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "GetComponentInfo", [](PowerCore &cpu) { return ret(cpu, (uint32_t)-3000); });
    lib("InterfaceLib", "GetComponentVersion", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "CallComponentUPP", [](PowerCore &cpu) { return ret(cpu, (uint32_t)-2002); });
    lib("InterfaceLib", "RegisterComponentResource", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("InterfaceLib", "OpenADefaultComponent", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[5])) put32(p, 0);
        return ret(cpu, (uint32_t)-3000);
    });

    /* ---------------------------------------------------------------- FPDebugLib (Metrowerks profiler) */
    lib("FPDebugLib", "RegisterCodeRange", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("FPDebugLib", "LogFile_SetLogName", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("FPDebugLib", "LogFile_SetParms", [](PowerCore &cpu) { return ret(cpu, 0); });

    qrx_register_quicktime();       /* QuickTimeLib: picture importers, no movies (qrx_quicktime.cpp) */
    qrx_register_sprockets();       /* DrawSprocketLib, InputSprocketLib (qrx_sprockets.cpp) */
}
}
