#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import argparse
import importlib.util
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
GUEST_REFERENCE = ROOT / "tests/guest-reference"
KEYBOARD_READY_BGR = bytes.fromhex("79 5a 12")
KEYBOARD_FIRST_RETURN_BGR = bytes.fromhex("b1 7a 46")
PC_OPTICAL_IMAGE = "BOOTTEST.ISO"
PC_ROM_NAMES = ("BIOS.BIN", "VGABIOS.BIN", "KVMVAPIC.BIN")


def write_loader_config(directory, executable):
    config = directory / "CTRBOOT.CFG"
    config.write_text(f"format = elf\npath = \\{executable}\n", encoding="ascii")
    return config


def create_disk(directory, loader, payload, guest, options, *, system=None,
                system_guest_name="kernel.elf", system_extra_files=()):
    disk = directory / "sd.img"
    if system:
        executable = f"qemu-system-{system}.elf"
    else:
        executable = "ctrboot-mp.elf" if guest is None else "ctrboot-tcg.elf"
    config = write_loader_config(directory, executable)
    sector_size = 512
    first_sector = 2048
    disk_sectors = 40 * 1024 * 1024 // sector_size
    with disk.open("wb") as store:
        mbr = bytearray(sector_size)
        struct.pack_into("<B3xB3xII", mbr, 446, 0, 0x0C, first_sector, disk_sectors - first_sector)
        mbr[510:512] = b"\x55\xaa"
        store.write(mbr)
        store.truncate(disk_sectors * sector_size)

    fat = f"{disk}@@{first_sector * sector_size}"
    subprocess.run(["mkfs.fat", "-F", "32", f"--offset={first_sector}", disk], check=True)
    subprocess.run(["mmd", "-i", fat, "::/EFI", "::/EFI/BOOT", "::/Images"], check=True)
    for path, destination in [
        (loader, "::/EFI/BOOT/BOOTARM.EFI"),
        (config, "::/EFI/BOOT/CTRBOOT.CFG"),
        (payload, f"::/{executable}"),
    ]:
        subprocess.run(["mcopy", "-i", fat, path, destination], check=True)

    if guest is None:
        return disk.read_bytes()

    if system:
        files = [(guest, system_guest_name), *system_extra_files]
    else:
        alternate = directory / "VALUE.BIN"
        # Read the zero-initialized word at 1 MiB, add 42 and halt.
        alternate.write_bytes(struct.pack("<4I", 0xE3A01601, 0xE5910000, 0xE280002A, 0xEF000000)
                              + bytes(1200))
        files = [(guest, "CRC32.BIN"), (alternate, "Images/Memory Boundary.bin")]
    for source, name in files:
        subprocess.run(["mcopy", "-i", fat, source, f"::/{name}"], check=True)

    if options is not None:
        qemu_config = directory / "QEMU.CFG"
        qemu_config.write_text(options, encoding="ascii")
        subprocess.run(["mcopy", "-i", fat, qemu_config, "::/QEMU.CFG"], check=True)

    return disk.read_bytes()


def create_pc_optical_disk(directory, loader, payload, iso, options, extra_files=()):
    config = GUEST_REFERENCE / "i386-optical.cfg"
    roms = tuple((iso.parent / name, name) for name in PC_ROM_NAMES)
    return create_disk(directory, loader, payload, iso, config.read_text(encoding="ascii") + options,
                       system="i386", system_guest_name=PC_OPTICAL_IMAGE,
                       system_extra_files=(*roms, *extra_files))


def diagnostic_font():
    source = ROOT / "config/diagnostic.c"
    text = source.read_text(encoding="ascii")
    glyphs = {" ": (0,) * 7, ".": (0, 0, 0, 0, 0, 0, 4)}
    for table, characters in [("Letters", "ABCDEFGHIJKLMNOPQRSTUVWXYZ"), ("Digits", "0123456789")]:
        data = text.split(f"{table}[", 1)[1].split("};", 1)[0]
        rows = re.findall(r"\{\s*([0-9, ]+)\}", data)
        glyphs.update(zip(characters, (tuple(map(int, row.split(","))) for row in rows), strict=True))
    return {rows: char for char, rows in glyphs.items()}


