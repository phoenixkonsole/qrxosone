# PawHub: upstream sources (unchanged)

The sources PawHub (`tools/pawhub`) is built from, exactly as published; `SHA256SUMS` checks them and
`tools/pawhub/build-deps.sh` / `build-web.sh` check them before unpacking. The changes for QRX OS One 64
are kept separately in `tools/pawhub/patches/`.

| File | Content |
| --- | --- |
| `desktop-3.7.1.tar.xz` | GitHub Desktop, tag `release-3.7.1` of https://github.com/desktop/desktop (commit `534cde998b8afb4f3b829e1ec6d6dbb27f360f4e`, 26.11.2026, the newest release), with its submodules `gemoji` (`50865e8`), `app/static/common/gitignore` (`81ceb66`), `app/static/common/choosealicense.com` (`aed28f9`; its nested `license-list-XML` is not used and not included). MIT; GitHub's logos are excluded from the licence (and not used by PawHub). |
| `libgit2-1.9.7.tar.xz` | libgit2, tag `v1.9.7` of https://github.com/libgit2/libgit2 (commit `49e408b3208bc3093757a1c2db938d3590f3f412`, newest stable release; 2.0.0 is a release candidate). GPLv2 with linking exception. |
| `mbedtls-3.6.8.tar.xz` | Mbed TLS, tag `v3.6.8` of https://github.com/Mbed-TLS/mbedtls (commit `82e69999f91126589a28b70dd75b69fbcabe2711`, newest 3.6 LTS; libgit2 1.9 supports the 3.x API) with its submodule `framework` (`ced3149`). Apache-2.0. |

The archives are made from the git checkouts (`git ls-files --recurse-submodules`, sorted, owner 0, mtime of
the commit, `xz -9`). GitHub's own tag archives would not contain the submodules. To check the content:

```sh
git clone --recurse-submodules --branch release-3.7.1 https://github.com/desktop/desktop
tar xJf desktop-3.7.1.tar.xz && diff -r desktop-3.7.1 desktop --exclude=.git
```

The npm packages of GitHub Desktop's web build are not stored here: `package-lock.json` (root and `app/`)
pins each one with its integrity hash, `build-web.sh` installs them with `npm ci --ignore-scripts`.
