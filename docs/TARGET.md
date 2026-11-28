<!-- SPDX-License-Identifier: MIT -->
# Target

## Audience
Ordinary users, gamers, developers, system administrators, enthusiasts, AI researchers, server operators, the project owner and family.

## Hardware design targets (not verified minimums)
Four CPU cores, 8 GB RAM, 64 GB storage, integrated or dedicated graphics, UEFI firmware. Legacy BIOS later.

## Architectures
x86-64 is primary, AArch64 secondary, i686 eventually. Architecture specific code stays isolated. Cross architecture executable translation will use existing open source technology where appropriate.

## Development host
Mother: Threadripper PRO 9965WX, 256 GB ECC RAM, QEMU/KVM. Dev VM `Axiovarn-DEV-001`: 16 vCPUs, 64 GiB RAM, 2 TB sparse QCOW2, OVMF, Limine. Everything is tested in QEMU before bare metal.

## Reference deployment
Vulcanus: Ryzen 9 9950X3D2, 128 GB DDR5, RTX PRO 6000 Blackwell, 8 TB NVMe. Bare metal compatibility is not claimed until verified.

## Editions
Desktop, Gaming, Developer, AI, Server, Minimal, Legacy. One core OS and package ecosystem. Users can switch editions without reinstalling.

## Success criteria
Boots in QEMU and on real hardware, installs safely, runs Linux and Windows applications that are tested one by one, runs local AI, and passes independent and daily-driver testing for 1.0.
