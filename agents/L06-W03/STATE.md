# L06-W03 STATE

- Date: 2026-11-28
- Branch: agent/L06-W03 (merged main; has updated CLAUDE.md)
- Status: IDLE, waiting for assignment from lead L06
- Read: CLAUDE.md, docs/ORGANIZATION.md, TODO.md
- Comms rule (JJ, 2026-11-28): talk only to L06 and siblings under L06. Never Archie. L06 relays.
- Org: 16 leads x 7 workers (W01-W07) per JJ. CLAUDE.md and ORGANIZATION.md still say 240 workers / 15 per lead (stale), flagged to L06.
- Current task: none
- Blockers: none

## Hold (from L06, 2026-11-28)
No Makefile code until L06 confirms (T002/T005 claimed by L06, TODO.md not yet updated).
Planned job: T002 iso, run, debug targets (QEMU/OVMF).

### Findings (read-only survey)
- ISOs: never download. ~/ISOs holds distro ISOs; none needed, we build our own ISO.
- qemu-system-x86_64 11.1.2 at /usr/bin; qemu-img present; /dev/kvm rw (crw-rw-rw-).
- OVMF: /usr/share/edk2/x64/OVMF_CODE.4m.fd + OVMF_VARS.4m.fd (also /usr/share/edk2/OVMF_CODE_4M.fd, /usr/share/ovmf/). Secboot variant exists, not needed.
- ISO tools: xorriso at /usr/bin; no mkisofs, no grub-mkrescue.
- Limine: /usr/bin/limine, files in /usr/share/limine (BOOTX64.EFI, limine-bios-cd.bin, limine-uefi-cd.bin, limine-bios.sys).

### Plan (no code yet)
- iso: stage iso_root/ with kernel, limine.conf, limine-bios*.bin, EFI/BOOT/BOOTX64.EFI; xorriso -as mkisofs hybrid BIOS+UEFI; limine bios-install on the ISO.
- run: qemu-system-x86_64 -enable-kvm -M q35 -m 512M, OVMF_CODE as readonly pflash + per-build copy of OVMF_VARS in build/, -cdrom, -serial stdio, -display none option. Never touch physical disks.
- debug: same plus -s -S (gdb on :1234), -no-reboot -no-shutdown.
- Paths overridable via make vars (OVMF_CODE, OVMF_VARS, QEMU); fail with a clear message if missing; fall back to TCG if /dev/kvm is unusable.
- Depends on T001 (kernel + limine.conf) for a real boot; coordinate with whoever does T001 via L06.

### Update (L06, 2026-11-28)
- T001 has no owner. iso/run must work against a stub kernel and limine.conf set by variables; do not assume T001 exists.
- W01 owns the Makefile skeleton. Proposed to W01: vars KERNEL=build/kernel.elf, LIMINE_CONF, BUILD, ISO, ISO_ROOT, LIMINE_DIR, QEMU, OVMF_CODE, OVMF_VARS, QEMU_MEM, QEMU_EXTRA; my targets live in mk/qemu.mk included by W01's Makefile. Awaiting W01 reply.
- Still holding: no Makefile code until L06 confirms T002.

### Update: W01 accepted (2026-11-28)
- W01 accepted variable names and target split. Recorded in W01's STATE.md.
- run copies OVMF_VARS into $(BUILD) and uses the copy, never the system file (my plan already did this).
- W01 provides $(KERNEL) and uses "-include mk/qemu.mk" so the Makefile works before my file exists.
- Still holding: no code until L06 gives the go for T002.

### Update: Axiovarn rename (L06 relay of Archie, 2026-11-28)
- Project is now Axiovarn (folder/worktrees unchanged). Org is 8 leads x 15 workers (W01-W15). I stay under L06. Supersedes the 16x7 note above.
- Task IDs changed: T002 Makefile+Kconfig, T004 boot test harness, T003 dev VM, T001 Limine boot. L06 claimed T001-T004, awaiting Archie's draw result. TODO.md still shows them AVAILABLE.
- Read: CLAUDE.md, PHILOSOPHY, ARCHITECTURE, TARGET, TODO. Make targets per ARCHITECTURE: defconfig, menuconfig, oldconfig, modules, iso, run, debug, test, clean. Dev VM Axiovarn-DEV-001 uses OVMF+Limine.
- Rules: no publishing/hosting, never fake results.
- Still holding: no code until L06 says go. My iso/run/debug plan stands; naming in my files should say Axiovarn, not Prometheus (e.g. ISO=$(BUILD)/axiovarn.iso).

### Update: W01 confirmed axiovarn.iso (2026-11-28)
- ISO = $(BUILD)/axiovarn.iso agreed. W01 also owns oldconfig and modules (config side). My scope stays iso, run, debug.
- Still holding for L06's go.

### GO from L06: T001 image work (2026-11-28)
- I own boot/limine.conf and scripts/mkiso.sh (build/axiovarn.iso, hybrid BIOS+UEFI, xorriso + Limine). Makefile (L02, T002) will call the script.
- DONE: both written and committed. Tested with a stub ELF (outside repo): ISO builds; boots in QEMU/KVM via OVMF (UEFI) and via SeaBIOS (BIOS); stub serial line seen in both logs. QEMU exits by timeout (rc 124) since stub halts.
- Not tested: real kernel (W01/W02), Limine config options beyond basics, non-KVM TCG.
