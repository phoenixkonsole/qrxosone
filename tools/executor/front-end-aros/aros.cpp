/* Executor 2000 front end for QRX OS One 64 (AROS 64 on the 68100EC64).
 *
 * The emulator runs on its own thread (an AROS task created by pthreads); this
 * driver owns an Intuition window on the default public screen (QRXDesktop's)
 * and runs on the process's main task.  The emulator thread asks for work
 * (mode change, title) and for repaints by signalling the main task; the main
 * task decodes the dirty rectangles of the guest framebuffer to ARGB with
 * VideoDriver::updateBuffer() and writes them with WritePixelArray().  On this
 * big-endian CPU a host uint32_t 0xAARRGGBB is the byte sequence RECTFMT_ARGB
 * expects, so no conversion is needed.
 *
 * Input: mouse moves and the left button go to the guest, the right button is
 * a Control-click (classic Mac has one button), Amiga raw keys are mapped to
 * Mac virtual key codes (Amiga keys are Command, Alt is Option). */
#include "aros.h"

#include <rsys/keyboard.h>

#include <cstdio>
#include <unistd.h>
#include <cstring>
#include <mutex>

#include <exec/types.h>
#include <dos/dos.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <devices/rawkeycodes.h>
#include <devices/inputevent.h>
#include <cybergraphx/cybergraphics.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>

