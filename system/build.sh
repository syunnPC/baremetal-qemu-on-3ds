#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

repo_dir=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
. "$repo_dir/system/build-cache.sh"
out=${SYSTEM_BUILD_DIR:-"$repo_dir/build/system-build"}
prefix=${CROSS_COMPILE:-arm-none-eabi-}
qemu_name=qemu-10.2.1
qemu_checksum=a3717477d8e2c84d630bfffbc20f6cd3293eb45aa1e6dac6d0cc27689991c9e1
sysroot=${ARM11_SYSROOT:-"$repo_dir/build/system-sysroot"}
newlib=${NEWLIB_ROOT:-"$repo_dir/build/system-newlib/install/arm-none-eabi"}

mode=${1:-configure}
arch=${2:-arm}
target="$arch-softmmu"
targets="$target"
cache_arch="$arch"
board_arches="$arch"
executable="qemu-system-$arch"
case "$mode" in
    configure|system) ;;
    *) echo "Usage: $0 [configure|system] [arm|riscv32|i386|x86_64]" >&2; exit 2 ;;
esac
case "$arch" in
    arm|riscv32)
        board=ctr-virt
        board_dir="$repo_dir/system/$arch"
        archive_override=${QEMU_TCG_TARBALL:-}
        set -- "$repo_dir/system/$qemu_name-ctrboot.patch" \
            "$repo_dir/system/thread/$qemu_name-cooperative.patch" \
            "$repo_dir/system/thread/$qemu_name-coroutine.patch" \
            "$repo_dir/system/host/$qemu_name-storage.patch" \
            "$repo_dir/system/host/$qemu_name-os-headers.patch" \
            "$repo_dir/system/host/$qemu_name-runtime.patch" \
            "$repo_dir/system/host/$qemu_name-network.patch" \
            "$repo_dir/system/host/$qemu_name-portability.patch" \
            "$repo_dir/system/$arch/$qemu_name-virt.patch" \
            "$repo_dir/system/$qemu_name-ctrboot-display.patch"
        if [ "$arch" = arm ]; then
            set -- "$@" "$repo_dir/system/arm/$qemu_name-paged-ram.patch"
        fi
        ;;
    i386|x86_64)
        board=ctr-pc
        board_dir="$repo_dir/system/pc"
        cache_arch=pc
        target=pc-softmmu
        targets=i386-softmmu,x86_64-softmmu
        board_arches='i386 x86_64'
        qemu_name=qemu-9.2.4
        qemu_checksum=f3cc1c4eabfdb288218ac3e33763dbe9e276d8bc890b867a2335d58de2ddd39a
        archive_override=${QEMU_X86_TARBALL:-}
        set -- "$board_dir/$qemu_name-ctrboot.patch" "$board_dir/$qemu_name-paged-ram.patch"
        ;;
    *) echo "Usage: $0 [configure|system] [arm|riscv32|i386|x86_64]" >&2; exit 2 ;;
esac
set -- "$@" "$repo_dir/system/host/$qemu_name-high-fcram.patch" \
    "$repo_dir/system/host/$qemu_name-boot-profile.patch" \
    "$repo_dir/system/thread/$qemu_name-bounded-chains.patch"
archive=${archive_override:-"$out/$qemu_name.tar.xz"}
devices="$board_dir/$board.mak"

cc=$(command -v "${prefix}gcc") || {
    echo 'ARM EABI GCC is required. Set CROSS_COMPILE to its toolchain prefix.' >&2
    exit 1
}
prefix="$(CDPATH='' cd -- "$(dirname -- "$cc")" && pwd)/$(basename -- "$cc" gcc)"
if ! "${prefix}gcc" -dumpmachine | grep -qx 'arm-none-eabi'; then
    echo 'The CTR boot QEMU port requires an arm-none-eabi toolchain.' >&2
    exit 1
fi

