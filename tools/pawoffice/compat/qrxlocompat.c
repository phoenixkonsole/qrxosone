/* What LibreOffice's objects need at the final link on QRX OS One 64 and AROS's C library lacks.
 * Built by build.sh into $LO_WORK/libqrxlocompat.a.
 *
 * Stack protector: configure turns on -fstack-protector-strong; AROS has no runtime for it.
 * The guard is a fixed canary (no per-process randomness on AROS: all programs share memory
 * anyway, see docs/tor-browser-machbarkeit-2026-11.md); a smashed stack ends the program.
 * Weak: libqrxaroscompat of claude/qrx-22.5.11 brings its own pair, which then wins. */
#include <stdio.h>
#include <stdlib.h>

__attribute__((weak)) unsigned long __stack_chk_guard = 0x5152584f53363421UL; /* "QRXOS64!" */

__attribute__((weak)) void __stack_chk_fail(void)
{
    fputs("soffice: stack smashing detected\n", stderr);
    abort();
}
