# L06-W01 STATE
- Status: IDLE, waiting for assignment from lead L06
- Merged main (new comms rules, 2026-11-28): workers talk only to lead L06 and L06 siblings; leads relay to Archie.
- Read: CLAUDE.md, docs/ORGANIZATION.md, TODO.md (T001-T005 AVAILABLE, none claimed by me)
- Note: CLAUDE.md still says "240 workers (W01-W15)"; org is now 7 per lead (112). Flagged to L06.
- Branch: agent/L06-W01

## HOLD (per L06, 2026-11-28)
T002 (Makefile) is claimed by L06 but NOT confirmed by Archie; TODO.md still AVAILABLE. Plan only, no Makefile code until L06 confirms.

## Plan sketch: T002 Makefile targets
Host tools present: qemu-system-x86_64, xorriso, limine; OVMF at /usr/share/edk2/x64 and OVMF_CODE_4M.fd / OVMF_VARS_4M.fd (verify exact paths when implementing).
Layout: Makefile, configs/defconfig, .config (generated, gitignored), build/ (gitignored), kernel/, boot/limine.conf.
- defconfig: copy configs/defconfig -> .config
- menuconfig: nano-friendly fallback or kconfig-frontend if available; must not hard-require tools not installed (check first)
- all/kernel: build kernel ELF into build/ using .config (depends on T001 kernel sources)
- iso: stage build/iso_root (kernel, limine.conf, limine bios/uefi files), xorriso -> build/prometheus.iso
- run: qemu-system-x86_64 -enable-kvm, OVMF pflash (copy VARS to build/), -cdrom iso, -serial stdio, -display none option
- debug: run with -s -S (gdb on :1234)
- test: hook for T005 harness (scripts/test-boot.sh), fails if harness missing, never fakes a pass
- clean: remove build/ only
Safety: no target touches any physical disk; QEMU uses file-backed images only.
Open questions for L06: Kconfig tool choice for menuconfig; kernel language/toolchain (depends on T001); who owns kernel/ layout.
