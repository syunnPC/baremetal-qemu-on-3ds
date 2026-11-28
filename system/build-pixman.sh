#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
cache=${SYSTEM_DOWNLOAD_DIR:-"$root/build/system-downloads"}
sysroot=${ARM11_SYSROOT:-"$root/build/system-sysroot"}
newlib=${NEWLIB_ROOT:-"$root/build/system-newlib/install/arm-none-eabi"}
prefix=${CROSS_COMPILE:-arm-none-eabi-}
python=${PYTHON:-python3}
meson=${MESON:-meson}
pixman=pixman-0.46.4
sha=83b133e7969ba34f883f4e08dcc5d388c4397f43ce836c191c05945fe77c16ff501d531600780c12678a0d08105828a6bdeff2156b63f9c1a84087bc7f40ae9f

if [ ! -f "$newlib/include/newlib.h" ] || [ ! -f "$newlib/lib/libc.a" ]; then
    echo 'Build the ARMv6K dynamic-reent Newlib first or set NEWLIB_ROOT.' >&2
    exit 1
fi
newlib=$(CDPATH='' cd -- "$newlib" && pwd)
cc=$(command -v "${prefix}gcc")
cc=$(CDPATH='' cd -- "$(dirname -- "$cc")" && pwd)/$(basename -- "$cc")
if [ "$("$cc" -dumpmachine)" != arm-none-eabi ]; then
    echo 'Set CROSS_COMPILE to the arm-none-eabi toolchain prefix.' >&2
    exit 1
fi

mkdir -p "$cache" "$sysroot"
cache=$(CDPATH='' cd -- "$cache" && pwd)
sysroot=$(CDPATH='' cd -- "$sysroot" && pwd)
work=$(mktemp -d "$cache/.pixman-XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
archive=${PIXMAN_TARBALL:-"$cache/$pixman.tar.xz"}
if [ ! -f "$archive" ]; then
    if [ -n "${PIXMAN_TARBALL:-}" ]; then
        echo "Pixman archive does not exist at $archive" >&2
        exit 1
    fi
    curl --fail --silent --show-error --location \
        "https://www.cairographics.org/releases/$pixman.tar.xz" -o "$work/download"
    printf '%s  %s\n' "$sha" "$work/download" | sha512sum -c -
    mv "$work/download" "$archive"
fi
printf '%s  %s\n' "$sha" "$archive" | sha512sum -c -
tar -xf "$archive" -C "$work"
patch -d "$work/$pixman" -p1 < "$root/system/pixman-0.46.4-ctrboot.patch"

"$python" - "$cc" "$newlib" "$work/cross" <<'PY'
from pathlib import Path
import sys

cc, newlib, output = sys.argv[1:]
arch = ["-mcpu=mpcore", "-marm", "-mfloat-abi=soft", "-mno-unaligned-access", "-mtp=soft"]
cflags = arch + ["-isystem", f"{newlib}/include", "-D__DYNAMIC_REENT__",
                "-ftls-model=local-exec", "-ffreestanding", "-fno-pic", "-fno-pie",
                "-fno-short-enums", "-ffunction-sections", "-fdata-sections"]
ldflags = arch + [f"-B{newlib}/lib/", "-nostartfiles"]
Path(output).write_text(f"""[binaries]
c = {cc!r}
ar = {cc[:-3] + 'ar'!r}
strip = {cc[:-3] + 'strip'!r}

[host_machine]
system = 'ctrboot'
cpu_family = 'arm'
cpu = 'mpcore'
endian = 'little'

[properties]
needs_exe_wrapper = true

[built-in options]
c_args = {cflags!r}
c_link_args = {ldflags!r}
""")
PY

export PKG_CONFIG_PATH=
export PKG_CONFIG_LIBDIR="$sysroot/lib/pkgconfig"
"$meson" setup "$work/build" "$work/$pixman" --cross-file="$work/cross" \
    --prefix="$sysroot" --libdir=lib --default-library=static --buildtype=release \
    --wrap-mode=nodownload -Dauto_features=disabled -Dtls=enabled -Db_staticpic=false
"$meson" compile -C "$work/build"
"$meson" install -C "$work/build" --no-rebuild