# QEMU configures and builds from the object directory.
resolve_tool()
{
    tool=$(command -v "$1") || {
        printf 'Required build tool not found: %s\n' "$1" >&2
        return 1
    }
    case "$tool" in
        /*) printf '%s\n' "$tool" ;;
        *) printf '%s/%s\n' "$PWD" "$tool" ;;
    esac
}
python=$(resolve_tool "${PYTHON:-python3}")
ninja=$(resolve_tool "${NINJA:-ninja}")
PKG_CONFIG=$(resolve_tool "${PKG_CONFIG:-pkg-config}")
export PKG_CONFIG

mkdir -p "$out"
out=$(CDPATH='' cd -P -- "$out" && pwd -P)
cache_lock
cache_resolve_inputs
cache_dir_root="$out"
if [ "$cache_arch" != arm ]; then
    cache_dir_root="$out/$cache_arch"
    cache_check_dir "$cache_dir_root"
    mkdir -p "$cache_dir_root"
fi
temp="$cache_dir_root/.ctrboot-build-stage"
cache_check_dir "$temp"
if cache_protected "$temp" || { [ -d "$temp" ] && ! cache_remove "$temp"; }; then
    printf 'Cannot reuse staging directory %s\n' "$temp" >&2
    exit 1
fi
cache_mkdir "$temp"
trap 'cache_remove "$temp" || :' EXIT
trap 'exit 1' HUP INT TERM

if [ ! -f "$archive" ]; then
    if [ -n "$archive_override" ]; then
        echo "QEMU archive does not exist at $archive" >&2
        exit 1
    fi
    curl --fail --location --silent --show-error \
        "https://download.qemu.org/$qemu_name.tar.xz" -o "$temp/$qemu_name.tar.xz"
    printf '%s  %s\n' "$qemu_checksum" "$temp/$qemu_name.tar.xz" | sha256sum -c -
    mv "$temp/$qemu_name.tar.xz" "$archive"
fi
printf '%s  %s\n' "$qemu_checksum" "$archive" | sha256sum -c -

port_id=$(cat "$@" "$devices" | sha256sum | cut -c 1-16)
src="$cache_dir_root/$qemu_name-$port_id"
obj="$cache_dir_root/$target-$port_id"
cache_check_dir "$src"
cache_check_dir "$obj"
cache_prune incomplete
if [ ! -d "$src" ]; then
    # Use the prebuilt firmware under pc-bios.
    tar --exclude="$qemu_name/roms" -xf "$archive" -C "$temp"
    for port_patch do
        patch --directory "$temp/$qemu_name" --strip=1 < "$port_patch"
    done
    for board_arch in $board_arches; do
        cp "$devices" "$temp/$qemu_name/configs/devices/$board_arch-softmmu/$board.mak"
    done
    cache_mark "$temp/$qemu_name"
    mv -T -- "$temp/$qemu_name" "$src"
fi

# Build directly from the platform sources.
if [ ! -e "$src/ctrboot" ]; then
    ln -s "$repo_dir" "$src/ctrboot"
fi

sysroot=$(CDPATH='' cd -- "$sysroot" && pwd)
export CTRBOOT_LIBDIR="$sysroot/lib"
export PKG_CONFIG_LIBDIR="${ARM11_PKG_CONFIG_LIBDIR:-"$sysroot/lib/pkgconfig"}"
export PKG_CONFIG_PATH=
export PKG_CONFIG_SYSROOT_DIR="${ARM11_PKG_CONFIG_SYSROOT_DIR:-}"
if ! "$PKG_CONFIG" --print-errors --exists 'glib-2.0 >= 2.66.0' zlib pixman-1; then
    echo 'ARM EABI GLib, zlib, Pixman and libfdt are required.' >&2
    exit 1
fi

cflags='-mcpu=mpcore -marm -mfloat-abi=soft -mno-unaligned-access -mtp=soft -ftls-model=local-exec -D__CTRBOOT__ -fno-pic -fno-pie -fno-short-enums'
cflags="$cflags -D_POSIX_THREADS=200809L -D_POSIX_THREAD_PRIORITY_SCHEDULING=200809L -D_UNIX98_THREAD_MUTEX_ATTRIBUTES"
cflags="$cflags -D_POSIX_READER_WRITER_LOCKS=200809L -D_POSIX_TIMERS=200809L -D_POSIX_MONOTONIC_CLOCK=200809L"
if [ -d "$repo_dir/system/host/compat" ]; then
    cflags="$cflags -isystem $repo_dir/system/host/compat"
fi
if [ ! -f "$newlib/include/newlib.h" ] || [ ! -f "$newlib/lib/libc.a" ]; then
    echo 'Use the ARMv6K dynamic-reent Newlib from system/build-newlib.sh or set NEWLIB_ROOT.' >&2
    exit 1
fi
newlib=$(CDPATH='' cd -- "$newlib" && pwd)
thread_archive="$sysroot/lib/libctrboot-thread.a"
if [ "$repo_dir/system/thread/Thread.c" -nt "$thread_archive" ] ||
   [ "$repo_dir/system/thread/Thread.h" -nt "$thread_archive" ] ||
   [ "$repo_dir/system/thread/Context.S" -nt "$thread_archive" ]; then
    (
        cd "$repo_dir"
        CROSS_COMPILE="$prefix" NEWLIB_ROOT="$newlib" \
            THREAD_BUILD="$temp/thread-build" SYSTEM_SYSROOT="$temp/thread-sysroot" \
            sh system/thread/build.sh
    )
    thread_new=$(mktemp "$sysroot/lib/.ctrboot-thread.XXXXXX")
    if ! install -m 0644 "$temp/thread-sysroot/lib/libctrboot-thread.a" "$thread_new" ||
       ! mv -T "$thread_new" "$thread_archive"; then
        unlink "$thread_new"
        exit 1
    fi
fi
cflags="$cflags -D__DYNAMIC_REENT__ -ffunction-sections -fdata-sections -isystem $newlib/include -I$sysroot/include ${ARM11_EXTRA_CFLAGS:-}"
cflags="$cflags -ffile-prefix-map=$repo_dir=. -ffile-prefix-map=$src=$qemu_name -ffile-prefix-map=$obj=."
cflags="$cflags -ffile-prefix-map=$newlib=newlib -ffile-prefix-map=$sysroot=sysroot"
ldflags="-mcpu=mpcore -marm -mfloat-abi=soft -B$newlib/lib/ -nostartfiles -L$sysroot/lib"
case "$arch" in
    arm|i386|x86_64)
        ldflags="$ldflags -Wl,--defsym,__ctr_payload_limit=0x26500000"
        ;;
esac
ldflags="$ldflags ${ARM11_EXTRA_LDFLAGS:-}"
cache_mkdir "$obj"
cd "$obj"
set --
for board_arch in $board_arches; do
    set -- "$@" "--with-devices-$board_arch=$board"
done
# Release completed coroutine stacks to bound heap usage.
"$src/configure" --cross-prefix="$prefix" --python="$python" --ninja="$ninja" \
    --target-list="$targets" --without-default-features --without-default-devices \
    "$@" --enable-tcg --enable-fdt --enable-pixman --disable-docs --static \
    --enable-rng-none --disable-pie --disable-download --disable-werror --disable-coroutine-pool \
    --extra-cflags="$cflags" --extra-ldflags="$ldflags"
if [ "$mode" = system ]; then
    "$ninja" -j "${JOBS:-4}" "$executable"
    if ! "${prefix}objdump" -d --disassemble=flush_idcache_range "$executable" |
        grep -q '<ctr_host_sync_code_alias>'; then
        echo 'TCG cache flush does not call the ARM11 cache sync routine.' >&2
        exit 1
    fi
    "${prefix}objcopy" --strip-debug "$executable" "$temp/$executable.elf"
    mv -T -- "$temp/$executable.elf" "$out/$executable.elf"
    if cache_managed "$obj"; then
        touch "$temp/.ctrboot-built"
        mv -T -- "$temp/.ctrboot-built" "$obj/.ctrboot-built"
    fi
    cache_prune all
fi
