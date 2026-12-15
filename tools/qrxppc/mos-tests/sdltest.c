/* powersdl.library's audio helpers, powersdl_image.library and powersdl_ttf.library the way
 * MorphOS' SDL 1.2 ports call them (PowerSDL SDK ppcinline headers): powersdl.library takes its
 * base in r3 and the arguments after it, powersdl_image/_ttf/_mixer their base in r12 and the
 * arguments from r3. Reads T:sdl.png (3x2, alpha), T:sdl.bmp (2x2, 24 bit), T:sdl.ttf and
 * T:sdl.wav (22050 Hz mono 16 bit, 200 samples), which test_mos.sh writes. PASS/FAIL lines. */
#include "mos.h"

static int failures;
static void check(const char *what, int ok)
{
    Printf("%s %s\n", (ULONG)(ok ? "PASS" : "FAIL"), (ULONG)what);
    if (!ok)
        failures++;
}

static APTR SDLBase, ImgBase, TTFBase, MixBase;

static void *vec(APTR base, int off) { return *(void **)((char *)base - off); }

/* r12-based calls */
typedef void *(*p_p)(const void *);
typedef void *(*p_pi)(const void *, int);
typedef void *(*p_ppp)(const void *, const void *, const void *);
typedef int (*i_v)(void);
typedef int (*i_p)(const void *);
typedef int (*i_pppp)(const void *, const void *, void *, void *);
static void *r12_p(APTR b, int off, const void *a)
{
    p_p f = (p_p)vec(b, off);
    __asm volatile("mr 12,%0" : : "r"(b) : "r12");
    return f(a);
}
static void *r12_pi(APTR b, int off, const void *a, int i)
{
    p_pi f = (p_pi)vec(b, off);
    __asm volatile("mr 12,%0" : : "r"(b) : "r12");
    return f(a, i);
}
static void *r12_ppp(APTR b, int off, const void *a, const void *c, const void *d)
{
    p_ppp f = (p_ppp)vec(b, off);
    __asm volatile("mr 12,%0" : : "r"(b) : "r12");
    return f(a, c, d);
}
static int r12_v(APTR b, int off)
{
    i_v f = (i_v)vec(b, off);
    __asm volatile("mr 12,%0" : : "r"(b) : "r12");
    return f();
}
static int r12_i(APTR b, int off, const void *a)
{
    i_p f = (i_p)vec(b, off);
    __asm volatile("mr 12,%0" : : "r"(b) : "r12");
    return f(a);
}
static int r12_pppp(APTR b, int off, const void *a, const void *c, void *d, void *e)
{
    i_pppp f = (i_pppp)vec(b, off);
    __asm volatile("mr 12,%0" : : "r"(b) : "r12");
    return f(a, c, d, e);
}

/* powersdl.library (base first) */
static void *RWFromFile(const char *n, const char *mode)
{
    void *(*f)(APTR, const char *, const char *) = vec(SDLBase, 58);
    return f(SDLBase, n, mode);
}
static void FreeSurface(void *s)
{
    void (*f)(APTR, void *) = vec(SDLBase, 100);
    f(SDLBase, s);
}

/* SDL_Surface: format 4, w 8, h 12, pitch 16, pixels 20; SDL_PixelFormat: BitsPerPixel 4 */
#define SW(s) (*(LONG *)((char *)(s) + 8))
#define SH(s) (*(LONG *)((char *)(s) + 12))
#define SPITCH(s) (*(UWORD *)((char *)(s) + 16))
#define SPIX(s) (*(UBYTE **)((char *)(s) + 20))
#define SBPP(s) (*(UBYTE *)(*(char **)((char *)(s) + 4) + 4))

static int ncb;
static void callback(void *ud, UBYTE *stream, int len) { (void)ud; (void)stream; (void)len; ncb++; }

