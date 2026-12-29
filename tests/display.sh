#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Replace only the Zephyr headers and DT declarations with host doubles.
sed -n '/^#define TRY/,$p' app/src/panel_bus.h > "$tmp/panel_bus.h"
cp app/src/uc8253c.c "$tmp/controller.h"
sed -n '/^static struct weather latest =/,/^#endif/p' app/src/main.c | sed '$d' > "$tmp/startup.h"
sed -n '/^static int sensor_report(void)/,/^}/p' app/src/main.c >> "$tmp/startup.h"
sed -n '/^#define SENSOR_READ_INTERVAL_S/p; /^#define BATTERY_READ_INTERVAL_S/p' app/src/main.c > "$tmp/intervals.h"
sed -n '/^static zb_ret_t schedule_sensor(void)/,/^}/p' app/src/main.c >> "$tmp/startup.h"
cc -D_POSIX_C_SOURCE=200809L -std=c11 -Wno-missing-field-initializers -Wall -Wextra -Werror -Iapp/src -I"$tmp" tests/display.c app/src/date.c -o "$tmp/display"
"$tmp/display" "$@"
cp app/src/ssd1683.c "$tmp/controller.h"
# Route a real minute alarm through display_submit to the mock SSD1683 bus.
sed -n '/^enum request/,$p' app/src/dashboard.c > "$tmp/cycle.h"
cc -DFROSTBEE_SSD1683 -DTEST_PANEL_TICK -Dmain=dashboard_tests -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Werror -Iapp/src -I"$tmp" -c tests/dashboard.c -o "$tmp/dashboard.o"
cc -DFROSTBEE_SSD1683 -D_POSIX_C_SOURCE=200809L -std=c11 -Wno-missing-field-initializers -Wall -Wextra -Werror -Iapp/src -I"$tmp" tests/display.c app/src/date.c "$tmp/dashboard.o" -o "$tmp/display2"
if [ -n "${1:-}" ]; then
    mkdir -p "$1/FBE_WD_2"
    "$tmp/display2" "$1/FBE_WD_2"
else
    "$tmp/display2"
fi
