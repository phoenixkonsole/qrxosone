#!/usr/bin/env bash
# Prepares the LibreOffice tree for QRX OS One 64 from the archives in upstream/libreoffice alone
# (no download):
#   1. joins the parts, checks everything against upstream/libreoffice/SHA256SUMS,
#   2. checks the source archive's signature with The Document Foundation's key (gpg),
#   3. unpacks the source and its German translations to $LO_SRC and applies patches/*.patch in name order,
#   4. puts the external archives LibreOffice builds into $LO_TARBALLS, with the Boost archive made
#      from Ubuntu's by make-boost-tarball.sh (download.lst names it with its SHA-256).
#   prepare.sh [-f]      -f: remove an existing $LO_SRC first
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
U="$QRX_REPO/upstream/libreoffice"
[ "${1:-}" = -f ] && rm -rf "$LO_SRC"
[ -e "$LO_SRC" ] && { echo "$LO_SRC exists (prepare.sh -f replaces it)"; exit 1; }
mkdir -p "$LO_WORK" "$LO_TARBALLS"
J="$LO_WORK/.join"; rm -rf "$J"; mkdir -p "$J/externals"; trap 'rm -rf "$J"' EXIT
cat "$U"/libreoffice_$LO_VERSION.orig.tar.xz.part* > "$J/libreoffice_$LO_VERSION.orig.tar.xz"
cat "$U"/externals/boost1.90_1.90.0.orig.tar.xz.part* > "$J/externals/boost1.90_1.90.0.orig.tar.xz"
for f in "$U"/*.asc "$U"/*.dsc "$U"/libreoffice-translations-de-*.tar.xz; do ln -s "$f" "$J/"; done
for f in "$U"/externals/*; do case $f in *.part[0-9]*) ;; *) ln -s "$f" "$J/externals/";; esac; done
(cd "$J" && sha256sum --quiet -c "$U/SHA256SUMS")
echo "checksums ok"
G=$(mktemp -d); export GNUPGHOME="$G"
gpg -q --import "$U/libreoffice-signing-key.asc" 2>/dev/null
gpg -q --verify "$U/libreoffice_$LO_VERSION.orig.tar.xz.asc" "$J/libreoffice_$LO_VERSION.orig.tar.xz" 2>&1 \
  | grep -q "Good signature" || { gpg --verify "$U/libreoffice_$LO_VERSION.orig.tar.xz.asc" "$J/libreoffice_$LO_VERSION.orig.tar.xz"; exit 1; }
rm -rf "$G"; echo "signature ok (LibreOffice Build Team, C2839ECAD9408FBE9531C3E9F434A1EFAFEEAEA3)"
tar -xJf "$J/libreoffice_$LO_VERSION.orig.tar.xz" -C "$LO_WORK"
# the German translations (translations/source/de, from make-translations-de.sh) for --with-lang=de,
# where `make` expects LibreOffice's translations archive (src/libreoffice-translations-<version>), linked
mkdir -p "$LO_SRC/src/libreoffice-translations-$LO_VERSION"
tar -xJf "$U/libreoffice-translations-de-$LO_VERSION.tar.xz" -C "$LO_SRC/src/libreoffice-translations-$LO_VERSION" \
  --strip-components=1
ln -sfn "src/libreoffice-translations-$LO_VERSION/translations" "$LO_SRC/translations"
for p in "$LO_TOOLS"/patches/*.patch; do echo "patch $(basename "$p")"; patch -d "$LO_SRC" -p1 -s < "$p"; done
for f in "$U"/externals/*; do
  case $f in *.part[0-9]*|*.dsc|*/boost1.90_*) ;; *) cp -p "$f" "$LO_TARBALLS/";; esac
done
"$LO_TOOLS/make-boost-tarball.sh" "$J/externals/boost1.90_1.90.0.orig.tar.xz" "$LO_TARBALLS" >/dev/null
want=$(sed -n 's/^BOOST_SHA256SUM := //p' "$LO_SRC/download.lst")
got=$(sha256sum "$LO_TARBALLS/boost_1_90_0.tar.xz" | cut -d' ' -f1)
[ "$want" = "$got" ] || { echo "boost_1_90_0.tar.xz: $got, download.lst wants $want"; exit 1; }
echo "ready: $LO_SRC, archives in $LO_TARBALLS; next: build-deps.sh, configure.sh, build.sh"
