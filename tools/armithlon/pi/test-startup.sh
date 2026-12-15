#!/bin/sh
# Run with the appliance's BusyBox ash. No network or root privileges needed.
set -eu
src=$(cd "$(dirname "$0")/image/rootfs" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
for f in usr/sbin/qrx-ram usr/sbin/qrx-bootmenu etc/init.d/rcS qrx/session qrx/netctl usr/share/udhcpc/default.script; do
    sh -n "$src/$f"
done
sed 's@/proc/meminfo@meminfo@g;s@/data/qrx-ram64@ram64@g' "$src/usr/sbin/qrx-ram" > ./ram
. ./ram
board() { echo "MemTotal: $(( $1 * 1024 )) kB" > meminfo; ram_limits; }
board 960
[ "$ram_max" = 384 ]
board 3900
[ "$ram_max" = 2816 ]
[ "$(ram_value 8192)" = 2816 ]
board 7936
[ "$ram_auto" = 3968 ]
[ "$(ram_value 999999999999)" = 3968 ]
printf m | ram_setup > menu
[ "$(cat ram64)" = 5888 ]
board 16384
printf 7 | ram_setup > menu
[ "$(cat ram64)" = 8192 ]
ram_setup </dev/null > menu
[ "$(cat ram64)" = 8192 ]
printf 1 | ram_setup > menu
[ "$(cat ram64)" = auto ]
grep -Fq 'udhcpc -f -s /usr/share/udhcpc/default.script' "$src/etc/init.d/rcS"
sed 's@^W=.*@W=./wifi@' "$src/qrx/netctl" > netctl
cat > wifi <<'EOF'
#!/bin/sh
case "$1" in
scan) echo "$reply" ;;
scan_results)
    printf 'bssid / frequency / signal level / flags / ssid\n'
    printf 'a\t2412\t-75\t[WPA2]\tHome WiFi\nb\t2462\t-42\t[WPA2]\tHome WiFi\nc\t2412\t-60\t[ESS]\tCafe\n' ;;
esac
EOF
chmod +x wifi
reply=OK sh netctl wifi-scan
reply=FAIL-BUSY sh netctl wifi-scan
if reply=FAIL sh netctl wifi-scan; then exit 1; fi
printf '%s\tsecured\tHome WiFi\n-60\topen\tCafe\n' -42 > expected
sh netctl wifi-list > actual
cmp expected actual
echo 'RAM selection and simulated Wi-Fi scans passed'
