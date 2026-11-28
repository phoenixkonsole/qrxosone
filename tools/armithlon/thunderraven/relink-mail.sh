#!/bin/sh
# Rebuilds the given objdir directories, then relinks libxul and thunderraven (AROS: relocatable
# libxul, see config/rules.mk in ThunderCat's patch). Usage: relink-mail.sh <dir in obj-mail>...
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HERE/env.sh"
for d in "$@"; do sh "$HERE/make-mail.sh" -C "$d" || exit 1; done
rm -f "$O/gecko/obj-mail/dist/bin/libxul.so"
rm -f "$O/gecko/obj-mail/dist/bin/thunderraven"   # its rule does not depend on the libraries
sh "$HERE/make-mail.sh" -C toolkit/library/build && sh "$HERE/make-mail.sh" -C comm/mail/app
