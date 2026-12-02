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
// QRXTEST_TRACE=1 in the guest's environment: a tick every 20 s while the main thread's event loop
// runs (to find where a start stops; every notification: MOZ_LOG=ObserverService:4 with
// MOZ_LOG_FILE=/T/moz.log)
// qrxTrace: a line on the console and in T:trace.txt (a host file while the guest runs)
function qrxTrace(line) {
  dump("QRXTEST " + line + "\n");
  try {
    let f = Cc["@mozilla.org/file/local;1"].createInstance(Ci.nsIFile);
    f.initWithPath("/T/trace.txt");
    let o = Cc["@mozilla.org/network/file-output-stream;1"].createInstance(Ci.nsIFileOutputStream);
    o.init(f, 0x02 | 0x08 | 0x10, 0o644, 0);
    let t = Math.round((Date.now() - qrxT0) / 1000) + " s " + line + "\n";
    o.write(t, t.length);
    o.close();
  } catch (e) {}
}
var qrxT0 = Date.now();
try {
  if (Services.env.get("QRXTEST_TRACE")) {
    qrxTrace("trace on");
    // a chrome script that runs this long is reported (with a build that prints its stack then)
    defaultPref("dom.max_chrome_script_run_time", 20);
    let qrxTick = Cc["@mozilla.org/timer;1"].createInstance(Ci.nsITimer);
    qrxTick.initWithCallback(() => qrxTrace("tick"), 20000, Ci.nsITimer.TYPE_REPEATING_SLACK);
    globalThis.qrxTick = qrxTick;
  }
} catch (e) {
  dump("QRXTEST trace error: " + e + "\n");
}
// progress on the way to the mail window
for (let topic of ["profile-do-change", "profile-after-change", "final-ui-startup", "toplevel-window-ready",
                   "chrome-document-loaded", "mail-tabs-session-restored", "quit-application"]) {
  Services.obs.addObserver(function (subject) {
    let where = "";
    try { where = " " + (subject.documentURI || subject.document?.documentURI || ""); } catch (e) {}
    qrxTrace(topic + where);
  }, topic);
}
Services.obs.addObserver(function observe(subject) {
  try {
    dump("QRXTEST " + Math.round((Date.now() - qrxT0) / 1000) + " s: mail-startup-done: " + subject.document.title + "\n");
    dump("QRXTEST brand: " + Services.strings.createBundle(
      "chrome://branding/locale/brand.properties").GetStringFromName("brandFullName") + "\n");
    dump("QRXTEST app: " + Services.appinfo.vendor + " " + Services.appinfo.name + " " +
         Services.appinfo.version + " " + Services.appinfo.OS + " " + Services.appinfo.XPCOMABI + "\n");
    const { MailServices } = ChromeUtils.importESModule("resource:///modules/MailServices.sys.mjs");
    dump("QRXTEST accounts: " + MailServices.accounts.accounts.length + "\n");
    // NSS: the secret decoder ring encrypts saved passwords with the profile's key4.db
    let nss = "ok";
    try {
      Cc["@mozilla.org/security/sdr;1"].getService(Ci.nsISecretDecoderRing).encryptString("qrx");
    } catch (e) {
      nss = "failed: " + e;
    }
    let dbs = ["cert9.db", "key4.db"].filter(n => {
      let f = Services.dirsvc.get("ProfD", Ci.nsIFile);
      f.append(n);
      return f.exists();
    });
    dump("QRXTEST nss: " + nss + ", profile has " + (dbs.join(" ") || "no NSS databases") + "\n");
    // Thunderbird's own keyboard shortcuts (they have no set for AROS's platform "other")
    const { ShortcutsManager } = ChromeUtils.importESModule("resource:///modules/ShortcutsManager.sys.mjs");
    ShortcutsManager.getShortcutStrings("space-mail").then(
      r => dump("QRXTEST shortcut space-mail: " + JSON.stringify(r) + "\n"),
      e => dump("QRXTEST shortcut error: " + e + "\n"));
  } catch (e) {
    dump("QRXTEST error: " + e + "\n");
  }
  // the built-in root certificates (libxul's trust anchors module) for TLS to mail servers; they
  // load in the background, so ask every 2 s for up to a minute, then end ThunderRaven
  let tries = 0;
  let quit = Cc["@mozilla.org/timer;1"].createInstance(Ci.nsITimer);
  quit.initWithCallback(() => {
    let roots = 0;
    try {
      roots = Cc["@mozilla.org/security/x509certdb;1"].getService(Ci.nsIX509CertDB)
        .getCerts().filter(c => c.isBuiltInRoot).length;
    } catch (e) {}
    if (!roots && ++tries < 15) {
      return;
    }
    quit.cancel();
    let certdb = Cc["@mozilla.org/security/x509certdb;1"].getService(Ci.nsIX509CertDB);
    let certs = certdb.getCerts();
    let tlsCAs = certs.filter(c => certdb.isCertTrusted(c, Ci.nsIX509Cert.CA_CERT,
                                                        Ci.nsIX509CertDB.TRUSTED_SSL)).length;
    dump("QRXTEST certificates: " + certs.length + ", trusted for TLS: " + tlsCAs +
         ", marked built-in root: " + roots + "\n");
    dump("QRXTEST quit\n");
    Services.startup.quit(Ci.nsIAppStartup.eForceQuit);
  }, 2000, Ci.nsITimer.TYPE_REPEATING_SLACK);
  globalThis.qrxQuit = quit;
}, "mail-startup-done");
EOC
mkdir -p $T/profile
# QRXTEST_PROFILE: start from this profile directory (e.g. a first run's, kept with QRXTEST_KEEP_PROFILE):
# a second start, with its startup cache
[ -n "${QRXTEST_PROFILE:-}" ] && cp -R "$QRXTEST_PROFILE"/. $T/profile/
cat > $T/profile/user.js <<'EOP'
user_pref("browser.dom.window.dump.enabled", true);
user_pref("devtools.console.stdout.chrome", true);
user_pref("extensions.webextensions.remote", false);
user_pref("toolkit.asyncshutdown.crash_timeout", 86400000);
user_pref("extensions.logging.enabled", true);
user_pref("browser.policies.loglevel", "debug");
EOP
# QRXTEST_USER_PREFS: more lines for the profile's user.js (e.g. JIT prefs, which apply at the start of JS)
[ -n "${QRXTEST_USER_PREFS:-}" ] && printf '%b\n' "$QRXTEST_USER_PREFS" >> $T/profile/user.js
AROSSRC=${QRX_AROS_SRC:-/opt/qrx-os-one/aros64/src}
export QRX_TREES="$A:ThunderRaven $T/profile:T/profile"
export QRX_SYS_HOSTFS=1 QRX_MEM_MB=${QRX_MEM_MB:-2048}
export QRX_PRE='Assign FONTS: SYS:ThunderRaven/Fonts\nStack 2000000\nSet TMPDIR /T\nSet HOME /T\nSet MOZ_FORCE_DISABLE_E10S 1\n'"${QRX_EXTRA_PRE:-}"
export QRX_CMD="SYS:ThunderRaven/ThunderRaven"
export QRX_ARGS="--headless --profile /T/profile"
# QRXTEST_KEEP_PROFILE=<dir>: the profile as ThunderRaven left it, copied there at the end
[ -n "${QRXTEST_KEEP_PROFILE:-}" ] && export QRX_KEEP_SYS=$T/keep
bash "$HERE/../../rust/tests/run-guest.sh" /dev/null "$SECS"
if [ -n "${QRXTEST_KEEP_PROFILE:-}" ] && [ -d $T/keep/T/profile ]; then
  rm -rf "$QRXTEST_KEEP_PROFILE"; cp -R $T/keep/T/profile "$QRXTEST_KEEP_PROFILE"
fi
