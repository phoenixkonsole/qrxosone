#!/bin/sh
# 68k libraries for AmigaOS 3.x programs (QRXOS3), from Aminet, into a drawer for build-qrxos64.sh
# (QRX_LIBS68=<drawer>): <drawer>/Libs68k goes to SYS:Libs68k, <drawer>/Charsets to LIBS:Charsets,
# <drawer>/Certs to AmiSSL:Certs, <drawer>/Classes68k to SYS:Classes68k,
# <drawer>/LibsMOS (MorphOS PPC libraries for QRXMorphOS) to SYS:LibsMOS. These are the libraries
# Aminet programs ask for that QRXOS3 has no HLE of, so that users of QRX OS One need not look
# for them; each one's licence text (or readme) goes along to SYS:Libs68k/Licenses. All of them
# may be passed on as they are (XPK: for non-commercial use).
# Usage: fetch-libs68.sh <drawer>   (needs curl, and lha or python3 with lhafile)
set -e
D=${1:?usage: fetch-libs68.sh <drawer>}
mkdir -p "$D/Libs68k" "$D/Charsets" "$D/.dl"
get() {   # get <aminet path> -> the archive extracted under $D/.dl/<name>
    n=$(basename "$1" .lha)
    [ -f "$D/.dl/$n.lha" ] || curl -sfL -o "$D/.dl/$n.lha" "https://aminet.net/$1"
    rm -rf "$D/.dl/$n" && mkdir -p "$D/.dl/$n"
    if command -v lha >/dev/null 2>&1; then
        lha xqw="$D/.dl/$n" "$D/.dl/$n.lha"
        return
    fi
    python3 -I - "$D/.dl/$n.lha" "$D/.dl/$n" <<'PY'
import lhafile, os, sys
f = lhafile.LhaFile(sys.argv[1])
for i in f.infolist():
    n = i.filename.replace('\\', '/')
    if n.endswith('/') or '..' in n.split('/'):
        continue
    p = os.path.join(sys.argv[2], n)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, 'wb').write(f.read(i.filename))
PY
}
# codesets.library 6.22 (LGPL): AmiScord, YAM-style programs; its Charsets drawer
get util/libs/codesets-6.22.lha
cp "$D/.dl/codesets-6.22/codesets/Libs/AmigaOS3/codesets.library" "$D/Libs68k/"
cp -R "$D/.dl/codesets-6.22/codesets/Charsets/." "$D/Charsets/"
# its MorphOS PPC build for QRXMorphOS programs (DOpus5 MorphOS): <drawer>/LibsMOS (SYS:LibsMOS)
mkdir -p "$D/LibsMOS"
cp "$D/.dl/codesets-6.22/codesets/Libs/MorphOS/codesets.library" "$D/LibsMOS/"
lic() {   # lic <name> <file>: a licence or readme to Libs68k/Licenses/<name>
    mkdir -p "$D/Libs68k/Licenses/$1"
    cp "$2" "$D/Libs68k/Licenses/$1/"
}
readme() {   # readme <aminet path> <name>: the archive's Aminet readme as its licence note
    curl -sfL -o "$D/.dl/$2.readme" "https://aminet.net/$1.readme" && lic "$2" "$D/.dl/$2.readme"
}
readme util/libs/codesets-6.22 codesets
# AmiSSL 5 (amissl_v362) and 6 (amissl_v41x), Apache 2.0: WhatsAmi, AmiScord, AmiCloud, ...;
# amisslmaster from the newer one; the root certificates
for v in AmiSSL-v5-OS3 AmiSSL-v6-OS3; do
    get util/libs/$v.lha
    mkdir -p "$D/Libs68k/AmiSSL" "$D/Certs"
    cp "$D/.dl/$v/AmiSSL/Libs/AmigaOS3/AmiSSL/68020-40/"amissl_v*.library "$D/Libs68k/AmiSSL/"
    cp "$D/.dl/$v/AmiSSL/Libs/AmigaOS3/amisslmaster.library" "$D/Libs68k/"
    cp -R "$D/.dl/$v/AmiSSL/Certs/." "$D/Certs/"
    readme util/libs/$v $v
