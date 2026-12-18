#pragma once
/* Executor 2000 on QRX OS One 64: the emulated Mac screen in an Intuition window on the
 * public screen (QRXDesktop), drawn with cybergraphics' WritePixelArray. */

#include <vdriver/vdriver.h>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <vector>

struct Window;
struct Task;

class AROSVideoDriver : public Executor::VideoDriver
{
public:
    AROSVideoDriver(Executor::IEventListener *listener, int &argc, char *argv[]);
    ~AROSVideoDriver() override;

    bool isAcceptableMode(int width, int height, int bpp, bool grayscale_p) override;
    bool setMode(int width, int height, int bpp, bool grayscale_p) override;
    void setTitle(const std::string &name) override;
    void setCursorVisible(bool show_p) override;

    /* the Mac scrap's TEXT is the AROS clipboard (clipboard.device unit 0, IFF FTXT) */
    void putScrap(Executor::OSType type, Executor::LONGINT length, char *p, int scrap_cnt) override;
    Executor::LONGINT getScrap(Executor::OSType type, Executor::Handle h) override;

    void runEventLoop() override;
    void endEventLoop() override;

private:
    void requestUpdate() override;
    /* Runs f on the GUI task (the process's main task, which owns the window) and waits. */
    void onMainThread(std::function<void()> f);
    void openWindow();
    void closeWindow();
    void repaint();
    void handleMessages();

    struct Task *mainTask_ = nullptr;
    int wakeSig_ = -1;
    std::atomic<bool> quit_{false};
    struct Window *window_ = nullptr;
    std::string title_ = "Executor 2000";
    bool titleDirty_ = false;
    std::vector<uint32_t> argb_;
    std::vector<std::function<void()>> todos_;
    std::condition_variable done_;
    uint64_t submitted_ = 0, completed_ = 0;   /* onMainThread tickets */
    uint16_t lastQualifier_ = 0;
};
