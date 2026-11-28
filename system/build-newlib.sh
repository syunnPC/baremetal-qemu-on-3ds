#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
out=${NEWLIB_BUILD_DIR:-"$root/build/system-newlib"}
cache=${SYSTEM_DOWNLOAD_DIR:-"$root/build/system-downloads"}
jobs=${JOBS:-4}
prefix=${CROSS_COMPILE:-arm-none-eabi-}
cc=$(command -v "${prefix}gcc")
toolbin=$(CDPATH='' cd -- "$(dirname -- "$cc")" && pwd)
if [ "$("$cc" -dumpmachine)" != arm-none-eabi ]; then
    echo 'Set CROSS_COMPILE to an arm-none-eabi toolchain.' >&2
    exit 1
fi

release=newlib-4.5.0.20241231
digest=33f12605e0054965996c25c1382b3e463b0af91799001f5bb8c0630f2ec8c852
mkdir -p "$out" "$cache"
out=$(CDPATH='' cd -- "$out" && pwd)
cache=$(CDPATH='' cd -- "$cache" && pwd)
work=$(mktemp -d "$out/.src-XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
archive=$cache/$release.tar.gz
if [ ! -f "$archive" ]; then
    curl --fail --location --silent --show-error "https://sourceware.org/pub/newlib/$release.tar.gz" -o "$work/download"
    printf '%s  %s\n' "$digest" "$work/download" | sha256sum -c -
    mv "$work/download" "$archive"
fi
printf '%s  %s\n' "$digest" "$archive" | sha256sum -c -
if [ ! -d "$out/$release" ]; then
    tar -xf "$archive" -C "$work"
    mv "$work/$release" "$out/$release"
fi

export PATH="$toolbin:$PATH"
export CFLAGS_FOR_TARGET="-O2 -D__DYNAMIC_REENT__ -mcpu=mpcore -marm -mfloat-abi=soft -mno-unaligned-access -fno-short-enums -ffunction-sections -fdata-sections -ffile-prefix-map=$out/$release=$release"
mkdir -p "$out/$release-build"
cd "$out/$release-build"
"$out/$release/configure" --target=arm-none-eabi --prefix="$out/install" \
    --disable-multilib --disable-libgloss --disable-nls --enable-newlib-multithread \
    --enable-newlib-retargetable-locking --disable-newlib-supplied-syscalls
make -j"$jobs" all-target-newlib
make install-target-newlib
