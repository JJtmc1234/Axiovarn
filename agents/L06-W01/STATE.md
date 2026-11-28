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

## Provisional assumptions from L06 (pending Archie confirm; still NO Makefile code)
1. Config: no Linux Kconfig on host. Plain `config/defconfig` KEY=value -> `.config`. menuconfig = small shell front end over whiptail (verified present at /usr/bin/whiptail; `dialog` absent; nano present as fallback editor).
2. Toolchain: clang --target=x86_64-unknown-none-elf + ld.lld, freestanding. CC and LD are Makefile variables so T001 can override. (clang, ld.lld, gcc present; no x86_64-elf-gcc.)
3. kernel/ is owned by T001. Makefile only assumes kernel/ produces build/kernel.elf; use wildcard/stub target so it works before T001 lands.

## Agreed naming with L06-W03 (planning only, no code; hold continues until L06 go)
Vars: KERNEL=build/kernel.elf, LIMINE_CONF=boot/limine.conf, BUILD=build, ISO=$(BUILD)/prometheus.iso, ISO_ROOT=$(BUILD)/iso_root, LIMINE_DIR=/usr/share/limine, QEMU=qemu-system-x86_64, QEMU_MEM=512M, QEMU_EXTRA=, OVMF_CODE=/usr/share/edk2/x64/OVMF_CODE.4m.fd, OVMF_VARS=/usr/share/edk2/x64/OVMF_VARS.4m.fd (both verified to exist).
Split: W01 owns Makefile, all, defconfig, menuconfig, test, clean (clean removes $(BUILD)), and $(KERNEL) target. W03 owns iso, run, debug in mk/qemu.mk, included by Makefile.
Interface: iso depends on $(KERNEL) and $(LIMINE_CONF). W03 must copy OVMF_VARS into $(BUILD) before use (never write the system copy).

## Update 2026-11-28: project is now Axiovarn (merged main)
- Org: 8 leads x 15 workers; I stay under L06. Task IDs renumbered: Makefile+Kconfig = T002, boot test harness = T004 (was T005). T001 boot, T003 dev VM.
- Read: CLAUDE.md, ORGANIZATION, PHILOSOPHY, ARCHITECTURE, TARGET, TODO.
- ARCHITECTURE.md says Kconfig style targets: defconfig, menuconfig, oldconfig, modules, iso, run, debug, test, clean. TODO T002 omits oldconfig and modules; plan must cover them (oldconfig = fill missing keys in .config from defconfig; modules = stub until kernel has loadable modules).
- Rules: never fake results, no publishing/hosting, Makefile must not touch physical disks.
- L06 claimed T002, T004, T003, T001; awaiting Archie's draw. HOLD: no Makefile code.
- Agreed with L06-W03: ISO = $(BUILD)/axiovarn.iso (replaces prometheus.iso). All other names unchanged.

## Scope beyond TODO T002 (ARCHITECTURE.md-driven, accepted by L06, relayed to Archie)
- oldconfig: fill missing keys in .config from config/defconfig, keep existing values.
- modules: stub; prints "no loadable modules yet" and exits 0.
Still HOLD: no Makefile code until L06 sends go (waiting on Archie's claim result).
