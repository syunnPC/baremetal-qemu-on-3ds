#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import argparse
import ctypes
import importlib.util
import mmap
from pathlib import Path
import struct
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
SECTOR_SIZE = 512
FIRST_SECTOR = 2048
SWAP_SIZE = 488 * 1024 * 1024
SECTORS_PER_CLUSTER = 8
PC_SWAP_SIZE = 496 * 1024 * 1024
PC_PAGE_MARKERS = {0x13579BDF: 0x0F1C2D3E, 0x2468ACE0: 0xF0E1D2C3}


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def create_disk(directory, args, swap_size, handoff):
    sector_count = (swap_size + 32 * 1024 * 1024) // SECTOR_SIZE
    path = directory / "sd.img"
    mbr = bytearray(SECTOR_SIZE)
    struct.pack_into("<B3xB3xII", mbr, 446, 0, 0x0C, FIRST_SECTOR, sector_count - FIRST_SECTOR)
    mbr[510:512] = b"\x55\xaa"
    with path.open("wb") as image:
        image.write(mbr)
        image.truncate(sector_count * SECTOR_SIZE)

    config = directory / "QEMU.CFG"
    architecture = args.pc or "arm"
    executable = f"qemu-system-{architecture}.elf"
    loader_config = handoff.write_loader_config(directory, executable)
    if args.pc:
        options = (handoff.GUEST_REFERENCE / f"{architecture}.cfg").read_text(encoding="ascii")
        options = options.replace("-machine pc ", "-machine pc,paged-ram=512M ", 1)
        guest_name = "X86DISK.IMG"
        roms = tuple((args.guest.parent / name, name)
                     for name in ("BIOS.BIN", "VGABIOS.BIN", "KVMVAPIC.BIN"))
    else:
        options = (
            "-machine virt,gic-version=2,highmem=off,flash-size=4M,paged-ram=512M -cpu cortex-a15\n"
            "-accel tcg,thread=single -smp 1 -m 24M -nodefaults -no-user-config\n"
            "-display none -monitor none -serial stdio -kernel /kernel.elf\n"
            "-device loader,addr=0x5f6ff100,data=0xa5a55a5a,data-len=4\n"
        )
        guest_name = "kernel.elf"
        roms = ()
    config.write_text(options, encoding="ascii")
    subprocess.run(
        ["mkfs.fat", "-F", "32", "-s", str(SECTORS_PER_CLUSTER), f"--offset={FIRST_SECTOR}", path],
        check=True,
    )
    fat = f"{path}@@{FIRST_SECTOR * SECTOR_SIZE}"
    subprocess.run(["mmd", "-i", fat, "::/EFI", "::/EFI/BOOT"], check=True)
    for source, destination in (
        (args.loader, "EFI/BOOT/BOOTARM.EFI"),
        (loader_config, "EFI/BOOT/CTRBOOT.CFG"),
        (args.payload, executable),
        (args.guest, guest_name),
        *roms,
        (config, "QEMU.CFG"),
    ):
        subprocess.run(["mcopy", "-i", fat, source, f"::/{destination}"], check=True)
    return path


