#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Replace only the Zephyr headers and DT declarations with host doubles.
sed -n '/^#define TRY/,$p' app/src/uc8253c.c > "$tmp/controller.h"
sed -n '/^static struct weather latest =/,/^#endif/p' app/src/main.c | sed '$d' > "$tmp/startup.h"
sed -n '/^static int sensor_report(void)/,/^}/p' app/src/main.c >> "$tmp/startup.h"
cc -D_POSIX_C_SOURCE=200809L -std=c11 -Wno-missing-field-initializers -Wall -Wextra -Werror -Iapp/src -I"$tmp" tests/display.c app/src/date.c -o "$tmp/display"
"$tmp/display" "$@"
