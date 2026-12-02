#!/bin/bash
# Screenshots of ThunderRaven on the QRX desktop: QRX OS One 64 on the EC64 machine (qrx_ec64_run,
# no host window, 2 cores, 2 GB), booted from a host directory, with QRXDesktop and its wallpaper,
# ThunderRaven installed in APPS:thunderraven from its App Store archive and started with its Start
# script. A demo profile in SYS:Home/ThunderRaven has a local Inbox with a few messages; a test-only
# autoconfig file shows it, opens a message to write and then the About dialog, one after the other.
#   run-desktop.sh ARCHIVE SECONDS OUT-PREFIX
# writes OUT-PREFIX-<T>.ppm every QRX_EVERY seconds (30) and OUT-PREFIX.log (the console).
# QRX_EXTRA_C: m68k64 programs for C: (QRXDesktop, QRXDesktopPrefs, EC64Input, OpenWB; build-desktop.py
# with QRX_CC64, ../../ec64input), QRX_ASSETS: output of ../../desktop/gen-assets.py (Wallpapers, Icons).
# QRX_VIEW: screen size (1280x900). QRX_COMPOSE_AFTER, QRX_ABOUT_AFTER: seconds after the mail window
# (90, 420), QRX_WIN_SIZE: the mail window (1110, 800). QRX_MEASURE=1: no demo, ThunderRaven ends
# QRX_QUIT_AFTER (30) seconds after its mail window; QRX_STARTS: how often it is started (1);
# QRX_PROFILE: the engine's profile file (with ThunderRaven's load base in the log). QRX_EC64_RUN: qrx_ec64_run, QRX_AROS64: the AROS 64 tree (native-m68k64).
set -u
ARCHIVE=$1; SECS=$2; OUT=$3
B=${QRX_AROS64:-/opt/qrx-os-one/aros64/build-qrx/bin/native-m68k64}; A=$B/AROS; CORE=$B/gen/rom/boot/core.elf
RUN=${QRX_EC64_RUN:-/opt/qrx-os-one/armx86/build/qrx_ec64_run}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; trap 'exit 143' TERM INT; SYS=$W/sys
mkdir -p $SYS/C $SYS/Libs $SYS/S $SYS/T $SYS/L $SYS/Devs $SYS/Storage/DOSDrivers $SYS/Apps $SYS/Home/ThunderRaven
echo m68k64 > $SYS/AROS.boot
cp $A/C/* $SYS/C/
for l in crt stdlib m locale iffparse uuid z1 gadtools workbench diskfont asl coolimages; do
  [ -f $A/Libs/$l.library ] && cp $A/Libs/$l.library $SYS/Libs/
done
cp $A/L/qrxpipe-handler $SYS/L/
# PIPE: not in DEVS:DOSDrivers, which the boot mounts before L: is assigned (a "Mount Failure"
# requester on the desktop); the Startup-Sequence mounts it
printf 'Handler = L:qrxpipe-handler\nStackSize = 16384\nPriority = 5\nGlobVec = -1\n' > $SYS/Storage/DOSDrivers/PIPE
[ -n "${QRX_EXTRA_C:-}" ] && cp "$QRX_EXTRA_C"/* $SYS/C/
if [ -n "${QRX_ASSETS:-}" ]; then
  mkdir -p $SYS/QRX/Wallpapers $SYS/QRX/Icons
  cp "$QRX_ASSETS"/Wallpapers/*.qrxwp $SYS/QRX/Wallpapers/
  cp -R "$QRX_ASSETS"/Icons/. $SYS/QRX/Icons/ && rm -f $SYS/QRX/Icons/sheet.png
fi
tar -xJf "$ARCHIVE" -C $SYS/Apps
T=$SYS/Apps/thunderraven
# test only: an autoconfig file next to the program (read from defaults/pref besides omni.ja)
mkdir -p $T/defaults/pref
printf 'pref("general.config.filename", "mozilla.cfg");\npref("general.config.obscure_value", 0);\npref("general.config.sandbox_enabled", false);\n' > $T/defaults/pref/qrx-demo.js
cat > $T/mozilla.cfg <<EOC
// QRX desktop screenshots of ThunderRaven (tools/armithlon/thunderraven/tests/run-desktop.sh)
var qrxTimers = [];
function qrxLater(s, f) {
  let t = Cc["@mozilla.org/timer;1"].createInstance(Ci.nsITimer);
  t.initWithCallback(() => { try { f(); } catch (e) { dump("QRXDEMO error: " + e + "\\n"); } }, s * 1000,
                     Ci.nsITimer.TYPE_ONE_SHOT);
  qrxTimers.push(t);
}
Services.obs.addObserver(function (win) {
  let since = Math.round((Date.now() - Services.startup.getStartupInfo().process) / 1000);
  dump("QRXDEMO mail window " + since + " s after the process started\\n");
  if (${QRX_MEASURE:-0}) {
    // measuring the start (QRX_MEASURE=1): no demo, end ThunderRaven after a while
    qrxLater(${QRX_QUIT_AFTER:-30}, () => {
      dump("QRXDEMO quit\\n");
      Services.startup.quit(Ci.nsIAppStartup.eForceQuit);
    });
    return;
  }
  const { MailServices } = ChromeUtils.importESModule("resource:///modules/MailServices.sys.mjs");
  // the demo account's Inbox (Mail/mail.qrx.rocks/Inbox)
  let server = MailServices.accounts.defaultAccount.incomingServer;
  let inbox = server.rootFolder.getChildNamed("Inbox");
  win.moveTo(40, 30);
  win.resizeTo(${QRX_WIN_SIZE:-1110, 800});
  let about3Pane = win.gTabmail.currentAbout3Pane;
  about3Pane.displayFolder(inbox.URI);
  // the first message, once the list is there
  let tries = 0;
  let pick = () => {
    try {
      // the window may have restored another folder (the account's start page) in the meantime
      if (about3Pane.gFolder?.URI != inbox.URI) about3Pane.displayFolder(inbox.URI);
      about3Pane.threadTree.selectedIndex = 0;
      dump("QRXDEMO message shown\\n");
    } catch (e) {
      if (++tries < 40) qrxLater(5, pick); else dump("QRXDEMO error: " + e + "\\n");
    }
  };
  qrxLater(10, pick);
  qrxLater(30, () => {
    let tb = win.document.querySelector("unified-toolbar");
    dump("QRXDEMO toolbar: " + (tb ? "items " + tb.querySelectorAll("li, button").length +
         ", html " + tb.innerHTML.length : "none") + ", tabs " + win.gTabmail.tabInfo.length +
         ", spaces toolbar loaded " + win.gSpacesToolbar.isLoaded + "\\n");
  });
  qrxLater(${QRX_COMPOSE_AFTER:-90}, () => {
    let p = Cc["@mozilla.org/messengercompose/composeparams;1"].createInstance(Ci.nsIMsgComposeParams);
    let f = Cc["@mozilla.org/messengercompose/composefields;1"].createInstance(Ci.nsIMsgCompFields);
    f.to = "QRX Community <community@qrx.rocks>";
    f.subject = "Hallo aus ThunderRaven auf QRX OS One 64";
    f.body = "Hallo zusammen,\\n\\ndiese Nachricht schreibe ich mit ThunderRaven for AROS, nativ auf dem 68100EC64.\\n\\nViele Grüße\\n";
    p.type = Ci.nsIMsgCompType.New;
    p.format = Ci.nsIMsgCompFormat.PlainText;
    p.composeFields = f;
    MailServices.compose.OpenComposeWindowWithParams(null, p);
    dump("QRXDEMO compose\\n");
  });
  qrxLater(${QRX_ABOUT_AFTER:-420}, () => {
    for (let w of Services.wm.getEnumerator("msgcompose")) w.close();
    win.openAboutDialog();
    dump("QRXDEMO about\\n");
  });
}, "mail-startup-done");
EOC
# the demo profile: no account wizard, a local Inbox
cat > $SYS/Home/ThunderRaven/user.js <<'EOP'
user_pref("mail.provider.suppress_dialog_on_startup", true);
user_pref("mail.accounthub.enabled", false);
user_pref("mailnews.start_page.enabled", false);
user_pref("toolkit.asyncshutdown.crash_timeout", 86400000);
user_pref("extensions.webextensions.remote", false);
// a demo POP3 account (no mail check at startup, nothing goes over the network) with an identity,
// so that a message can be written; its Inbox holds the demo messages. And Local Folders.
user_pref("mail.accountmanager.accounts", "account2,account1");
user_pref("mail.accountmanager.defaultaccount", "account2");
user_pref("mail.accountmanager.localfoldersserver", "server1");
user_pref("mail.account.account1.server", "server1");
user_pref("mail.server.server1.type", "none");
user_pref("mail.server.server1.hostname", "Local Folders");
user_pref("mail.server.server1.name", "Local Folders");
user_pref("mail.server.server1.userName", "nobody");
user_pref("mail.server.server1.directory-rel", "[ProfD]Mail/Local Folders");
user_pref("mail.account.account2.server", "server2");
user_pref("mail.account.account2.identities", "id1");
user_pref("mail.identity.id1.fullName", "Du");
user_pref("mail.identity.id1.useremail", "du@qrx.rocks");
user_pref("mail.identity.id1.valid", true);
user_pref("mail.server.server2.type", "pop3");
user_pref("mail.server.server2.hostname", "mail.qrx.rocks");
user_pref("mail.server.server2.userName", "du");
user_pref("mail.server.server2.name", "du@qrx.rocks");
user_pref("mail.server.server2.login_at_startup", false);
user_pref("mail.server.server2.check_new_mail", false);
user_pref("mail.server.server2.directory-rel", "[ProfD]Mail/mail.qrx.rocks");
EOP
# QRX_DEMO_PREFS: more lines for the demo profile's user.js
[ -n "${QRX_DEMO_PREFS:-}" ] && printf '%b\n' "$QRX_DEMO_PREFS" >> $SYS/Home/ThunderRaven/user.js
MB="$SYS/Home/ThunderRaven/Mail/mail.qrx.rocks"; mkdir -p "$MB" "$SYS/Home/ThunderRaven/Mail/Local Folders"
python3 -I - "$MB/Inbox" <<'EOPY'
import sys
msgs = [
 ("QRX Team <team@qrx.rocks>", "Willkommen bei ThunderRaven for AROS", "Sat, 28 Nov 2026 18:04:00 +0100",
  "Hallo!\n\nThunderRaven ist der Mail-Client für QRX OS One 64: Thunderbird 153.8 als natives\nProgramm auf dem 68100EC64, mit Intuition-Fenstern und zwei Kernen.\n\nIMAP, POP3 und SMTP mit TLS, Adressbuch, Kalender und Feeds sind dabei.\nKonten richtest du über Konten-Einstellungen ein.\n\nViel Spaß!\nDas QRX-Team\n"),
 ("ARES Computer <news@qrx.rocks>", "QRX OS One 64: Neuigkeiten aus dem App Store", "Sat, 28 Nov 2026 12:30:00 +0100",
  "Neu im QRX App Store: ThunderCat (Web), ThunderRaven (Mail), VLC, GIMP und Blender.\nInstallieren mit einem Klick, jede App mit SHA-256 geprüft.\n"),
 ("Aura <aura@qrx.rocks>", "Dein Assistent auf dem Desktop", "Fri, 27 Nov 2026 21:15:00 +0100",
  "Aura sitzt unten rechts auf dem Desktop und beantwortet Fragen, ganz lokal.\n"),
 ("QRX Community <community@qrx.rocks>", "Re: 68100EC64 - zwei Kerne, ein Ziel", "Fri, 27 Nov 2026 09:42:00 +0100",
  "Danke für die Messungen! Die Zahlen mit beiden Kernen sehen gut aus.\n"),
]
with open(sys.argv[1], "w", encoding="utf-8") as f:
    for i, (frm, subj, date, body) in enumerate(msgs):
        f.write("From - %s\n" % date)
        f.write("From: %s\nTo: Du <du@qrx.rocks>\nSubject: %s\nDate: %s\nMessage-ID: <demo%d@qrx.rocks>\n"
                "MIME-Version: 1.0\nContent-Type: text/plain; charset=utf-8\n\n%s\n" % (frm, subj, date, i, body))
EOPY
cat > $SYS/S/Startup-Sequence <<'SEQ'
SetClock LOAD
Assign >NIL: L: SYS:L
Assign >NIL: DEVS: SYS:Devs
Assign >NIL: T: SYS:T
Mount >NIL: SYS:Storage/DOSDrivers/PIPE
Assign >NIL: APPS: SYS:Apps
Assign >NIL: QRX: SYS:
If EXISTS C:EC64Input
  Run >NIL: C:EC64Input
EndIf
If EXISTS C:OpenWB
  C:OpenWB
EndIf
If EXISTS C:QRXDesktop
  Run >NIL: C:QRXDesktop
EndIf
Wait 5
SEQ
# QRX_PROFILE: the engine's profile (tools/armithlon/ec64prof.py); ThunderRaven prints its load base
[ -n "${QRX_PROFILE:-}" ] && echo "Set QRX_PROFILE_ANCHOR 1" >> $SYS/S/Startup-Sequence
# QRX_STARTS: ThunderRaven started this many times one after the other, on the same profile (with
# QRX_MEASURE=1, which ends it: the first start and the next ones, with their startup cache)
for ((i = 0; i < ${QRX_STARTS:-1}; i++)); do echo "Execute APPS:thunderraven/Start" >> $SYS/S/Startup-Sequence; done
set --
for m in Libs/utility.library Libs/aros.library boot/native/Devs/battclock.resource boot/native/Devs/timer.device \
         boot/native/Libs/expansion.library Devs/bootloader.resource Libs/dos.library Devs/lddemon.resource \
         L/econsole-handler Devs/FileSystem.resource L/afs-handler L/qrxsys-handler Devs/qrxdisk.device \
         Devs/shell.resource Devs/shellcommands.resource Devs/dosboot.resource Libs/oop.library \
         Devs/Drivers/hiddclass.hidd Devs/Drivers/gfx.hidd Libs/graphics.library Libs/layers.library \
         Libs/keymap.library Devs/Drivers/inputclass.hidd Devs/Drivers/keyboard.hidd Devs/Drivers/mouse.hidd \
         Devs/input.device Devs/keyboard.device Devs/gameport.device Libs/intuition.library \
         Devs/console.device L/con-handler Libs/cybergraphics.library Devs/Drivers/ec64gfx.hidd; do
  set -- "$@" "$A/$m"
done
EVERY=${QRX_EVERY:-30}; CAPS=""
for ((t = EVERY; t < SECS; t += EVERY)); do CAPS="$CAPS${CAPS:+,}$t:$OUT-$(printf %04d $t).ppm"; done
"$RUN" --cores ${QRX_CORES:-2} --ram 2048 --hostfs $SYS --cmdline econsole-startup --seconds $SECS \
  --host-view ${QRX_VIEW:-1280x900} --capture-at "$CAPS" --capture "$OUT-end.ppm" \
  ${QRX_PROFILE:+--profile "$QRX_PROFILE"} "$CORE" "$@" > "$OUT.log" 2>&1
grep -E "QRXDEMO|Software Failure|JavaScript error" "$OUT.log" | head -20
