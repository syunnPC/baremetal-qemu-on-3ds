# baremetal-qemu-on-3ds

> [!NOTE]
> This project uses LLMs.


## Overview
baremetal-qemu-on-3ds is a project that implements qemu machine emulators on (new) 3DS family.

<img width="25%" alt="Windows 2000 setup is running on New 3DS XL" src="https://github.com/user-attachments/assets/a3ec86b9-5e1f-4f2f-8418-babca00aea54" />

## Ported emulators

- RISC-V (32bit, version 10.2.1)
- ARM (32bit, version 10.2.1)
- i386 (version 9.2.4)
- x86-64 (version 9.2.4)

## How to use

Use [ctr-uefi](https://github.com/syunnPC/ctr-uefi) and [ctrboot](https://github.com/syunnPC/ctrboot) to boot the QEMU ELF with `QEMU.CFG` at the SD card root.

## Limitations

- Some features are not implemented yet (e.g. MTTCG, inter-core TCG cache sync, SD card paging for RISC-V)
- Performance will be extremely poor

## Third-party libraries

This project uses third-party libraries. See [NOTICE](NOTICE) for all third-party libraries and their license conditions.

## Legal disclaimer

This project is available under GPL-2.0 or later. See [LICENSE](LICENSE) for full text of GPL-2.0 license.

This project is independent, and is not supported by the QEMU project.
