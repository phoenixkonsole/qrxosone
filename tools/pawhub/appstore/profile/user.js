// ThunderCat settings for PawHub on QRX OS One 64 (copied into SYS:Home/PawHub/Browser on every start)
// One process: AROS cannot start Gecko's content processes.
user_pref("extensions.webextensions.remote", false);
user_pref("toolkit.asyncshutdown.crash_timeout", 86400000);
// Start-up: the JavaScript bytecode cache. PawHub is 4 MB of JavaScript; parsing it again on
// every start is the largest cost on the emulated core. With the cache Gecko stores the compiled
// bytecode with the HTTP cache (pawhub-server sends the files as immutable) and loads that.
user_pref("dom.script_loader.bytecode_cache.enabled", true);
user_pref("dom.script_loader.bytecode_cache.strategy", -1);
user_pref("browser.cache.disk.enable", true);
user_pref("browser.cache.disk.capacity", 524288);
user_pref("browser.cache.disk.smart_size.enabled", false);
user_pref("browser.cache.memory.capacity", 65536);
// no work PawHub does not need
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
// parallel git calls on the one server
user_pref("network.http.max-persistent-connections-per-server", 10);
// keys PawHub wants for itself (its menu accelerators) (Ctrl+W, Ctrl+N, ... reach the page; Alt does not open the menu)
user_pref("permissions.default.shortcuts", 2);
user_pref("ui.key.menuAccessKeyFocuses", false);
// the window without tab and address bar
user_pref("toolkit.legacyUserProfileCustomizations.stylesheets", true);
user_pref("browser.tabs.warnOnClose", false);
// PawHub's sign-in dialog and the clipboard: the page is a secure context (127.0.0.1)
user_pref("dom.events.asyncClipboard.clipboardItem", true);
// WebAssembly is not needed (ThunderCat has none on the 68100EC64; PawHub uses none)
user_pref("javascript.options.wasm", false);
// No helper processes: in the desktop system test Gecko aborted ("IPC I/O Parent", MOZ_CRASH in
// ipc_channel_posix.cc) about a minute after PawHub's page had loaded. AROS cannot start child
// processes; these features start one after a page has loaded (translations' language detection
// and the ML engine: the inference process) or for media (RDD, utility, GMP), network and GPU.
user_pref("browser.translations.enable", false);
user_pref("browser.translations.automaticallyPopup", false);
user_pref("browser.ml.enable", false);
user_pref("browser.ml.chat.enabled", false);
user_pref("browser.ml.linkPreview.enabled", false);
user_pref("browser.tabs.groups.smart.enabled", false);
user_pref("extensions.ml.enabled", false);
user_pref("media.rdd-process.enabled", false);
user_pref("media.utility-process.enabled", false);
user_pref("media.gmp-provider.enabled", false);
user_pref("media.gmp-manager.updateEnabled", false);
user_pref("media.gmp-gmpopenh264.enabled", false);
user_pref("media.eme.enabled", false);
user_pref("network.process.enabled", false);
user_pref("layers.gpu-process.enabled", false);
user_pref("dom.ipc.processPrelaunch.enabled", false);
// nothing PawHub needs from Mozilla's servers (region, experiments, add-on and remote settings)
user_pref("browser.region.update.enabled", false);
user_pref("browser.region.network.url", "");
user_pref("messaging-system.rsexperimentloader.enabled", false);
user_pref("extensions.systemAddon.update.enabled", false);
user_pref("browser.newtabpage.enabled", false);
user_pref("browser.newtabpage.activity-stream.feeds.topsites", false);
