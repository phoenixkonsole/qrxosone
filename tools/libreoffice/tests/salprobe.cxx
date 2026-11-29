// Probes the sal calls of LibreOffice's bootstrap on a file URL in the QRX OS One 64 guest, linked
// against the build's sal (instdir/program/libuno_sal.a): which one fails for an ini file.
// Build: tests/build-probe.sh tests/salprobe.cxx OUT; run with run-headless.sh (QRX_GUEST_C, QRX_GUEST_PRE)
#include <cstdio>
#include <osl/file.hxx>
#include <osl/process.h>
#include <rtl/bootstrap.hxx>
#include <rtl/ustring.hxx>
#include <rtl/uri.hxx>
#include <rtl/character.hxx>

static const char* s(const OUString& u) { static OString o; o = OUStringToOString(u, RTL_TEXTENCODING_UTF8); return o.getStr(); }

int main(int argc, char** argv)
{
    osl_setCommandArgs(argc, argv);
    // arguments starting with '%' ('%' stands for '$', which the AROS shell expands itself): print their expansion by rtl::Bootstrap (the program's fundamentalrc
    // and the other ini files of LibreOffice when SalProbe is in program/), then stop
    // '+' before an argument: osl::Directory::createPath of its expansion
    if (argc > 1 && (argv[1][0] == '%' || argv[1][0] == '+')) {
        for (int i = 1; i < argc; i++) {
            bool const mk = argv[i][0] == '+';
            OUString m = OUString::fromUtf8(argv[i] + (mk ? 1 : 0)).replace('%', '$');
            rtl::Bootstrap::expandMacros(m);
            if (mk)
                std::printf("createPath '%s' %d\n", s(m), (int)osl::Directory::createPath(m));
            osl::DirectoryItem it;
            std::printf("%s = '%s' (DirectoryItem::get %d)\n", argv[i], s(m), (int)osl::DirectoryItem::get(m, it));
        }
        return 0;
    }
    OUString exe;
    std::printf("osl_getExecutableFile %d %s\n", (int)osl_getExecutableFile(&exe.pData), s(exe));
    OUString url = argc > 1 ? OUString::fromUtf8(argv[1]) : u"file:///QRXSYS/Apps/libreoffice/program/unorc"_ustr;
    std::printf("url length %d '%s' first %d\n", (int)url.getLength(), s(url), url.isEmpty() ? -1 : (int)url[0]);
    OUString lit = u"file:///QRXSYS/x"_ustr;
    std::printf("literal length %d refCount %d '%s'\n", (int)lit.getLength(), (int)lit.pData->refCount, s(lit));
    OUString dyn = OUString::createFromAscii("file:///QRXSYS/C/SalProbe");
    OUString sysx;
    std::printf("exe -> path %d %s\n", (int)osl::FileBase::getSystemPathFromFileURL(exe, sysx), s(sysx));
    std::printf("dyn -> path %d %s\n", (int)osl::FileBase::getSystemPathFromFileURL(dyn, sysx), s(sysx));
    std::printf("isAsciiAlpha(f) %d\n", (int)rtl::isAsciiAlpha(url[0]));
    std::printf("compare file %d\n", (int)rtl_ustr_ascii_compareIgnoreAsciiCase_WithLengths(url.pData->buffer, 4, "file", 4));
    std::printf("indexOf ? %d # %d %%2F %d\n", (int)url.indexOf('?', 5), (int)url.indexOf('#', 5), (int)url.indexOf("%2F", 7));
    std::printf("indexOf / from 7: %d\n", (int)url.indexOf('/', 7));
    OUString dec = rtl::Uri::decode(url.copy(7), rtl_UriDecodeWithCharset, RTL_TEXTENCODING_UTF8);
    std::printf("decode '%s' len %d nul %d\n", s(dec), (int)dec.getLength(), (int)dec.indexOf('\0'));
    OUString sys;
    std::printf("getSystemPathFromFileURL %d %s\n", (int)osl::FileBase::getSystemPathFromFileURL(url, sys), s(sys));
    OUString back;
    std::printf("getFileURLFromSystemPath %d %s\n", (int)osl::FileBase::getFileURLFromSystemPath(sys, back), s(back));
    OUString abs;
    std::printf("getAbsoluteFileURL %d %s\n", (int)osl::FileBase::getAbsoluteFileURL(OUString(), url, abs), s(abs));
    osl::DirectoryItem item;
    std::printf("DirectoryItem::get %d\n", (int)osl::DirectoryItem::get(url, item));
    osl::FileStatus st(osl_FileStatus_Mask_Type | osl_FileStatus_Mask_FileSize | osl_FileStatus_Mask_FileURL);
    if (item.is())
        std::printf("getFileStatus %d size %lu\n", (int)item.getFileStatus(st), (unsigned long)st.getFileSize());
    osl::File f(url);
    std::printf("File::open %d\n", (int)f.open(osl_File_OpenFlag_Read));
    rtlBootstrapHandle h = rtl_bootstrap_args_open(url.pData);
    std::printf("rtl_bootstrap_args_open %p\n", (void*)h);
    return 0;
}
