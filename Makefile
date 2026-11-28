# SPDX-License-Identifier: GPL-2.0-or-later

.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

BUILD_DIR ?= build
CROSS_COMPILE ?= arm-none-eabi-
QEMU_SYSTEM_ARM ?= qemu-system-arm
QEMU_IMG ?= qemu-img
CLANG ?= clang
LLD ?= lld
NASM ?= nasm
PYTHON ?= python3
HOST_CC ?= cc
TCG_NATIVE_BUILD_DIR ?= $(BUILD_DIR)/tcg-native
SYSTEM_BUILD_DIR ?= $(BUILD_DIR)/system-build
ARM11_SYSROOT ?= $(BUILD_DIR)/system-sysroot
NEWLIB_BUILD_DIR ?= $(BUILD_DIR)/system-newlib
NEWLIB_ROOT ?= $(NEWLIB_BUILD_DIR)/install/arm-none-eabi
SYSTEM_ENV = CROSS_COMPILE="$(CROSS_COMPILE)" PYTHON="$(PYTHON)" \
	SYSTEM_BUILD_DIR="$(abspath $(SYSTEM_BUILD_DIR))" ARM11_SYSROOT="$(abspath $(ARM11_SYSROOT))" \
	NEWLIB_BUILD_DIR="$(abspath $(NEWLIB_BUILD_DIR))" NEWLIB_ROOT="$(abspath $(NEWLIB_ROOT))"
CTR_UEFI_DIR ?= ../ctr-uefi
CTRBOOT_DIR ?= ../ctrboot
CTR_UEFI_FIRM ?= $(CTR_UEFI_DIR)/build/ctr-uefi.firm
CTR_UEFI_MP_FIRM ?= $(CTR_UEFI_DIR)/build/ctr-uefi-mp.firm
CTRBOOT_EFI ?= $(CTRBOOT_DIR)/build/BOOTARM.EFI
CTRBOOT_GENFW ?= $(CTRBOOT_DIR)/build/edk2-tools/bin/GenFw
ARM11_THREAD_ENV = $(SYSTEM_ENV) BUILD_DIR="$(abspath $(BUILD_DIR))" \
	SYSTEM_SYSROOT="$(abspath $(ARM11_SYSROOT))" QEMU_SYSTEM_ARM="$(QEMU_SYSTEM_ARM)" \
	CTR_UEFI_DIR="$(abspath $(CTR_UEFI_DIR))"

ARM11_DIR := platform/arm11
ARM11_BUILD := $(BUILD_DIR)/tcg-arm11
ARM11_COMMON := $(addprefix $(ARM11_BUILD)/,Start.o Display.o Memory.o)
ARM11_PROGRAM := $(ARM11_COMMON) $(addprefix $(ARM11_BUILD)/,Runtime.o SdFat.o boot_options.o diagnostic.o)
ARM11_TCG_TEST := $(ARM11_COMMON) $(ARM11_BUILD)/TcgTest.o $(ARM11_BUILD)/Cases.o
ARM11_GUEST := $(ARM11_BUILD)/CRC32.BIN
ARM_PFLASH_BUILD := $(BUILD_DIR)/arm-pflash
ARM_UEFI_BUILD := $(BUILD_DIR)/arm-uefi
ARM_OPTICAL_BUILD := $(BUILD_DIR)/arm-optical
X86_64_TEST_BUILD := $(BUILD_DIR)/tests/x86_64
I386_TEST_BUILD := $(BUILD_DIR)/tests/i386
PC_TEST_ROMS := BIOS.BIN VGABIOS.BIN KVMVAPIC.BIN
X86_64_QEMU_ARCHIVE := $(or $(QEMU_X86_TARBALL),$(SYSTEM_BUILD_DIR)/qemu-9.2.4.tar.xz)
ARM_UEFI_QEMU_ARCHIVE := $(or $(QEMU_TCG_TARBALL),$(SYSTEM_BUILD_DIR)/qemu-10.2.1.tar.xz)
ARM11_DISPLAY_TEST := $(ARM11_COMMON) $(ARM11_BUILD)/DisplayTest.o
ARM11_FLAGS := -mcpu=mpcore -marm -mfloat-abi=soft -mno-unaligned-access
ARM11_CFLAGS := $(ARM11_FLAGS) -std=gnu11 -O2 -Wall -Wextra -Werror -ffreestanding \
	-fno-pic -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-ffile-prefix-map="$(CURDIR)=." -Iinclude -Itcg -Iconfig -I$(ARM11_DIR)
