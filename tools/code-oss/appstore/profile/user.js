// ThunderCat settings for Code - OSS on QRX OS One 64 (copied into SYS:Home/QRXCode on every start)
// One process: AROS cannot start Gecko's content processes.
user_pref("extensions.webextensions.remote", false);
user_pref("toolkit.asyncshutdown.crash_timeout", 86400000);
// Start-up: the JavaScript bytecode cache. The editor is 25 MB of JavaScript; parsing it again on
// every start is the largest cost on the emulated core. With the cache Gecko stores the compiled
// bytecode with the HTTP cache (qrxcode-server sends the files as immutable) and loads that.
user_pref("dom.script_loader.bytecode_cache.enabled", true);
user_pref("dom.script_loader.bytecode_cache.strategy", -1);
user_pref("browser.cache.disk.enable", true);
user_pref("browser.cache.disk.capacity", 524288);
user_pref("browser.cache.disk.smart_size.enabled", false);
user_pref("browser.cache.memory.capacity", 65536);
// no work the editor does not need
user_pref("browser.startup.page", 0);
user_pref("browser.startup.homepage_override.mstone", "ignore");
user_pref("browser.shell.checkDefaultBrowser", false);
user_pref("browser.sessionstore.resume_from_crash", false);
user_pref("browser.sessionstore.interval", 600000);
user_pref("browser.aboutwelcome.enabled", false);
user_pref("datareporting.healthreport.uploadEnabled", false);
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("toolkit.telemetry.enabled", false);
user_pref("app.update.enabled", false);
user_pref("app.normandy.enabled", false);
user_pref("extensions.update.enabled", false);
user_pref("browser.safebrowsing.malware.enabled", false);
user_pref("browser.safebrowsing.phishing.enabled", false);
user_pref("network.prefetch-next", false);
user_pref("network.dns.disablePrefetch", true);
user_pref("network.http.speculative-parallel-limit", 0);
user_pref("general.smoothScroll", false);
user_pref("ui.prefersReducedMotion", 1);
user_pref("layout.css.prefers-reduced-motion.enabled", true);
// the editor's long polls and parallel loads on the one server
user_pref("network.http.max-persistent-connections-per-server", 10);
// keys the editor wants for itself (Ctrl+W, Ctrl+N, ... reach the page; Alt does not open the menu)
user_pref("permissions.default.shortcuts", 2);
user_pref("ui.key.menuAccessKeyFocuses", false);
// the window without tab and address bar
user_pref("toolkit.legacyUserProfileCustomizations.stylesheets", true);
user_pref("browser.tabs.warnOnClose", false);
// Firefox's background services: they look for the network (remote settings, experiments, add-on
// and blocklist updates, new tab feeds, captive portal and connectivity checks) and cost the
// emulated core time while the editor starts; the editor needs none of them
user_pref("browser.newtabpage.enabled", false);
user_pref("browser.newtabpage.activity-stream.feeds.topsites", false);
user_pref("browser.newtabpage.activity-stream.feeds.system.topstories", false);
user_pref("browser.newtabpage.activity-stream.feeds.section.topstories", false);
user_pref("browser.newtabpage.activity-stream.telemetry", false);
user_pref("browser.ping-centre.telemetry", false);
user_pref("messaging-system.rsexperimentloader.enabled", false);
user_pref("nimbus.rollouts.enabled", false);
user_pref("services.settings.poll_interval", 2147483647);
user_pref("extensions.systemAddon.update.enabled", false);
user_pref("extensions.getAddons.cache.enabled", false);
user_pref("extensions.blocklist.enabled", false);
user_pref("security.remote_settings.crlite_filters.enabled", false);
user_pref("security.remote_settings.intermediates.enabled", false);
user_pref("browser.search.update", false);
user_pref("browser.region.update.enabled", false);
user_pref("browser.urlbar.quicksuggest.enabled", false);
user_pref("network.captive-portal-service.enabled", false);
user_pref("network.connectivity-service.enabled", false);
user_pref("captivedetect.canonicalURL", "");
// no "unresponsive script" dialog: evaluating the 25 MB workbench takes minutes on the emulated
// core, and the dialog would stop it
user_pref("dom.max_script_run_time", 0);
user_pref("dom.max_chrome_script_run_time", 0);
user_pref("dom.max_ext_content_script_run_time", 0);
