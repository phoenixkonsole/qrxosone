/* QRX OS One: a small QuickTimeLib for PowerPC programs under Executor 2000.
 *
 * Games of the QuickTime 3 era use QuickTime for two things: graphics importers to load their pictures
 * (PICT files, sometimes JPEG) and short movies (intros, win/lose scenes).  Executor has no QuickTime.
 * Here:
 *   - Gestalt 'qtim' answers 3.0, EnterMovies/ExitMovies succeed;
 *   - GetGraphicsImporterForFile on a PICT file (type 'PICT' or a PICT header after 512 bytes) gives an
 *     importer that draws the picture with Executor's own DrawPicture into the GWorld the program set
 *     (GraphicsImportSetGWorld/GetBoundsRect/Draw; CloseComponent frees it).  Other formats: no importer;
 *   - movies are not played: a movie file opens as an empty movie that IsMovieDone reports finished at
 *     once, the rest of the movie calls do nothing.
 * Registered from qrx_register_ppc_libs(). */
#include <base/common.h>
#include <base/builtinlibs.h>
#include <QuickDraw.h>
#include <CQuickDraw.h>
#include <MemoryMgr.h>
#include <FileMgr.h>
#include <PowerCore.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

using namespace Executor;

namespace Executor
{
void qrx_gestalt_set(OSType selector, intptr_t value);
}

namespace
{
uint8_t *G(uint32_t addr) { return addr ? (uint8_t *)SYN68K_TO_US(addr) : nullptr; }
void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
uint32_t ret(PowerCore &cpu, uint32_t v) { cpu.r[3] = v; return cpu.lr; }

constexpr uint32_t kImporterBase = 0x51540001;   /* importer instances: 'QT' + n */
constexpr int32_t kNoCodec = -8961;             /* noCodecErr */
constexpr int32_t kCantOpen = -2000;            /* couldNotResolveDataRef */

struct Importer
{
    PicHandle pic = nullptr;
    CGrafPtr port = nullptr;
    GDHandle device = nullptr;
};
std::map<uint32_t, Importer> importers;
uint32_t nextImporter = kImporterBase;

/* the picture of a PICT file: data fork after the 512-byte header */
PicHandle readPict(FSSpec *spec)
{
    GUEST<INTEGER> refNum;
    if(FSpOpenDF(spec, fsRdPerm, &refNum) != noErr)
        return nullptr;
    GUEST<LONGINT> len;
    GetEOF(refNum, &len);
    PicHandle pic = nullptr;
    LONGINT n = (LONGINT)len - 512;
    if(n > 10)
    {
        Handle h = NewHandle(n);
        if(h)
        {
            HLock(h);
            SetFPos(refNum, fsFromStart, 512);
            GUEST<LONGINT> count = n;
            if(FSRead(refNum, &count, *h) == noErr)
                pic = (PicHandle)h;
            else
                DisposeHandle(h);
            if(pic)
                HUnlock(h);
        }
    }
    FSClose(refNum);
    return pic;
}

void lib(const char *name, std::function<uint32_t(PowerCore &)> f)
{
    builtinlibs::addPPCEntrypoint("QuickTimeLib", name, f);
}
}