ARM11_LDFLAGS := $(ARM11_FLAGS) -nostdlib -static -Wl,-T,$(ARM11_DIR)/Payload.ld,--gc-sections,-z,noexecstack
TCG_NATIVE_LIB := $(TCG_NATIVE_BUILD_DIR)/libctrboot-tcg.a
TCG_NATIVE_INPUTS := tcg/build.sh $(wildcard tcg/*.c tcg/*.h tcg/compat/*.h \
	tcg/compat/*/*.h tcg/compat/*/*/*.h)

.PHONY: all system-deps-arm11 configure-system-arm11 system-arm11 tcg-arm11 test test-boot-options test-diagnostic test-tcg-arm11 test-ctrboot-handoff
.PHONY: test-arm11-thread test-arm11-mp-handoff test-system-arm11 test-system-arm11-display
.PHONY: test-system-arm11-pflash test-system-arm11-upper-ram
.PHONY: test-system-arm11-uefi
.PHONY: test-system-arm11-optical
.PHONY: test-system-arm11-paged
.PHONY: configure-system-riscv32 system-riscv32 test-system-riscv32
.PHONY: configure-system-x86_64 system-x86_64 test-system-x86_64
.PHONY: configure-system-i386 system-i386 test-system-i386
.PHONY: test-system-x86_64-paged-ram test-system-i386-paged-ram

all: system-i386 system-x86_64 system-riscv32 system-arm11

tcg-arm11: $(ARM11_BUILD)/ctrboot-tcg.elf $(ARM11_GUEST)

system-deps-arm11:
	$(SYSTEM_ENV) sh system/build-newlib.sh
	$(SYSTEM_ENV) SYSTEM_SYSROOT="$(abspath $(ARM11_SYSROOT))" sh system/thread/build.sh
	$(SYSTEM_ENV) sh system/build-storage-libs.sh
	$(SYSTEM_ENV) sh system/build-pixman.sh
	$(SYSTEM_ENV) sh system/build-glib.sh

configure-system-arm11:
	$(SYSTEM_ENV) sh system/build.sh configure

system-arm11:
	$(SYSTEM_ENV) sh system/build.sh system

configure-system-riscv32:
	$(SYSTEM_ENV) sh system/build.sh configure riscv32

system-riscv32:
	$(SYSTEM_ENV) sh system/build.sh system riscv32

configure-system-x86_64:
	$(SYSTEM_ENV) sh system/build.sh configure x86_64

system-x86_64:
	$(SYSTEM_ENV) sh system/build.sh system x86_64

configure-system-i386:
	$(SYSTEM_ENV) sh system/build.sh configure i386

system-i386:
	$(SYSTEM_ENV) sh system/build.sh system i386

$(X86_64_TEST_BUILD)/X86DISK.IMG: X86_BOOT_FLAGS := -DCTRBOOT_TEST_X86_64
$(X86_64_TEST_BUILD)/X86DISK.IMG $(I386_TEST_BUILD)/X86DISK.IMG: tests/guest-reference/x86-boot.asm Makefile
	mkdir -p "$(@D)"
	"$(NASM)" $(X86_BOOT_FLAGS) -Werror -f bin "$<" -o "$@"

$(X86_64_TEST_BUILD)/X86PAGED.IMG: X86_BOOT_FLAGS := -DCTRBOOT_TEST_X86_64 -DCTRBOOT_TEST_PAGED
$(I386_TEST_BUILD)/X86PAGED.IMG: X86_BOOT_FLAGS := -DCTRBOOT_TEST_PAGED
$(X86_64_TEST_BUILD)/X86PAGED.IMG $(I386_TEST_BUILD)/X86PAGED.IMG: tests/guest-reference/x86-boot.asm Makefile
	mkdir -p "$(@D)"
	"$(NASM)" $(X86_BOOT_FLAGS) -Werror -f bin "$<" -o "$@"

$(X86_64_TEST_BUILD)/BIOS.BIN: $(X86_64_QEMU_ARCHIVE)
	mkdir -p "$(@D)"
	tar -xOf "$<" qemu-9.2.4/pc-bios/bios-256k.bin > "$@"

