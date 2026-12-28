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
    grep -Fxq -- "-Dapp_EXTRA_CONF_FILE=$root/app/$profile.conf;$root/app/FBE_WD_1.conf" args
    grep -Fq 'FBE_WD_1.overlay' args
    grep -Fxq -- "-Dmcuboot_DTC_OVERLAY_FILE=$root/app/sysbuild/mcuboot.overlay;$root/app/boards/retained.overlay" args
    if [[ $profile == prod ]]; then grep -Fq 'no-usb.overlay;' args; fi
done
"$root/scripts/build" dev custom unknown && exit 1 || [[ $? == 2 ]]
