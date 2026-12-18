/* QRX OS One: real sound output for Executor 2000.
 *
 * Executor's Sound Manager mixes into buffers the driver hands out (HungerStart/HungerFinish:
 * 8-bit unsigned mono at 22255 Hz, 2048 samples a buffer); its stock driver, SoundFake, only paces
 * them with a Time Manager task and drops them.  QrxSound keeps that pacing and sends each finished
 * buffer to an output:
 *   - ahi.device on QRX OS One 64 (AROS): a writer thread queues the buffers as CMD_WRITE requests,
 *     two in flight linked with ahir_Link so AHI plays them without a gap; AHI's host driver
 *     (qrxhost.audio) takes them to the host's sound output;
 *   - a WAV file when EXECUTOR_SOUND_WAV names one (any host): to check what a program plays.
 * Without an output it behaves exactly like SoundFake. */
#include <base/common.h>
#include <sound/sounddriver.h>
#include <sound/soundfake.h>
#include <prefs/prefs.h>

#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__AROS__) && __has_include(<devices/ahi.h>)
#define QRX_SOUND_AHI 1
#include <exec/types.h>
#include <devices/ahi.h>
#include <proto/exec.h>
#endif

namespace Executor
{
namespace
{
constexpr int kRate = 22255;
constexpr int kBufSize = 2048;          /* SoundFake's buffer: 1 << LOGBUFSIZE */
constexpr size_t kMaxQueued = 8;        /* more than that: the output is behind, drop */

class Output
{
public:
    virtual ~Output() = default;
    virtual void write(const uint8_t *samples, int n) = 0;
};

/* RIFF WAVE, 8-bit unsigned mono; the sizes are patched when the file is closed */
class WavOutput : public Output
{
    FILE *f;
    uint32_t bytes = 0;
    static void le32(FILE *f, uint32_t v) { for(int i = 0; i < 4; i++) fputc((v >> (8 * i)) & 0xFF, f); }
    static void le16(FILE *f, uint16_t v) { fputc(v & 0xFF, f); fputc(v >> 8, f); }
public:
    explicit WavOutput(const char *path) : f(std::fopen(path, "wb"))
    {
        if(!f)
            return;
        std::fwrite("RIFF\0\0\0\0WAVEfmt ", 1, 16, f);
        le32(f, 16); le16(f, 1); le16(f, 1); le32(f, kRate); le32(f, kRate); le16(f, 1); le16(f, 8);
        std::fwrite("data\0\0\0\0", 1, 8, f);
        std::fflush(f);
    }
    bool ok() const { return f != nullptr; }
    void write(const uint8_t *s, int n) override
    {
        if(f)
        {
            std::fwrite(s, 1, n, f);
            bytes += n;
            std::fflush(f);
            long end = std::ftell(f);
            std::fseek(f, 4, SEEK_SET); le32(f, 36 + bytes);
            std::fseek(f, 40, SEEK_SET); le32(f, bytes);
            std::fseek(f, end, SEEK_SET);
        }
    }
    ~WavOutput() override { if(f) std::fclose(f); }
};

#if QRX_SOUND_AHI
/* ahi.device unit 0, signed 8-bit mono at the Mac's rate; AHI mixes and resamples */
class AhiOutput : public Output
{
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::vector<int8_t>> queue;
    bool stop = false, opened = false;
    std::thread thread;

