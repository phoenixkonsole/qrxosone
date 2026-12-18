#!/usr/bin/env python3
"""Packs ThunderRaven of an obj-mail dist/bin for QRX OS One 64 (AROS), like a shipped Thunderbird:
everything but the program goes into one omni.ja (Thunderbird has no separate application
directory such as Firefox's browser/). AROS's FFS allows file names of 30 characters only, and the
unpacked tree has hundreds longer. Next to omni.ja: the thunderraven program (libxul linked in),
application.ini, platform.ini. The AROS preferences go into omni.ja as
defaults/preferences/qrx-aros.js: ThunderCat's (one process, AROS fonts, JIT tiers, no telemetry)
and ThunderRaven's for speed on the 68100EC64.
usage: package-mail.py <obj-mail/dist/bin> <output dir>"""
import os
import shutil
import sys
import zipfile
import json
import time

src, out = sys.argv[1], sys.argv[2]
PROGRAM = "thunderraven"
SKIP_TOP = {PROGRAM, PROGRAM + "-bin", "plugin-container", "xpcshell", "pingsender", "nsinstall",
            "certutil", "pk12util", "rnp", "rnpkeys", "application.ini", "platform.ini",
            "dependentlibs.list", "dependentlibs.list.gtest", ".mkdir.done"}

AROS_PREFS = """// QRX OS One 64 (AROS): Gecko in one process (no fork, no shared memory handed to children), as
// ThunderCat (tools/armithlon/spidermonkey/package-browser.py)
pref("browser.tabs.remote.autostart", false);
pref("fission.autostart", false);
pref("dom.ipc.processCount", 1);
pref("network.process.enabled", false);
pref("media.rdd-process.enabled", false);
pref("layers.gpu-process.enabled", false);
pref("gfx.webrender.fallback.software-requires-gpu-process", false);
pref("browser.opaqueResponseBlocking.javascriptValidator", false);
pref("media.utility-process.enabled", false);
pref("dom.ipc.processPrelaunch.enabled", false);
pref("extensions.webextensions.remote", false);
pref("telemetry.fog.test.localhost_port", -1);
pref("toolkit.asyncshutdown.crash_timeout", 86400000);
// the JIT (docs/armithlon/m68k64-jit.md): Baseline Interpreter and Baseline JIT; no Ion yet, and
// SpiderMonkey has no WebAssembly on big endian
pref("javascript.options.ion", false);
pref("javascript.options.wasm", false);
pref("datareporting.policy.dataSubmissionEnabled", false);
pref("datareporting.healthreport.uploadEnabled", false);
pref("toolkit.telemetry.enabled", false);
pref("app.update.enabled", false);
pref("app.update.auto", false);
pref("extensions.update.enabled", false);
pref("toolkit.startup.max_resumed_crashes", -1);
pref("font.name.sans-serif.x-western", "Bitstream Vera Sans");
pref("font.name.serif.x-western", "Bitstream Vera Serif");
pref("font.name.monospace.x-western", "Bitstream Vera Sans Mono");
pref("font.default.x-western", "sans-serif");

// ThunderRaven: speed on the 68100EC64. Each of these trades a feature that costs CPU or disk in the
// background for a faster, quieter client; all can be turned back on in the Config Editor.
// Global search index (Gloda): indexes every message in the background, the heaviest background job
// of Thunderbird. Quick filter and folder search work without it.
pref("mailnews.database.global.indexer.enabled", false);
// no animations (folder pane, tabs, notifications)
pref("ui.prefersReducedMotion", 1);
pref("toolkit.cosmeticAnimations.enabled", false);
// offline copies of IMAP folders are downloaded only when the user asks (folder properties)
pref("mail.server.default.autosync_offline_stores", false);
// no start page, no in-app notifications (both from thunderbird.net)
pref("mailnews.start_page.enabled", false);
pref("mail.inappnotifications.enabled", false);
pref("mail.rights.override", true);
pref("mail.shell.checkDefaultClient", false);
// chat: OTR needs libotr through js-ctypes, which this build does not have
pref("chat.otr.enable", false);
// Thunderbird Pro (Thundermail) is not in this build: the account hub does not offer it
pref("mail.accounthub.thundermail.enabled", false);
"""


def add_tree(z, root, skip):
    n = 0
    for dirpath, dirnames, filenames in os.walk(root, followlinks=True):
        rel = os.path.relpath(dirpath, root)
        if rel == ".":
            dirnames[:] = sorted(d for d in dirnames if d not in skip and not d.startswith("gmp-"))
            filenames = [f for f in filenames if f not in skip]
        else:
            dirnames.sort()
        if os.path.basename(dirpath) == "builtin-addons":
            # Thunderbird Pro (Thundermail, Send): Mozilla's service, not on QRX. On AROS its
            # background page never finishes starting, and quitting waited for it forever.
            dirnames[:] = [d for d in dirnames if d != "thundermail"]
        for f in sorted(filenames):
            if f.endswith((".so", ".so.deps")):
                continue
            full = os.path.join(dirpath, f)
            arc = f if rel == "." else os.path.normpath(os.path.join(rel, f))
            if arc == "chrome/browser/content/built_in_addons.json":
                data = json.load(open(full))
                data["builtins"] = [b for b in data.get("builtins", [])
                                    if b.get("addon_id") != "tbpro-system-add-on@thunderbird.net"]
                zi = zipfile.ZipInfo(arc, date_time=time.localtime(os.stat(full).st_mtime)[:6])
                zi.compress_type = zipfile.ZIP_DEFLATED
                z.writestr(zi, json.dumps(data))
                n += 1
                continue
            z.write(os.path.realpath(full), arc)
            n += 1
    return n


os.makedirs(out, exist_ok=True)
with zipfile.ZipFile(os.path.join(out, "omni.ja"), "w", zipfile.ZIP_DEFLATED) as z:
    n = add_tree(z, src, SKIP_TOP)
    # a fixed date: the same omni.ja on every run (package-appstore.sh is reproducible)
    zi = zipfile.ZipInfo("defaults/preferences/qrx-aros.js", date_time=(2026, 1, 1, 0, 0, 0))
    zi.compress_type = zipfile.ZIP_DEFLATED
    z.writestr(zi, AROS_PREFS)
for f in ("application.ini", "platform.ini"):
    if os.path.exists(os.path.join(src, f)):
        shutil.copy(os.path.join(src, f), out)
shutil.copy(os.path.join(src, PROGRAM), out)
print(f"omni.ja: {n} files + qrx-aros.js")
