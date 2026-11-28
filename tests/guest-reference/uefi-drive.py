#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from pathlib import Path
import struct
import subprocess
import sys


disk, application = map(Path, sys.argv[1:])
sector_size = 512
first_sector = 2048
partition_sectors = 16 * 1024 * 1024 // sector_size

mbr = bytearray(sector_size)
struct.pack_into("<B3xB3xII", mbr, 446, 0, 0xEF, first_sector, partition_sectors)
mbr[510:512] = b"\x55\xaa"
with disk.open("wb") as image:
    image.write(mbr)
    image.truncate((first_sector + partition_sectors) * sector_size)

fat = f"{disk}@@{first_sector * sector_size}"
subprocess.run(["mkfs.fat", "-F", "16", f"--offset={first_sector}", disk], check=True)
subprocess.run(["mmd", "-i", fat, "::/EFI", "::/EFI/BOOT"], check=True)
subprocess.run(["mcopy", "-i", fat, application, "::/EFI/BOOT/BOOTARM.EFI"], check=True)