$(X86_64_TEST_BUILD)/VGABIOS.BIN: $(X86_64_QEMU_ARCHIVE)
	mkdir -p "$(@D)"
	tar -xOf "$<" qemu-9.2.4/pc-bios/vgabios-stdvga.bin > "$@"

$(X86_64_TEST_BUILD)/KVMVAPIC.BIN: $(X86_64_QEMU_ARCHIVE)
	mkdir -p "$(@D)"
	tar -xOf "$<" qemu-9.2.4/pc-bios/kvmvapic.bin > "$@"

$(addprefix $(I386_TEST_BUILD)/,$(PC_TEST_ROMS)): $(I386_TEST_BUILD)/%.BIN: $(X86_64_TEST_BUILD)/%.BIN
	mkdir -p "$(@D)"
	cp "$<" "$@"

.PHONY: test-system-i386-optical test-system-i386-qcow2

$(I386_TEST_BUILD)/qcow2/BOOT.IMG: tests/guest-reference/qcow2-boot.asm
	mkdir -p "$(@D)"
	"$(NASM)" -Werror -f bin "$<" -o "$@"

$(I386_TEST_BUILD)/QCOWTEST.ISO: $(I386_TEST_BUILD)/qcow2/BOOT.IMG
	xorriso -as mkisofs -V CTRBOOT_QCOW -b BOOT.IMG -no-emul-boot -boot-load-size 4 -o "$@" "$(<D)"

test-system-i386-qcow2: system-i386 $(I386_TEST_BUILD)/QCOWTEST.ISO \
		$(CTRBOOT_EFI) $(CTR_UEFI_MP_FIRM)
	$(MAKE) $(addprefix $(I386_TEST_BUILD)/,$(PC_TEST_ROMS))
	"$(PYTHON)" tests/ctrboot-qcow2.py --qemu "$(QEMU_SYSTEM_ARM)" --qemu-img "$(QEMU_IMG)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-i386.elf" "$(I386_TEST_BUILD)/QCOWTEST.ISO"

$(I386_TEST_BUILD)/optical/BOOT.IMG: tests/guest-reference/x86-boot.asm Makefile
	mkdir -p "$(@D)"
	"$(NASM)" -DCTRBOOT_TEST_OPTICAL -Werror -f bin "$<" -o "$@"

$(I386_TEST_BUILD)/BOOTTEST.ISO: $(I386_TEST_BUILD)/optical/BOOT.IMG
	xorriso -as mkisofs -V CTRBOOT_PC -b BOOT.IMG -no-emul-boot -boot-load-size 4 \
		-boot-info-table -o "$@" "$(<D)"

test-system-i386-optical: system-i386 $(I386_TEST_BUILD)/BOOTTEST.ISO
	$(MAKE) $(addprefix $(I386_TEST_BUILD)/,$(PC_TEST_ROMS))
	"$(PYTHON)" tests/ctrboot-handoff.py --system-pc-optical --timeout 120 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-i386.elf" "$(I386_TEST_BUILD)/BOOTTEST.ISO"

test-system-x86_64: system-x86_64
	$(MAKE) $(addprefix $(X86_64_TEST_BUILD)/,$(PC_TEST_ROMS) X86DISK.IMG)
	"$(PYTHON)" tests/ctrboot-handoff.py --system-pc x86_64 --timeout 180 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-x86_64.elf" "$(X86_64_TEST_BUILD)/X86DISK.IMG"

test-system-i386: system-i386
	$(MAKE) $(addprefix $(I386_TEST_BUILD)/,$(PC_TEST_ROMS) X86DISK.IMG)
	"$(PYTHON)" tests/ctrboot-handoff.py --system-pc i386 --timeout 180 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-i386.elf" "$(I386_TEST_BUILD)/X86DISK.IMG"

test-system-x86_64-paged-ram: system-x86_64
	$(MAKE) $(addprefix $(X86_64_TEST_BUILD)/,$(PC_TEST_ROMS) X86PAGED.IMG)
	"$(PYTHON)" tests/ctrboot-paged-ram.py --pc x86_64 --timeout 180 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-x86_64.elf" "$(X86_64_TEST_BUILD)/X86PAGED.IMG"

test-system-i386-paged-ram: system-i386
	$(MAKE) $(addprefix $(I386_TEST_BUILD)/,$(PC_TEST_ROMS) X86PAGED.IMG)
	"$(PYTHON)" tests/ctrboot-paged-ram.py --pc i386 --timeout 180 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-i386.elf" "$(I386_TEST_BUILD)/X86PAGED.IMG"

