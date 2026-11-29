#!/bin/bash
# Regenerates tools/pawhub/patches/desktop/*.patch from the unchanged source (upstream/pawhub) by
# the edits below. The patch files are what the build applies; this script documents how they came
# to be and makes them again for a new version of GitHub Desktop.
#   make-patches.sh WORKDIR
set -euo pipefail
. "$(dirname "$0")/../env.sh"
W=${1:?work dir}
rm -rf "$W"; mkdir -p "$W"
xz -dc "$PAWHUB_REPO/upstream/pawhub/desktop-$DESKTOP_VERSION.tar.xz" | tar -x -C "$W"
cp -a "$W/desktop-$DESKTOP_VERSION" "$W/a"; mv "$W/desktop-$DESKTOP_VERSION" "$W/b"
P=$PAWHUB_HERE/patches/desktop; mkdir -p "$P"; rm -f "$P"/*.patch
mk() { (cd "$W" && diff -ruN a b > "$P/$1.patch" || true); rm -rf "$W/a"; cp -a "$W/b" "$W/a"; echo "$P/$1.patch: $(grep -c '^+++' "$P/$1.patch") files"; }
S=$W/b/app/src

# 0001: the product name PawHub (window title, the name in the UI's own words), the PawHub
# define, and the product name of the package; GitHub's terms, the Copilot texts (a GitHub
# product) and GitHub's own names in links and accounts stay as they are
python3 - "$W/b" <<'EOP'
import json, sys, pathlib, re
b = pathlib.Path(sys.argv[1])
pj = b / 'app/package.json'
d = json.loads(pj.read_text())
d['productName'] = 'PawHub'
pj.write_text(json.dumps(d, indent=2) + '\n')
(b / 'app/static/index.html').write_text((b / 'app/static/index.html').read_text().replace('<title>GitHub Desktop</title>', '<title>PawHub</title>'))
skip = {'terms-and-conditions.tsx', 'copilot.tsx', 'copilot-disclaimer.tsx', 'acknowledgements.tsx'}
for f in (b / 'app/src/ui').rglob('*.tsx'):
    if f.name in skip: continue
    t = f.read_text()
    n = re.sub(r'(?<![\w-])GitHub Desktop(?![\w-])', 'PawHub', t)
    if n != t: f.write_text(n)
ack = b / 'app/src/ui/acknowledgements/acknowledgements.tsx'
t = ack.read_text()
t = t.replace('<LinkButton uri={WebsiteURL}>GitHub Desktop</LinkButton> is an open', 'PawHub is based on <LinkButton uri={WebsiteURL}>GitHub Desktop</LinkButton>, an open')
t = t.replace('<p>GitHub Desktop also distributes these libraries:</p>', '<p>PawHub also distributes these libraries:</p>')
ack.write_text(t)
g = b / 'app/src/lib/globals.d.ts'
g.write_text(g.read_text() + '\n/** PawHub: the build for QRX OS One (ThunderCat and pawhub-server instead of Electron) */\ndeclare const __PAWHUB__: boolean\n')
EOP
mk 0001-pawhub-product-name

# 0002: the in-window menu bar and title bar on PawHub (Linux has Electron's native menu, PawHub none)
python3 - "$S/ui/app.tsx" <<'EOP'
import sys
p = sys.argv[1]; t = open(p).read()
a = "    // We only render the app menu bar on Windows\n    if (!__WIN32__) {"
assert a in t; t = t.replace(a, "    // We only render the app menu bar on Windows (and in PawHub, which has no native menu)\n    if (!__WIN32__ && !__PAWHUB__) {")
a = "    if (__LINUX__) {\n      return null\n    }"
assert a in t; t = t.replace(a, "    if (__LINUX__ && !__PAWHUB__) {\n      return null\n    }", 1)
open(p, 'w').write(t)
EOP
# the title bar's look is Windows only: a mixin that also applies with <body class="pawhub">
python3 - "$W/b/app/styles" <<'EOP'
import sys, pathlib
d = pathlib.Path(sys.argv[1])
m = d / 'mixins/_platform.scss'
m.write_text(m.read_text() + "\n// PawHub draws the Windows title bar with its menu (no native menu in a browser)\n@mixin win32-or-pawhub {\n  body.platform-win32 &,\n  body.pawhub & {\n    @content;\n  }\n}\n")
t = d / 'ui/window/_title-bar.scss'
x = t.read_text(); assert x.count('@include win32 {') == 2
t.write_text(x.replace('@include win32 {', '@include win32-or-pawhub {'))
EOP
mk 0002-pawhub-menu-bar

# 0003: sign-in with a token: PawHub's sign-in dialog (shims/pawhub-ui.js) passes the token as the
# OAuth code "pawhub-token:<token>", which needs no exchange with GitHub's token endpoint
python3 - "$S/lib/oauth-token.ts" <<'EOP'
import sys
p = sys.argv[1]; t = open(p).read()
a = "  code: string\n): Promise<IOAuthToken> {\n  return requestOAuthToken(htmlEndpoint, { code }, false)"
assert a in t
t = t.replace(a, "  code: string\n): Promise<IOAuthToken> {\n  if (__PAWHUB__ && code.startsWith('pawhub-token:')) {\n    return { accessToken: code.substring('pawhub-token:'.length) }\n  }\n  return requestOAuthToken(htmlEndpoint, { code }, false)")
open(p, 'w').write(t)
EOP
mk 0003-pawhub-token-sign-in

# 0004: nothing leaves the machine on its own (usage statistics, error reporting opt-in ping: PawHub
# is not GitHub's product), and no search for Linux editors and terminals that QRX OS One does not
# have (about 60 file checks at every start, each a trip to the server on the emulated core)
python3 - "$S" <<'EOP'
import sys, pathlib
s = pathlib.Path(sys.argv[1])
def edit(rel, a, b):
    p = s / rel; t = p.read_text(); assert a in t, (rel, a); p.write_text(t.replace(a, b, 1))
edit('lib/stats/stats-store.ts', "const defaultPostImplementation = (body: StatsPayload) => {\n",
     "const defaultPostImplementation = (body: StatsPayload) => {\n  if (__PAWHUB__) {\n    return Promise.resolve(new Response(null, { status: 204 }))\n  }\n")
edit('lib/stats/stats-store.ts', "  private async sendOptInStatusPing(\n", "  private async sendOptInStatusPing(\n")
t = (s / 'lib/stats/stats-store.ts').read_text()
i = t.index('  private async sendOptInStatusPing(')
j = t.index('{', t.index(')', i)) + 1
t = t[:j] + '\n    if (__PAWHUB__) {\n      return\n    }' + t[j:]
(s / 'lib/stats/stats-store.ts').write_text(t)
edit('lib/editors/linux.ts', "  const results: Array<IFoundEditor<string>> = []\n",
     "  const results: Array<IFoundEditor<string>> = []\n  if (__PAWHUB__) {\n    return results\n  }\n")
edit('lib/shells/linux.ts', "export async function getAvailableShells(): Promise<\n  ReadonlyArray<FoundShell<Shell>>\n> {\n",
     "export async function getAvailableShells(): Promise<\n  ReadonlyArray<FoundShell<Shell>>\n> {\n  if (__PAWHUB__) {\n    return []\n  }\n")
EOP
mk 0004-pawhub-no-phone-home-no-linux-programs
rm -rf "$W"
