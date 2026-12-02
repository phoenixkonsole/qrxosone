# the DejaVu fonts (Sans, Serif, Mono) for Pango: fontconfig looks in share/fonts
mkdir -p "$GIMP_STAGE/share/fonts/dejavu"
cp "$S"/usr/share/fonts/truetype/dejavu/*.ttf "$GIMP_STAGE/share/fonts/dejavu/"
mkdir -p "$GIMP_STAGE/share/doc/fonts-dejavu" && cp "$S"/usr/share/doc/fonts-dejavu-core/copyright "$GIMP_STAGE/share/doc/fonts-dejavu/" 2>/dev/null || true
