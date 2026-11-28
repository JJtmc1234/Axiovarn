<!-- SPDX-License-Identifier: MIT -->
# Axiovarn-DEV-001 dev VM (T003)

x86-64, QEMU/KVM q35, 16 vCPUs, 64 GiB RAM, 2 TiB sparse qcow2, OVMF (Secure Boot off), per-VM OVMF_VARS.
Files live in `~/vms/Axiovarn-DEV-001/` (override with `AXV_VM_DIR`). Never a physical disk.

- `create.sh`    create disk and vars (refuses to overwrite)
- `launch.sh`    `[--iso F] [--serial-log F] [--debug] [--dry-run] [-- qemu args]` (always headless, no GUI)
- `snapshot.sh`  `save|list|restore|delete [name]` (VM must be stopped)

Guards: disk/ISO must be regular files outside /dev; launch refuses below 300 GiB free (`AXV_MIN_FREE_GIB`).
OVMF with no media drops to the boot manager; pick "EFI Internal Shell" for the UEFI shell.