def diagnostic_line(memory, address, font, row):
    glyphs = []
    top = 8 + 16 * row
    for column in range(25):
        rows = []
        for y in range(top, top + 14, 2):
            bits = 0
            for x in range(8 + 12 * column, 18 + 12 * column, 2):
                offset = address + 3 * (x * 240 + 239 - y)
                bits = (bits << 1) | (memory[offset:offset + 3] == b"\xff\xff\xff")
            rows.append(bits)
        glyphs.append(font.get(tuple(rows), "?"))
    return "".join(glyphs).rstrip()


def lcd_patterns(firmware):
    # CTR LCD storage is column-major BGR24 with each column running bottom to top.
    patterns = []
    for addresses, width, colors in (
        ((firmware.FRAMEBUFFER, 0x18400000), 400,
         ((255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0))),
        (firmware.BOTTOM_FRAMEBUFFERS, 320,
         ((0, 255, 255), (255, 0, 255), (255, 255, 255), (40, 20, 10))),
    ):
        columns = []
        for x in range(width):
            for y in range(239, -1, -1):
                rgb = colors[2 * (y >= 81) + (x >= width // 3)]
                if 13 <= x < 42 and 17 <= y < 28:
                    rgb = (33, 66, 99)
                columns.append(bytes(reversed(rgb)))
        frame = b"".join(columns)
        patterns.extend((address, frame) for address in addresses)
    return patterns


UPPER_WORDS = ((0x28208000, 0x19832475), (0x2c008000, 0xc954e602), (0x2ffff000, 0xfeab800e))
UPPER_PROBES = ((0x29400000, 0x361256f7), (0x2d400000, 0xafb298b0)) + tuple(
    (address, word ^ 0xffffffff) for address, word in UPPER_WORDS
)


def configure_fcram(firmware, mode):
    """Provide the 256 MiB FCRAM address range and a single-core SoC model."""
    firmware.RAM_SIZE = 768 * 1024 * 1024
    load_firm = firmware.load_firm

    def load_firm_with_soc(memory, path):
        entry = load_firm(memory, path)
        struct.pack_into("<H", memory, 0x10140ffc, 0 if mode == "old" else 7)
        struct.pack_into("<H", memory, 0x10141300, 1 if mode == "new" else 0)
        for address, value in UPPER_PROBES:
            struct.pack_into("<I", memory, address, value)
        return entry

    def popen_with_fcram(command, **kwargs):
        # Match QEMU's RAM backend size to the memory mapping.
        command = [argument.replace("size=640M,", "size=768M,")
                   if argument != "640M" else "768M" for argument in command]
        return subprocess.Popen(command, **kwargs)

    firmware.load_firm = load_firm_with_soc
    firmware.subprocess = SimpleNamespace(Popen=popen_with_fcram, DEVNULL=subprocess.DEVNULL,
                                          TimeoutExpired=subprocess.TimeoutExpired)


def verify_boot(args, disk, expected=None, *, stacked=False, keyboard=False):
    spec = importlib.util.spec_from_file_location(
        "ctr_uefi_smoke", args.ctr_uefi_dir / "Tests/ctr_qemu_smoke.py"
    )
    firmware = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(firmware)

    if args.upper_fcram:
        configure_fcram(firmware, args.upper_fcram)

    font = diagnostic_font()
    patterns = lcd_patterns(firmware) if expected is None else ()

    class PayloadBoot(firmware.SmokeTest):
        def diagnostic_lines(self, rows):
            return tuple(
                tuple(diagnostic_line(self.memory, address, font, row)
                      for row in range(rows))
                for address in firmware.BOTTOM_FRAMEBUFFERS
            )

        def run(self):
            deadline = time.monotonic() + self.timeout
            next_screen = 0
            keyboard_step = 0
            release_at = 0
            while time.monotonic() < deadline:
                if self.process.poll() is not None:
                    raise RuntimeError(f"QEMU exited with status {self.process.returncode}")

                self.tick()
                now = time.monotonic()
                if now >= next_screen:
                    if keyboard:
                        pixel = firmware.FRAMEBUFFER + firmware.PIXEL_SIZE * (firmware.SCREEN_HEIGHT - 1)
                        color = self.memory[pixel:pixel + firmware.PIXEL_SIZE]
                        if keyboard_step == 0 and color == KEYBOARD_READY_BGR:
                            struct.pack_into("<H", self.memory, firmware.HID_PAD, 0xffff ^ (1 << 0))
                            keyboard_step = 1
                        elif keyboard_step == 1 and color == KEYBOARD_FIRST_RETURN_BGR:
                            struct.pack_into("<H", self.memory, firmware.HID_PAD, 0xffff)
                            keyboard_step = 2
                            # Allow time to detect an unintended repeat before pressing START.
                            release_at = now + 1
                        elif keyboard_step == 2 and now >= release_at:
                            struct.pack_into("<H", self.memory, firmware.HID_PAD, 0xffff ^ (1 << 3))
                            keyboard_step = 3
                    if patterns:
                        if all(self.memory[at:at + len(image)] == image
                               for at, image in patterns):
                            if keyboard:
                                if keyboard_step != 3:
                                    raise RuntimeError("Received two guest Returns before START was pressed")
                                struct.pack_into("<H", self.memory, firmware.HID_PAD, 0xffff)
                                print("A and START each produced a guest Return", flush=True)
                            layout = "stacked" if stacked else "dual scanout"
                            print(f"Both LCDs matched in both buffers with {layout} "
                                  f"({self.sd_reads} SD reads)", flush=True)
                            return
                    elif all(lines == expected for lines in self.diagnostic_lines(len(expected))):
                        if args.upper_fcram:
                            magic, = struct.unpack_from("<I", self.memory, 0x1ffef240)
                            version, flags = struct.unpack_from("<II", self.memory, 0x1ffef258)
                            upper = args.upper_fcram == "new"
                            if magic != 0x4354524d or version < 2 or bool(flags & (1 << 21)) != upper:
                                raise RuntimeError(f"Unexpected MP FCRAM diagnostics {version=}, {flags=:#x}")
                            for address, word in UPPER_WORDS if upper else UPPER_PROBES:
                                actual, = struct.unpack_from("<I", self.memory, address)
                                if word != actual:
                                    raise RuntimeError(f"FCRAM {address:#x}: {actual:#x} != {word:#x}")
                            print(f"FCRAM {args.upper_fcram}: firmware capability and physical words verified",
                                  flush=True)
                        print(f"{', '.join(filter(None, expected))} ({self.sd_reads} SD reads)", flush=True)
                        return
                    next_screen = now + 0.01
                time.sleep(0.0001)

            screen = "\n".join(self.screen_line(row) for row in range(25)).rstrip()
            got = tuple("\n".join(lines).rstrip() for lines in self.diagnostic_lines(14))
            if patterns:
                wrong = []
                for address, expected_pixels in patterns:
                    actual = self.memory[address:address + len(expected_pixels)]
                    if actual != expected_pixels:
                        index = next(i for i, (a, b) in enumerate(zip(actual, expected_pixels))
                                     if a != b) // 3
                        x, row = divmod(index, 240)
                        pixel = slice(3 * index, 3 * index + 3)
                        wrong.append(f"{address:#x} pixel ({x}, {239 - row}) "
                                     f"{actual[pixel].hex()} != {expected_pixels[pixel].hex()}")
                keys = f", keyboard test step {keyboard_step}" if keyboard else ""
                raise RuntimeError(f"LCD pixels differed ({self.sd_reads} SD reads{keys})\n"
                                   + "\n".join(wrong) + f"\n{screen}\n{got!r}")
            raise RuntimeError(f"expected {expected!r}, got {got!r} ({self.sd_reads} SD reads)\n{screen}")

    firmware.SmokeTest = PayloadBoot
    firmware.run_qemu(args, disk)


def main():
    parser = argparse.ArgumentParser(description="Test the ctrboot ELF handoff in the ARM11 emulator")
    parser.add_argument("payload", type=Path)
    parser.add_argument("guest", nargs="?", type=Path)
    parser.add_argument("drive", nargs="?", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--system-guest", dest="system_arch", action="store_const", const="arm",
                      help="boot the ARM system guest")
    mode.add_argument("--system-arch", choices=("arm", "riscv32"),
                      help="boot a system guest with the specified architecture")
    mode.add_argument("--system-pc-optical", action="store_true",
                      help="verify repeated ATAPI reads from a bootable CD and stacked VGA")
    mode.add_argument("--system-pc", choices=("i386", "x86_64"),
                      help="verify SeaBIOS disk boot and stacked VGA on both LCDs")
    mode.add_argument("--system-pflash", action="store_true",
                      help="boot from ARM virt pflash and read an SD-backed VirtIO block device")
    mode.add_argument("--system-uefi", action="store_true",
                      help="check both LCDs after booting an ARM UEFI application from an SD-backed VirtIO disk")
    mode.add_argument("--system-display", action="store_true",
                      help="check both LCDs with two VirtIO GPU scanouts")
    mode.add_argument("--system-optical", action="store_true",
                      help="boot an ARM UEFI application from an SD-backed USB CD-ROM")
    mode.add_argument("--system-display-stacked", action="store_true",
                      help="check both LCDs with a single stacked VirtIO GPU scanout")
    mode.add_argument("--mp-probe", choices=("normal", "smp"))
    parser.add_argument("--ctr-uefi-dir", type=Path, required=True)
    parser.add_argument("--firm", type=Path, required=True)
    parser.add_argument("--loader", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-arm")
    parser.add_argument("--upper-fcram", choices=("new", "old", "unverified"))
    parser.add_argument("--timeout", type=float, default=15)
    args = parser.parse_args()
    if args.upper_fcram and not args.system_pflash:
        parser.error("--upper-fcram requires --system-pflash")
    if args.timeout <= 0:
        parser.error("--timeout must be positive")
    if bool(args.mp_probe) == (args.guest is not None):
        parser.error("specify either the guest image or --mp-probe")

    if bool(args.drive) != (args.system_pflash or args.system_uefi or args.system_optical):
        parser.error("specify the drive image with --system-pflash, --system-uefi, or --system-optical")

    try:
        with tempfile.TemporaryDirectory(prefix="ctrboot-handoff-") as directory:
            if args.system_pc_optical:
                disk = create_pc_optical_disk(Path(directory), args.loader, args.payload, args.guest,
                                              "-display ctrboot,stacked=on\n")
                verify_boot(args, disk, stacked=True)
                return
            if args.system_pc:
                profile = args.guest.parent
                config = GUEST_REFERENCE / f"{args.system_pc}.cfg"
                roms = tuple((profile / name, name) for name in ("BIOS.BIN", "VGABIOS.BIN", "KVMVAPIC.BIN"))
                disk = create_disk(Path(directory), args.loader, args.payload, args.guest,
                                   config.read_text(encoding="ascii"), system=args.system_pc,
                                   system_guest_name="X86DISK.IMG", system_extra_files=roms)
                verify_boot(args, disk, stacked=True)
                return
            if args.system_optical:
                config = GUEST_REFERENCE / "arm-optical.cfg"
                disk = create_disk(Path(directory), args.loader, args.payload, args.guest,
                                   config.read_text(encoding="ascii"), system="arm",
                                   system_guest_name="ARMUEFI.FD",
                                   system_extra_files=((args.drive, "ARMBOOT.ISO"),))
                verify_boot(args, disk, stacked=True, keyboard=True)
                return
            if args.system_uefi:
                config = GUEST_REFERENCE / "arm-uefi.cfg"
                disk = create_disk(Path(directory), args.loader, args.payload, args.guest,
                                   config.read_text(encoding="ascii"), system="arm",
                                   system_guest_name="ARMUEFI.FD",
                                   system_extra_files=((args.drive, "ARMESP.IMG"),))
                verify_boot(args, disk, stacked=True)
                return
            if args.system_pflash:
                config = GUEST_REFERENCE / "arm-pflash.cfg"
                options = config.read_text(encoding="ascii")
                expected = ("ARM PFLASH RESET", "ARM UNALIGNED WORD PASS")
                if args.upper_fcram == "new":
                    options = options.replace("-m 16M", "-m 128M")
                    expected += ("ARM UPPER RAM PASS",)
                disk = create_disk(Path(directory), args.loader, args.payload, args.guest,
                                   options, system="arm", system_guest_name="ARMFLASH.BIN",
                                   system_extra_files=((args.drive, "ARMDISK.IMG"),))
                verify_boot(args, disk, expected + ("VIRTIO BLK SECTOR 17 PASS",))
                return
            if args.system_display or args.system_display_stacked:
                config = GUEST_REFERENCE / "arm-display.cfg"
                options = config.read_text(encoding="ascii")
                if args.system_display_stacked:
                    options = options.replace("-display ctrboot ", "-display ctrboot,stacked=on ")
                    options = options.replace("max_outputs=2,xres=400,yres=240",
                                              "max_outputs=1,xres=400,yres=480")
                disk = create_disk(Path(directory), args.loader, args.payload, args.guest,
                                   options, system="arm", system_guest_name="gpu.elf")
                verify_boot(args, disk, stacked=args.system_display_stacked)
                return
            if args.system_arch:
                config = GUEST_REFERENCE / f"{args.system_arch}.cfg"
                disk = create_disk(Path(directory), args.loader, args.payload, args.guest,
                                   config.read_text(encoding="ascii"), system=args.system_arch)
                verify_boot(args, disk, ("CBF43926",))
                return
            if args.mp_probe:
                disk = create_disk(Path(directory), args.loader, args.payload, None, None)
                firm_report = ("FIRM HANDOFF ABSENT" if args.mp_probe == "normal"
                               else "FIRM CORES 00000001")
                expected = (firm_report, "SCHEDULER CORES 00000001",
                            "OBSERVED CORES 00000001", "PTHREAD PASS")
                if args.mp_probe == "smp":
                    expected += ("MP FLAGS 00000000", "SOCINFO 00000000",
                                 "SCU CONFIG 00000000", "SCU STATUS 00000000",
                                 "SOCMODE 00000000", "LGR CNT 00000000",
                                 "RESET OVERLAY 00000000", "CPU2 CONTROL 00000000",
                                 "CPU3 CONTROL 00000000")
                verify_boot(args, disk, expected + ("",))
                return

            example = GUEST_REFERENCE / "flat.cfg"
            alternate = '-machine ctrboot-flat -m {} -kernel "images/Memory Boundary.bin"\n'
            for options, expected in [
                (example.read_text(encoding="ascii"), "GUEST R0  CBF43926"),
                (alternate.format("2M"), "GUEST R0  0000002A"),
                (alternate.format("1M"), "GUEST MEMORY FAULT"),
                ("-kernel /ABSENT.BIN\n", "KERNEL FILE MISSING"),
                (None, "QEMU.CFG MISSING"),
                ("-kernel\n", "QEMU.CFG MALFORMED"),
                ("-M virt -kernel /CRC32.BIN\n", "QEMU.CFG UNSUPPORTED"),
            ]:
                disk = create_disk(Path(directory), args.loader, args.payload, args.guest, options)
                verify_boot(args, disk, (expected,))
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
