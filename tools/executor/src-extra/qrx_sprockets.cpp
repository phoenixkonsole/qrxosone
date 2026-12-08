/* QRX OS One: DrawSprocketLib and InputSprocketLib for PowerPC games under Executor 2000.
 *
 * Games of the Game Sprockets era (Nanosaur, Bugdom, ...) take the screen with DrawSprocket and read
 * the keyboard/joystick with InputSprocket; their imports are not weak, so without the libraries the
 * first call stops the program.
 *   - DrawSprocket: one context, the main screen as Executor shows it (its size and depth; the depth
 *     is not switched).  Its front buffer is a borderless colour window over the whole screen, which
 *     the game draws into (QuickDraw 3D's Mac draw context on that window, CopyBits, ...).  Gamma fades
 *     do nothing; the user cannot pick a display.
 *   - InputSprocket: virtual elements from the game's needs; button needs are read from the keyboard
 *     by the need's name (forward/up, back/down, left, right, jump, fire/attack/shoot, ...), the others
 *     in their order on keys that are left over; axes rest in the middle.  ISpConfigure: no dialog.
 * Registered from qrx_register_ppc_libs(). */
#include <base/common.h>
#include <base/builtinlibs.h>
#include <QuickDraw.h>
#include <CQuickDraw.h>
#include <WindowMgr.h>
#include <ToolboxEvent.h>
#include <PowerCore.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace Executor;

namespace
{
uint8_t *G(uint32_t addr) { return addr ? (uint8_t *)SYN68K_TO_US(addr) : nullptr; }
void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
uint32_t ret(PowerCore &cpu, uint32_t v) { cpu.r[3] = v; return cpu.lr; }
uint32_t guestAddr(const void *p) { return p ? US_TO_SYN68K(p) : 0; }

/* ---------------------------------------------------------------- DrawSprocket */
constexpr uint32_t kContext = 0x44537031;       /* 'DSp1': the one context */
WindowPtr frontWindow = nullptr;

Rect screenRect() { return qdGlobals().screenBits.bounds; }

int screenDepth()
{
    GDHandle gd = LM(MainDevice);
    return gd ? (int)(*(*gd)->gdPMap)->pixelSize : 8;
}

/* DSpContextAttributes: frequency, displayWidth, displayHeight, reserved1, reserved2, colorNeeds,
   colorTable, contextOptions, backBufferDepthMask, displayDepthMask, backBufferBestDepth,
   displayBestDepth, pageCount (all 32 bit) ... */
void fillAttributes(uint8_t *a)
{
    Rect r = screenRect();
    int d = screenDepth();
    put32(a + 0, 0);
    put32(a + 4, r.right - r.left);
    put32(a + 8, r.bottom - r.top);
    put32(a + 32, d);
    put32(a + 36, d);
    put32(a + 40, d);
    put32(a + 44, d);
    put32(a + 48, 1);
}

void dsp(const char *name, std::function<uint32_t(PowerCore &)> f)
{
    builtinlibs::addPPCEntrypoint("DrawSprocketLib", name, f);
}

/* ---------------------------------------------------------------- InputSprocket */
struct Element
{
    std::string name;
    uint32_t kind;              /* 'butn', 'axis', 'dpad', 'delt', ... */
    int key = -1;               /* Mac virtual key code of a button */
};
std::vector<Element> elements;  /* element reference i + 1 */

bool ispKeyDown(int code)
{
    if(code < 0)
        return false;
    uint8_t keys[16];
    C_GetKeys(keys);
    return (keys[code >> 3] >> (code & 7)) & 1;
}

std::string lower(std::string s)
{
    for(char &c : s)
        c = (char)std::tolower((unsigned char)c);
    return s;
}

/* the keys for button needs, by their names: the words in order of preference; a need takes the key
   of its first word whose key is still free, needs with an earlier word choose first (so "Walk
   Forward" gets the up arrow before "Jet Up" does) */
const struct { const char *word; int key; } kWords[] = {
    {"forward", 0x7E}, {"backward", 0x7D}, {"turn left", 0x7B}, {"turn right", 0x7C},
    {"accel", 0x7E}, {"thrust", 0x7E}, {"reverse", 0x7D}, {"brake", 0x7D},
    {"left", 0x7B}, {"right", 0x7C}, {"up", 0x7E}, {"down", 0x7D}, {"back", 0x7D},
    {"pause", 0x35}, {"quit", 0x35}, {"abort", 0x35}, {"menu", 0x35},
    {"jump", 0x31}, {"fire", 0x3A}, {"attack", 0x3A}, {"shoot", 0x3A}, {"kick", 0x3A},
    {"pick", 0x37}, {"grab", 0x37}, {"throw", 0x37}, {"action", 0x37},
    {"jet", 0x38}, {"boost", 0x38}, {"run", 0x38}, {"camera", 0x30}, {"view", 0x30},
};
constexpr int kNoWord = 1000;

int firstWord(const std::string &name)
{
    std::string l = lower(name);
    for(int i = 0; i < (int)(sizeof kWords / sizeof kWords[0]); i++)
        if(l.find(kWords[i].word) != std::string::npos)
            return i;
    return kNoWord;
}

int keyFor(const std::string &n, std::vector<bool> &used)
{
    std::string l = lower(n);
    for(auto &m : kWords)
        if(l.find(m.word) != std::string::npos && !used[m.key])
        {
            used[m.key] = true;
            return m.key;
        }
    /* left over: A, S, D, F, ... */
    static const int spare[] = {0x00, 0x01, 0x02, 0x03, 0x05, 0x04, 0x26, 0x28, 0x25, 0x06, 0x07, 0x08,
                                0x09, 0x0B, 0x2D, 0x2E, 0x0C, 0x0D, 0x0E, 0x0F, 0x11, 0x10};
    for(int k : spare)
        if(!used[k])
        {
            used[k] = true;
            return k;
        }
    return -1;
}

/* ISpNeed: Str63 name (64), iconSuiteResourceId (2), playerNum (1), group (1), theKind (4),
   theLabel (4), flags (4), reserved1..3 (12) = 92 bytes */
void makeElements(uint32_t count, uint32_t needs, uint32_t out)
{
    std::vector<bool> used(128, false);
    size_t base = elements.size();
    std::vector<uint32_t> order;
    for(uint32_t i = 0; i < count; i++)
    {
        uint8_t *n = G(needs + 92 * i);
        Element e;
        e.name.assign((const char *)n + 1, n[0]);
        e.kind = get32(n + 68);
        elements.push_back(e);
        order.push_back(i);
        if(uint8_t *o = G(out + 4 * i))
            put32(o, (uint32_t)elements.size());
    }
    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        return firstWord(elements[base + a].name) < firstWord(elements[base + b].name);
    });
    for(uint32_t i : order)
        if(elements[base + i].kind == 0x6275746E)   /* 'butn' */
            elements[base + i].key = keyFor(elements[base + i].name, used);
    for(uint32_t i = 0; i < count; i++)
    {
        uint8_t *n = G(needs + 92 * i);
        const Element &e = elements[base + i];
        if(std::getenv("EXECUTOR_ISP_DEBUG"))
            std::fprintf(stderr, "isp: need %u \"%s\" kind %.4s -> key 0x%02x\n", i, e.name.c_str(),
                         (const char *)n + 68, e.key);
    }
}