namespace
{
/* Amiga raw key (positional, US layout) -> Mac virtual key code, 0xFF = none. */
struct KeyMap
{
    unsigned char mkv[128];
    KeyMap()
    {
        std::memset(mkv, 0xFF, sizeof mkv);
        static const unsigned char pairs[][2] = {
            {RAWKEY_TILDE, MKV_BACKTICK}, {RAWKEY_1, MKV_1}, {RAWKEY_2, MKV_2}, {RAWKEY_3, MKV_3},
            {RAWKEY_4, MKV_4}, {RAWKEY_5, MKV_5}, {RAWKEY_6, MKV_6}, {RAWKEY_7, MKV_7},
            {RAWKEY_8, MKV_8}, {RAWKEY_9, MKV_9}, {RAWKEY_0, MKV_0}, {RAWKEY_MINUS, MKV_MINUS},
            {RAWKEY_EQUAL, MKV_EQUAL}, {RAWKEY_BACKSLASH, MKV_BACKSLASH},
            {RAWKEY_BACKSPACE, MKV_BACKSPACE}, {RAWKEY_TAB, MKV_TAB},
            {RAWKEY_Q, MKV_q}, {RAWKEY_W, MKV_w}, {RAWKEY_E, MKV_e}, {RAWKEY_R, MKV_r},
            {RAWKEY_T, MKV_t}, {RAWKEY_Y, MKV_y}, {RAWKEY_U, MKV_u}, {RAWKEY_I, MKV_i},
            {RAWKEY_O, MKV_o}, {RAWKEY_P, MKV_p}, {RAWKEY_LBRACKET, MKV_LEFTBRACKET},
            {RAWKEY_RBRACKET, MKV_RIGHTBRACKET}, {RAWKEY_RETURN, MKV_RETURN},
            {RAWKEY_CAPSLOCK, MKV_CAPS}, {RAWKEY_A, MKV_a}, {RAWKEY_S, MKV_s}, {RAWKEY_D, MKV_d},
            {RAWKEY_F, MKV_f}, {RAWKEY_G, MKV_g}, {RAWKEY_H, MKV_h}, {RAWKEY_J, MKV_j},
            {RAWKEY_K, MKV_k}, {RAWKEY_L, MKV_l}, {RAWKEY_SEMICOLON, MKV_SEMI},
            {RAWKEY_QUOTE, MKV_TICK}, {RAWKEY_2B, MKV_BACKSLASH}, {RAWKEY_LSHIFT, MKV_LEFTSHIFT},
            {RAWKEY_LESSGREATER, MKV_BACKTICK}, {RAWKEY_Z, MKV_z}, {RAWKEY_X, MKV_x},
            {RAWKEY_C, MKV_c}, {RAWKEY_V, MKV_v}, {RAWKEY_B, MKV_b}, {RAWKEY_N, MKV_n},
            {RAWKEY_M, MKV_m}, {RAWKEY_COMMA, MKV_COMMA}, {RAWKEY_PERIOD, MKV_PERIOD},
            {RAWKEY_SLASH, MKV_SLASH}, {RAWKEY_RSHIFT, MKV_RIGHTSHIFT},
            {RAWKEY_CONTROL, MKV_LEFTCNTL}, {RAWKEY_LAMIGA, MKV_CLOVER},
            {RAWKEY_RAMIGA, MKV_CLOVER}, {RAWKEY_LALT, MKV_LEFTOPTION},
            {RAWKEY_RALT, MKV_RIGHTOPTION}, {RAWKEY_SPACE, MKV_SPACE},
            {RAWKEY_ESCAPE, MKV_ESCAPE}, {RAWKEY_F1, MKV_F1}, {RAWKEY_F2, MKV_F2},
            {RAWKEY_F3, MKV_F3}, {RAWKEY_F4, MKV_F4}, {RAWKEY_F5, MKV_F5}, {RAWKEY_F6, MKV_F6},
            {RAWKEY_F7, MKV_F7}, {RAWKEY_F8, MKV_F8}, {RAWKEY_F9, MKV_F9}, {RAWKEY_F10, MKV_F10},
            {RAWKEY_F11, MKV_F11}, {RAWKEY_F12, MKV_F12}, {RAWKEY_INSERT, MKV_HELP},
            {RAWKEY_DELETE, MKV_DELFORWARD}, {RAWKEY_HOME, MKV_HOME}, {RAWKEY_END, MKV_END},
            {RAWKEY_PAGEUP, MKV_PAGEUP}, {RAWKEY_PAGEDOWN, MKV_PAGEDOWN}, {RAWKEY_HELP, MKV_HELP},
            {RAWKEY_UP, MKV_UPARROW}, {RAWKEY_DOWN, MKV_DOWNARROW}, {RAWKEY_LEFT, MKV_LEFTARROW},
            {RAWKEY_RIGHT, MKV_RIGHTARROW}, {RAWKEY_KP_0, MKV_NUM0}, {RAWKEY_KP_1, MKV_NUM1},
            {RAWKEY_KP_2, MKV_NUM2}, {RAWKEY_KP_3, MKV_NUM3}, {RAWKEY_KP_4, MKV_NUM4},
            {RAWKEY_KP_5, MKV_NUM5}, {RAWKEY_KP_6, MKV_NUM6}, {RAWKEY_KP_7, MKV_NUM7},
            {RAWKEY_KP_8, MKV_NUM8}, {RAWKEY_KP_9, MKV_NUM9}, {RAWKEY_KP_DECIMAL, MKV_NUMPOINT},
            {RAWKEY_KP_PLUS, MKV_NUMPLUS}, {RAWKEY_KP_MINUS, MKV_NUMMINUS},
            {RAWKEY_KP_ENTER, MKV_NUMENTER}, {RAWKEY_KP_DIVIDE, MKV_NUMDIVIDE},
            {RAWKEY_KP_MULTIPLY, MKV_NUMMULTIPLY}, {RAWKEY_NUMLOCK, MKV_NUMCLEAR},
        };
        for(const auto &p : pairs)
            if(p[0] < 128)
                mkv[p[0]] = p[1];
    }
};
const KeyMap keyMap;

/* AROS' POSIX layer sets TMPDIR=/tmp, and "/tmp" is the DOS device tmp:, which does not exist on
 * QRX OS One: the first temporary file would put up an "insert volume tmp" requester.  tmp: becomes
 * an assign to T: unless the user has one. */
void ensureTmpAssign()
{
    struct Process *me = (struct Process *)FindTask(nullptr);
    APTR oldWin = me->pr_WindowPtr;
    me->pr_WindowPtr = (APTR)-1;                      /* no "insert volume" requester */
    BPTR l = Lock((CONST_STRPTR)"tmp:", SHARED_LOCK);
    if(l)
        UnLock(l);
    else
    {
        BPTR t = Lock((CONST_STRPTR)"T:", SHARED_LOCK);
        if(t && !AssignLock((CONST_STRPTR)"tmp", t))
            UnLock(t);
    }
    me->pr_WindowPtr = oldWin;
}
}

/* Profiling inside QRX OS One (tools/armithlon/ec64prof.py, ec64offcpu.py): the address of
 * this function gives the program's load base. */
extern "C" void qrx_bt_anchor(void);


