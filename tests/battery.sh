#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
binary=$(mktemp)
trap 'rm -f "$binary"' EXIT
cc -std=c99 -Wall -Wextra -Werror -Iapp/src tests/battery.c -o "$binary"
"$binary"
cc -DFROSTBEE_DISPLAY -std=c99 -Wall -Wextra -Werror -Iapp/src tests/battery.c -o "$binary"
"$binary"

# Check the actual ZCL initialization and measurement wiring without ZBOSS.
init=$(sed -n '/^static void clusters_attr_init(/,/^}/p' app/src/main.c)
for field in battery_voltage battery_percentage; do
    echo "$init" | grep -Fq "dev_ctx.$field = 0xff;"
done
grep -Fq '*battery_pct_zcl = calculate_pct_from_lookup(battery_mv);' app/src/main.c