$(BUILD_DIR)/guest-reference/kernel.elf: tests/guest-reference/start.S tests/guest-reference/crc32.c
$(BUILD_DIR)/guest-reference/gpu.elf: tests/guest-reference/start.S tests/guest-reference/virtio-gpu.c
$(BUILD_DIR)/guest-reference/input-arm.elf: tests/guest-reference/start.S tests/guest-reference/virtio-input.c tests/guest-reference/virtio-gpu.c
$(BUILD_DIR)/guest-reference/input-arm.elf: ARM_GUEST_FLAGS = -DCTRBOOT_TEST_INPUT_GRAPHICS
$(BUILD_DIR)/guest-reference/kernel.elf $(BUILD_DIR)/guest-reference/gpu.elf $(BUILD_DIR)/guest-reference/input-arm.elf:
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" -mcpu=cortex-a15 -marm -mfloat-abi=soft -O2 -ffreestanding -nostdlib -Wall -Wextra -Werror \
		$(ARM_GUEST_FLAGS) -Wl,-e,_start,-Ttext-segment,0x40100000,-Ttext,0x40110000 $^ -o "$@"

test-system-arm11: system-arm11 $(BUILD_DIR)/guest-reference/kernel.elf
	"$(PYTHON)" tests/ctrboot-handoff.py --system-guest --timeout 90 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf" "$(BUILD_DIR)/guest-reference/kernel.elf"

test-system-arm11-display: system-arm11 $(BUILD_DIR)/guest-reference/gpu.elf
	"$(PYTHON)" tests/ctrboot-handoff.py --system-display --timeout 120 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf" "$(BUILD_DIR)/guest-reference/gpu.elf"
	"$(PYTHON)" tests/ctrboot-handoff.py --system-display-stacked --timeout 120 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf" "$(BUILD_DIR)/guest-reference/gpu.elf"

$(BUILD_DIR)/guest-reference/pflash-upper.elf: PFLASH_TEST_FLAGS = -DCTRBOOT_TEST_UPPER
$(BUILD_DIR)/guest-reference/pflash.elf $(BUILD_DIR)/guest-reference/pflash-upper.elf: tests/guest-reference/pflash-start.S tests/guest-reference/pflash.c tests/guest-reference/pflash.ld Makefile
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" -mcpu=cortex-a15 -marm -mfloat-abi=soft -O2 -ffreestanding -nostdlib -Wall -Wextra -Werror \
		$(PFLASH_TEST_FLAGS) -Wl,-T,tests/guest-reference/pflash.ld,-z,noexecstack $(filter %.S %.c,$^) -o "$@"

$(ARM_PFLASH_BUILD)/ARMFLASH.BIN: $(BUILD_DIR)/guest-reference/pflash.elf
$(ARM_PFLASH_BUILD)/UPPERFLASH.BIN: $(BUILD_DIR)/guest-reference/pflash-upper.elf
$(ARM_PFLASH_BUILD)/ARMFLASH.BIN $(ARM_PFLASH_BUILD)/UPPERFLASH.BIN:
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)objcopy" -O binary --gap-fill=0xff --pad-to=0x40000 "$<" "$@"

$(ARM_PFLASH_BUILD)/ARMDISK.IMG: Makefile
	mkdir -p "$(@D)"
	printf '%s\n' 'from pathlib import Path' 'import sys' \
		'sector = bytes((i * 37 + (i >> 8) * 11 + 0x5d) & 255 for i in range(512))' \
		'Path(sys.argv[1]).write_bytes(bytes(17 * 512) + sector + bytes(14 * 512))' | "$(PYTHON)" - "$@"

test-system-arm11-pflash: system-arm11 $(addprefix $(ARM_PFLASH_BUILD)/,ARMFLASH.BIN ARMDISK.IMG)
	"$(PYTHON)" tests/ctrboot-handoff.py --system-pflash --timeout 120 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf" "$(ARM_PFLASH_BUILD)/ARMFLASH.BIN" \
		"$(ARM_PFLASH_BUILD)/ARMDISK.IMG"

