#!/usr/bin/env bash
# QRX OS One - a real NSIS installer and its uninstaller under qrx-win32 (host build):
# the start-menu shortcut lands where the QRX start menu ("All Apps" (heading Windows)) looks for it,
# qrx-win32 --lnk starts the program from it, and the uninstaller removes the shortcut, the
# program folder and its Uninstall key again (the NSIS uninstaller copies itself to TEMP and
# deletes the original from that child process). Per user, for all users and as a Unicode build.
#   test-installer-startmenu.sh WORKDIR
# Needs: gcc, makensis (nsis), i686-w64-mingw32-gcc.
set -Euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WK="${1:?usage: test-installer-startmenu.sh WORKDIR}"
mkdir -p "$WK"; cd "$WK"; WK="$PWD"
pass=0; fail=0
ok(){ echo "PASS $*"; pass=$((pass+1)); }
ko(){ echo "FAIL $*"; fail=$((fail+1)); }

bash "$HERE/qmath/build-qmath.sh" gcc ar "$WK" >/dev/null
gcc -std=gnu99 -O2 -w -o qrx-win32 "$HERE"/core/qrx86core.c "$HERE"/win32/*.c "$WK/libqmath.a" -lm || { ko "build qrx-win32"; exit 1; }
cat > hello.c <<'EOF'
#include <stdio.h>
int main(int argc, char **argv)
{
    FILE *f = fopen("C:\\qrx-hello-ran.txt", "w");
    if (f) { fprintf(f, "ran"); for (int i = 1; i < argc; i++) fprintf(f, " %s", argv[i]); fprintf(f, "\n"); fclose(f); }
    return 7;
}
EOF
i686-w64-mingw32-gcc -O2 -o hello.exe hello.c || { ko "build hello.exe"; exit 1; }
for ctx in user all unicode; do
    uni=false; [ $ctx = unicode ] && uni=true     # NSIS 3's default build: the W APIs and the W registry
    if [ $ctx = all ]; then sv="  SetShellVarContext all"; hk=HKLM; sm="ProgramData/Microsoft/Windows/Start Menu/Programs"
    else sv=""; hk=HKCU; sm="users/qrx/AppData/Roaming/Microsoft/Windows/Start Menu/Programs"; fi
    cat > setup-$ctx.nsi <<EOF
Unicode $uni
Name "QRX Hello"
OutFile "setup-$ctx.exe"
InstallDir "\$PROGRAMFILES\\QRX Hello"
RequestExecutionLevel user
SilentInstall silent
Section
$sv
  SetOutPath "\$INSTDIR"
  File "hello.exe"
  CreateDirectory "\$SMPROGRAMS\\QRX Hello"
  CreateShortCut "\$SMPROGRAMS\\QRX Hello\\QRX Hello.lnk" "\$INSTDIR\\hello.exe" "--from-menu"
  WriteUninstaller "\$INSTDIR\\uninstall.exe"
  WriteRegStr $hk "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\QRXHello" "DisplayName" "QRX Hello"
  WriteRegStr $hk "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\QRXHello" "UninstallString" "\$INSTDIR\\uninstall.exe"
SectionEnd
Section "Uninstall"
$sv
  Delete "\$SMPROGRAMS\\QRX Hello\\QRX Hello.lnk"
  RMDir "\$SMPROGRAMS\\QRX Hello"
  Delete "\$INSTDIR\\hello.exe"
  Delete "\$INSTDIR\\uninstall.exe"
  RMDir "\$INSTDIR"
  DeleteRegKey $hk "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\QRXHello"
SectionEnd
EOF
    makensis -V1 setup-$ctx.nsi || { ko "makensis ($ctx)"; continue; }
    C="$WK/C-$ctx"; rm -rf "$C"; mkdir -p "$C"; cp setup-$ctx.exe "$C/"
    ( cd "$C" && QRX_WIN_DRIVE_C="$C" timeout 120 "$WK/qrx-win32" setup-$ctx.exe >/dev/null 2>&1 )
    L="$C/$sm/QRX Hello/QRX Hello.lnk"
    [ -f "$L" ] && [ -f "$C/Program Files/QRX Hello/hello.exe" ] && ok "NSIS install ($ctx): program and start-menu shortcut" || ko "NSIS install ($ctx)"
    grep -q "uninstall\\\\qrxhello|DisplayName" "$C/QRXREG.TXT" 2>/dev/null && ok "NSIS install ($ctx): Uninstall key kept" || ko "NSIS install ($ctx): Uninstall key"
    ( cd "$C" && QRX_WIN_DRIVE_C="$C" timeout 60 "$WK/qrx-win32" --lnk "$L" >/dev/null 2>&1 ); rc=$?
    [ $rc = 7 ] && grep -q "ran --from-menu" "$C/qrx-hello-ran.txt" 2>/dev/null && ok "qrx-win32 --lnk ($ctx) starts the program with its arguments" || ko "qrx-win32 --lnk ($ctx) rc=$rc"
    ( cd "$C" && QRX_WIN_DRIVE_C="$C" timeout 120 "$WK/qrx-win32" "Program Files/QRX Hello/uninstall.exe" /S >/dev/null 2>&1 )
    for i in 1 2 3 4 5 6 7 8 9 10; do [ -e "$C/Program Files/QRX Hello" ] || break; sleep 1; done   # the TEMP copy runs on
    [ ! -e "$L" ] && [ ! -e "$C/$sm/QRX Hello" ] && ok "NSIS uninstall ($ctx): shortcut and its folder gone" || ko "NSIS uninstall ($ctx): shortcut left"
    [ ! -e "$C/Program Files/QRX Hello" ] && ok "NSIS uninstall ($ctx): program folder gone (uninstall.exe too)" || ko "NSIS uninstall ($ctx): $(ls "$C/Program Files/QRX Hello" | tr '\n' ' ') left"
    ! grep -q "uninstall\\\\qrxhello" "$C/QRXREG.TXT" && ok "NSIS uninstall ($ctx): Uninstall key gone" || ko "NSIS uninstall ($ctx): Uninstall key left"
done
echo "installer/start menu: $pass passed, $fail failed"
[ $fail = 0 ]