class SwapAccess:
    def __init__(self, disk, size):
        self.disk = disk
        self.size = size
        bpb = FIRST_SECTOR * SECTOR_SIZE
        reserved = struct.unpack_from("<H", disk, bpb + 14)[0]
        self.copies = disk[bpb + 16]
        total, fat_sectors = struct.unpack_from("<II", disk, bpb + 32)
        self.fat_size = fat_sectors * SECTOR_SIZE
        self.fat_start = (FIRST_SECTOR + reserved) * SECTOR_SIZE
        self.fat_end = self.fat_start + self.copies * self.fat_size
        self.original_fats = disk[self.fat_start:self.fat_end]
        self.cluster_size = SECTORS_PER_CLUSTER * SECTOR_SIZE
        self.last_cluster = 1 + (total - reserved - self.copies * fat_sectors) // SECTORS_PER_CLUSTER
        root = struct.unpack_from("<I", disk, bpb + 44)[0]
        self.root_start = self.fat_end + (root - 2) * self.cluster_size
        fsinfo, backup = struct.unpack_from("<HH", disk, bpb + 48)
        self.fsinfo = {(FIRST_SECTOR + offset) * SECTOR_SIZE
                       for offset in (fsinfo, backup + fsinfo) if offset < reserved}
        self.metadata_writes = 0
        self.chain = None
        self.clusters = None
        self.data_clusters = set()

    def verify_created(self):
        if self.metadata_writes == 0:
            raise RuntimeError("Paging did not create CTRBOOT.SWP on the simulated SD")
        self.load_chain()
        if not self.data_clusters <= self.clusters:
            raise RuntimeError("Mock SD wrote data outside the published swap chain")

    def load_chain(self):
        if self.chain is not None:
            return
        for offset in range(self.root_start, self.root_start + self.cluster_size, 32):
            entry = self.disk[offset:offset + 32]
            if entry[:11] == b"CTRBOOT SWP":
                break
        else:
            raise RuntimeError("Mock SD data write before publishing CTRBOOT.SWP")

        cluster = (struct.unpack_from("<H", entry, 20)[0] << 16 |
                   struct.unpack_from("<H", entry, 26)[0])
        size = struct.unpack_from("<I", entry, 28)[0]
        if size != self.size:
            raise RuntimeError(f"Expected a {self.size}-byte swap file, found {size} bytes")
        self.chain = []
        self.clusters = set()
        for _ in range((size + self.cluster_size - 1) // self.cluster_size):
            if (not 2 <= cluster <= self.last_cluster or cluster >= self.fat_size // 4 or
                cluster in self.clusters):
                raise RuntimeError(f"Invalid mock SD swap cluster {cluster:#x}")
            self.chain.append(cluster)
            self.clusters.add(cluster)
            entries = {
                struct.unpack_from("<I", self.disk, self.fat_start + i * self.fat_size + 4 * cluster)[0]
                & 0x0FFFFFFF
                for i in range(self.copies)
            }
            if len(entries) != 1:
                raise RuntimeError("Mock SD FAT copies disagree on the swap chain")
            cluster, = entries
        if cluster < 0x0FFFFFF8:
            raise RuntimeError("Mock SD swap chain exceeds its published size")

    def offset(self, position):
        self.load_chain()
        index, within = divmod(position, self.cluster_size)
        return self.fat_end + (self.chain[index] - 2) * self.cluster_size + within

    def write(self, offset, data):
        if self.fat_end <= offset <= len(self.disk) - SECTOR_SIZE:
            if not self.root_start <= offset < self.root_start + self.cluster_size:
                cluster = 2 + (offset - self.fat_end) // self.cluster_size
                if cluster > self.last_cluster:
                    raise RuntimeError("Mock SD write is beyond the FAT data area")
                fat_offset = 4 * cluster
                previous = struct.unpack_from("<I", self.original_fats, fat_offset)[0]
                current = struct.unpack_from("<I", self.disk, self.fat_start + fat_offset)[0]
                if previous & 0x0FFFFFFF or not (current & 0x0FFFFFFF):
                    raise RuntimeError("Mock SD write is outside newly allocated clusters")
                # Check the full chain after paging to avoid delaying mailbox acknowledgments.
                self.data_clusters.add(cluster)
                self.disk[offset:offset + SECTOR_SIZE] = data
                return True

        if self.fat_start <= offset < self.fat_end:
            relative = offset - self.fat_start
            original = self.original_fats[relative:relative + SECTOR_SIZE]
            for (previous,), (changed,) in zip(struct.iter_unpack("<I", original),
                                               struct.iter_unpack("<I", data)):
                if previous and previous != changed:
                    raise RuntimeError("Mock SD changed a FAT entry of an existing file")
        elif self.root_start <= offset < self.root_start + self.cluster_size:
            original = self.disk[offset:offset + SECTOR_SIZE]
            for index in range(0, SECTOR_SIZE, 32):
                old_entry = original[index:index + 32]
                new_entry = data[index:index + 32]
                if old_entry != new_entry and not (
                    (old_entry[0] in (0, 0xE5) or old_entry[:11] == b"CTRBOOT SWP")
                    and new_entry[:11] == b"CTRBOOT SWP"
                ):
                    raise RuntimeError("Mock SD changed an unrelated root directory entry")
        elif offset in self.fsinfo:
            original = self.disk[offset:offset + SECTOR_SIZE]
            if original[:488] != data[:488] or original[496:] != data[496:]:
                raise RuntimeError("Mock SD changed unrelated FAT32 FSInfo fields")
        else:
            raise RuntimeError("Mock SD write is outside writable test sectors")
        self.disk[offset:offset + SECTOR_SIZE] = data
        self.metadata_writes += 1
        return False


def run(args, disk, swap, swap_size, handoff):
    firmware = load_module("firmware", args.ctr_uefi_dir / "Tests/ctr_qemu_smoke.py")
    font = handoff.diagnostic_font()
    patterns = handoff.lcd_patterns(firmware) if args.pc else ()

    class PagedBoot(firmware.SmokeTest):
        def __init__(self, *parameters):
            super().__init__(*parameters)
            self.writes = 0
            self.pc_pages_written = set()

        def service_sd(self):
            mailbox = firmware.SD_MAILBOX
            request_word = ctypes.c_uint32.from_buffer(self.memory, mailbox)
            request = request_word.value
            if request == 0:
                return
            if request in (1, 2):
                super().service_sd()
                return
            if request != 3:
                raise RuntimeError(f"Unexpected mock SD request {request}")

            lba = struct.unpack_from("<I", self.memory, mailbox + 8)[0]
            offset = lba * SECTOR_SIZE
            if struct.unpack_from("<I", self.memory, mailbox + 532)[0] != 1:
                raise RuntimeError("Mock SD write used an unexpected mount generation")

            data = self.memory[mailbox + 20:mailbox + 532]
            wrote_swap = swap.write(offset, data)
            if (wrote_swap and patterns and (offset - swap.fat_end) % 4096 == 0 and
                data[0] == 0xB8 and data[5] == 0xC3):
                code, = struct.unpack_from("<I", data, 1)
                value, = struct.unpack_from("<I", data, 64)
                if PC_PAGE_MARKERS.get(code) == value:
                    self.pc_pages_written.add(code)
            struct.pack_into("<III", self.memory, mailbox + 4, 0, lba, len(disk) // SECTOR_SIZE - 1)
            request_word.value = 0
            self.writes += wrote_swap

        def run(self):
            deadline = time.monotonic() + self.timeout
            last = ""
            next_screen = 0
            while time.monotonic() < deadline:
                self.tick()
                now = time.monotonic()
                if now < next_screen:
                    time.sleep(0.0001)
                    continue
                next_screen = now + 0.01
                if patterns:
                    if all(self.memory[address:address + len(image)] == image
                           for address, image in patterns):
                        swap.verify_created()
                        if self.pc_pages_written != PC_PAGE_MARKERS.keys():
                            raise RuntimeError("PC guest rendered before both cold pages reached swap")
                        print(f"{args.pc} paged RAM and both LCDs passed "
                              f"({self.writes} swap sectors, {swap.metadata_writes} metadata writes, "
                              f"{self.sd_reads} SD reads)")
                        return
                for address in (() if patterns else firmware.BOTTOM_FRAMEBUFFERS):
                    line = handoff.diagnostic_line(self.memory, address, font, 0)
                    if line == "ARM PAGED RAM PASS":
                        assert self.writes == 32
                        swap.verify_created()
                        end_page = swap.offset(swap_size - 4096)
                        zeroed_page = swap.offset(swap_size - 4096 - 512 * 1024)
                        assert struct.unpack_from("<II", disk, end_page) == (0xE3A0002A, 0xE12FFF1E)
                        assert struct.unpack_from("<I", disk, end_page + 64)[0] == 0x12345678
                        assert struct.unpack_from("<I", disk, zeroed_page)[0] == 0x12345678
                        print(f"{line} ({self.writes} swap sectors, "
                              f"{swap.metadata_writes} metadata writes, {self.sd_reads} SD reads)")
                        return
                    if line == "ARM PAGED RAM FAILED":
                        raise RuntimeError(f"{line} after {self.writes} swap writes")
                    if line:
                        last = line
                if self.process.poll() is not None:
                    raise RuntimeError(f"QEMU exited with status {self.process.returncode}")
                time.sleep(0.0001)
            if patterns:
                last = tuple(
                    handoff.diagnostic_line(self.memory, firmware.BOTTOM_FRAMEBUFFERS[0], font, row)
                    for row in range(12)
                )
            architecture = args.pc or "ARM"
            request, result, lba = struct.unpack_from("<III", self.memory, firmware.SD_MAILBOX)
            raise RuntimeError(f"{architecture} paged RAM stalled at {last!r}, "
                               f"{self.writes} swap writes, {swap.metadata_writes} metadata writes, "
                               f"{self.sd_reads} SD reads, mailbox request={request} "
                               f"result={result} lba={lba}")

    firmware.SmokeTest = PagedBoot
    firmware.run_qemu(args, disk)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("payload", type=Path)
    parser.add_argument("guest", type=Path)
    parser.add_argument("--ctr-uefi-dir", type=Path, required=True)
    parser.add_argument("--firm", type=Path, required=True)
    parser.add_argument("--loader", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-arm")
    parser.add_argument("--pc", choices=("i386", "x86_64"))
    parser.add_argument("--timeout", type=float, default=120)
    args = parser.parse_args()
    handoff = load_module("handoff", ROOT / "tests/ctrboot-handoff.py")
    swap_size = PC_SWAP_SIZE if args.pc else SWAP_SIZE
    with tempfile.TemporaryDirectory(prefix="ctrboot-paged-ram-") as work:
        with create_disk(Path(work), args, swap_size, handoff).open("r+b") as image:
            with mmap.mmap(image.fileno(), 0, access=mmap.ACCESS_WRITE) as disk:
                swap = SwapAccess(disk, swap_size)
                run(args, disk, swap, swap_size, handoff)


if __name__ == "__main__":
    main()