test-system-arm11-upper-ram: system-arm11 $(addprefix $(ARM_PFLASH_BUILD)/,ARMFLASH.BIN UPPERFLASH.BIN ARMDISK.IMG)
	"$(PYTHON)" tests/ctrboot-handoff.py --system-pflash --upper-fcram new --timeout 120 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf" "$(ARM_PFLASH_BUILD)/UPPERFLASH.BIN" "$(ARM_PFLASH_BUILD)/ARMDISK.IMG"
	for mode in old unverified; do \
		"$(PYTHON)" tests/ctrboot-handoff.py --system-pflash --upper-fcram "$$mode" --timeout 120 --qemu "$(QEMU_SYSTEM_ARM)" \
			--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
			"$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf" "$(ARM_PFLASH_BUILD)/ARMFLASH.BIN" "$(ARM_PFLASH_BUILD)/ARMDISK.IMG" || exit $$?; \
	done

$(ARM_UEFI_BUILD)/ARMUEFI.FD: system/arm/uefi/build.sh $(ARM_UEFI_QEMU_ARCHIVE)
	mkdir -p "$(@D)"
	CROSS_COMPILE="$(CROSS_COMPILE)" HOST_CC="$(HOST_CC)" PYTHON="$(PYTHON)" bash "$<" "$(ARM_UEFI_QEMU_ARCHIVE)" "$@"

$(CTRBOOT_GENFW):
	$(MAKE) -C "$(CTRBOOT_DIR)" build/edk2-tools/bin/GenFw

$(BUILD_DIR)/guest-reference/uefi-gop.elf: tests/guest-reference/uefi-gop.c Makefile
$(BUILD_DIR)/guest-reference/uefi-optical.elf: UEFI_APP_FLAGS := -DCTRBOOT_TEST_OPTICAL
$(BUILD_DIR)/guest-reference/uefi-optical.elf: tests/guest-reference/uefi-gop.c tests/guest-reference/uefi-optical.c Makefile
$(addprefix $(BUILD_DIR)/guest-reference/,uefi-gop.elf uefi-optical.elf):
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" -mcpu=cortex-a15 -mthumb -mfloat-abi=soft -mword-relocations \
		-O2 -ffreestanding -fshort-wchar -fno-pic -fno-asynchronous-unwind-tables -nostdlib -Wall -Wextra -Werror \
		-I"$(CTRBOOT_DIR)/third_party/edk2/MdePkg/Include" -I"$(CTRBOOT_DIR)/third_party/edk2/MdePkg/Include/Arm" \
		$(UEFI_APP_FLAGS) -Wl,-Ttext=0,-e,UefiMain,--emit-relocs,-z,noexecstack $(filter %.c,$^) -o "$@"

$(addprefix $(BUILD_DIR)/guest-reference/,uefi-gop.efi uefi-optical.efi): $(BUILD_DIR)/guest-reference/%.efi: $(BUILD_DIR)/guest-reference/%.elf $(CTRBOOT_GENFW)
	cd "$(@D)" && "$(abspath $(CTRBOOT_GENFW))" -e UEFI_APPLICATION -o "$(@F)" "$(<F)"

$(ARM_UEFI_BUILD)/ARMESP.IMG: tests/guest-reference/uefi-drive.py $(BUILD_DIR)/guest-reference/uefi-gop.efi
	mkdir -p "$(@D)"
	"$(PYTHON)" "$<" "$@" "$(BUILD_DIR)/guest-reference/uefi-gop.efi"

test-system-arm11-uefi: system-arm11
	$(MAKE) $(addprefix $(ARM_UEFI_BUILD)/,ARMUEFI.FD ARMESP.IMG)
	"$(PYTHON)" tests/ctrboot-handoff.py --system-uefi --timeout 120 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf" "$(ARM_UEFI_BUILD)/ARMUEFI.FD" "$(ARM_UEFI_BUILD)/ARMESP.IMG"

$(ARM_OPTICAL_BUILD)/ARMBOOT.ISO: tests/guest-reference/uefi-iso.py $(BUILD_DIR)/guest-reference/uefi-optical.efi
	mkdir -p "$(@D)"
	"$(PYTHON)" "$<" "$@" "$(BUILD_DIR)/guest-reference/uefi-optical.efi"

test-system-arm11-optical: system-arm11
	$(MAKE) "$(ARM_UEFI_BUILD)/ARMUEFI.FD" "$(ARM_OPTICAL_BUILD)/ARMBOOT.ISO"
	"$(PYTHON)" tests/ctrboot-handoff.py --system-optical --timeout 120 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf" "$(ARM_UEFI_BUILD)/ARMUEFI.FD" "$(ARM_OPTICAL_BUILD)/ARMBOOT.ISO"

