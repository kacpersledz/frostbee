#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
export SDK_DIR=$tmp MCUBOOT_SIGNING_KEY=$tmp/key PATH="$tmp:$PATH"
touch key
# Stop before west can clean the requested output directory.
cat >west <<'STUB'
#!/usr/bin/env bash
printf '%s\n' "$@" >args
exit 42
STUB
chmod +x west
capture() {
    "$root/scripts/build" "$@" && exit 1 || [[ $? == 42 ]]
}
for profile in dev prod; do
    capture "$profile"
    grep -Fxq "$tmp/build-$profile" args
    capture "$profile" custom
    grep -Fxq "$tmp/custom" args
    cp args legacy
    capture "$profile" custom FBE_TH_1
    cmp legacy args
    capture "$profile" custom FBE_WD_1
    grep -Fxq -- "-Dapp_EXTRA_CONF_FILE=$root/app/$profile.conf;$root/app/weather.conf;$root/app/FBE_WD_1.conf" args
    grep -Fq 'FBE_WD_1.overlay' args
    capture "$profile" custom FBE_WD_2
    grep -Fq "FBE_WD_2.overlay" args
    grep -Fq "weather.conf;$root/app/FBE_WD_2.conf" args
    grep -Fxq -- "-Dmcuboot_DTC_OVERLAY_FILE=$root/app/sysbuild/mcuboot.overlay;$root/app/boards/retained.overlay" args
    if [[ $profile == prod ]]; then grep -Fq 'no-usb.overlay;' args; fi
done
"$root/scripts/build" dev custom unknown && exit 1 || [[ $? == 2 ]]
SSD1683_DIAGNOSTIC=fast capture dev "" FBE_WD_2
grep -Fxq "$tmp/build-FBE_WD_2-fast-full-dev" args
grep -Fxq -- "-Dapp_SSD1683_FAST_FULL=ON" args
SSD1683_DIAGNOSTIC=fast "$root/scripts/build" prod custom FBE_WD_2 && exit 1 || [[ $? == 2 ]]
SSD1683_DIAGNOSTIC=1 capture dev "" FBE_WD_2
grep -Fxq "$tmp/build-FBE_WD_2-diag-dev" args
if grep -q SSD1683_FAST_FULL args; then exit 1; fi
SSD1683_DIAGNOSTIC=read capture dev "" FBE_WD_2
grep -Fxq -- "-Dapp_SSD1683_READ=ON" args
grep -Fxq -- "-Dapp_CONFIG_SPI=n" args
for model in FBE_TH_1 FBE_WD_1; do
    SSD1683_DIAGNOSTIC=read "$root/scripts/build" dev custom "$model" && exit 1 || [[ $? == 2 ]]
done
