#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n '/^enum request/,$p' app/src/dashboard.c > "$tmp/cycle.h"
cc -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Werror -Iapp/src -I"$tmp" \
    tests/dashboard.c app/src/date.c -o "$tmp/test"
"$tmp/test" "$@"
