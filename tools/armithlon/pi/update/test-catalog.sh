#!/bin/bash
# test-catalog.sh: the App Store's signed catalog (qrx-update catalog, catalog-path, the store) on a
# Linux computer, as root, without a Pi: keys, two app versions and four catalogs made here, a local
# web server as the channel and the mirror, /data, /etc/qrx and /qrx as tmpfs in a mount namespace
# (unshare -m; nothing on the computer changes). Needs gcc, libssl-dev, openssl, python3, wget.
#   sudo tools/armithlon/pi/update/test-catalog.sh
set -u
R="$(cd "$(dirname "$0")/../../../.." && pwd)"
if [ "${1:-}" != --inside ]; then
    [ "$(id -u)" = 0 ] || { echo "run as root (mount namespace)"; exit 2; }
    C=$(mktemp -d); export C R
    trap 'kill $HTTP 2>/dev/null; rm -rf "$C"' EXIT
    cd "$C"; mkdir -p www/chan www/arc work/demo sbin
    gcc -O2 -o qrx-verify "$R/tools/armithlon/pi/update/qrx-verify.c" -lcrypto || exit 1
    openssl genpkey -algorithm ed25519 -out key.pem 2>/dev/null; openssl pkey -in key.pem -pubout -out key.pub
    openssl genpkey -algorithm ed25519 -out evil.pem 2>/dev/null
    mk() {   # an archive demo-VERSION and its catalog line
        echo "v$1" > work/demo/hello; f=www/arc/demo-$1-qrx64-1.tar.xz; tar -C work -cJf $f demo
        printf 'demo\tDemo\tA test app\tPlay\t%s\t%s\t100\t%s\thttps://example.invalid/demo-%s-qrx64-1.tar.xz\thello\tQRX\tMIT\thello-%s\tm68k64\n' \
            $1 $(wc -c < $f) $(sha256sum $f | cut -d' ' -f1) $1 $1
    }
    cp "$R/tools/armithlon/pi/image/rootfs/qrx/appstore/catalog.tsv" cat.tsv
    sign() { bash "$R/tools/armithlon/appstore/sign-catalog.sh" "$@" >/dev/null || exit 1; }
    mk 1.0 >> cat.tsv; sign key.pem cat.tsv out2
    grep -v '^demo' cat.tsv > c2; mk 1.1 >> c2; mv c2 cat.tsv; sign key.pem cat.tsv out3
    sign key.pem cat.tsv out4; sign evil.pem cat.tsv out5
    (cd www && exec python3 -m http.server 8765 --bind 127.0.0.1 >/dev/null 2>&1) & HTTP=$!; sleep 1
    unshare -m "$0" --inside; rc=$?
    exit $rc