AROSVideoDriver::AROSVideoDriver(Executor::IEventListener *listener, int &, char *[])
    : VideoDriver(listener)
{
    /* One log: stderr (Executor's diagnostics) goes where stdout goes, line by line, so
     * "Run >file C:Executor ..." keeps both (AROS' Run has no separate stderr redirection). */
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    dup2(fileno(stdout), fileno(stderr));
    std::setvbuf(stderr, nullptr, _IOLBF, 0);
    std::printf("QRXBT anchor %p\n", (void *)qrx_bt_anchor);
    ensureTmpAssign();
    std::fflush(stdout);
    mainTask_ = FindTask(nullptr);
    wakeSig_ = AllocSignal(-1);
    if(wakeSig_ < 0)
        throw std::runtime_error("Executor: no free signal for the window task");
}

AROSVideoDriver::~AROSVideoDriver()
{
    closeWindow();
    if(wakeSig_ >= 0)
        FreeSignal(wakeSig_);
}

bool AROSVideoDriver::isAcceptableMode(int width, int height, int bpp, bool grayscale_p)
{
    return VideoDriver::isAcceptableMode(width, height, bpp, grayscale_p) && bpp != 2;
}

void AROSVideoDriver::requestUpdate()
{
    Signal(mainTask_, 1UL << wakeSig_);
}

void AROSVideoDriver::endEventLoop()
{
    quit_ = true;
    Signal(mainTask_, 1UL << wakeSig_);
}

void AROSVideoDriver::onMainThread(std::function<void()> f)
{
    if(FindTask(nullptr) == mainTask_)
    {
        f();
        return;
    }
    std::unique_lock lk(mutex_);
    todos_.push_back(f);
    uint64_t ticket = ++submitted_;
    requestUpdate();
    done_.wait(lk, [this, ticket] { return completed_ >= ticket; });
}

void AROSVideoDriver::closeWindow()
{
    if(window_)
    {
        CloseWindow(window_);
        window_ = nullptr;
    }
}

void AROSVideoDriver::openWindow()
{
    closeWindow();
    struct Screen *scr = LockPubScreen(nullptr);
    int left = 0, top = 0;
    if(scr)
    {
        /* centred on the desktop, below its bar when there is room */
        left = (scr->Width - framebuffer_.width) / 2;
        top = (scr->Height - framebuffer_.height) / 2;
        if(left < 0) left = 0;
        if(top < 0) top = 0;
    }
    window_ = OpenWindowTags(nullptr,
        WA_Left, left, WA_Top, top,
        WA_InnerWidth, framebuffer_.width, WA_InnerHeight, framebuffer_.height,
        WA_Title, (IPTR)title_.c_str(),
        WA_ScreenTitle, (IPTR)"Executor 2000",
        WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_CloseGadget, TRUE,
        WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
        WA_NoCareRefresh, TRUE, WA_SimpleRefresh, TRUE,
        WA_PubScreen, (IPTR)scr,
        WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_RAWKEY |
                  IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW | IDCMP_REFRESHWINDOW,
        TAG_DONE);
    if(scr)
        UnlockPubScreen(nullptr, scr);
    if(!window_)
        std::fprintf(stderr, "Executor: cannot open a %dx%d window\n", framebuffer_.width, framebuffer_.height);
    argb_.assign((size_t)framebuffer_.width * framebuffer_.height, 0xFF000000u);
    std::lock_guard lk(mutex_);
    dirtyRects_.add(0, 0, framebuffer_.height, framebuffer_.width);
}

bool AROSVideoDriver::setMode(int width, int height, int bpp, bool grayscale_p)
{
    onMainThread([&] {
        if(!width || !height)
        {
            width = framebuffer_.width;
            height = framebuffer_.height;
        }
        if(!width || !height)
        {
            width = 640;
            height = 480;
        }
        if(!bpp)
            bpp = framebuffer_.bpp ? framebuffer_.bpp : 8;
        std::printf("set_mode: %d %d %d\n", width, height, bpp);
        framebuffer_ = Executor::Framebuffer(width, height, bpp);
        framebuffer_.grayscale = grayscale_p;
        openWindow();
    });
    return true;
}

void AROSVideoDriver::setTitle(const std::string &name)
{
    std::lock_guard lk(mutex_);
    title_ = name.empty() ? std::string("Executor 2000") : name + " - Executor 2000";
    titleDirty_ = true;
    requestUpdate();
}

void AROSVideoDriver::setCursorVisible(bool)
{
    /* the AROS pointer stays: the guest cursor is a host cursor in Executor */
}

