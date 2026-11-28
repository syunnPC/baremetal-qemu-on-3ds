#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
cache=${SYSTEM_DOWNLOAD_DIR:-"$root/build/system-downloads"}
sysroot=${ARM11_SYSROOT:-"$root/build/system-sysroot"}
cross=${CROSS_COMPILE:-arm-none-eabi-}
cc=$(command -v "${cross}gcc")
cc=$(CDPATH='' cd -- "$(dirname -- "$cc")" && pwd)/$(basename -- "$cc")
ar=${cc%gcc}ar
ranlib=${cc%gcc}ranlib
if [ "$("$cc" -dumpmachine)" != arm-none-eabi ]; then
    echo 'Set CROSS_COMPILE to the arm-none-eabi toolchain prefix.' >&2
    exit 1
fi

mkdir -p "$cache" "$sysroot/include" "$sysroot/lib/pkgconfig"
cache=$(CDPATH='' cd -- "$cache" && pwd)
sysroot=$(CDPATH='' cd -- "$sysroot" && pwd)
work=$(mktemp -d "$cache/build-libs-XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

unpack() {
    url=$1
    checksum=$2
    archive=$cache/${url##*/}
    if [ ! -f "$archive" ]; then
        curl --fail --silent --show-error --location "$url" -o "$work/download"
        printf '%s  %s\n' "$checksum" "$work/download" | sha256sum -c -
        mv "$work/download" "$archive"
    fi
    printf '%s  %s\n' "$checksum" "$archive" | sha256sum -c -
    tar -xf "$archive" -C "$work"
}

unpack 'https://zlib.net/fossils/zlib-1.3.1.tar.gz' \
    9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23
unpack 'https://www.kernel.org/pub/software/utils/dtc/dtc-1.7.2.tar.xz' \
    92d8ca769805ae1f176204230438fe52808f4e1c7944053c9eec0e649b237539

flags="-mcpu=mpcore -marm -mfloat-abi=soft -mno-unaligned-access -fno-short-enums -D__DYNAMIC_REENT__ -O2 -ffunction-sections -fdata-sections"
newlib_root=${NEWLIB_ROOT:-"$root/build/system-newlib/install/arm-none-eabi"}
newlib_include=${NEWLIB_INCLUDE:-"$newlib_root/include"}
if [ ! -f "$newlib_include/newlib.h" ]; then
    echo 'Build the target Newlib with system/build-newlib.sh first.' >&2
    exit 1
fi
newlib=$(CDPATH='' cd -- "$newlib_include" && pwd)
export C_INCLUDE_PATH="$newlib${C_INCLUDE_PATH:+:$C_INCLUDE_PATH}"

(
    cd "$work/zlib-1.3.1"
    CC="$cc" AR="$ar" RANLIB="$ranlib" CFLAGS="$flags" ./configure --static --uname=Generic --prefix="$sysroot"
    make libz.a
    install -m 644 zlib.h zconf.h "$sysroot/include/"
    install -m 644 libz.a "$sysroot/lib/"
    install -m 644 zlib.pc "$sysroot/lib/pkgconfig/"
)
(
    cd "$work/dtc-1.7.2"
    make NO_YAML=1 NO_VALGRIND=1 NO_PYTHON=1 CC="$cc" AR="$ar" CFLAGS="$flags" libfdt/libfdt.a
    install -m 644 libfdt/libfdt.h libfdt/libfdt_env.h libfdt/fdt.h "$sysroot/include/"
    install -m 644 libfdt/libfdt.a "$sysroot/lib/"
)