$(BUILD_DIR)/guest-reference/riscv32-none-elf.elf: tests/guest-reference/start.S tests/guest-reference/crc32.c Makefile
$(BUILD_DIR)/guest-reference/input-riscv32.elf: tests/guest-reference/start.S tests/guest-reference/virtio-input.c tests/guest-reference/virtio-gpu.c Makefile
$(BUILD_DIR)/guest-reference/input-riscv32.elf: RISCV_GUEST_FLAGS = -DCTRBOOT_TEST_INPUT_GRAPHICS
$(BUILD_DIR)/guest-reference/riscv32-none-elf.elf $(BUILD_DIR)/guest-reference/input-riscv32.elf:
	mkdir -p "$(@D)"
	"$(CLANG)" --target=riscv32-none-elf -march=rv32imac -mabi=ilp32 -mcmodel=medany \
		-O2 -ffreestanding -nostdlib -static "-fuse-ld=$(LLD)" \
		$(RISCV_GUEST_FLAGS) -Wl,-e,_start,--image-base,0x801f0000,-Ttext,0x80200000 $(filter %.S %.c,$^) -o "$@"

test-system-riscv32: system-riscv32 $(BUILD_DIR)/guest-reference/riscv32-none-elf.elf
	"$(PYTHON)" tests/ctrboot-handoff.py --system-arch riscv32 --timeout 90 --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-riscv32.elf" "$(BUILD_DIR)/guest-reference/riscv32-none-elf.elf"

.PHONY: test-sd-swap test-sd-swap-image test-ctr-input
test: test-boot-options test-diagnostic test-sd-swap test-tcg-arm11 test-ctr-input

.PHONY: test-ctr-l2
test: test-ctr-l2
test-ctr-l2: $(BUILD_DIR)/ctr-l2-test
	"$<"

$(BUILD_DIR)/ctr-l2-test: tests/ctr-l2-test.c system/host/L2Cache.c system/host/L2Cache.h $(ARM11_DIR)/CtrArm11Clock.h include/CtrMpHandoff.h
	mkdir -p "$(@D)"
	"$(HOST_CC)" -std=c11 -O2 -Wall -Wextra -Werror -Iinclude -I$(ARM11_DIR) -o "$@" "$<"

test-sd-swap: $(BUILD_DIR)/sd-swap-test
	"$<"

test-sd-swap-image: $(BUILD_DIR)/sd-swap-test
	"$(PYTHON)" tests/sd-swap-image.py "$<"

test-ctr-input: $(BUILD_DIR)/ctr-input-test
	"$<"

test-system-arm11-paged: system-arm11 $(BUILD_DIR)/guest-reference/paged-arm.elf
	"$(PYTHON)" tests/ctrboot-paged-ram.py --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)" \
		"$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf" "$(BUILD_DIR)/guest-reference/paged-arm.elf"

test-tcg-arm11: $(ARM11_BUILD)/tcg-test.elf $(ARM11_BUILD)/display-test.elf
	"$(PYTHON)" $(ARM11_DIR)/test.py --qemu "$(QEMU_SYSTEM_ARM)" $^

test-boot-options: $(BUILD_DIR)/boot-options-test
	"$<"

test-diagnostic: $(BUILD_DIR)/diagnostic-test
	"$<"

test-ctrboot-handoff: $(ARM11_BUILD)/ctrboot-tcg.elf $(ARM11_GUEST)
	"$(PYTHON)" tests/ctrboot-handoff.py --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_FIRM)" \
		--loader "$(CTRBOOT_EFI)" $^

test-arm11-thread:
	$(ARM11_THREAD_ENV) sh tests/arm11-thread/run.sh

test-arm11-mp-handoff:
	$(ARM11_THREAD_ENV) sh tests/arm11-thread/run.sh --hardware
	"$(PYTHON)" tests/ctrboot-handoff.py --mp-probe normal --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_FIRM)" \
		--loader "$(CTRBOOT_EFI)" "$(BUILD_DIR)/test-arm11-thread/ctrboot-mp.elf"
	"$(PYTHON)" tests/ctrboot-handoff.py --mp-probe smp --qemu "$(QEMU_SYSTEM_ARM)" \
		--ctr-uefi-dir "$(CTR_UEFI_DIR)" --firm "$(CTR_UEFI_MP_FIRM)" \
		--loader "$(CTRBOOT_EFI)" "$(BUILD_DIR)/test-arm11-thread/ctrboot-mp.elf"

