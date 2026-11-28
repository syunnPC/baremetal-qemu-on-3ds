#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import argparse
import mmap
from pathlib import Path
import struct
import subprocess
import tempfile
import time


RAM_SIZE = 640 << 20
MAILBOX = 0x1FFEF200
BUFFERS = (0x18300000, 0x18380000, 0x18400000,
           0x18480000, 0x18500000, 0x18580000)
HEIGHT = 240
WIDTHS = (400, 400, 320) * 2
GREEN = bytes((0, 255, 0))


def frame(width, pixels, fill=(0, 0, 0)):
    data = bytearray(bytes(fill) * (width * HEIGHT))
    for (x, y), color in pixels.items():
        offset = (x * HEIGHT + HEIGHT - 1 - y) * 3
        data[offset:offset + 3] = bytes(color)
    return bytes(data)


def run(qemu, image, addresses, expected, timeout, checks=BUFFERS):
    with tempfile.TemporaryDirectory(prefix="ctrboot-arm11-") as directory:
        ram = Path(directory) / "ram"
        with ram.open("w+b") as store:
            store.truncate(RAM_SIZE)
            with mmap.mmap(store.fileno(), RAM_SIZE) as memory:
                struct.pack_into("<7I", memory, MAILBOX, 0x31424643, *addresses)
                guards = [(address - 1, address + len(data))
                          for address, data in zip(checks, expected)]
                for before, after in guards:
                    memory[before] = 0x97
                    memory[after] = 0xA7

                command = [
                    qemu, "-M", "none,memory-backend=ram", "-accel", "tcg",
                    "-cpu", "arm11mpcore", "-m", "640M", "-display", "none",
                    "-serial", "none", "-monitor", "none",
                    "-object", f"memory-backend-file,id=ram,mem-path={ram},size=640M,share=on",
                    "-device", f"loader,file={image},cpu-num=0",
                ]
                with subprocess.Popen(command, stdin=subprocess.DEVNULL) as process:
                    try:
                        deadline = time.monotonic() + timeout
                        while True:
                            if process.poll() is not None:
                                raise RuntimeError(f"QEMU exited with status {process.returncode}")

                            frames = [memory[address:address + len(data)]
                                      for address, data in zip(checks, expected)]
                            if frames == expected:
                                if any(memory[before] != 0x97 or memory[after] != 0xA7
                                       for before, after in guards):
                                    raise RuntimeError("scanout changed guard bytes")
                                return

                            if frames[0][1:3] == bytes((0, 255)):
                                check = frames[0][0]
                                if check == 255:
                                    raise RuntimeError("ARM11 payload reported a TCG fatal error")
                                raise RuntimeError(f"ARM11 TCG test failed on check {check}")
                            if time.monotonic() >= deadline:
                                break
                            time.sleep(0.02)

                        mismatches = [f"{address:#010x}" for address, got, want
                                      in zip(checks, frames, expected) if got != want]
                        raise RuntimeError("unexpected framebuffer contents at " + ", ".join(mismatches))
                    finally:
                        process.terminate()
                        try:
                            process.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            process.kill()


def main():
    parser = argparse.ArgumentParser(description="Verify the CTR bare-metal payload on an ARM11")
    parser.add_argument("image", type=Path)
    parser.add_argument("display_test", type=Path)
    parser.add_argument("--qemu", default="qemu-system-arm")
    parser.add_argument("--timeout", type=float, default=10)
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error("--timeout must be positive")

    top = {(0, 0): [1, 2, 3], (1, 0): [4, 5, 6],
           (0, 1): [7, 8, 9], (1, 1): [10, 11, 12]}
    bottom = {(0, 0): [13, 14, 15], (1, 0): [16, 17, 18],
              (0, 1): [19, 20, 21], (1, 1): [22, 23, 24]}
    rectangle = {
        (3 + x, 5 + y): (30 + x * 9 + y, 70 + x + y * 4, 190 - x * 11 - y * 3)
        for x in range(4) for y in range(9)
    }
    top.update(rectangle)
    bottom.update(rectangle)
    try:
        run(args.qemu, args.image, BUFFERS,
            [(GREEN * (w * HEIGHT)) if w == 400 else bytes(w * HEIGHT * 3) for w in WIDTHS],
            args.timeout)
        top_frame = frame(400, top)
        bottom_frame = frame(320, bottom, fill=(37, 67, 97))
        run(args.qemu, args.display_test, BUFFERS, [top_frame, top_frame, bottom_frame] * 2, args.timeout)

        unaligned = tuple(address + index % 4 for index, address in enumerate(BUFFERS))
        run(args.qemu, args.display_test, unaligned, [top_frame, top_frame, bottom_frame] * 2,
            args.timeout, checks=unaligned)

        bad_top = (BUFFERS[0], 0x185FFFFF, *BUFFERS[2:])
        run(args.qemu, args.display_test, bad_top,
            [bytes(400 * HEIGHT * 3), bytes(400 * HEIGHT * 3), bottom_frame] * 2, args.timeout)
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")

    print("ARM11 TCG, flat A32 guest, and dual-screen scanout passed")


if __name__ == "__main__":
    main()