void AROSVideoDriver::handleMessages()
{
    struct IntuiMessage *msg;
    while(window_ && (msg = (struct IntuiMessage *)GetMsg(window_->UserPort)))
    {
        ULONG cls = msg->Class;
        UWORD code = msg->Code;
        UWORD qual = msg->Qualifier;
        int x = msg->MouseX - window_->BorderLeft;
        int y = msg->MouseY - window_->BorderTop;
        ReplyMsg(&msg->ExecMessage);

        switch(cls)
        {
            case IDCMP_CLOSEWINDOW:
                callbacks_->requestQuit();
                break;
            case IDCMP_MOUSEMOVE:
                callbacks_->mouseMoved(x, y);
                break;
            case IDCMP_MOUSEBUTTONS:
                if(code == SELECTDOWN || code == SELECTUP)
                    callbacks_->mouseButtonEvent(code == SELECTDOWN, x, y);
                else if(code == MENUDOWN || code == MENUUP)
                {
                    /* one-button Mac: the right button is a Control-click */
                    if(code == MENUDOWN)
                        callbacks_->keyboardEvent(true, MKV_LEFTCNTL);
                    callbacks_->mouseButtonEvent(code == MENUDOWN, x, y);
                    if(code == MENUUP)
                        callbacks_->keyboardEvent(false, MKV_LEFTCNTL);
                }
                break;
            case IDCMP_RAWKEY:
            {
                bool up = (code & IECODE_UP_PREFIX) != 0;
                unsigned raw = code & 0x7F;
                if(raw == 0x7A || raw == 0x7B)      /* wheel up / down (NM_WHEEL) */
                {
                    if(!up)
                        callbacks_->mouseWheelEvent(0, raw == 0x7A ? 1 : -1, -1, -1);
                    break;
                }
                unsigned char mkv = keyMap.mkv[raw];
                if(mkv != 0xFF)
                    callbacks_->keyboardEvent(!up, mkv);
                break;
            }
            case IDCMP_ACTIVEWINDOW:
                callbacks_->resumeEvent(false);
                break;
            case IDCMP_INACTIVEWINDOW:
                callbacks_->suspendEvent();
                break;
            case IDCMP_REFRESHWINDOW:
            {
                std::lock_guard lk(mutex_);
                dirtyRects_.add(0, 0, framebuffer_.height, framebuffer_.width);
                break;
            }
        }
        (void)qual;
    }
}

void AROSVideoDriver::repaint()
{
    std::unique_lock lk(mutex_);
    if(titleDirty_ && window_)
    {
        SetWindowTitles(window_, (CONST_STRPTR)title_.c_str(), (CONST_STRPTR)-1);
        titleDirty_ = false;
    }
    if(dirtyRects_.empty() || !window_ || argb_.empty())
        return;
    auto rects = dirtyRects_.getAndClear();
    lk.unlock();

    int w = framebuffer_.width, h = framebuffer_.height;
    updateBuffer(framebuffer_, argb_.data(), w, h, rects);
    for(const auto &r : rects)
    {
        int l = std::max(0, (int)r.left), t = std::max(0, (int)r.top);
        int rr = std::min(w, (int)r.right), b = std::min(h, (int)r.bottom);
        if(rr <= l || b <= t)
            continue;
        WritePixelArray((APTR)argb_.data(), l, t, w * 4, window_->RPort,
                        window_->BorderLeft + l, window_->BorderTop + t, rr - l, b - t,
                        RECTFMT_ARGB);
    }
}

void AROSVideoDriver::runEventLoop()
{
    const ULONG wakeMask = 1UL << wakeSig_;
    while(!quit_)
    {
        ULONG winMask = window_ ? 1UL << window_->UserPort->mp_SigBit : 0;
        ULONG got = Wait(wakeMask | winMask | SIGBREAKF_CTRL_C);
        if(got & SIGBREAKF_CTRL_C)
            callbacks_->requestQuit();
        handleMessages();
        /* the work runs without the lock: setMode's openWindow() takes it itself */
        std::vector<std::function<void()>> work;
        uint64_t upTo;
        {
            std::lock_guard lk(mutex_);
            work.swap(todos_);
            upTo = submitted_;
        }
        if(!work.empty())
        {
            for(const auto &f : work)
                f();
            std::lock_guard lk(mutex_);
            completed_ = upTo;
            done_.notify_all();
        }
        repaint();
    }
}
