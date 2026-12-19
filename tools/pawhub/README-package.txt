PawHub 1.0 for QRX OS One 64
============================

PawHub is the git client of GitHub Desktop 3.7.1 (https://github.com/desktop/desktop, MIT licence)
for QRX OS One 64 (64-bit AROS on the 68100EC64, SMP): changes and diffs, staging of single lines,
commits, history, branches, merge, rebase, cherry-pick, stash, tags, fetch, pull, push and clone,
pull requests and issues of GitHub. This port is not made, supported or endorsed by GitHub; it
contains no GitHub logo, no telemetry and no Copilot.

Needs: ThunderCat (the browser) from the App Store, in APPS:thundercat.

Start: "Start" in this folder, or from a shell:
    APPS:pawhub/Start Work:projects/hello
The folder is an AROS path; it is added to PawHub's repository list and opened.

How it works: GitHub Desktop is an Electron program (Chromium and Node.js), which QRX OS One does
not have. PawHub runs GitHub Desktop's own interface in ThunderCat, and pawhub-server (a native
program) does the rest on 127.0.0.1: git itself (libgit2, in the server: no git program, no
processes), files on all volumes and assigns (the window shows Work:src/x as /Work/src/x),
the credentials, https through mbedTLS. The access token changes on every start; other
programs on the machine cannot use the server without it.

Sign in to GitHub: File > Options > Accounts > Sign in. PawHub asks for a personal access token
(github.com > Settings > Developer settings > Personal access tokens; scopes repo, user,
workflow). The token is kept in SYS:Home/PawHub/credentials and used for the GitHub API and for
git over https. Other git hosts: PawHub asks for user name and password when a push or fetch
needs them.

Settings: the global git configuration is SYS:Home/PawHub/.gitconfig (File > Options > Git sets
name and e-mail). Files thrown away with "Discard changes" go to SYS:Home/PawHub/Trash.
The repository list and PawHub's own settings are kept in SYS:Home/PawHub/Storage (two JSON
files), not in the browser profile. pawhub-server ends a minute after PawHub's window was closed.

Not on QRX OS One: git hooks, git LFS, SSH remotes (https only), signed commits, opening a
repository in an external editor or shell, Copilot.

Fast on the emulated core: git runs natively (libgit2, C, -O3) in one process with a cache of
the opened repositories; pack files are read in 32 MB windows; the UI is minified JavaScript
whose bytecode ThunderCat keeps (SYS:Home/PawHub/Browser), so the second start is faster.

Licences: LICENSE-GitHub-Desktop.txt (MIT), COPYING-libgit2.txt (GPLv2 with linking exception),
LICENSE-mbedTLS.txt (Apache-2.0), cacert.pem (Mozilla CA certificates, MPL-2.0). Source, patches
and build scripts: tools/pawhub and upstream/pawhub of the QRX OS One repository.
"GitHub" and "GitHub Desktop" are trademarks of GitHub, Inc.; "Git" is a trademark of the
Software Freedom Conservancy. PawHub is not affiliated with either.
