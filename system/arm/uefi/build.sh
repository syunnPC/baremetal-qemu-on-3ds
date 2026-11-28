#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

archive=$1
output=$2
qemu_name=qemu-10.2.1
checksum=a3717477d8e2c84d630bfffbc20f6cd3293eb45aa1e6dac6d0cc27689991c9e1
prefix=${CROSS_COMPILE:-arm-none-eabi-}
compiler=$(command -v "${prefix}gcc")
compiler_dir=$(CDPATH='' cd -- "$(dirname -- "$compiler")" && pwd -P)
python=$(command -v "${PYTHON:-python3}") || {
    printf 'Required build tool not found: %s\n' "${PYTHON:-python3}" >&2
    exit 1
}
case "$python" in
    /*) ;;
    *) python="$PWD/$python" ;;
esac
printf '%s  %s\n' "$checksum" "$archive" | sha256sum -c -

work=$(mktemp -d "${TMPDIR:-/tmp}/ctrboot-arm-uefi.XXXXXX")
trap 'rm -r -- "$work"' EXIT
trap 'exit 1' HUP INT TERM

tar --strip-components=3 -xf "$archive" -C "$work" "$qemu_name/roms/edk2"
"$python" - "$work" <<'PY'
from pathlib import Path
import sys

root = Path(sys.argv[1])
for name, changes in (
    ("ArmVirtPkg/Library/QemuVirtMemInfoLib/QemuVirtMemInfoPeiLibConstructor.c",
     [("128 MB of memory", "16 MiB of memory"),
      ("NewSize >= SIZE_128MB", "NewSize >= SIZE_16MB")]),
    ("ArmVirtPkg/MemoryInitPei/MemoryInitPeim.c",
     [("first 128 MiB of DRAM", "first 16 MiB of DRAM"),
      ("+ SIZE_128MB", "+ SIZE_16MB")]),
    ("ArmVirtPkg/ArmVirtQemu.dsc",
     [("[BuildOptions]\n",
       "[BuildOptions]\n"
       "  # Keep local build paths out of release firmware modules.\n"
       "  GCC:RELEASE_GCC5_ARM_CC_FLAGS = -ffile-prefix-map=$(WORKSPACE)=.\n"
       "  RELEASE_GCC5_ARM_GENFW_FLAGS = -z\n"),
      ("PcdSystemMemoryUefiRegionSize|0x04000000",
       "PcdSystemMemoryUefiRegionSize|0x00e00000"),
      ("[Components.AARCH64]\n  MdeModulePkg/Universal/Acpi/BootGraphicsResourceTableDxe",
       "[Components.ARM]\n"
       "  MdeModulePkg/Universal/Acpi/AcpiTableDxe/AcpiTableDxe.inf {\n"
       "    <LibraryClasses>\n"
       "      NULL|EmbeddedPkg/Library/PlatformHasAcpiLib/PlatformHasAcpiLib.inf\n"
       "  }\n\n"
       "[Components.ARM, Components.AARCH64]\n"
       "  MdeModulePkg/Universal/Acpi/BootGraphicsResourceTableDxe")]),
    ("ArmVirtPkg/ArmVirtQemuFvMain.fdf.inc",
     [("!if $(ARCH) == AARCH64\n  INF MdeModulePkg/Universal/Acpi/AcpiTableDxe",
       "  INF MdeModulePkg/Universal/Acpi/AcpiTableDxe"),
      ("  INF OvmfPkg/AcpiPlatformDxe/AcpiPlatformDxe.inf\n!endif",
       "  INF OvmfPkg/AcpiPlatformDxe/AcpiPlatformDxe.inf")]),
    ("OvmfPkg/PlatformHasAcpiDtDxe/PlatformHasAcpiDtDxe.c",
     [("  if ((MAX_UINTN == MAX_UINT64) &&\n      !PcdGetBool (PcdForceNoAcpi) &&",
       "  if (!PcdGetBool (PcdForceNoAcpi) &&"),
      ("    // Only make ACPI available on 64-bit systems, and only if QEMU generates\n"
       "    // (a subset of) the ACPI tables.",
       "    // Only expose ACPI when QEMU supplies the table loader.")]),
    ("OvmfPkg/QemuRamfbDxe/QemuRamfb.c",
     [("    1024, // HorizontalResolution\n    768,  // VerticalResolution\n",
       "    1024, // HorizontalResolution\n    768,  // VerticalResolution\n"
       "  },{\n    0,    // Version\n    400,  // HorizontalResolution\n"
       "    480,  // VerticalResolution\n")]),
):
    path = root / name
    source = path.read_text(encoding="utf-8")
    for old, new in changes:
        if source.count(old) != 1:
            sys.exit(f"Unexpected ArmVirt source in {name}")
        source = source.replace(old, new)
    path.write_text(source, encoding="utf-8")
PY

make -C "$work/BaseTools" -j "${JOBS:-4}" Source/C \
    "CC=${HOST_CC:-cc} -std=gnu17" BUILD_OPTFLAGS=-Wno-error
(
    cd "$work"
    unset WORKSPACE PACKAGES_PATH EDK_TOOLS_PATH CONF_PATH
    unset MAKEFLAGS MFLAGS MAKEOVERRIDES
    set --
    set +u
    . ./edksetup.sh
    set -u
    export GCC5_ARM_PREFIX="$compiler_dir/$(basename -- "$compiler" gcc)"
    export PYTHON_COMMAND="$python"
    build -a ARM -t GCC5 -b RELEASE -p ArmVirtPkg/ArmVirtQemu.dsc -n "${JOBS:-4}"
)
install -m 0644 "$work/Build/ArmVirtQemu-ARM/RELEASE_GCC5/FV/QEMU_EFI.fd" "$output"
