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

### Update: env defaults, TCG, BIOS/UEFI how-to (2026-11-28)
- mkiso.sh env contract (L02): BUILD (default build), KERNEL (default $BUILD/kernel.elf), OUT (default $ISO, else $BUILD/axiovarn.iso). Command-line KERNEL=/OUT=/ISO= args beat env. AXV_* vars are ignored.
- Device-path refusal hardened: realpath -m on OUT and ISO_ROOT, so /dev/* and symlinks into /dev are refused, as are block devices. Tested /dev/null, /dev/zero, symlink to /dev/null: all refused, rc 1.
- Tested: ISO+KERNEL env, BUILD-only env, arg-over-env, missing-kernel error. All as designed.
- TCG (-accel tcg, stub ISO): BIOS boot shows the stub serial line; UEFI boot (OVMF) shows it too (slow, not timed precisely). QEMU ran to timeout since the stub halts.
- Observation: with `serial: yes`, Limine's own console output (escape codes plus "limine: ..." lines) goes to COM1 before kernel output. Smoke tests must grep for the banner, not expect a clean log. `serial: no` or `verbose: no` would quiet it if L06 wants.

### How W14 runs BIOS vs UEFI against build/axiovarn.iso
Hybrid ISO: limine-bios-cd.bin (El Torito) + `limine bios-install` MBR stage for BIOS; limine-uefi-cd.bin + EFI/BOOT/BOOTX64.EFI for UEFI.
- BIOS: qemu-system-x86_64 -M q35 -m 256M -display none -serial file:bios.log -no-reboot -cdrom build/axiovarn.iso   (SeaBIOS default; add -enable-kvm or -accel tcg)
- UEFI: cp /usr/share/edk2/x64/OVMF_VARS.4m.fd to a temp file, then add -drive if=pflash,format=raw,readonly=on,file=/usr/share/edk2/x64/OVMF_CODE.4m.fd -drive if=pflash,format=raw,file=<temp vars copy>
- Which path ran: Limine's version line in the serial log ends "(x86-64, BIOS)" or "(x86-64, UEFI)" (seen: "Limine 12.9.4 (x86-64, UEFI)").
- The stub halts: use a timeout or isa-debug-exit; rc 124 is not a failure with the stub.

### Update: BOOT_TIMEOUT (2026-11-28)
- Measured BIOS+KVM, single runs (two each), stub-free real kernel: limine.conf timeout 3 -> banner at 3.2 s; timeout 0 -> 0.32 s. So Limine's menu timeout was the boot-time cost.
- mkiso.sh now accepts optional BOOT_TIMEOUT=<int> (env or arg): rewrites the `timeout:` line in the STAGED config only. boot/limine.conf is untouched; default keeps the config value (3). Non-integer values are rejected (rc 1); a config without a timeout line is rejected.
- Verified: BOOT_TIMEOUT=0 ISO boots in 0.32 s with banner; default ISO still 3.2 s; staged conf shows `timeout: 0`, source conf still `timeout: 3`.
- Not tested: UEFI with timeout 0; BOOT_TIMEOUT with a custom conf using other timeout syntax.

### Update: MUST FIX from W09 review, mkiso.sh deletion safety (2026-11-28)
- Bug: ISO_ROOT was only checked against /dev, then `rm -rf "$ISO_ROOT"`. ISO_ROOT=$HOME or a scratch dir would be wiped.
- Fix: BUILD, OUT, ISO_ROOT are resolved with realpath -m. OUT and ISO_ROOT must be strictly inside $BUILD; BUILD must not be /, $HOME, the repo root or cwd; ISO_ROOT must not equal/contain /, $HOME, repo or cwd, nor be OUT's directory. /dev and block-device refusals kept. rm -rf only runs on an existing ISO_ROOT that holds the marker file .axiovarn-iso-root (written by the script) or, for dirs from older versions, whose only top-level entries are boot and/or EFI. Any other existing dir: refused with an error, nothing deleted. Behaviour change: OUT outside $BUILD is now refused (set BUILD to its directory).
- Tested (scratch dirs stand in for $HOME; important.txt survived every refusal): ISO_ROOT=fake $HOME, /, ., .., symlink->outside, build/../outside, BUILD itself; BUILD=fake $HOME, /, repo root; OUT outside BUILD; OUT=/dev/null; unmarked dir with important.txt; dir with boot/ plus a foreign file; ISO_ROOT containing the repo. All rc 1. Normal path built twice (2nd run replaced a stale file in the marked iso_root); legacy iso_root from the old script accepted; BOOT_TIMEOUT=0 ISO still boots (banner in ~0.3 s, KVM).
- Not tested: ISO_ROOT on a bind mount; a non-bash caller; UEFI after the fix. The marker file (empty) ends up inside the ISO.

### Update: W09 minors + marker out of ISO + scratch location (2026-11-28)
- W09 minor 1: legacy (unmarked) staging dirs are now accepted only if the top-level entries are exactly boot/EFI AND boot/limine/limine.conf and EFI/BOOT/BOOTX64.EFI exist. A user dir with only boot/f is refused (tested, file survives).
- W09 minor 2: word-splitting `ls -A` loop replaced with a nullglob/dotglob glob loop; a dir holding a file named "boot EFI" is refused (tested).
- W09 minor 3: BOOT_TIMEOUT (and the timeout: line presence) is validated before anything is deleted (tested: bad value leaves the old staging dir intact).
- L06: marker excluded from the image with xorriso `-m .axiovarn-iso-root`; `xorriso -indev ... -find` shows no marker entry (count 0). Marker still lives in iso_root.
- Archie rule: scratch/ISOs/logs now go under ~/.cache/axiovarn/L06-W03/ (not /tmp), deleted after each run. Complied; test dir removed (0 KiB left). Old /tmp scratchpad keeps only ~84 KiB of evidence logs and the stub.
- Not tested: UEFI boot of the final script; ISO_ROOT on a bind mount.
