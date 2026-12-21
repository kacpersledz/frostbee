#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Compile the actual callbacks and startup sequence against host doubles.
sed -n '/^#define FROSTBEE_.*_VALUE /p
/^static void trial_timeout(/,/^}/p
/^static void check_trial(/,/^}/p
/^static void ota_callback(/,/^}/p
/^static int initialize(/,/^}/p
/^int main(void)/,/^}/p' app/src/main.c > "$tmp/startup.h"
sed -n '/case ZB_ZDO_SIGNAL_SKIP_STARTUP:/,/break;/p' app/src/main.c > "$tmp/skip.h"
cc -std=c11 -Wall -Werror -I"$tmp" -DCONFIG_ZIGBEE_FOTA=1 tests/trial.c -o "$tmp/test"
"$tmp/test"
