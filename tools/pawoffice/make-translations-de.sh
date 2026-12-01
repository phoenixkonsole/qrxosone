#!/usr/bin/env bash
# Makes the German part of LibreOffice's translations from Ubuntu's unchanged
# libreoffice_26.8.3.1.orig-translations.tar.xz (240 MB, every language; SHA-256 in
# upstream/libreoffice/libreoffice_26.8.3.1-0ubuntu1.dsc, which this script checks).
# PawOffice builds the German user interface (--with-lang=de, autogen.input.aros64), which needs
# only translations/source/de; the result is reproducible and is kept in upstream/libreoffice.
#   make-translations-de.sh ORIG-TRANSLATIONS.tar.xz OUTDIR  ->  OUTDIR/libreoffice-translations-de-26.8.3.1.tar.xz
set -Eeuo pipefail
orig=$(realpath "${1:?usage: make-translations-de.sh libreoffice_26.8.3.1.orig-translations.tar.xz OUTDIR}"); out=$(realpath "${2:?}")
U="$(cd "$(dirname "$0")/../../upstream/libreoffice" && pwd)"
want=$(sed -n '/^Checksums-Sha256:/,/^Files:/p' "$U/libreoffice_26.8.3.1-0ubuntu1.dsc" \
  | awk '/orig-translations.tar.xz$/ {print $1}')
got=$(sha256sum "$orig" | cut -d' ' -f1)
[ "$want" = "$got" ] || { echo "$orig: SHA-256 $got, the .dsc says $want"; exit 1; }
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
# Ubuntu's archive is LibreOffice's translations/ directory (source/<lang>/...)
top=libreoffice-26.8.3.1; mkdir -p "$t/$top/translations"
tar -xJf "$orig" -C "$t/$top/translations" source/de
cd "$t"
LC_ALL=C tar -c --format=gnu --sort=name --owner=0 --group=0 --mode=go=rX,u=rwX \
  --mtime='2025-12-01 00:00Z' "$top" | xz -9 -T1 > "$out/libreoffice-translations-de-26.8.3.1.tar.xz"
sha256sum "$out/libreoffice-translations-de-26.8.3.1.tar.xz"
