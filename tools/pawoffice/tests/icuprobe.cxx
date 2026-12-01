// ICU break iterators in the guest, as i18npool's breakiterator_unicode.cxx makes them: LibreOffice's
// own rules (OpenOffice_dat, udata_setAppData/udata_open) and ICU's per locale. Built with
// build-icuprobe.sh against the build's static ICU and i18npool data.
#include <unicode/brkiter.h>
#include <unicode/rbbi.h>
#include <unicode/udata.h>
#include <unicode/ures.h>
#include <cstdio>

extern "C" const char OpenOffice_dat[];

static void ourRule(const char* name)
{
    UErrorCode st = U_ZERO_ERROR;
    UDataMemory* m = udata_open("OpenOffice", "brk", name, &st);
    std::printf("udata_open OpenOffice %s: %s\n", name, u_errorName(st));
    if (m)
        udata_close(m);
}

static void icuBi(const char* loc)
{
    icu::Locale l(loc);
    const char* kind[] = { "character", "word", "sentence", "line" };
    for (int k = 0; k < 4; k++)
    {
        UErrorCode st = U_ZERO_ERROR;
        icu::BreakIterator* bi = k == 0   ? icu::BreakIterator::createCharacterInstance(l, st)
                                 : k == 1 ? icu::BreakIterator::createWordInstance(l, st)
                                 : k == 2 ? icu::BreakIterator::createSentenceInstance(l, st)
                                          : icu::BreakIterator::createLineInstance(l, st);
        std::printf("ICU %s %s: %s\n", loc, kind[k], u_errorName(st));
        delete bi;
    }
}

int main()
{
    UErrorCode st = U_ZERO_ERROR;
    UResourceBundle* r = ures_open(nullptr, "de_DE", &st);
    std::printf("ures_open de_DE: %s\n", u_errorName(st));
    ures_close(r);
    st = U_ZERO_ERROR;
    r = ures_open(U_ICUDATA_NAME U_TREE_SEPARATOR_STRING "brkitr", "root", &st);
    std::printf("ures_open brkitr root: %s\n", u_errorName(st));
    if (r)
    {
        UErrorCode s2 = U_ZERO_ERROR;
        UResourceBundle* b = ures_getByKey(r, "boundaries", nullptr, &s2);
        std::printf("  boundaries: %s\n", u_errorName(s2));
        ures_close(b);
    }
    ures_close(r);
    st = U_ZERO_ERROR;
    UDataMemory* w = udata_open(U_ICUDATA_NAME U_TREE_SEPARATOR_STRING "brkitr", "brk", "word", &st);
    std::printf("udata_open brkitr word.brk: %s\n", u_errorName(st));
    if (w)
        udata_close(w);
    st = U_ZERO_ERROR;
    udata_setAppData("OpenOffice", OpenOffice_dat, &st);
    std::printf("udata_setAppData: %s\n", u_errorName(st));
    ourRule("line");
    ourRule("dict_word");
    ourRule("edit_word");
    ourRule("count_word");
    icuBi("en_US");
    icuBi("de_DE");
    icuBi("de");
    return 0;
}
