/* Runs 3DMark2001 SE's TextureCompressor.dll the way its InstallShield setup does, to make the
   DXT-compressed textures.ras from original-textures.ras (both from the setup: data1.cab and the folder):
     i686-w64-mingw32-gcc -O2 -o texconv.exe texconv-3dmark2001.c
     QRX_HL_REALTIME=1 qrx-win32-hg texconv.exe TextureCompressor.dll original-textures.ras "out\\"
   writes out\textures.ras (about 46 MB). The second argument is a directory prefix. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
typedef int (__stdcall *init_t)(const char *, const char *);
typedef int (*count_t)(void);
typedef int (__stdcall *conv_t)(int);
typedef int (*deinit_t)(void);
int main(int argc, char **argv)
{
    HMODULE h; init_t init; count_t count; conv_t conv; deinit_t deinit; int r, n, i;
    if (argc < 4) { printf("usage: texconv dll src dst\n"); return 2; }
    h = LoadLibraryA(argv[1]);
    if (!h) { printf("LoadLibrary failed %lu\n", GetLastError()); return 1; }
    init = (init_t)GetProcAddress(h, "MO_initConvert"); count = (count_t)GetProcAddress(h, "MO_getTextureCount");
    conv = (conv_t)GetProcAddress(h, "MO_convertTexture"); deinit = (deinit_t)GetProcAddress(h, "MO_deinitConvert");
    r = init(argv[2], argv[3]);
    printf("init -> %d\n", r); fflush(stdout);
    n = count();
    printf("count -> %d\n", n); fflush(stdout);
    if (argc > 4 && atoi(argv[4]) < n) n = atoi(argv[4]);
    for (i = 0; i < n; i++) { r = conv(i); if (i % 50 == 0 || !r) { printf("convert %d -> %d\n", i, r); fflush(stdout); } }
    r = deinit();
    printf("deinit -> %d\n", r);
    return 0;
}
