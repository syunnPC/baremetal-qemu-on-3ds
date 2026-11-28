#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

: "${CROSS_COMPILE:=arm-none-eabi-}"
: "${NEWLIB_ROOT:=build/system-newlib/install/arm-none-eabi}"
: "${SYSTEM_SYSROOT:=build/system-sysroot}"
: "${THREAD_BUILD:=build/system-thread}"

mkdir -p "$THREAD_BUILD" "$SYSTEM_SYSROOT/lib"

"${CROSS_COMPILE}gcc" -mcpu=mpcore -marm -mfloat-abi=soft -fno-short-enums -mtp=soft \
    -ffreestanding -fno-unwind-tables -fno-asynchronous-unwind-tables \
    -ffunction-sections -fdata-sections -O2 -Wall -Wextra -Werror \
    -D_GNU_SOURCE -D__DYNAMIC_REENT__ \
    -D_POSIX_THREADS=200809L -D_POSIX_THREAD_PRIORITY_SCHEDULING=200809L \
    -D_UNIX98_THREAD_MUTEX_ATTRIBUTES -D_POSIX_READER_WRITER_LOCKS=200809L \
    -D_POSIX_TIMERS=200809L -D_POSIX_MONOTONIC_CLOCK=200809L \
    -Isystem/host -Isystem/host/compat -isystem "$NEWLIB_ROOT/include" \
    -c system/thread/Thread.c -o "$THREAD_BUILD/Thread.o"
"${CROSS_COMPILE}gcc" -mcpu=mpcore -marm -mfloat-abi=soft \
    -c system/thread/Context.S -o "$THREAD_BUILD/Context.o"
"${CROSS_COMPILE}ar" rcs "$SYSTEM_SYSROOT/lib/libctrboot-thread.a" \
    "$THREAD_BUILD/Thread.o" "$THREAD_BUILD/Context.o"
