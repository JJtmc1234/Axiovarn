<!-- SPDX-License-Identifier: MIT -->
# Status

2026-11-28. First boot achieved. Archie built the merged main and booted it in QEMU: UEFI/OVMF with KVM and BIOS/SeaBIOS both print `Axiovarn kernel booted` from the original kernel via Limine. The kernel then halts. That is all it does.

Working: kernel build with clang and ld.lld, ISO build, QEMU run script, the Axiovarn-DEV-001 VM image and scripts (2 TiB sparse qcow2, snapshots, safety guards).

Not working or unverified: everything else. Interrupts, memory manager, console, filesystems, syscalls and userspace exist only as host tested code or plans. Limine's HHDM does not map MMIO, so LAPIC and IOAPIC need the memory manager (T005) first.

Workforce: 256 subordinate sessions (16 leads, 240 workers) launching on a Foot server.
