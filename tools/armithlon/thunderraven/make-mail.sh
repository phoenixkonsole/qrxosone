#!/bin/sh
# make in ThunderRaven's objdir (configure-mail.sh) with the toolchain environment.
# Without arguments: the whole build. Helper programs that are not shipped (pingsender, xpcshell,
# plugin-container, NSS's atob/btoa/cmsutil) do not link on AROS; their failure stops the top-level
# make after the compile tier, so the tiers after it (misc, libs, tools: chrome, localization,
# chrome.manifest, application.ini) run on their own afterwards. The exit status is that of those.
# With arguments: make -k with them (e.g. -C comm/mail/app).
. "$(cd "$(dirname "$0")" && pwd)/env.sh"
cd "$O/gecko/obj-mail"
J=-j"$(nproc)"
[ $# -gt 0 ] && exec make $J -k "$@"
make $J -k
echo "== the tiers after compile (misc, libs, tools)"
make $J -k recurse_misc && make $J -k recurse_libs && make $J -k recurse_tools
