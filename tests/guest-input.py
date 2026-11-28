#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

import argparse
import importlib.util
import json
from pathlib import Path
import shlex
import socket
import struct
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]


def read_until(path, marker, process):
    deadline = time.monotonic() + 15
    text = ""
    while time.monotonic() < deadline and process.poll() is None:
        text = path.read_text(errors="replace") if path.exists() else ""
        if marker in text:
            return
        if "FAILED" in text:
            break
        time.sleep(0.01)
    raise RuntimeError(f"Missing guest marker {marker!r} in {text!r}")


def send(stream, command, **arguments):
    stream.write(json.dumps({"execute": command, "arguments": arguments}).encode() + b"\n")
    stream.flush()
    while True:
        result = json.loads(stream.readline())
        if "return" in result:
            return
        if "error" in result:
            raise RuntimeError(result["error"])


def test(args, directory):
    pc = args.arch in ("i386", "x86_64")
    suffix = "" if pc else "-input"
    config = ROOT / "tests/guest-reference" / f"{args.arch}{suffix}.cfg"
    config = config.read_text().replace("ctrboot,keyboard=on", "none").replace("ctrboot,stacked=on", "none")
    config = config.replace("-serial stdio", f"-serial file:{directory / 'serial'}")
    config = config.replace(",flash-size=8M", "")
    replacements = {"/kernel.elf": args.guest.resolve()}
    if pc:
        replacements = {"/X86DISK.IMG": args.guest.resolve()}
        for filename in ("BIOS.BIN", "VGABIOS.BIN"):
            replacements[f"/{filename}"] = (args.roms / filename).resolve()
    options = []
    for token in shlex.split(config):
        for name, path in replacements.items():
            token = token.replace(name, str(path))
        options.append(token)

    qmp = directory / "qmp"
    serial = directory / "serial"
    prefix = "PS2" if pc else "VIRTIO"
    with subprocess.Popen([args.qemu or f"qemu-system-{args.arch}", *options,
                           "-qmp", f"unix:{qmp},server=on,wait=off"]) as process:
        try:
            read_until(serial, f"{prefix} INPUT READY", process)
            with socket.socket(socket.AF_UNIX) as connection:
                connection.settimeout(8)
                connection.connect(str(qmp))
                with connection.makefile("rwb") as stream:
                    json.loads(stream.readline())
                    send(stream, "qmp_capabilities")
                    for down in (True, False):
                        send(stream, "input-send-event", events=[
                            {"type": "key", "data": {
                                "key": {"type": "qcode", "data": "a"}, "down": down,
                            }}
                        ])
                    read_until(serial, f"{prefix} KEYBOARD PASS", process)
                    for down in (True, False):
                        send(stream, "input-send-event", events=[
                            {"type": "btn", "data": {"button": "right", "down": down}}
                        ])
                        marker = "POINTER DOWN" if down else "POINTER PASS"
                        read_until(serial, f"{prefix} {marker}", process)
        finally:
            if process.poll() is None:
                process.terminate()
    print(f"{args.arch}: guest {prefix} keyboard and pointer press/release passed")


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_handoff(args, directory):
    pc = args.arch in ("i386", "x86_64")
    handoff = load_module("handoff", ROOT / "tests/ctrboot-handoff.py")
    firmware = load_module("firmware", args.ctr_uefi_dir / "Tests/ctr_qemu_smoke.py")
    suffix = "" if pc else "-input"
    config = ROOT / "tests/guest-reference" / f"{args.arch}{suffix}.cfg"
    options = config.read_text().replace("ctrboot,stacked=on", "ctrboot,keyboard=on")
    files = ()
    if pc:
        files = tuple((args.roms / name, name) for name in ("BIOS.BIN", "VGABIOS.BIN", "KVMVAPIC.BIN"))
    disk = handoff.create_disk(directory, args.loader, args.payload, args.guest, options,
                               system=args.arch, system_guest_name="X86DISK.IMG" if pc else "kernel.elf",
                               system_extra_files=files)
    x, y = (14, 8) if pc else (4, 4)
    pixel = firmware.FRAMEBUFFER + firmware.PIXEL_SIZE * (x * firmware.SCREEN_HEIGHT +
                                                           firmware.SCREEN_HEIGHT - 1 - y)
    colors = ("0000a8", "00a800", "a80000") if pc else ("125a79", "467ab1", "137519")
    values = tuple(bytes.fromhex(color)[::-1] for color in colors)

    class InputBoot(firmware.SmokeTest):
        def run(self):
            deadline = time.monotonic() + args.timeout
            stage = 0
            color = b""
            while time.monotonic() < deadline and self.process.poll() is None:
                self.tick()
                color = self.memory[pixel:pixel + 3]
                if color == values[stage]:
                    if stage == 2:
                        print(f"{args.arch}: 3DS B button delivered guest right-click press/release "
                              f"({self.sd_reads} SD reads)")
                        return
                    struct.pack_into("<H", self.memory, firmware.HID_PAD,
                                     0xfffd if stage == 0 else 0xffff)
                    stage += 1
                time.sleep(0.0001)
            raise RuntimeError(f"{args.arch} input stalled at step {stage}, "
                               f"color {color.hex()}, {self.sd_reads} SD reads")

    firmware.SmokeTest = InputBoot
    args.qemu = args.qemu or "qemu-system-arm"
    firmware.run_qemu(args, disk)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("arch", choices=("arm", "riscv32", "i386", "x86_64"))
    parser.add_argument("guest", type=Path)
    parser.add_argument("--roms", type=Path)
    parser.add_argument("--qemu")
    parser.add_argument("--payload", type=Path)
    parser.add_argument("--ctr-uefi-dir", type=Path)
    parser.add_argument("--firm", type=Path)
    parser.add_argument("--loader", type=Path)
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()
    if args.arch in ("i386", "x86_64") and args.roms is None:
        parser.error("PC tests require --roms")
    if args.payload and not all((args.ctr_uefi_dir, args.firm, args.loader)):
        parser.error("nested tests require --ctr-uefi-dir, --firm and --loader")
    with tempfile.TemporaryDirectory(prefix="ctr-input-test-") as work:
        if args.payload:
            test_handoff(args, Path(work))
        else:
            test(args, Path(work))


if __name__ == "__main__":
    main()