void isp(const char *name, std::function<uint32_t(PowerCore &)> f)
{
    builtinlibs::addPPCEntrypoint("InputSprocketLib", name, f);
}
}

namespace Executor
{
void qrx_register_sprockets()
{
    dsp("DSpStartup", [](PowerCore &cpu) { return ret(cpu, 0); });
    dsp("DSpShutdown", [](PowerCore &cpu) { return ret(cpu, 0); });
    dsp("DSpGetVersion", [](PowerCore &cpu) { return ret(cpu, 0x01708000); });
    /* DSpFindBestContext(DSpContextAttributes *, DSpContextReference *) */
    dsp("DSpFindBestContext", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) put32(p, kContext);
        return ret(cpu, 0);
    });
    dsp("DSpGetFirstContext", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) put32(p, kContext);
        return ret(cpu, 0);
    });
    dsp("DSpGetNextContext", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) put32(p, 0);
        return ret(cpu, (uint32_t)-30440);     /* kDSpContextNotFoundErr */
    });
    dsp("DSpContext_GetAttributes", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) fillAttributes(p);
        return ret(cpu, 0);
    });
    dsp("DSpContext_Reserve", [](PowerCore &cpu) { return ret(cpu, 0); });
    dsp("DSpContext_GetDisplayID", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) put32(p, 0);
        return ret(cpu, 0);
    });
    /* DSpContext_SetState(ctx, kDSpContextState_Active = 0 / Inactive / Paused) */
    dsp("DSpContext_SetState", [](PowerCore &cpu) {
        if(cpu.r[4] != 0 && frontWindow)       /* not active: the desktop again */
            HideWindow(frontWindow);
        else if(cpu.r[4] == 0 && frontWindow)
            ShowWindow(frontWindow);
        return ret(cpu, 0);
    });
    /* DSpContext_GetFrontBuffer(ctx, CGrafPtr *): a borderless window over the whole screen */
    dsp("DSpContext_GetFrontBuffer", [](PowerCore &cpu) {
        if(!frontWindow)
        {
            Rect r = screenRect();
            frontWindow = NewCWindow(nullptr, &r, (ConstStringPtr) "\pDrawSprocket", true, plainDBox,
                                     (WindowPtr)-1, false, 0);
            if(frontWindow)
            {
                SetPort(frontWindow);
                RGBColor black{0, 0, 0};
                RGBBackColor(&black);
                EraseRect(&frontWindow->portRect);
            }
        }
        if(uint8_t *p = G(cpu.r[4])) put32(p, guestAddr(frontWindow));
        return ret(cpu, frontWindow ? 0 : (uint32_t)-108);
    });
    dsp("DSpContext_GetBackBuffer", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[5])) put32(p, guestAddr(frontWindow));
        return ret(cpu, 0);
    });
    dsp("DSpContext_SwapBuffers", [](PowerCore &cpu) { return ret(cpu, 0); });
    dsp("DSpContext_InvalBackBufferRect", [](PowerCore &cpu) { return ret(cpu, 0); });
    dsp("DSpContext_Release", [](PowerCore &cpu) {
        if(frontWindow)
        {
            DisposeWindow(frontWindow);
            frontWindow = nullptr;
        }
        return ret(cpu, 0);
    });
    for(const char *n : {"DSpContext_FadeGammaOut", "DSpContext_FadeGammaIn", "DSpContext_FadeGamma",
                         "DSpContext_SetCLUTEntries", "DSpContext_Queue", "DSpContext_Switch",
                         "DSpSetBlankingColor", "DSpProcessEvent", "DSpSetDebugMode"})
        dsp(n, [](PowerCore &cpu) { return ret(cpu, 0); });
    dsp("DSpCanUserSelectContext", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) p[0] = 0;
        return ret(cpu, 0);
    });
    dsp("DSpUserSelectContext", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[6])) put32(p, kContext);
        return ret(cpu, 0);
    });

    /* InputSprocket */
    isp("ISpGetVersion", [](PowerCore &cpu) { return ret(cpu, 0x01708000); });
    /* ISpInit(count, needs, virtualElements, appCreator, subCreator, flags, setListResourceId, reserved) */
    isp("ISpInit", [](PowerCore &cpu) {
        elements.clear();
        makeElements(cpu.r[3], cpu.r[4], cpu.r[5]);
        return ret(cpu, 0);
    });
    /* ISpElement_NewVirtualFromNeeds(count, needs, elements, flags) */
    isp("ISpElement_NewVirtualFromNeeds", [](PowerCore &cpu) {
        makeElements(cpu.r[3], cpu.r[4], cpu.r[5]);
        return ret(cpu, 0);
    });
    isp("ISpElement_DisposeVirtual", [](PowerCore &cpu) { return ret(cpu, 0); });
    /* ISpElement_GetSimpleState(element, UInt32 *): buttons 1/0, axes the middle */
    isp("ISpElement_GetSimpleState", [](PowerCore &cpu) {
        uint32_t i = cpu.r[3];
        uint32_t v = 0;
        if(i >= 1 && i <= elements.size())
        {
            const Element &e = elements[i - 1];
            if(e.kind == 0x6275746E)            /* 'butn' */
                v = ispKeyDown(e.key) ? 1 : 0;
            else if(e.kind == 0x61786973)       /* 'axis': kISpAxisMiddle */
                v = 0x7FFFFFFF;
        }
        if(uint8_t *p = G(cpu.r[4])) put32(p, v);
        return ret(cpu, 0);
    });
    /* ISpElement_GetNextEvent(element, bufSize, event, wasEvent): no events */
    isp("ISpElement_GetNextEvent", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[6])) p[0] = 0;
        return ret(cpu, 0);
    });
    isp("ISpElement_Flush", [](PowerCore &cpu) { return ret(cpu, 0); });
    /* ISpDevices_Extract(bufferCount, count *, buffer): no devices */
    isp("ISpDevices_Extract", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) put32(p, 0);
        return ret(cpu, 0);
    });
    isp("ISpDevices_ExtractByClass", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[5])) put32(p, 0);
        return ret(cpu, 0);
    });
    for(const char *n : {"ISpStop", "ISpSuspend", "ISpResume", "ISpConfigure", "ISpShutdown", "ISpStartup",
                         "ISpDevices_Activate", "ISpDevices_Deactivate", "ISpDevices_ActivateClass",
                         "ISpDevices_DeactivateClass", "ISpTickle", "ISpAllocateVirtualElements"})
        isp(n, [](PowerCore &cpu) { return ret(cpu, 0); });
}
}
