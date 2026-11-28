#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

repo_dir=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
out=${SYSTEM_BUILD_DIR:-"$repo_dir/build/system-build"}
prefix=${CROSS_COMPILE:-arm-none-eabi-}
python=${PYTHON:-python3}
meson=${MESON:-meson}
glib=glib-2.66.8
checksum=97bc87dd91365589af5cbbfea2574833aea7a1b71840fd365ecd2852c76b9c8b
mode=${1:-install}

case "$mode" in
    configure|install) ;;
    *) echo "Usage: $0 [configure|install]" >&2; exit 2 ;;
esac

mkdir -p "$out"
out=$(CDPATH='' cd -- "$out" && pwd)
deps="$out/deps"
sysroot=${ARM11_SYSROOT:-"$repo_dir/build/system-sysroot"}
newlib=${NEWLIB_ROOT:-"$repo_dir/build/system-newlib/install/arm-none-eabi"}
if [ ! -f "$newlib/include/newlib.h" ] || [ ! -f "$newlib/lib/libc.a" ]; then
    echo 'Use the ARMv6K dynamic-reent Newlib from system/build-newlib.sh or set NEWLIB_ROOT.' >&2
    exit 1
fi
newlib=$(CDPATH='' cd -- "$newlib" && pwd)
ARM11_EXTRA_CFLAGS="-D__DYNAMIC_REENT__ -isystem $newlib/include ${ARM11_EXTRA_CFLAGS:-}"
ARM11_EXTRA_LDFLAGS="-B$newlib/lib/ -nostartfiles ${ARM11_EXTRA_LDFLAGS:-}"
export ARM11_EXTRA_CFLAGS ARM11_EXTRA_LDFLAGS
mkdir -p "$deps" "$sysroot"
sysroot=$(CDPATH='' cd -- "$sysroot" && pwd)
cc=$(command -v "${prefix}gcc") || {
    echo 'ARM EABI GCC is required. Set CROSS_COMPILE to its toolchain prefix.' >&2
    exit 1
}
prefix="$(CDPATH='' cd -- "$(dirname -- "$cc")" && pwd)/$(basename -- "$cc" gcc)"
cc=${prefix}gcc
if ! "$cc" -dumpmachine | grep -qx 'arm-none-eabi'; then
    echo 'The CTR boot dependency sysroot requires an arm-none-eabi toolchain.' >&2
    exit 1
fi

fetch()
{
    url=$1
    checksum=$2
    archive=$3
    if [ ! -f "$archive" ]; then
        curl --fail --silent --show-error --location "$url" -o "$temp/download"
        printf '%s  %s\n' "$checksum" "$temp/download" | sha256sum -c -
        mv "$temp/download" "$archive"
    fi
    printf '%s  %s\n' "$checksum" "$archive" | sha256sum -c -
}

temp=$(mktemp -d "$deps/.glib-XXXXXXXX")
trap 'rm -rf "$temp"' EXIT
trap 'exit 1' HUP INT TERM
archive=${GLIB_TARBALL:-"$deps/$glib.tar.xz"}
if [ -n "${GLIB_TARBALL:-}" ] && [ ! -f "$archive" ]; then
    echo "GLib archive does not exist at $archive" >&2
    exit 1
fi
fetch "https://download.gnome.org/sources/glib/2.66/$glib.tar.xz" "$checksum" "$archive"
port="$repo_dir/system/$glib-ctrboot.patch"
port_id=$(sha256sum "$port" | cut -c 1-16)
src="$deps/$glib-$port_id"
proxy=e792f40de9b2d5c660003276c022ba8d3038fe62
if [ ! -d "$src" ]; then
    tar -xf "$archive" -C "$temp"
    fetch "https://codeload.github.com/frida/proxy-libintl/tar.gz/$proxy" \
        ee56cdf38b8be43a2c05e95dd1b49735d7e6775239eeb492fcbebf27b1342e70 \
        "$deps/proxy-libintl-$proxy.tar.gz"
    tar -xf "$deps/proxy-libintl-$proxy.tar.gz" -C "$temp"
    mv "$temp/proxy-libintl-$proxy" "$temp/$glib/subprojects/proxy-libintl"
    patch --directory "$temp/$glib" --strip=1 < "$port"
    mv "$temp/$glib" "$src"
fi

