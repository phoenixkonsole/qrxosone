/* fontconfig's font scan alone, as soffice.bin does it at startup (FcInit, then the font list), with
 * LibreOffice's fonts.conf: in the guest the file system handler (DH0) crashed right after
 * soffice.bin read the DejaVu fonts through FreeType (2026-11-29). Prints the fonts found.
 * Build: m68k64-aros-cc -O2 fcprobe.c $(pkg-config.sh --cflags --libs fontconfig) -o FcProbe
 * fontconfig finds LibreOffice's fonts.conf by its prefix (/APPS/libreoffice). "Set FC_DEBUG 1168" in the
 * guest's shell first shows the cache, scan and configuration steps. */
#include <stdio.h>
#include <fontconfig/fontconfig.h>
int main(void)
{
    /* step by step, so that the last line printed names the step that crashed */
    printf("FcConfigCreate\n"); fflush(stdout);
    FcConfig *c = FcConfigCreate();
    printf("FcConfigParseAndLoad %d\n", (int)FcConfigParseAndLoad(c, NULL, FcTrue)); fflush(stdout);
    printf("FcConfigBuildFonts\n"); fflush(stdout);
    printf(" -> %d\n", (int)FcConfigBuildFonts(c)); fflush(stdout);
    FcConfigSetCurrent(c);
    FcPattern *pat = FcPatternCreate();
    FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, FC_STYLE, FC_FILE, (char *)0);
    FcFontSet *fs = FcFontList(NULL, pat, os);
    printf("%d fonts\n", fs ? fs->nfont : -1);
    for (int i = 0; fs && i < fs->nfont; i++) {
        FcChar8 *f = NULL;
        FcPatternGetString(fs->fonts[i], FC_FILE, 0, &f);
        printf("  %s\n", f ? (char *)f : "?");
    }
    printf("done\n");
    return 0;
}