$(ARM11_BUILD)/%.o: $(ARM11_DIR)/%.c Makefile
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" $(ARM11_CFLAGS) -MMD -MP -c -o "$@" "$<"

$(ARM11_BUILD)/%.o: config/%.c Makefile
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" $(ARM11_CFLAGS) -MMD -MP -c -o "$@" "$<"

$(BUILD_DIR)/boot-options-test: config/boot_options.c config/boot_options_test.c config/boot_options.h Makefile
	mkdir -p "$(@D)"
	"$(HOST_CC)" -std=c11 -O2 -Wall -Wextra -Werror -o "$@" $(filter %.c,$^)

$(BUILD_DIR)/display-scale-test: tests/display-scale-test.c system/host/DisplayScale.h
	mkdir -p "$(@D)"
	"$(HOST_CC)" -std=c11 -O2 -Wall -Wextra -Werror $$(pkg-config --cflags pixman-1) \
		-o "$@" "$<" $$(pkg-config --libs pixman-1)

.PHONY: test-display-scale
test-display-scale: $(BUILD_DIR)/display-scale-test
	"$<"

$(BUILD_DIR)/diagnostic-test: config/diagnostic.c config/diagnostic_test.c config/diagnostic.h $(ARM11_DIR)/Display.h Makefile
	mkdir -p "$(@D)"
	"$(HOST_CC)" -std=c11 -O2 -Wall -Wextra -Werror -I$(ARM11_DIR) -o "$@" $(filter %.c,$^)

$(BUILD_DIR)/sd-swap-test: tests/sd-swap-test.c $(ARM11_DIR)/SdFat.c $(ARM11_DIR)/SdFat.h $(ARM11_DIR)/CtrArm11Clock.h include/CtrSdMailbox.h
	mkdir -p "$(@D)"
	"$(HOST_CC)" -std=c11 -O2 -Wall -Wextra -Werror -Iinclude -I$(ARM11_DIR) -o "$@" "$<"

$(BUILD_DIR)/ctr-input-test: tests/ctr-input-test.c system/host/Input.c system/host/Input.h system/host/Host.h system/host/Keyboard.c system/host/KeyboardFont.h $(ARM11_DIR)/CtrArm11Clock.h
	mkdir -p "$(@D)"
	"$(HOST_CC)" -std=c11 -O2 -Wall -Wextra -Werror -Iinclude -I$(ARM11_DIR) -o "$@" "$<" system/host/Keyboard.c

$(BUILD_DIR)/guest-reference/PS2INPUT.IMG: tests/guest-reference/ps2-input.asm
	mkdir -p "$(@D)"
	"$(NASM)" -f bin "$<" -o "$@"

.PHONY: test-native-guest-input
test-native-guest-input: $(addprefix $(BUILD_DIR)/guest-reference/,input-arm.elf input-riscv32.elf PS2INPUT.IMG) \
		$(addprefix $(X86_64_TEST_BUILD)/,BIOS.BIN VGABIOS.BIN) \
		$(addprefix $(I386_TEST_BUILD)/,BIOS.BIN VGABIOS.BIN)
	"$(PYTHON)" tests/guest-input.py arm "$(BUILD_DIR)/guest-reference/input-arm.elf"
	"$(PYTHON)" tests/guest-input.py riscv32 "$(BUILD_DIR)/guest-reference/input-riscv32.elf"
	"$(PYTHON)" tests/guest-input.py i386 "$(BUILD_DIR)/guest-reference/PS2INPUT.IMG" --roms "$(I386_TEST_BUILD)"
	"$(PYTHON)" tests/guest-input.py x86_64 "$(BUILD_DIR)/guest-reference/PS2INPUT.IMG" --roms "$(X86_64_TEST_BUILD)"

INPUT_TEST_HANDOFF = --qemu "$(QEMU_SYSTEM_ARM)" --ctr-uefi-dir "$(CTR_UEFI_DIR)" \
	--firm "$(CTR_UEFI_MP_FIRM)" --loader "$(CTRBOOT_EFI)"

