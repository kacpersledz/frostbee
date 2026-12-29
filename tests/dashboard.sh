#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n '/^enum request/,$p' app/src/dashboard.c > "$tmp/cycle.h"
for flags in '' '-DFROSTBEE_SSD1683'; do
    cc $flags -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Werror -Iapp/src -I"$tmp" \
        tests/dashboard.c app/src/date.c -o "$tmp/test"
    "$tmp/test" "$@"
done
