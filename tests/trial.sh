#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Compile the actual callbacks and startup sequence against host doubles.
sed -n '/^#define FROSTBEE_TEMP_MIN_VALUE/,/^#define FROSTBEE_HUM_MAX_VALUE/p
/^struct measurement_snapshot {/,/^};/p
/^static int read_sensor_once(/,/^}/p
/^static void trial_timeout(/,/^}/p
/^static void check_trial(/,/^}/p
/^static void ota_callback(/,/^}/p
/^static int initialize(/,/^}/p
/^int main(void)/,/^}/p' app/src/main.c > "$tmp/startup.h"
sed -n '/case ZB_ZDO_SIGNAL_SKIP_STARTUP:/,/break;/p' app/src/main.c > "$tmp/skip.h"
for type in 1 2 3; do
    flags=""
    if [ "$type" != 1 ]; then flags="-DCONFIG_BME280=1 -DFROSTBEE_DISPLAY"; fi
    if [ "$type" = 3 ]; then flags="$flags -DFROSTBEE_SSD1683"; fi
    cc -std=c11 -Wall -Werror -I"$tmp" -DCONFIG_ZIGBEE_FOTA=1 $flags \
        -DCONFIG_ZIGBEE_FOTA_IMAGE_TYPE="$type" tests/trial.c -o "$tmp/test"
    for other in 1 2 3; do
        if [ "$other" != "$type" ]; then "$tmp/test" "$other"; fi
    done
done
