#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
cd "$(dirname "$0")/../.."

: "${CROSS_COMPILE:=arm-none-eabi-}"
: "${NEWLIB_ROOT:=build/system-newlib/install/arm-none-eabi}"
: "${SYSTEM_SYSROOT:=build/system-sysroot}"
: "${QEMU_SYSTEM_ARM:=qemu-system-arm}"
: "${PYTHON:=python3}"
: "${BUILD_DIR:=build}"
: "${CTR_UEFI_DIR:=../ctr-uefi}"
export CROSS_COMPILE NEWLIB_ROOT SYSTEM_SYSROOT QEMU_SYSTEM_ARM

build=$BUILD_DIR/test-arm11-thread
mkdir -p "$build"
sh system/thread/build.sh

link() {
    image=$1
    shift
    "${CROSS_COMPILE}gcc" -mcpu=mpcore -marm -mfloat-abi=soft -fno-short-enums -mtp=soft \
        -ftls-model=local-exec -O2 -ffreestanding -ffunction-sections -fdata-sections \
        -Wall -Wextra -Werror -D_GNU_SOURCE -D__DYNAMIC_REENT__ \
        -D_POSIX_THREADS=200809L -D_POSIX_TIMERS=200809L -D_POSIX_MONOTONIC_CLOCK=200809L \
        -Isystem/thread -Isystem/host -Iplatform/arm11 -Iconfig -Iinclude \
        -Isystem/host/compat -isystem "$NEWLIB_ROOT/include" \
        -L"$NEWLIB_ROOT/lib" -L"$SYSTEM_SYSROOT/lib" -nostartfiles \
        platform/arm11/Start.S system/host/Main.c system/host/Multicore.c system/host/Secondary.S \
        system/host/NewlibLocks.c system/host/L2Cache.c "$@" \
        -Wl,-T,system/host/Payload.ld,--gc-sections,-z,noexecstack \
        -Wl,--start-group -lctrboot-thread -lc -lgcc -Wl,--end-group -o "$image"
}

if [ "${1-}" = --hardware ]; then
    link "$build/ctrboot-mp.elf" -Wl,--defsym,__ctr_payload_limit=0x21800000 tests/arm11-thread/Hardware.c \
        platform/arm11/Display.c platform/arm11/SdFat.c config/diagnostic.c \
        system/host/Clock.c system/host/Files.c system/host/Memory.c system/host/Process.c
    exit 0
fi

mailbox=0x00901000
"${CROSS_COMPILE}gcc" -mcpu=mpcore -marm -DCTR_MP_BRIDGE -D_start=CtrFirmwareArm11Entry \
    -DCTR_MP_MAILBOX="$mailbox" -I"$CTR_UEFI_DIR/CtrPkg/Include" \
    -c "$CTR_UEFI_DIR/loader/arm11.S" -o "$build/firmware-arm11.o"

run() {
    name=$1 cpus=$2 parked=$3 responding=$4 online=$5 late=$6 layout=${7:-0}
    image="$build/threads-$name.elf"
    link "$image" -DTEST_PARKED_MASK="$parked" -DTEST_RESPOND_MASK="$responding" \
        -DTEST_ONLINE_MASK="$online" -DTEST_FCRAM_LAYOUT="$layout" \
        -DTEST_LATE_MASK="$late" -DCTR_MP_MAILBOX="$mailbox" -DCTR_MP_SCU_BASE=0x10100000 \
        -DCTR_MP_RAM_BASE=0x00000000 -DCTR_MP_RAM_END=0x08000000 \
        -DCTR_HOST_HIGH_FCRAM_BASE=0x08000000U -DCTR_HOST_HIGH_FCRAM_END=0x10000000U \
        -DCTR_HOST_HIGH_FCRAM_EXEC_BASE=0x20000000U \
        -Wl,--defsym,__ctr_payload_base=0x01000000,--defsym,__ctr_payload_limit=0x02000000 \
        -Wl,--undefined=Park tests/arm11-thread/Park.S tests/arm11-thread/Threads.c \
        system/host/Memory.c "$build/firmware-arm11.o"
    park=$("${CROSS_COMPILE}nm" "$image" | awk '$3 == "Park" { print "0x" $1 }')
    test -n "$park"
    "$PYTHON" tests/arm11-thread/check.py "$image" "$cpus" "$park" "$name"
}

run absent 4 0 0 1 0
run boot-only 4 1 1 1 0
run two 2 3 3 3 0
run sparse 4 5 5 5 8
run four 4 15 15 15 0
run upper-partition 4 15 15 15 0 1
run upper-full 4 15 15 15 0 2
run upper-near-limit 4 15 15 15 0 3
run stalled 4 7 3 3 0