namespace Executor
{
void qrx_register_quicktime()
{
    qrx_gestalt_set(0x7174696D, 0x03008000);     /* 'qtim': QuickTime 3.0 */

    lib("EnterMovies", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("ExitMovies", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("GetMoviesError", [](PowerCore &cpu) { return ret(cpu, 0); });

    /* GetGraphicsImporterForFile(const FSSpec *, ComponentInstance *) */
    lib("GetGraphicsImporterForFile", [](PowerCore &cpu) {
        FSSpec *spec = (FSSpec *)G(cpu.r[3]);
        uint8_t *out = G(cpu.r[4]);
        if(out)
            put32(out, 0);
        PicHandle pic = spec ? readPict(spec) : nullptr;
        if(std::getenv("EXECUTOR_QT_DEBUG") && spec)
            std::fprintf(stderr, "qt: importer for \"%.*s\" (dir %d) -> %s\n", spec->name[0], (const char *)spec->name + 1,
                         (int)(LONGINT)spec->parID, pic ? "PICT" : "none");
        if(!pic)
            return ret(cpu, (uint32_t)kNoCodec);
        uint32_t id = nextImporter++;
        importers[id].pic = pic;
        if(out)
            put32(out, id);
        return ret(cpu, 0);
    });
    /* GraphicsImportGetBoundsRect(ci, Rect *): the picture's natural bounds at 0,0 */
    lib("GraphicsImportGetBoundsRect", [](PowerCore &cpu) {
        auto it = importers.find(cpu.r[3]);
        Rect *r = (Rect *)G(cpu.r[4]);
        if(it == importers.end() || !r)
            return ret(cpu, (uint32_t)-50);
        Rect f = (*it->second.pic)->picFrame;
        *r = Rect{0, 0, (int16_t)(f.bottom - f.top), (int16_t)(f.right - f.left)};
        return ret(cpu, 0);
    });
    lib("GraphicsImportGetNaturalBounds", [](PowerCore &cpu) {
        auto it = importers.find(cpu.r[3]);
        Rect *r = (Rect *)G(cpu.r[4]);
        if(it == importers.end() || !r)
            return ret(cpu, (uint32_t)-50);
        Rect f = (*it->second.pic)->picFrame;
        *r = Rect{0, 0, (int16_t)(f.bottom - f.top), (int16_t)(f.right - f.left)};
        return ret(cpu, 0);
    });
    /* GraphicsImportSetGWorld(ci, CGrafPtr, GDHandle) */
    lib("GraphicsImportSetGWorld", [](PowerCore &cpu) {
        auto it = importers.find(cpu.r[3]);
        if(it == importers.end())
            return ret(cpu, (uint32_t)-50);
        it->second.port = (CGrafPtr)G(cpu.r[4]);
        it->second.device = (GDHandle)G(cpu.r[5]);
        return ret(cpu, 0);
    });
    /* GraphicsImportDraw(ci): DrawPicture into the importer's GWorld (or the current port) */
    lib("GraphicsImportDraw", [](PowerCore &cpu) {
        auto it = importers.find(cpu.r[3]);
        if(it == importers.end())
            return ret(cpu, (uint32_t)-50);
        Importer &im = it->second;
        GUEST<CGrafPtr> savePort;
        GUEST<GDHandle> saveDevice;
        GetGWorld(&savePort, &saveDevice);
        if(im.port)
            SetGWorld(im.port, im.device);
        Rect f = (*im.pic)->picFrame;
        Rect dst{0, 0, (int16_t)(f.bottom - f.top), (int16_t)(f.right - f.left)};
        DrawPicture(im.pic, &dst);
        SetGWorld(savePort, saveDevice);
        return ret(cpu, 0);
    });

    /* movies: opened as empty movies that are over at once (games wait for IsMovieDone, or fail with
       "OpenMovieFile failed" when the file cannot be opened) */
    lib("OpenMovieFile", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) { p[0] = 0; p[1] = 1; }
        return ret(cpu, 0);
    });
    lib("NewMovieFromFile", [](PowerCore &cpu) {
        Handle h = NewHandleClear(16);
        if(uint8_t *p = G(cpu.r[3])) put32(p, h ? US_TO_SYN68K(h) : 0);
        return ret(cpu, h ? 0 : (uint32_t)kCantOpen);
    });
    lib("CloseMovieFile", [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("DisposeMovie", [](PowerCore &cpu) {
        if(cpu.r[3]) DisposeHandle((Handle)G(cpu.r[3]));
        return ret(cpu, 0);
    });
    lib("GetMovieBox", [](PowerCore &cpu) {
        if(uint8_t *p = G(cpu.r[4])) { std::memset(p, 0, 8); p[5] = 240; p[6] = 1; p[7] = 64; }   /* 0,0,240,320 */
        return ret(cpu, 0);
    });
    for(const char *n : {"SetMovieBox", "SetMovieGWorld", "GoToBeginningOfMovie", "StartMovie",
                         "StopMovie", "MoviesTask", "SetMovieVolume", "PrerollMovie", "SetMovieActive",
                         "SetMovieRate", "SetMoviePlayHints", "UpdateMovie"})
        lib(n, [](PowerCore &cpu) { return ret(cpu, 0); });
    lib("IsMovieDone", [](PowerCore &cpu) { return ret(cpu, 1); });

    /* CloseComponent frees importers; anything else: no components (qrx_ppclibs.cpp) */
    builtinlibs::addPPCEntrypoint("InterfaceLib", "CloseComponent", [](PowerCore &cpu) {
        auto it = importers.find(cpu.r[3]);
        if(it != importers.end())
        {
            if(it->second.pic)
                DisposeHandle((Handle)it->second.pic);
            importers.erase(it);
        }
        return ret(cpu, 0);
    });
}
}
