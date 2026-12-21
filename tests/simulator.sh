#!/usr/bin/env bash
set -euo pipefail
here=$(cd "$(dirname "$0")/sim" && pwd)
boot=$(realpath "$SDK_DIR/bootloader/mcuboot")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$boot/sim"
# NCS bootutil needs two Kconfig values and the simulator submodule's OID header.
export CFLAGS="-I$here -DCONFIG_MCUBOOT_MCUBOOT_IMAGE_NUMBER=-1 -DCONFIG_NCS_MCUBOOT_IMG_VALIDATE_ATTEMPT_COUNT=1"
unset MCUBOOT_SKIP_SLOW_TESTS
cargo test --release --features sig-ecdsa,swap-move,validate-primary-slot
cd "$work"
# The simulator embeds MCUboot's public test key. Never publish these fixtures.
for version in old:1 new:2; do
    head -c 291396 /dev/zero > payload
    printf '%s' "$version" >> payload
    imgtool sign -k "$boot/root-ec-p256.pem" -v "${version#*:}.0.0" -H 512 --pad-header \
        --align 4 -S 458752 payload "${version%:*}.bin"
done
args=()
while read -r dir; do args+=(-L "$dir"); done < <(find "$boot/target/release" -type f -printf '%h\n' | sort -u)
for lib in mcuboot_sys simflash; do
    args+=(--extern "$lib=$(find "$boot/target/release" -name "lib$lib-*.rlib" -print -quit)")
done
rustc --edition 2021 -O "${args[@]}" "$here/layout.rs"
./layout