iconv=libiconv-1.18
if [ ! -f "$sysroot/include/iconv.h" ] || [ ! -f "$sysroot/lib/libiconv.a" ]; then
    fetch "https://ftp.gnu.org/pub/gnu/libiconv/$iconv.tar.gz" \
        3b08f5f4f9b4eb82f151a7040bfd6fe6c6fb922efe4b1659c66ea933276965e8 \
        "$deps/$iconv.tar.gz"
    tar -xf "$deps/$iconv.tar.gz" -C "$temp"
    mkdir "$temp/iconv-build"
    (
        cd "$temp/iconv-build"
        CC="$cc" AR="${prefix}ar" RANLIB="${prefix}ranlib" \
        CFLAGS="-mcpu=mpcore -marm -mfloat-abi=soft -mno-unaligned-access -Os ${ARM11_EXTRA_CFLAGS:-}" \
        LDFLAGS="${ARM11_EXTRA_LDFLAGS:-}" \
            "../$iconv/configure" --host=arm-none-eabi --build="$("../$iconv/build-aux/config.guess")" \
            --prefix="$sysroot" --disable-shared --enable-static --disable-nls
        make lib/localcharset.h
        make -C lib
        install -d "$sysroot/include" "$sysroot/lib"
        install -m 644 lib/.libs/libiconv.a "$sysroot/lib/"
        install -m 644 include/iconv.h.inst "$sysroot/include/iconv.h"
    )
fi

probe="$out/host-probe/libctrboot-probe.a"
thread="$sysroot/lib/libctrboot-thread.a"
if [ ! -f "$thread" ]; then
    echo "Build the CTR host thread archive with system/thread/build.sh before GLib." >&2
    exit 1
fi
SYSTEM_BUILD_DIR="$out" CROSS_COMPILE="$prefix" NEWLIB_ROOT="$newlib" \
    sh "$repo_dir/system/host/build-probe.sh"
layout="$repo_dir/system/host/Payload.ld"
ARM11_EXTRA_LDFLAGS="$ARM11_EXTRA_LDFLAGS -Wl,--gc-sections,-e,main,--defsym,CtrTcgMain=main,-T,$layout,-u,__getreent,-u,sysconf,-z,noexecstack -Wl,--start-group $probe $thread $newlib/lib/libc.a -lm -lgcc -Wl,--end-group"

# Keep hosted pkg-config files out of all target dependency probes.
pcdir=${ARM11_PKG_CONFIG_LIBDIR:-"$sysroot/lib/pkgconfig"}
export PKG_CONFIG_PATH=
export PKG_CONFIG_LIBDIR="$pcdir"
export PKG_CONFIG_SYSROOT_DIR="${ARM11_PKG_CONFIG_SYSROOT_DIR:-}"
export PKG_CONFIG=${PKG_CONFIG:-pkg-config}

cross="$deps/$glib-ctrboot.cross"
"$python" - "$prefix" "$cross" "$sysroot" "$repo_dir" <<'PY'
import os
from pathlib import Path
import shlex
import sys

prefix, output, sysroot, repo_dir = sys.argv[1:]
arch = ["-mcpu=mpcore", "-marm", "-mfloat-abi=soft", "-mno-unaligned-access", "-mtp=soft"]
cflags = arch + [
    "-D__CTRBOOT__", "-D_POSIX_THREADS=200809L",
    "-D_POSIX_THREAD_PRIORITY_SCHEDULING=200809L",
    "-D_UNIX98_THREAD_MUTEX_ATTRIBUTES", "-D_POSIX_READER_WRITER_LOCKS=200809L",
    "-D_POSIX_TIMERS=200809L", "-D_POSIX_MONOTONIC_CLOCK=200809L",
    "-ftls-model=local-exec", "-ffunction-sections", "-fdata-sections", "-ffreestanding", "-fno-pic", "-fno-pie", "-fno-short-enums",
    f"-I{sysroot}/include", "-isystem", f"{repo_dir}/system/host/compat",
]
cflags += shlex.split(os.environ.get("ARM11_EXTRA_CFLAGS", ""))
ldflags = arch + [f"-L{sysroot}/lib"] + shlex.split(os.environ.get("ARM11_EXTRA_LDFLAGS", ""))

Path(output).write_text(f"""[binaries]
c = {prefix + 'gcc'!r}
cpp = {prefix + 'g++'!r}
ar = {prefix + 'ar'!r}
strip = {prefix + 'strip'!r}
pkg-config = {os.environ['PKG_CONFIG']!r}

[host_machine]
system = 'ctrboot'
cpu_family = 'arm'
cpu = 'mpcore'
endian = 'little'

[properties]
needs_exe_wrapper = true

[built-in options]
c_args = {cflags!r}
cpp_args = {cflags!r}
c_link_args = {ldflags!r}
cpp_link_args = {ldflags!r}
""", encoding="utf-8")
PY

obj="$deps/$glib-ctrboot-$port_id"
"$meson" setup --wipe --cross-file "$cross" --wrap-mode=nodownload \
    --prefix=/ --libdir=lib --default-library=static -Db_staticpic=false -Dpkgconfig.relocatable=true \
    -Diconv=external -Dinternal_pcre=true -Dlibmount=disabled -Dselinux=disabled -Dxattr=false -Dnls=disabled \
    "$obj" "$src"
if [ "$mode" = install ]; then
    "$meson" compile -C "$obj"
    DESTDIR="$sysroot" "$meson" install -C "$obj" --no-rebuild
fi