done
# regex.library 5.1 (Henry Spencer's licence): LMChat and other ARexx tools
get util/libs/regex_ranieri.lha
cp "$D/.dl/regex_ranieri/regex/Libs/regex.library" "$D/Libs68k/"
lic regex "$D/.dl/regex_ranieri/regex/Docs/COPYRIGHT"
# controlpad.library (freely redistributable): AmiGameBoy, AmiPCEngine and other emulators
get util/libs/ControlPad.lha
cp "$(find "$D/.dl/ControlPad" -name controlpad.library | head -1)" "$D/Libs68k/"
readme util/libs/ControlPad controlpad
# utf8rastport.library (LGPL 2), from EmojiGear: LMChat, EmojiGear
get text/edit/EmojiGear6.1.lha
cp "$D/.dl/EmojiGear6.1/EmojiGear6.1/bin/utf8rastport.library" "$D/Libs68k/"
lic utf8rastport "$D/.dl/EmojiGear6.1/EmojiGear6.1/LICENSE"
# XPK (freely distributable for non-commercial use): xpkmaster.library and its compressors,
# for Wzonka-Lad, AmiPCEngine and packed data files
get util/pack/xpk_User.lha
mkdir -p "$D/Libs68k/compressors"
cp "$D/.dl/xpk_User/xpk_User/Libs/xpkmaster.library" "$D/Libs68k/"
cp "$D/.dl/xpk_User/xpk_User/Libs/compressors/"*.library "$D/Libs68k/compressors/"
readme util/pack/xpk_User xpk
# freetype2.library (FreeType licence, MIT) and harfbuzz.library (MIT)
for n in freetype2 harfbuzz; do
    get util/libs/$n.lha
    cp "$D/.dl/$n/$n/Libs/$n.library" "$D/Libs68k/"
    readme util/libs/$n $n
done
# openurl.library 7.18 (LGPL): DefBrowser, programs that open links (it replaces the HLE's placeholder)
get comm/www/OpenURL-7.18.lha
cp "$D/.dl/OpenURL-7.18/OpenURL/Libs/AmigaOS3/openurl.library" "$D/Libs68k/"
readme comm/www/OpenURL-7.18 openurl
# libcryptossh.library 1.50 / libbebbocrypt.library (GPL): bebbossh, bebboscp, bebbosshd (the
# 68000 build; the archive also has 020 and 060 ones)
get comm/net/bebbossh.lha
for f in libcryptossh.library libbebbocrypt.library; do   # (renamed to libbebbocrypt in later releases)
    if [ -f "$D/.dl/bebbossh/bebbossh/$f" ]; then cp "$D/.dl/bebbossh/bebbossh/$f" "$D/Libs68k/"; fi
done
lic bebbossh "$D/.dl/bebbossh/bebbossh/COPYING"
# html.gadget 1.2 (MIT): Kickdown's preview; a 68k ReAction class, so it goes to
# <drawer>/Classes68k/Gadgets (SYS:Classes68k/Gadgets, where QRXOS3 finds "gadgets/html.gadget")
get dev/gui/html_gadget.lha
mkdir -p "$D/Classes68k/Gadgets"
cp "$D/.dl/html_gadget/html_gadget/Classes/Gadgets/html.gadget" "$D/Classes68k/Gadgets/"
readme dev/gui/html_gadget html_gadget
# mpega.library 3.1 (GPL-2, libmad, no FPU needed): MP3 for LumiAMP and other players
get util/libs/mpega_library_3.lha
cp "$D/.dl/mpega_library_3/mpega_library_3/mpega.library-bugfix" "$D/Libs68k/mpega.library"
readme util/libs/mpega_library_3 mpega_library_3
lic mpega_library_3 "$D/.dl/mpega_library_3/mpega_library_3/COPYING"
# picture datatypes of the Lumi suite (Aminet, Matthias Muench; free distribution): the classes
# to <drawer>/Classes68k/DataTypes (SYS:Classes68k/DataTypes), their descriptors to
# <drawer>/DataTypes68k (SYS:Devs/DataTypes68k), where QRXOS3's datatypes.library looks
# (qrx_os3_dt68.c); the 68020 builds. PDFDatatype's pdfpic (pages that are one picture) too.
mkdir -p "$D/Classes68k/DataTypes" "$D/DataTypes68k"
for n in LumiBMP LumiGIF LumiILBM LumiJPEG LumiJXL LumiPCX LumiPNG LumiPSD LumiSVG LumiTGA LumiTIFF LumiWebP; do
    get util/dtype/$n.lha
    cp "$D/.dl/$n/$n/Classes/DataTypes/"*.datatype "$D/Classes68k/DataTypes/"
    for f in "$D/.dl/$n/$n/Devs/DataTypes/"*; do
        case "$f" in *.info) ;; *) cp "$f" "$D/DataTypes68k/" ;; esac
    done
    readme util/dtype/$n $n
done
get util/dtype/PDFDatatype.lha
cp "$D/.dl/PDFDatatype/PDFDatatype/Files/68020/Classes/pdfpic.datatype" "$D/Classes68k/DataTypes/"
cp "$D/.dl/PDFDatatype/PDFDatatype/Files/DataTypes/PDFpic" "$D/DataTypes68k/"
lic PDFDatatype "$D/.dl/PDFDatatype/PDFDatatype/LICENSE"
chmod -R a+rX "$D/Libs68k" "$D/Certs" "$D/DataTypes68k"
[ -d "$D/Classes68k" ] && chmod -R a+rX "$D/Classes68k"
[ -d "$D/LibsMOS" ] && chmod -R a+rX "$D/LibsMOS"
echo "68k libraries in $D:"; ls -R "$D/Libs68k"
