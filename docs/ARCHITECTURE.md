<!-- SPDX-License-Identifier: MIT -->
# Architecture

Confirmed by JJ. Details are refined by Atlas and the leads and recorded in DECISIONS.md.

- Original modular monolithic kernel. Minimal core, dynamically loaded drivers, boot critical code built in. Ring 0 for kernel and modules, Ring 3 for applications.
- Languages: C, assembly, Rust, C++ where appropriate, Python for tooling and AI infrastructure.
- Boot: Limine first, original UEFI bootloader later. Legacy BIOS eventually.
- Config: Kconfig style, with make targets defconfig, menuconfig, oldconfig, modules, iso, run, debug, test, clean.
- Linux compatibility inside the kernel: Linux syscalls beside native ones, ELF loading and dynamic linking. Claims need executable tests.
- Windows compatibility: Wine ported to Axiovarn, mostly outside the kernel.
- Filesystem: VFS with PromFS (native, to be renamed), ext4, Btrfs, NTFS, FAT32, exFAT, ISO 9660, tmpfs. Combined Unix and Windows layout (/bin, /home, /Program Files, /Users, /Windows, /ai, /compat and so on). /home/user and C:\Users\user are the same directory.
- Mutable system with automatic snapshots and recovery. Traditional config files plus an optional declarative layer. Hardware, config, AI state and services exposed as files.
- Init: original `prominit` (to be renamed), systemctl compatible later. Package manager: original `ax`, binary and source, official repositories core, extra and testing plus independent third-party repositories, configurable trust and signature verification, stable and dev channels, recovery snapshots. Updates restart affected services and never force a reboot, with live kernel patching as a later goal.
- libc: musl first, glibc for Linux compatibility, original libc later. Version aware dynamic linking and multiple library versions side by side.
- Graphics: Wayland first, original native desktop with Plasma style customization, loosely coupled to the kernel. Audio: PipeWire first, original subsystem possible later.
- Logging: structured JSONL with dmesg, journalctl, cat, grep and less friendly views. Crash recovery per application.
- Privileges: root, sudo, su, file permissions, graphical elevation, fine grained capabilities. Human controlled recovery and shutdown stay outside any AI's authority.
- Shells: Zsh default, Bash for scripts, free choice.

Open: system level AI integration (Decision 65).
