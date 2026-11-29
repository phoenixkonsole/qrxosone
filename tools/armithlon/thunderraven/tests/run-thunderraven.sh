#!/bin/bash
# Starts ThunderRaven from its App Store archive in the QRX OS One 64 guest (rust/tests/run-guest.sh:
# qrxboot, two EC64 cores, the system on a host directory) without a screen (--headless), with a new
# profile, and checks that the mail window comes up: an autoconfig file (mozilla.cfg next to the
# program, only in this test copy) waits for "mail-startup-done", prints the window's title, the
# number of accounts and the OpenPGP status, and ends ThunderRaven.
#   run-thunderraven.sh <thunderraven-...tar.xz> [seconds]
# Prints the guest's console from the start of ThunderRaven; lines of the test start with "QRXTEST".
set -e
ARCHIVE="$1"; SECS="${2:-3600}"
HERE="$(cd "$(dirname "$0")" && pwd)"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; trap 'exit 143' TERM INT
tar -xJf "$ARCHIVE" -C "$T"
A=$T/thunderraven
# autoconfig: read from the program's defaults/pref directory on disk, besides omni.ja
mkdir -p "$A/defaults/pref"
cat > "$A/defaults/pref/qrx-test.js" <<'EOP'
pref("general.config.filename", "mozilla.cfg");
pref("general.config.obscure_value", 0);
pref("general.config.sandbox_enabled", false);
EOP
cat > "$A/mozilla.cfg" <<'EOC'
// QRX test of ThunderRaven (tools/armithlon/thunderraven/tests/run-thunderraven.sh)
dump("QRXTEST autoconfig read\n");
Services.obs.addObserver(function observe(subject) {
  try {
    dump("QRXTEST mail-startup-done: " + subject.document.title + "\n");
    dump("QRXTEST brand: " + Services.strings.createBundle(
      "chrome://branding/locale/brand.properties").GetStringFromName("brandFullName") + "\n");
    dump("QRXTEST app: " + Services.appinfo.vendor + " " + Services.appinfo.name + " " +
         Services.appinfo.version + " " + Services.appinfo.OS + " " + Services.appinfo.XPCOMABI + "\n");
    dump("QRXTEST accounts: " + MailServices.accounts.accounts.length + "\n");
  } catch (e) {
    dump("QRXTEST error: " + e + "\n");
  }
  dump("QRXTEST quit\n");
  Services.startup.quit(Ci.nsIAppStartup.eForceQuit);
}, "mail-startup-done");
var { MailServices } = ChromeUtils.importESModule("resource:///modules/MailServices.sys.mjs");
EOC
mkdir -p $T/profile
cat > $T/profile/user.js <<'EOP'
user_pref("browser.dom.window.dump.enabled", true);
user_pref("devtools.console.stdout.chrome", true);
user_pref("extensions.webextensions.remote", false);
user_pref("toolkit.asyncshutdown.crash_timeout", 86400000);
EOP
AROSSRC=${QRX_AROS_SRC:-/opt/qrx-os-one/aros64/src}
export QRX_TREES="$A:ThunderRaven $T/profile:T/profile"
export QRX_SYS_HOSTFS=1 QRX_MEM_MB=${QRX_MEM_MB:-2048}
export QRX_PRE='Assign FONTS: SYS:ThunderRaven/Fonts\nStack 2000000\nSet TMPDIR /T\nSet HOME /T\nSet MOZ_FORCE_DISABLE_E10S 1\n'"${QRX_EXTRA_PRE:-}"
export QRX_CMD="SYS:ThunderRaven/ThunderRaven"
export QRX_ARGS="--headless --profile /T/profile"
bash "$HERE/../../rust/tests/run-guest.sh" /dev/null "$SECS"
