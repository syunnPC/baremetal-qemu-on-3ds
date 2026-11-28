#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

repo_dir=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
out=${TCG_NATIVE_BUILD_DIR:-"$repo_dir/build/tcg-native"}
prefix=${CROSS_COMPILE:-arm-none-eabi-}
cc=${prefix}gcc
ar=${prefix}ar
python=${PYTHON:-python3}
qemu_version=10.2.1
qemu_checksum=a3717477d8e2c84d630bfffbc20f6cd3293eb45aa1e6dac6d0cc27689991c9e1
qemu_name=qemu-$qemu_version
qemu_archive=${QEMU_TCG_TARBALL:-"$out/$qemu_name.tar.xz"}

mkdir -p "$out"
if ! command -v "$cc" >/dev/null || ! command -v "$ar" >/dev/null; then
    echo "ARM EABI GCC and ar are required. Set CROSS_COMPILE to their prefix." >&2
    exit 1
fi
if ! printf '#include <stdlib.h>\n' |
    "$cc" -mcpu=mpcore -marm -mfloat-abi=soft -E -x c - >/dev/null 2>&1; then
    NEWLIB_INCLUDE=${NEWLIB_INCLUDE:-/usr/include/newlib}
fi
if [ -n "${NEWLIB_INCLUDE:-}" ] && [ ! -f "$NEWLIB_INCLUDE/stdlib.h" ]; then
    echo "Newlib headers are required. Set NEWLIB_INCLUDE to their directory." >&2
    exit 1
fi

temp=$(mktemp -d "$out/.build-XXXXXXXX")
trap 'rm -rf "$temp"' EXIT
trap 'exit 1' HUP INT TERM

if [ ! -f "$qemu_archive" ]; then
    if [ -n "${QEMU_TCG_TARBALL:-}" ]; then
        echo "QEMU archive does not exist at $qemu_archive" >&2
        exit 1
    fi
    curl --fail --location --silent --show-error \
        "https://download.qemu.org/$qemu_name.tar.xz" -o "$temp/qemu.tar.xz"
    printf '%s  %s\n' "$qemu_checksum" "$temp/qemu.tar.xz" | sha256sum -c -
    mv "$temp/qemu.tar.xz" "$qemu_archive"
fi
printf '%s  %s\n' "$qemu_checksum" "$qemu_archive" | sha256sum -c -

qemu_dir="$out/$qemu_name"
if [ ! -d "$qemu_dir" ]; then
    tar -xf "$qemu_archive" -C "$temp" \
        "$qemu_name/include" "$qemu_name/host/include" "$qemu_name/tcg" \
        "$qemu_name/accel/tcg/tcg-runtime.h" \
        "$qemu_name/util/host-utils.c" "$qemu_name/util/interval-tree.c" \
        "$qemu_name/COPYING" "$qemu_name/COPYING.LIB" "$qemu_name/LICENSE"
    mv "$temp/$qemu_name" "$qemu_dir"
fi

if [ ! -f "$qemu_dir/scripts/decodetree.py" ] ||
   [ ! -f "$qemu_dir/target/arm/tcg/a32.decode" ]; then
    tar -xf "$qemu_archive" -C "$out" \
        "$qemu_name/scripts/decodetree.py" "$qemu_name/target/arm/tcg/a32.decode"
fi

# Keep argument/field definitions and the supported conditional A32 patterns.
awk '
    continuation || /^[%&@]/ {
        print
        continuation = /\\$/
        next
    }
    $1 ~ /^(AND|EOR|SUB|RSB|ADD|ADC|SBC|RSC|ORR|BIC)_rr(r[ir]|i)$/ ||
    $1 ~ /^(TST|TEQ|CMP|CMN)_xr(r[ir]|i)$/ ||
    $1 ~ /^(MOV|MVN)_rx(r[ir]|i)$/ ||
    $1 ~ /^(STR|STRB|STRH|LDR|LDRB|LDRH|LDRSB|LDRSH)_(ri|rr)$/ ||
    $1 ~ /^(MUL|MLA|B|BL|BX|SVC)$/ { print }
' "$qemu_dir/target/arm/tcg/a32.decode" > "$temp/a32.decode"
"$python" "$qemu_dir/scripts/decodetree.py" --static-decode=decode_a32 \
    -o "$temp/guest-decode.inc" "$temp/a32.decode"

compile()
{
    source=$1
    shift
    if [ -n "${NEWLIB_INCLUDE:-}" ]; then
        set -- -isystem "$NEWLIB_INCLUDE" "$@"
    fi
    "$cc" -mcpu=mpcore -marm -mfloat-abi=soft -mno-unaligned-access \
        -std=gnu11 -ffreestanding -O2 -ffunction-sections -fdata-sections \
        -fno-stack-protector -fno-pic -fno-pie \
        -fno-unwind-tables -fno-asynchronous-unwind-tables \
        -D__thread= -DCOMPILING_SYSTEM_VS_USER \
        -I"$repo_dir/tcg/compat" -I"$qemu_dir/include" \
        -I"$qemu_dir/host/include/arm" -I"$qemu_dir/host/include/generic" \
        -I"$qemu_dir/tcg/arm" -I"$qemu_dir/tcg" -I"$qemu_dir" \
        "$@" -c "$source" -o "$temp/$(basename "$source" .c).o"
}

for source in tcg tcg-op tcg-op-vec tcg-op-gvec tcg-common optimize; do
    compile "$qemu_dir/tcg/$source.c"
done
compile "$qemu_dir/util/host-utils.c"
compile "$qemu_dir/util/interval-tree.c"
compile "$repo_dir/tcg/runtime.c"
compile "$repo_dir/tcg/block.c"
compile "$repo_dir/tcg/smoke.c"
compile "$repo_dir/tcg/guest.c" -I"$temp"

"$ar" rcs "$temp/libctrboot-tcg.a" "$temp"/*.o
mv "$temp/libctrboot-tcg.a" "$out/libctrboot-tcg.a"