int main(char *args, ULONG len)
{
    void *s, *rw, *font;
    (void)args; (void)len;
    SDLBase = OpenLibrary((STRPTR)"powersdl.library", 0);
    ImgBase = OpenLibrary((STRPTR)"powersdl_image.library", 0);
    TTFBase = OpenLibrary((STRPTR)"powersdl_ttf.library", 0);
    MixBase = OpenLibrary((STRPTR)"powersdl_mixer.library", 0);
    check("open powersdl, _image, _ttf, _mixer", SDLBase && ImgBase && TTFBase && MixBase);
    if (!SDLBase || !ImgBase || !TTFBase || !MixBase)
        goto out;

    /* IMG_Load (-34): PNG with alpha */
    s = r12_p(ImgBase, 34, "T:sdl.png");
    check("IMG_Load PNG", s != 0);
    if (s) {
        ULONG *p = (ULONG *)SPIX(s);
        check("PNG 3x2, 32 bits", SW(s) == 3 && SH(s) == 2 && SBPP(s) == 32);
        check("PNG pixel 0 opaque red, pixel 1 half transparent green",
              p[0] == 0xFFFF0000UL && p[1] == 0x8000FF00UL);
        FreeSurface(s);
    }
    s = r12_p(ImgBase, 34, "T:sdl.bmp");
    check("IMG_Load BMP 2x2 24 bit", s && SW(s) == 2 && SH(s) == 2 && SBPP(s) == 24);
    if (s) {
        UBYTE *p = SPIX(s);
        /* the top left pixel, blue (BMP stores B, G, R; SDL keeps those bytes) */
        check("BMP pixel 0 blue", p[0] == 255 && p[1] == 0 && p[2] == 0);
        FreeSurface(s);
    }
    check("IMG_Load of a missing file: NULL", r12_p(ImgBase, 34, "T:no-such.png") == 0);
    rw = RWFromFile("T:sdl.png", "rb");
    check("IMG_isPNG (-100)", rw && r12_i(ImgBase, 100, rw) == 1);
    s = rw ? r12_pi(ImgBase, 40, rw, 1) : 0;                    /* IMG_Load_RW(rw, freesrc) */
    check("IMG_Load_RW", s && SW(s) == 3);
    if (s)
        FreeSurface(s);

    /* SDL_ttf */
    check("TTF_Init (-40)", r12_v(TTFBase, 40) == 0);
    font = r12_pi(TTFBase, 46, "T:sdl.ttf", 20);                /* TTF_OpenFont */
    check("TTF_OpenFont 20 pt", font != 0);
    if (font) {
        LONG w = 0, h = 0, fh = r12_i(TTFBase, 82, font);          /* TTF_FontHeight */
        static const UBYTE white[4] = { 255, 255, 255, 0 };
        check("TTF_FontHeight 18..30", fh >= 18 && fh <= 30);
        check("TTF_SizeText", r12_pppp(TTFBase, 136, font, "Hello", &w, &h) == 0 && w > 30 && w < 80 && h == fh);
        s = r12_ppp(TTFBase, 202, font, "Hi", white);             /* TTF_RenderText_Blended */
        check("TTF_RenderText_Blended", s && SH(s) == fh && SW(s) > 8 && SBPP(s) == 32);
        if (s) {
            int x, y, ink = 0;
            for (y = 0; y < SH(s); y++)
                for (x = 0; x < SW(s); x++) {
                    ULONG v = ((ULONG *)(SPIX(s) + y * SPITCH(s)))[x];
                    if ((v >> 24) == 255 && (v & 0xFFFFFF) == 0xFFFFFF)
                        ink++;
                }
            check("rendered text has opaque white pixels", ink > 10);
            FreeSurface(s);
        }
        r12_p(TTFBase, 226, font);                                 /* TTF_CloseFont */
    }

    /* SDL_LoadWAV_RW (-724), SDL_OpenAudio (-706), SDL_MixAudio (-748) */
    {
        static UBYTE spec[24], want[24];
        static WORD a[4] = { 1000, -1000, 30000, 0 }, b[4] = { 1000, -1000, 30000, 5 };
        UBYTE *buf = 0;
        ULONG blen = 0;
        void *(*loadwav)(APTR, void *, int, void *, UBYTE **, ULONG *) = vec(SDLBase, 724);
        int (*open)(APTR, void *, void *) = vec(SDLBase, 706);
        void (*mix)(APTR, void *, const void *, ULONG, int) = vec(SDLBase, 748);
        void (*freewav)(APTR, void *) = vec(SDLBase, 730);
        void (*close)(APTR) = vec(SDLBase, 766);
        rw = RWFromFile("T:sdl.wav", "rb");
        check("SDL_LoadWAV_RW", rw && loadwav(SDLBase, rw, 1, spec, &buf, &blen) == spec);
        check("WAV 22050 Hz, S16LSB, mono, 400 bytes", *(ULONG *)spec == 22050 && *(UWORD *)(spec + 4) == 0x8010 &&
              spec[6] == 1 && blen == 400 && buf && buf[2] == 0x10 && buf[3] == 0x27);   /* sample 1: 10000 */
        if (buf)
            freewav(SDLBase, buf);
        *(ULONG *)want = 22050;
        *(UWORD *)(want + 4) = 0x9010;                             /* AUDIO_S16MSB */
        want[6] = 2;
        *(UWORD *)(want + 8) = 512;
        *(void **)(want + 16) = (void *)callback;
        check("SDL_OpenAudio with a callback", open(SDLBase, want, 0) == 0);
        mix(SDLBase, a, b, sizeof(a), 128);
        check("SDL_MixAudio adds and clips (S16MSB)", a[0] == 2000 && a[1] == -2000 && a[2] == 32767 && a[3] == 5);
        mix(SDLBase, a, b, 2, 64);
        check("SDL_MixAudio at half volume", a[0] == 2500);
        close(SDLBase);
    }
    {
        UBYTE *v = (UBYTE *)r12_v(MixBase, 406);                   /* Mix_Linked_Version */
        check("Mix_Linked_Version 1.2.x", v && v[0] == 1 && v[1] == 2);
    }
out:
    if (MixBase) CloseLibrary(MixBase);
    if (TTFBase) CloseLibrary(TTFBase);
    if (ImgBase) CloseLibrary(ImgBase);
    if (SDLBase) CloseLibrary(SDLBase);
    Printf("sdltest: %ld failure(s)\n", (ULONG)failures);
    return failures ? 10 : 0;
}
