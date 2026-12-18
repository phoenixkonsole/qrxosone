/* QRXAHITest for QRX OS One 64: checks ahi.device with qrxhost.audio without someone listening.
 *  1. CMD_WRITE on the default unit: one second of a 440 Hz sine (48 kHz, 16-bit mono)
 *  2. one second of silence
 *  3. the low-level API: AHI_AllocAudio with the default mode, a 660 Hz sine as sound 0 looped
 *     on channel 0 for one second (AHI_LoadSound, AHI_Play, AHI_ControlAudio)
 * Run with the engine's --audio-wav FILE: the WAV then holds 440 Hz, a gap, 660 Hz. A verdict per
 * part goes to the output ("[AHITEST] ..."), the return code is 0 when both parts played.
 * Build: clang --sysroot AROS/Development -O2 -o QRXAHITest QRXAHITest.c (see build-test.sh) */
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/io.h>
#include <devices/ahi.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/ahi.h>

#define RATE 48000u

struct Library *AHIBase;

/* n samples of a sine of freq Hz at RATE, amplitude 16000 (a rotation, no libm) */
static void sine(WORD *pcm, ULONG n, ULONG freq)
{
    /* the step's cosine and sine from their series, precise enough for 2*pi*freq/RATE < 0.1 */
    double w = 6.283185307179586 * (double)freq / (double)RATE;
    double c = 1 - w * w / 2 + w * w * w * w / 24, s = w - w * w * w / 6 + w * w * w * w * w / 120;
    double x = 1, y = 0;
    for (ULONG i = 0; i < n; i++) {
        pcm[i] = (WORD)(y * 16000.0);
        double nx = x * c - y * s, ny = x * s + y * c;
        x = nx; y = ny;
        if ((i & 1023) == 1023) { double r = 1.5 - (x * x + y * y) / 2; x *= r; y *= r; }
    }
}

static BOOL highlevel(WORD *pcm)
{
    BOOL ok = FALSE;
    struct MsgPort *port = CreateMsgPort();
    struct AHIRequest *req = port ? (struct AHIRequest *)CreateIORequest(port, sizeof(struct AHIRequest)) : NULL;
    if (req) {
        req->ahir_Version = 4;
        LONG err = OpenDevice((CONST_STRPTR)AHINAME, AHI_DEFAULT_UNIT, (struct IORequest *)req, 0);
        if (err == 0) {
            sine(pcm, RATE, 440);
            req->ahir_Std.io_Command = CMD_WRITE;
            req->ahir_Std.io_Data = pcm;
            req->ahir_Std.io_Length = RATE * 2u;
            req->ahir_Std.io_Offset = 0;
            req->ahir_Type = AHIST_M16S;
            req->ahir_Frequency = RATE;
            req->ahir_Volume = 0x10000;
            req->ahir_Position = 0x8000;
            req->ahir_Link = NULL;
            err = DoIO((struct IORequest *)req);
            ok = err == 0;
            if (!ok) Printf("[AHITEST] CMD_WRITE error %ld\n", (long)err);
            CloseDevice((struct IORequest *)req);
        } else Printf("[AHITEST] OpenDevice(ahi.device, 0) failed: %ld\n", (long)err);
        DeleteIORequest((struct IORequest *)req);
    }
    if (port) DeleteMsgPort(port);
    return ok;
}

static BOOL lowlevel(WORD *pcm)
{
    BOOL ok = FALSE;
    struct MsgPort *port = CreateMsgPort();
    struct AHIRequest *req = port ? (struct AHIRequest *)CreateIORequest(port, sizeof(struct AHIRequest)) : NULL;
    if (req) {
        req->ahir_Version = 4;
        if (OpenDevice((CONST_STRPTR)AHINAME, AHI_NO_UNIT, (struct IORequest *)req, 0) == 0) {
            AHIBase = (struct Library *)req->ahir_Std.io_Device;
            ULONG id = AHI_DEFAULT_ID;
            char name[64] = "";
            ULONG mode = AHI_BestAudioID(AHIDB_Realtime, TRUE, TAG_DONE);
            AHI_GetAudioAttrs(AHI_DEFAULT_ID, NULL, AHIDB_Name, (IPTR)name, AHIDB_BufferLen, sizeof name, TAG_DONE);
            Printf("[AHITEST] default mode \"%s\", best real-time mode 0x%08lx\n", name, (unsigned long)mode);
            /* 48000/660 is not whole: 11 periods in 800 samples (660 Hz exactly) */
            sine(pcm, 800, 660);
            struct AHIAudioCtrl *ctrl = AHI_AllocAudio(AHIA_AudioID, id, AHIA_MixFreq, RATE, AHIA_Channels, 1,
                                                       AHIA_Sounds, 1, TAG_DONE);
            if (ctrl) {
                struct AHISampleInfo si = { AHIST_M16S, pcm, 800 };
                ULONG err = AHI_LoadSound(0, AHIST_SAMPLE, &si, ctrl);
                if (err == AHIE_OK) {
                    AHI_Play(ctrl, AHIP_BeginChannel, 0, AHIP_Freq, RATE, AHIP_Vol, 0x10000, AHIP_Pan, 0x8000,
                             AHIP_Sound, 0, AHIP_EndChannel, 0, TAG_DONE);
                    err = AHI_ControlAudio(ctrl, AHIC_Play, TRUE, TAG_DONE);
                    if (err == AHIE_OK) {
                        Delay(50);
                        AHI_ControlAudio(ctrl, AHIC_Play, FALSE, TAG_DONE);
                        ok = TRUE;
                    } else Printf("[AHITEST] AHI_ControlAudio error %lu\n", (unsigned long)err);
                    AHI_UnloadSound(0, ctrl);
                } else Printf("[AHITEST] AHI_LoadSound error %lu\n", (unsigned long)err);
                AHI_FreeAudio(ctrl);
            } else Printf("[AHITEST] AHI_AllocAudio failed\n");
            CloseDevice((struct IORequest *)req);
        } else Printf("[AHITEST] OpenDevice(ahi.device, AHI_NO_UNIT) failed\n");
        DeleteIORequest((struct IORequest *)req);
    }
    if (port) DeleteMsgPort(port);
    return ok;
}

int main(void)
{
    WORD *pcm = (WORD *)AllocVec(RATE * 2u, MEMF_PUBLIC);
    if (!pcm) return 20;
    BOOL hi = highlevel(pcm);
    Printf(hi ? "[AHITEST] CMD_WRITE PLAYED\n" : "[AHITEST] CMD_WRITE FAILED\n");
    Delay(50);
    BOOL lo = lowlevel(pcm);
    Printf(lo ? "[AHITEST] AHI_AllocAudio PLAYED\n" : "[AHITEST] AHI_AllocAudio FAILED\n");
    FreeVec(pcm);
    return hi && lo ? 0 : 20;
}
