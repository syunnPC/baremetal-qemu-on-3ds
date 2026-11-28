#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
out=${SYSTEM_BUILD_DIR:-"$root/build/system-build"}/host-probe
prefix=${CROSS_COMPILE:-arm-none-eabi-}
newlib=${NEWLIB_ROOT:-"$root/build/system-newlib/install/arm-none-eabi"}

mkdir -p "$out"
out=$(CDPATH='' cd -- "$out" && pwd)
cd "$root"

for source in platform/arm11/Start.S platform/arm11/Display.c platform/arm11/SdFat.c \
              config/diagnostic.c system/host/Clock.c system/host/Files.c \
              system/host/Multicore.c system/host/Secondary.S \
              system/host/Directory.c system/host/Identity.c system/host/Memory.c system/host/Mapping.c \
              system/host/NewlibLocks.c system/host/Process.c; do
    "${prefix}gcc" -mcpu=mpcore -marm -mfloat-abi=soft -mno-unaligned-access -mtp=soft \
        -ftls-model=local-exec -fno-short-enums -ffunction-sections -fdata-sections \
        -std=gnu11 -O2 -ffreestanding -fno-pic -fno-pie -D_GNU_SOURCE -D__DYNAMIC_REENT__ \
        -D_POSIX_THREADS=200809L -D_POSIX_THREAD_PRIORITY_SCHEDULING=200809L \
        -D_UNIX98_THREAD_MUTEX_ATTRIBUTES -D_POSIX_READER_WRITER_LOCKS=200809L \
        -D_POSIX_TIMERS=200809L -D_POSIX_MONOTONIC_CLOCK=200809L \
        -Iinclude -Iconfig -Iplatform/arm11 -Isystem/thread \
        -isystem system/host/compat -isystem "$newlib/include" \
        -c "$source" -o "$out/$(basename "$source").o"
done
"${prefix}ar" rcs "$out/libctrboot-probe.a" "$out"/*.o
