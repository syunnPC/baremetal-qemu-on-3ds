#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import os
import select
import subprocess
import sys
import time


def main():
    image, cpus, park, scenario = sys.argv[1:]
    memory = "256M" if scenario.startswith("upper-") else "128M"
    command = [
        os.environ["QEMU_SYSTEM_ARM"], "-M", "realview-eb-mpcore",
        "-accel", "tcg,thread=multi", "-smp", cpus, "-m", memory,
        "-display", "none", "-audio", "none", "-monitor", "none", "-serial", "none",
        "-qtest", "stdio", "-qtest-log", os.devnull,
        "-device", f"loader,file={image}",
    ]
    for core in range(int(cpus)):
        command.extend(["-device", f"loader,addr={park},cpu-num={core}"])

    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as qemu:
        try:
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                qemu.stdin.write(b"readl 0x00900000\n")
                qemu.stdin.flush()
                if not select.select([qemu.stdout], [], [], 1)[0]:
                    break
                status, value = qemu.stdout.readline().split()
                result = int(value, 16)
                if status != b"OK" or result not in (0, 0xD6000000):
                    raise RuntimeError(f"ARM11 scheduler check ({scenario}) failed with {result:#x}")
                if result != 0:
                    print(f"ARM11 scheduler passed ({scenario}, {cpus} emulated CPUs)")
                    return
                time.sleep(0.01)
            raise RuntimeError(f"ARM11 scheduler check ({scenario}) timed out")
        finally:
            qemu.terminate()
            try:
                qemu.wait(timeout=2)
            except subprocess.TimeoutExpired:
                qemu.kill()
                qemu.wait()


if __name__ == "__main__":
    main()
