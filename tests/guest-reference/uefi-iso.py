#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

from pathlib import Path
import subprocess
import sys
import tempfile


iso, application = map(Path, sys.argv[1:])
with tempfile.TemporaryDirectory(prefix="ctrboot-optical-") as directory:
    boot_image = Path(directory) / "BOOT.IMG"
    with boot_image.open("wb") as image:
        image.truncate(16 * 1024 * 1024)
    subprocess.run(["mkfs.fat", "-F", "16", boot_image], check=True)
    subprocess.run(["mmd", "-i", boot_image, "::/EFI", "::/EFI/BOOT"], check=True)
    subprocess.run(["mcopy", "-i", boot_image, application, "::/EFI/BOOT/BOOTARM.EFI"], check=True)
    subprocess.run(["xorriso", "-as", "mkisofs", "-V", "CTRBOOT_ARM", "-e", boot_image.name,
                    "-no-emul-boot", "-o", iso, directory], check=True)