fi
mkdir -p /data /etc/qrx /qrx; mount -t tmpfs t /data; mount -t tmpfs t /etc/qrx; mount -t tmpfs t /qrx
cp -a /usr/sbin/. $C/sbin/ 2>/dev/null; cp $C/qrx-verify "$R/tools/armithlon/pi/image/rootfs/usr/sbin/qrx-update" $C/sbin/
mount --bind $C/sbin /usr/sbin
cp $C/key.pub /etc/qrx/update.pub
mkdir -p /qrx/appstore /data/system/appstore; touch /data/system/appstore/.checked   # no background check before step 9
cp "$R/tools/armithlon/pi/image/rootfs/qrx/appstore/store" "$R/tools/armithlon/pi/image/rootfs/qrx/appstore/catalog.tsv" /qrx/appstore/
export QRX_UPDATE_MIRROR=http://127.0.0.1:8765/chan QRX_STORE_MIRROR=http://127.0.0.1:8765/arc QRX_APPS_DIR=/data/user/Apps64
ST=/qrx/appstore/store
fails=0
ok() { echo "PASS: $*"; }; no() { echo "FAIL: $*"; fails=$((fails + 1)); }
pub() { cp $C/out$1/catalog.tsv $C/www/chan/catalog.tsv; cp $C/out$1/catalog.sig $C/www/chan/catalog.sig; }
echo "== 1. image catalog only"
[ "$(qrx-update catalog-path)" = /qrx/appstore/catalog.tsv ] && ok "image catalog in use" || no "path $(qrx-update catalog-path)"
$ST store-catalog | grep -q '^demo' && no "demo visible" || ok "demo not offered yet"
echo "== 2. signed catalog with demo 1.0"
pub 2; r=$(qrx-update catalog); echo "  $r"
[ "$(qrx-update catalog-path)" = /data/system/appstore/catalog.tsv ] && ok "downloaded catalog in use" || no "path"
$ST store-catalog | awk -F'\t' '$1=="demo"{print $5, $10}' | grep -q '^1.0 get$' && ok "demo 1.0 offered (get)" || no "demo: $($ST store-catalog | grep ^demo)"
$ST store-get demo >/dev/null; for i in $(seq 30); do [ -f /data/user/Apps64/demo/.qrx-store ] && break; sleep 0.5; done
[ "$(cat /data/user/Apps64/demo/.qrx-store 2>/dev/null)" = 1.0 ] && [ -f /data/user/Apps64/demo/hello ] && ok "demo 1.0 installed" || no "install: $(cat /data/user/Apps64/.store/demo.status 2>/dev/null)"
echo "== 3. catalog with demo 1.1: an update"
pub 3; r=$(qrx-update catalog); echo "  $r"
$ST store-catalog | awk -F'\t' '$1=="demo"{print $5, $10}' | grep -q '^1.1 update$' && ok "demo shows update to 1.1" || no "demo: $($ST store-catalog | grep ^demo | cut -f5,10)"
$ST store-get demo >/dev/null; for i in $(seq 30); do [ "$(cat /data/user/Apps64/demo/.qrx-store 2>/dev/null)" = 1.1 ] && break; sleep 0.5; done
[ "$(cat /data/user/Apps64/demo/.qrx-store)" = 1.1 ] && grep -q v1.1 /data/user/Apps64/demo/hello && ok "demo updated to 1.1" || no "update"
echo "== 4. replay of the older catalog (serial lower)"
pub 2; r=$(qrx-update catalog); echo "  $r"
$ST store-catalog | awk -F'\t' '$1=="demo"{print $5}' | grep -q '^1.1$' && ok "old catalog refused" || no "replay taken"
echo "== 5. wrong signature (catalog changed after signing)"
cp $C/out4/catalog.tsv $C/www/chan/catalog.tsv; cp $C/out4/catalog.sig $C/www/chan/catalog.sig; sed -i 's/hello-1.1/hello-EVIL/' $C/www/chan/catalog.tsv
r=$(qrx-update catalog); echo "  $r"; [ "$r" = "signature wrong" ] && ok "tampered catalog refused" || no "tampered: $r"
echo "== 6. signed by another key"
cp $C/out5/catalog.tsv $C/out5/catalog.sig $C/www/chan/; r=$(qrx-update catalog); echo "  $r"; [ "$r" = "signature wrong" ] && ok "foreign key refused" || no "$r"
echo "== 7. the stored copy damaged: back to the image's"
echo "x" >> /data/system/appstore/catalog.tsv
[ "$(qrx-update catalog-path)" = /qrx/appstore/catalog.tsv ] && ok "damaged copy ignored" || no "damaged copy used"
echo "== 8. a new image whose catalog is newer than the download"
pub 3; rm /data/system/appstore/catalog.*; qrx-update catalog >/dev/null
sed -i '1s/serial=[0-9]*/serial=209912310000/' /qrx/appstore/catalog.tsv
[ "$(qrx-update catalog-path)" = /qrx/appstore/catalog.tsv ] && ok "newer image catalog wins" || no "older download wins"
echo "== 9. the store starts a check by itself (6 h)"
rm -f /data/system/appstore/.checked; $ST store-catalog >/dev/null; sleep 1; [ -f /data/system/appstore/.checked ] && ok "background check started" || no "no check"
echo "$fails failed"; exit $fails
