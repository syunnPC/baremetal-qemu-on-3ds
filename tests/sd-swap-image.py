#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


SECTOR = 512
PAGE = 4096
SENTINEL = bytes(range(256)) * 11


def run(*args):
    result = subprocess.run(args, stdout=subprocess.PIPE, text=True)
    assert result.returncode == 0, f"{args}: exit {result.returncode}\n{result.stdout}"


def extract(image, name, directory):
    output = directory / "extract"
    run("mcopy", "-o", "-i", image, f"::{name}", output)
    return output.read_bytes()


def geometry(image):
    with image.open("rb") as disk:
        boot = disk.read(SECTOR)
        reserved = struct.unpack_from("<H", boot, 14)[0]
        fat_sectors = struct.unpack_from("<I", boot, 36)[0]
        total = struct.unpack_from("<I", boot, 32)[0]
        assert boot[13] == 1 and boot[16] == 2
        disk.seek(reserved * SECTOR)
        fat = disk.read(fat_sectors * SECTOR)
        assert fat == disk.read(fat_sectors * SECTOR)
    return fat, total - reserved - 2 * fat_sectors


def digest(image):
    with image.open("rb") as disk:
        return hashlib.file_digest(disk, "sha256").digest()


def check(executable, directory, mode):
    image = directory / "card.img"
    with image.open("wb") as disk:
        disk.truncate(36 * 1024 * 1024)
    run("mkfs.fat", "-F", "32", "-s", "1", image)
    source = directory / "source"
    source.write_bytes(SENTINEL)
    run("mcopy", "-i", image, source, "::ARMBOOT.ISO")

    if mode.startswith("image-"):
        run("mcopy", "-i", image, source, "::CTRBOOT.SWP")
        run("mcopy", "-i", image, source, "::LOCKED.QCOW2")
        run("mattrib", "-i", image, "+r", "::LOCKED.QCOW2")
        if mode == "image-create":
            for index in range(12):
                run("mcopy", "-i", image, source, f"::FILE{index:02}.BIN")
            name = "An image across a directory sector.qcow2"
        else:
            name = "DISKS/Test writable.qcow2"
            run("mmd", "-i", image, "::DISKS")
            source.write_bytes(b"\x7a" * 701)
            run("mcopy", "-i", image, source, f"::{name}")
            source.write_bytes(SENTINEL)
            run("mcopy", "-i", image, source, "::NEIGHBOR.BIN")
        if mode == "image-full":
            fat, clusters = geometry(image)
            free = sum(entry[0] == 0 for entry in
                       struct.iter_unpack("<I", fat[8 : (clusters + 2) * 4]))
            with source.open("wb") as filler:
                filler.truncate((free - 8) * SECTOR)
            run("mcopy", "-i", image, source, "::FILLER.BIN")
            before = digest(image)
        run(executable, image, mode)
        actual = extract(image, name, directory)
        initial = b"" if mode == "image-create" else b"\x7a" * 701
        if mode == "image-full":
            assert digest(image) == before and actual == initial
        elif mode == "image-incremental":
            assert actual == initial.ljust(2 * 1024 * 1024 + 8 * 64 * 1024, b"\0")
        else:
            expected = bytearray(3 * PAGE)
            expected[:len(initial)] = initial
            expected[2 * PAGE - 1 : 2 * PAGE + 2] = b"\x5c" * 3
            expected[-1] = 0x34
            assert actual == expected
        for name in ("ARMBOOT.ISO", "CTRBOOT.SWP", "LOCKED.QCOW2"):
            assert extract(image, name, directory) == SENTINEL
        if mode != "image-create":
            assert extract(image, "NEIGHBOR.BIN", directory) == SENTINEL
        geometry(image)
        run("fsck.fat", "-n", image)
        print(f"FAT32 writable {mode}: passed")
        return

    initial = b""
    if mode in ("grow", "full-grow", "reuse") or mode.startswith("retry-grow:"):
        initial = b"\xa7" * (2 * PAGE if mode == "reuse" else PAGE)
        source.write_bytes(initial)
        run("mcopy", "-i", image, source, "::CTRBOOT.SWP")
    if mode == "grow":
        source.write_bytes(SENTINEL)
        run("mcopy", "-i", image, source, "::NEIGHBOR.BIN")
    if mode == "root":
        for index in range(15):
            run("mcopy", "-i", image, source, f"::FILE{index:02}.BIN")
        fat, _ = geometry(image)
        assert (struct.unpack_from("<I", fat, 8)[0] & 0x0fffffff) >= 0x0ffffff8
    if mode in ("full", "full-grow"):
        fat, clusters = geometry(image)
        free = sum(
            (entry[0] & 0x0fffffff) == 0
            for entry in struct.iter_unpack("<I", fat[8 : (clusters + 2) * 4])
        )
        with source.open("wb") as filler:
            filler.truncate((free - (4 if mode == "full-grow" else 8)) * SECTOR)
        run("mcopy", "-i", image, source, "::FILLER.BIN")

    before = digest(image) if mode in ("readonly", "full", "full-grow", "writefail") else None
    run(executable, image, mode)
    if before:
        assert digest(image) == before, mode
    else:
        swap = extract(image, "CTRBOOT.SWP", directory)
        marker = (PAGE if mode == "reuse" else 2 * PAGE) - SECTOR
        assert len(swap) == 2 * PAGE
        assert swap[marker : marker + SECTOR] == b"\x3b" * SECTOR
        if initial:
            assert swap[: min(len(initial), marker)] == initial[:marker]
            assert swap[marker + SECTOR : len(initial)] == initial[marker + SECTOR :]
    assert extract(image, "ARMBOOT.ISO", directory) == SENTINEL
    if mode == "grow":
        assert extract(image, "NEIGHBOR.BIN", directory) == SENTINEL
    if mode == "root":
        for index in range(15):
            assert extract(image, f"FILE{index:02}.BIN", directory) == SENTINEL
    geometry(image)
    run("fsck.fat", "-n", image)
    print(f"FAT32 swap {mode}: passed")


if __name__ == "__main__":
    executable = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="ctr-swap-test-") as scratch:
        for mode in ("readonly", "create", "grow", "reuse", "root",
                     "full", "full-grow", "writefail",
                     *(f"retry-create:{write}" for write in range(1, 8)),
                     *(f"retry-grow:{write}" for write in range(1, 9)),
                     "image-create", "image-edit", "image-full", "image-retry",
                     "image-incremental"):
            check(executable, Path(scratch), mode)