.PHONY: test-system-guest-input
test-system-guest-input: system-arm11 system-riscv32 system-i386 system-x86_64 \
		$(addprefix $(BUILD_DIR)/guest-reference/,input-arm.elf input-riscv32.elf PS2INPUT.IMG)
	$(MAKE) $(addprefix $(X86_64_TEST_BUILD)/,$(PC_TEST_ROMS)) \
		$(addprefix $(I386_TEST_BUILD)/,$(PC_TEST_ROMS))
	"$(PYTHON)" tests/guest-input.py arm "$(BUILD_DIR)/guest-reference/input-arm.elf" $(INPUT_TEST_HANDOFF) \
		--payload "$(SYSTEM_BUILD_DIR)/qemu-system-arm.elf"
	"$(PYTHON)" tests/guest-input.py riscv32 "$(BUILD_DIR)/guest-reference/input-riscv32.elf" $(INPUT_TEST_HANDOFF) \
		--payload "$(SYSTEM_BUILD_DIR)/qemu-system-riscv32.elf"
	"$(PYTHON)" tests/guest-input.py i386 "$(BUILD_DIR)/guest-reference/PS2INPUT.IMG" $(INPUT_TEST_HANDOFF) \
		--payload "$(SYSTEM_BUILD_DIR)/qemu-system-i386.elf" --roms "$(I386_TEST_BUILD)"
	"$(PYTHON)" tests/guest-input.py x86_64 "$(BUILD_DIR)/guest-reference/PS2INPUT.IMG" $(INPUT_TEST_HANDOFF) \
		--payload "$(SYSTEM_BUILD_DIR)/qemu-system-x86_64.elf" --roms "$(X86_64_TEST_BUILD)"

$(BUILD_DIR)/guest-reference/paged-arm.elf: tests/guest-reference/paged-arm.S
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" -mcpu=cortex-a15 -marm -mfloat-abi=soft -nostdlib \
		-Wl,-e,_start,-Ttext-segment,0x40100000,-Ttext,0x40110000 "$<" -o "$@"

$(ARM11_BUILD)/TcgTest.o: tests/guest-flat/TcgTest.c Makefile
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" $(ARM11_CFLAGS) -MMD -MP -c -o "$@" "$<"

$(ARM11_BUILD)/Cases.o: tests/guest-flat/Cases.S Makefile
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" $(ARM11_FLAGS) -c -o "$@" "$<"

$(ARM11_BUILD)/crc32.o: tests/guest-flat/crc32.S Makefile
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" -mcpu=arm1176jzf-s -marm -c -o "$@" "$<"

$(ARM11_GUEST): $(ARM11_BUILD)/crc32.o
	"$(CROSS_COMPILE)objcopy" -O binary -j .text "$<" "$@"

$(ARM11_BUILD)/Start.o: $(ARM11_DIR)/Start.S Makefile
	mkdir -p "$(@D)"
	"$(CROSS_COMPILE)gcc" $(ARM11_FLAGS) -c -o "$@" "$<"

$(TCG_NATIVE_LIB): $(TCG_NATIVE_INPUTS) $(QEMU_TCG_TARBALL) Makefile
	CROSS_COMPILE="$(CROSS_COMPILE)" PYTHON="$(PYTHON)" TCG_NATIVE_BUILD_DIR="$(TCG_NATIVE_BUILD_DIR)" sh tcg/build.sh

$(ARM11_BUILD)/ctrboot-tcg.elf: $(ARM11_PROGRAM) $(TCG_NATIVE_LIB) $(ARM11_DIR)/Payload.ld
	"$(CROSS_COMPILE)gcc" $(ARM11_LDFLAGS) -o "$@" $(ARM11_PROGRAM) "$(TCG_NATIVE_LIB)" -lgcc

$(ARM11_BUILD)/tcg-test.elf: $(ARM11_TCG_TEST) $(TCG_NATIVE_LIB) $(ARM11_DIR)/Payload.ld
	"$(CROSS_COMPILE)gcc" $(ARM11_LDFLAGS) -o "$@" $(ARM11_TCG_TEST) "$(TCG_NATIVE_LIB)" -lgcc

$(ARM11_BUILD)/display-test.elf: $(ARM11_DISPLAY_TEST) $(ARM11_DIR)/Payload.ld
	"$(CROSS_COMPILE)gcc" $(ARM11_LDFLAGS) -o "$@" $(ARM11_DISPLAY_TEST) -lgcc

-include $(sort $(ARM11_PROGRAM:.o=.d) $(ARM11_TCG_TEST:.o=.d) $(ARM11_DISPLAY_TEST:.o=.d))
