/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// QRX: ThunderRaven for AROS. No start page from thunderbird.net (it would greet the user as
// Thunderbird), no updates through Mozilla's servers: new versions come from the QRX App Store.
pref("mailnews.start_page.url", "about:blank");
pref("mailnews.start_page.override_url", "");
pref("mailnews.start_page.enabled", false);
pref("app.update.url.manual", "https://qrx.rocks/");
pref("app.update.url.details", "https://qrx.rocks/");
pref("app.vendorURL", "https://qrx.rocks/");
pref("app.update.interval", 86400);
pref("app.update.promptWaitTime", 86400);
pref("app.update.checkInstallTime.days", 63);
pref("app.update.badgeWaitTime", 0);