    void run()
    {
        struct MsgPort *port = CreateMsgPort();
        struct AHIRequest *io[2] = { nullptr, nullptr };
        if(port)
            io[0] = (struct AHIRequest *)CreateIORequest(port, sizeof(struct AHIRequest));
        if(io[0])
        {
            io[0]->ahir_Version = 4;
            opened = OpenDevice((CONST_STRPTR)AHINAME, 0, (struct IORequest *)io[0], 0) == 0;
        }
        if(opened)
        {
            io[1] = (struct AHIRequest *)CreateIORequest(port, sizeof(struct AHIRequest));
            if(io[1])
                std::memcpy(io[1], io[0], sizeof(struct AHIRequest));
        }
        std::vector<int8_t> buf[2];
        struct AHIRequest *last = nullptr;
        int k = 0;
        while(opened && io[1])
        {
            {
                std::unique_lock lk(m);
                cv.wait(lk, [this] { return stop || !queue.empty(); });
                if(stop)
                    break;
                buf[k] = std::move(queue.front());
                queue.pop_front();
            }
            struct AHIRequest *r = io[k];
            if(r->ahir_Std.io_Data)             /* this request is still busy from two buffers ago */
                WaitIO((struct IORequest *)r);
            r->ahir_Std.io_Message.mn_Node.ln_Pri = 0;
            r->ahir_Std.io_Command = CMD_WRITE;
            r->ahir_Std.io_Data = buf[k].data();
            r->ahir_Std.io_Length = buf[k].size();
            r->ahir_Std.io_Offset = 0;
            r->ahir_Frequency = kRate;
            r->ahir_Type = AHIST_M8S;
            r->ahir_Volume = 0x10000;
            r->ahir_Position = 0x8000;
            r->ahir_Link = last;                /* play right after the previous one */
            SendIO((struct IORequest *)r);
            last = r;
            k ^= 1;
        }
        for(int i = 0; i < 2; i++)
            if(io[i] && opened && io[i]->ahir_Std.io_Data)
            {
                AbortIO((struct IORequest *)io[i]);
                WaitIO((struct IORequest *)io[i]);
            }
        if(opened)
            CloseDevice((struct IORequest *)io[0]);
        for(int i = 0; i < 2; i++)
            if(io[i])
                DeleteIORequest((struct IORequest *)io[i]);
        if(port)
            DeleteMsgPort(port);
    }
public:
    AhiOutput() : thread([this] { run(); }) {}
    void write(const uint8_t *s, int n) override
    {
        std::vector<int8_t> v(n);
        for(int i = 0; i < n; i++)
            v[i] = (int8_t)(s[i] ^ 0x80);
        std::lock_guard lk(m);
        if(queue.size() < kMaxQueued)
            queue.push_back(std::move(v));
        cv.notify_one();
    }
    ~AhiOutput() override
    {
        {
            std::lock_guard lk(m);
            stop = true;
        }
        cv.notify_one();
        thread.join();
    }
};
#endif

class QrxSound : public SoundFake
{
    std::vector<Output *> outputs;
    uint8_t buf[kBufSize];
public:
    bool sound_init() override
    {
        if(const char *wav = std::getenv("EXECUTOR_SOUND_WAV"))
        {
            auto *w = new WavOutput(wav);
            if(w->ok())
                outputs.push_back(w);
            else
                delete w;
        }
#if QRX_SOUND_AHI
        if(!std::getenv("EXECUTOR_NO_AHI"))
            outputs.push_back(new AhiOutput());
#endif
        bool ok = SoundFake::sound_init();
        if(!outputs.empty() && ROMlib_PretendSound == soundpretend)
            ROMlib_PretendSound = soundon;      /* mix for real: there is somewhere to play it */
        return ok;
    }
    void sound_shutdown() override
    {
        SoundFake::sound_shutdown();
        for(Output *o : outputs)
            delete o;
        outputs.clear();
    }
    HungerInfo HungerStart() override
    {
        HungerInfo info = SoundFake::HungerStart();
        std::memset(buf, 0x80, sizeof buf);
        info.buf = buf;                 /* the Sound Manager mixes into our buffer */
        return info;
    }
    void HungerFinish() override
    {
        static int n = 0;
        if(std::getenv("EXECUTOR_SOUND_DEBUG") && (++n % 50) == 1)
            std::fprintf(stderr, "qrx_sound: buffer %d\n", n);
        for(Output *o : outputs)
            o->write(buf, kBufSize);
        SoundFake::HungerFinish();
    }
};
}

SoundDriver *qrx_new_sound_driver()
{
    return new QrxSound();
}
}
