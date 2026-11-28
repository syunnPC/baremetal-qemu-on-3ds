#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

"""Boot from IDE CD and verify writable qcow2 over the simulated FAT32 SD."""

import argparse
import importlib.util
from pathlib import Path
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
SECTOR_SIZE = 512
PARTITION = 2048 * SECTOR_SIZE
TEST_LBAS = (33, 2049, 32769, 65537)
TEST_WORD = 0x72574351
VIRTUAL_SIZE = 64 * 1024 * 1024
DISK_NAME = "TESTDISK.QCOW2"


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def extract(sd_image, names, directory):
    directory.mkdir()
    subprocess.run(["mcopy", "-i", f"{sd_image}@@{PARTITION}",
                    *("::/" + name for name in names), directory], check=True)


def verify_ide(handoff, firmware, args, disk, expected):
    font = handoff.diagnostic_font()

    class DiskBoot(firmware.SmokeTest):
        writes = 0

        def service_sd(self):
            mailbox = firmware.SD_MAILBOX
            request, = struct.unpack_from("<I", self.memory, mailbox)
            if request != 3:
                super().service_sd()
                return
            lba, = struct.unpack_from("<I", self.memory, mailbox + 8)
            generation, = struct.unpack_from("<I", self.memory, mailbox + 532)
            offset = lba * SECTOR_SIZE
            if generation != 1 or not PARTITION <= offset <= len(self.disk) - SECTOR_SIZE:
                raise RuntimeError(f"Unexpected SD write at LBA {lba}, generation {generation}")
            self.disk[offset:offset + SECTOR_SIZE] = self.memory[mailbox + 20:mailbox + 532]
            struct.pack_into("<I", self.memory, mailbox + 4, 0)
            struct.pack_into("<I", self.memory, mailbox + 12, len(self.disk) // SECTOR_SIZE - 1)
            struct.pack_into("<I", self.memory, mailbox, 0)
            self.writes += 1

        def run(self):
            deadline = time.monotonic() + self.timeout
            last = ""
            next_screen = 0
            while time.monotonic() < deadline:
                self.tick()
                now = time.monotonic()
                if now >= next_screen:
                    next_screen = now + 0.01
                    address = firmware.BOTTOM_FRAMEBUFFERS[0]
                    lines = tuple(handoff.diagnostic_line(self.memory, address, font, row)
                                  for row in range(10))
                    if expected in lines:
                        if expected == "QCOW2 WRITE PASS" and self.writes == 0:
                            raise RuntimeError("IDE guest wrote no sectors to the mock SD")
                        if expected == "QCOW2 REBOOT PASS" and self.writes:
                            raise RuntimeError(f"Cold readback wrote {self.writes} unexpected SD sectors")
                        print(f"{expected} ({self.writes} SD writes, {self.sd_reads} SD reads)", flush=True)
                        return
                    if "QCOW2 DISK FAIL" in lines:
                        raise RuntimeError(f"Guest IDE disk check failed after {self.writes} SD writes")
                    if any(lines):
                        last = lines
                if self.process.poll() is not None:
                    raise RuntimeError(f"QEMU exited with status {self.process.returncode}")
                time.sleep(0.0001)
            raise RuntimeError(f"Expected {expected!r}; last diagnostic {last!r}, "
                               f"{self.writes} SD writes, {self.sd_reads} SD reads")

    firmware.SmokeTest = DiskBoot
    firmware.run_qemu(args, disk)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("payload", type=Path)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--ctr-uefi-dir", type=Path, required=True)
    parser.add_argument("--firm", type=Path, required=True)
    parser.add_argument("--loader", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-arm")
    parser.add_argument("--qemu-img", default="qemu-img")
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()

    handoff = load_module("handoff", ROOT / "tests/ctrboot-handoff.py")
    firmware = load_module("firmware", args.ctr_uefi_dir / "Tests/ctr_qemu_smoke.py")
    options = ("-display none\n"
               f"-drive if=none,id=harddisk,format=qcow2,readonly=off,file=/{DISK_NAME}\n"
               "-device ide-hd,drive=harddisk,bus=ide.0,unit=0,bootindex=1\n")
    with tempfile.TemporaryDirectory(prefix="ctrboot-qcow2-") as temporary:
        work = Path(temporary)
        hdd = work / DISK_NAME
        expected = work / "expected.raw"
        sentinel = work / "KEEP.BIN"
        sentinel.write_bytes(bytes(range(256)) * 257)
        with expected.open("wb") as image:
            image.truncate(VIRTUAL_SIZE)
            for lba in TEST_LBAS:
                image.seek(lba * SECTOR_SIZE)
                image.write(struct.pack("<I", TEST_WORD + lba) * 128)
        subprocess.run([args.qemu_img, "create", "-f", "qcow2", hdd, str(VIRTUAL_SIZE)], check=True)

        original = handoff.create_pc_optical_disk(work, args.loader, args.payload, args.iso, options,
                                                  ((hdd, DISK_NAME), (sentinel, sentinel.name)))
        disk = bytearray(original)
        image = work / "sd.img"
        protected = (handoff.PC_OPTICAL_IMAGE, sentinel.name, *handoff.PC_ROM_NAMES, "QEMU.CFG",
                     "qemu-system-i386.elf", "EFI/BOOT/CTRBOOT.CFG", "EFI/BOOT/BOOTARM.EFI")
        before = work / "before"
        extract(image, protected, before)
        for attempt, marker in enumerate(("QCOW2 WRITE PASS", "QCOW2 REBOOT PASS")):
            verify_ide(handoff, firmware, args, disk, marker)
            if len(disk) != len(original) or disk[:PARTITION] != original[:PARTITION]:
                raise RuntimeError("Guest changed the simulated disk partition table")
            image.write_bytes(disk)
            after = work / f"after-{attempt}"
            extract(image, (*protected, DISK_NAME), after)
            for source in protected:
                name = Path(source).name
                if (after / name).read_bytes() != (before / name).read_bytes():
                    raise RuntimeError(f"Guest modified protected FAT file {source}")
            subprocess.run([args.qemu_img, "check", "-f", "qcow2", after / DISK_NAME], check=True)
            subprocess.run([args.qemu_img, "compare", "-f", "qcow2", "-F", "raw",
                            after / DISK_NAME, expected], check=True)


if __name__ == "__main__":
    main()
