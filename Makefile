# SPDX-License-Identifier: MIT
# Axiovarn top-level Makefile (skeleton). Owner: L02-W01. See agents/L02/T002-PLAN.md for the contract.
# Variables are overridable on the command line or in the environment.

# Grouped targets (&:) need GNU make 4.3 or newer.
ifneq ($(filter 3.% 4.0 4.0.% 4.1 4.1.% 4.2 4.2.%,$(MAKE_VERSION)),)
$(error GNU make >= 4.3 required, found $(MAKE_VERSION))
endif
ifeq ($(MAKE_VERSION),)
$(error cannot determine GNU make version; GNU make >= 4.3 required)
endif

ARCH    ?= x86_64
BUILD   ?= build
KERNEL  ?= $(BUILD)/kernel.elf
ISO     ?= $(BUILD)/axiovarn.iso
CONFIG  ?= .config
# make predefines CC=cc and LD=ld; treat those as unset.
ifeq ($(origin CC),default)
  CC = clang
endif
ifeq ($(origin LD),default)
  LD = ld.lld
endif
# CFLAGS is appended to, never replaced: users may pass CFLAGS on the command line or env.
CFLAGS  ?=
J       ?= $(shell nproc 2>/dev/null || echo 1)
V       ?= 0

# The ONE way configuration reaches the compiler (contract). kernel/Makefile.inc appends it to its CFLAGS.
AX_CONFIG_CFLAGS = -I$(BUILD)/generated -include ax/autoconf.h
AX_GENERATED     = $(BUILD)/generated
AX_CONFIG_MK     = $(BUILD)/config.mk
AX_AUTOCONF_H    = $(AX_GENERATED)/ax/autoconf.h

# ISO inputs (L06): bootloader config and Limine files. LIMINE_DIR is passed to scripts/mkiso.sh.
LIMINE_DIR  ?= /usr/share/limine
LIMINE_CONF ?= boot/limine.conf

# Environment handed to delegate scripts (contract).
export ARCH BUILD KERNEL ISO CC LD LIMINE_DIR LIMINE_CONF
export AXV_ISO    = $(ISO)
export AXV_BUILD  = $(BUILD)
export AXV_CONFIG = $(CONFIG)

space := $(subst ,, )

# Verbosity: default quiet ("  CC foo.o"), V=1 prints full commands.
ifeq ($(V),1)
  Q :=
  ax_say = @:
else
  Q := @
  ax_say = @printf '  %-7s %s\n' '$(1)' '$(2)'
endif

# Usage: $(call ax_missing,<path>,<owner>)  -> clear error, non-zero exit, never a silent pass.
# $(call ax_need,<path>,<owner>) expands to a shell snippet: fails unless <path> exists.
ax_need = test -e '$(1)' || { echo 'make: error: $(1) not yet available (owner $(2))' >&2; exit 1; }

# clean/distclean must be the only goal: `make -j8 iso clean` would race them.
ifneq ($(filter clean distclean,$(MAKECMDGOALS)),)
ifneq ($(words $(MAKECMDGOALS)),1)
$(error run clean/distclean as the only goal)
endif
endif

# ---- clean safety guard (owner: L02-W01) ---------------------------------------------------
# clean/distclean delete paths given by the user (BUILD, CONFIG). Refuse anything that is not clearly ours:
#  * BUILD that exists must resolve (symlinks followed) STRICTLY inside the source tree and hold no
#    git-tracked files, OR lie outside the tree and contain the marker $(BUILD)/.axiovarn-build that
#    our own build writes. A BUILD that does not exist is fine (nothing to remove).
#  * CONFIG (distclean) must be a plain file path inside the source tree, not a directory, not tracked.
# Paths with spaces or quotes are not supported and are refused.
ax_src := $(realpath $(CURDIR))
ifneq ($(filter clean distclean,$(MAKECMDGOALS)),)
ifeq ($(strip $(BUILD)),)
$(error refusing to clean: BUILD is empty)
endif
ifneq ($(or $(findstring ',$(BUILD)),$(findstring $(space),$(strip $(BUILD)))),)
$(error refusing to clean: BUILD='$(BUILD)' contains a quote or space)
endif
ax_b := $(realpath $(BUILD))
ifneq ($(ax_b),)
ax_b_inside := $(patsubst $(ax_src)/%,inside,$(ax_b))
ifeq ($(ax_b_inside),inside)
ax_b_rel := /$(patsubst $(ax_src)/%,%,$(ax_b))/
ifneq ($(or $(findstring /.git/,$(ax_b_rel)),$(findstring /.worktrees/,$(ax_b_rel))),)
$(error refusing to clean BUILD='$(BUILD)': it is or contains .git or .worktrees)
endif
ifneq ($(strip $(shell git -C '$(ax_src)' ls-files -- '$(ax_b)' 2>/dev/null | head -n 1)),)
$(error refusing to clean BUILD='$(BUILD)': it contains git-tracked source files)
endif
else ifeq ($(wildcard $(ax_b)/.axiovarn-build),)
$(error refusing to clean BUILD='$(BUILD)' ($(ax_b)): it is not inside the source tree and has no .axiovarn-build marker)
endif
endif
endif
ifneq ($(filter distclean,$(MAKECMDGOALS)),)
ifeq ($(strip $(CONFIG)),)
$(error refusing to distclean: CONFIG is empty)
endif
ifneq ($(or $(findstring ',$(CONFIG)),$(findstring $(space),$(strip $(CONFIG)))),)
$(error refusing to distclean: CONFIG='$(CONFIG)' contains a quote or space)
endif
ax_c := $(abspath $(CONFIG))
ifneq ($(patsubst $(ax_src)/%,inside,$(ax_c)),inside)
$(error refusing to distclean: CONFIG='$(CONFIG)' ($(ax_c)) is not a file inside the source tree)
endif
ifneq ($(wildcard $(CONFIG)/.),)
$(error refusing to distclean: CONFIG='$(CONFIG)' is a directory)
endif
ifneq ($(strip $(shell git -C '$(ax_src)' ls-files -- '$(ax_c)' 2>/dev/null | head -n 1)),)
$(error refusing to distclean: CONFIG='$(CONFIG)' is a git-tracked file)
endif
endif

.DEFAULT_GOAL := help
.DELETE_ON_ERROR:
.SECONDARY:

# Config-derived variables (CONFIG_FOO=...) when present. Absent before `make defconfig`.
# Only included once .config exists, so `make help` etc. work before `make defconfig`.
# Skipped for goals that must work even when it is missing or corrupt (clean, help, config tools).
ax_nocfg := $(filter clean distclean help modules test-list doctor menuconfig oldconfig defconfig %_defconfig aarch64 test-aarch64 ax-aarch64-test-run,$(MAKECMDGOALS))
ifeq ($(ax_nocfg),)
ifneq ($(wildcard $(CONFIG)),)
-include $(AX_CONFIG_MK)
endif
endif

# Component build rules (written by other teams). Objects land under $(BUILD)/.
# Tolerate their absence so the skeleton works standalone.
-include $(wildcard kernel/*/Makefile.inc)
-include kernel/Makefile.inc

# Optional userspace build (musl, rootfs); provides phony targets userspace, musl, rootfs (L05).
# Absent file is fine. .DEFAULT_GOAL is set to help, so it cannot hijack the default goal.
-include userspace/Makefile.inc

# Delegation targets: iso run debug test modules clean distclean (written by L02-W06).
-include make/targets.mk

# AArch64 bring-up proof (T041): goals aarch64 and test-aarch64, isolated from the x86-64 build.
-include make/aarch64.mk

# Test-suite target for the build system itself (written by L02-W07).
-include tests/make/check-make.mk

# The ISO is rebuilt when its builder script or any of its inputs change.
# wildcard: a missing file must not break the Makefile itself; `make doctor` reports missing Limine files.
AX_ISO_INPUTS = $(MKISO_SH) $(wildcard $(LIMINE_CONF) $(addprefix $(LIMINE_DIR)/,limine-bios-cd.bin limine-uefi-cd.bin limine-bios.sys BOOTX64.EFI))
$(ISO): $(AX_ISO_INPUTS)
$(MKISO_SH): ;

.PHONY: all help doctor version defconfig menuconfig oldconfig config-check

# ---- one command from a clean tree: `make all` ----------------------------
# Without a config, `make all` writes one from configs/$(ARCH)_defconfig (never overwrites an existing one),
# then builds the ISO in a second make so the new config is included. .DEFAULT_GOAL stays help.
# Goals that need a config but find none fail at parse time (exit 2, nothing created) and print the fix.
ax_cfggoals := iso run debug test test-iso $(ISO) $(KERNEL)
ifeq ($(wildcard $(CONFIG)),)
ifneq ($(filter $(ax_cfggoals),$(MAKECMDGOALS)),)
ifeq ($(filter all defconfig %_defconfig,$(MAKECMDGOALS))$(AX_FROM_ALL),)
$(error no $(CONFIG): run `make all` or `make qemu_defconfig`)
endif
endif
all:
	@echo 'make all: no $(CONFIG), using configs/$(ARCH)_defconfig; run `make menuconfig` to change it'
	@$(call ax_need,scripts/axconfig.py,L02-W03)
	$(Q)python3 scripts/axconfig.py --config $(CONFIG) defconfig configs/$(ARCH)_defconfig
	+$(MAKE) iso AX_FROM_ALL=1
else
all: iso
endif

# version.h is regenerated by every build (FORCE); version.sh rewrites it only when content changed,
# so the kernel relinks only then. The rule for $(KERNEL) itself lives in kernel/Makefile.inc.
AX_VERSION_H = $(AX_GENERATED)/ax/version.h
$(KERNEL): $(AX_VERSION_H)

# (iso/$(ISO)/run/debug/test dependencies live in make/targets.mk, W06.)

# If nobody supplied a rule for the kernel yet, fail loudly instead of "nothing to be done".
ifeq ($(wildcard kernel/Makefile.inc kernel/*/Makefile.inc),)
$(KERNEL):
	@echo 'make: error: $(KERNEL) not yet available: kernel/Makefile.inc missing (owner L06)' >&2; exit 1
endif

# ---- configuration -------------------------------------------------------
defconfig:
	@$(call ax_need,scripts/axconfig.py,L02-W03)
	$(Q)python3 scripts/axconfig.py --config $(CONFIG) defconfig configs/$(ARCH)_defconfig

# Profiles: make qemu_defconfig, vulcanus_defconfig, mother_defconfig, x86_64_defconfig (any configs/<name>_defconfig).
%_defconfig:
	@test -e 'configs/$*_defconfig' || { echo 'make: error: configs/$*_defconfig does not exist' >&2; exit 1; }
	@$(call ax_need,scripts/axconfig.py,L02-W03)
	$(Q)python3 scripts/axconfig.py --config $(CONFIG) defconfig configs/$*_defconfig

oldconfig:
	@$(call ax_need,scripts/axconfig.py,L02-W03)
	$(Q)python3 scripts/axconfig.py --config $(CONFIG) oldconfig

menuconfig:
	@$(call ax_need,scripts/axmenuconfig.py,L02-W04)
	$(Q)python3 scripts/axmenuconfig.py --config $(CONFIG)

# Generated files follow .config (staleness rule): changing .config regenerates them.
$(CONFIG):
	@echo 'make: error: no $(CONFIG): run `make all` or `make qemu_defconfig`' >&2; exit 1

# Generated files follow .config. Grouped target (&:, make >= 4.3) so the recipe runs once under -j.
# genconfig.py rewrites an output only when its content changed (interface per L02-W05).
$(AX_CONFIG_MK) $(AX_AUTOCONF_H) &: $(CONFIG) scripts/genconfig.py
	@$(call ax_need,scripts/genconfig.py,L02-W05)
	$(call ax_say,GEN,$(AX_CONFIG_MK))
	$(Q)mkdir -p '$(BUILD)' && touch '$(BUILD)/.axiovarn-build'
	$(Q)python3 scripts/genconfig.py --config $(CONFIG) --mk $(AX_CONFIG_MK) --header $(AX_AUTOCONF_H)

scripts/genconfig.py: ;

# The kernel is rebuilt when generated config content changes.
$(KERNEL): $(AX_AUTOCONF_H)

# ---- tools check and version stamp -----------------------------------------
doctor:
	@CC='$(CC)' LD='$(LD)' MAKE='$(MAKE)' scripts/check-tools.sh

version: $(AX_VERSION_H)

$(AX_VERSION_H): FORCE
	@$(call ax_need,scripts/version.sh,L02-W10)
	$(Q)mkdir -p '$(BUILD)' && touch '$(BUILD)/.axiovarn-build'
	$(Q)CONFIG='$(CONFIG)' BUILD='$(BUILD)' scripts/version.sh

FORCE:
.PHONY: FORCE

# ---- help ----------------------------------------------------------------
help:
	@echo 'Axiovarn build system'
	@echo
	@echo 'Configuration:'
	@echo '  defconfig    write $(CONFIG) from configs/$(ARCH)_defconfig'
	@echo '  oldconfig    update $(CONFIG), keep answers, add new defaults'
	@echo '  menuconfig   interactive configuration'
	@echo 'Build and run (QEMU only):'
	@echo '  all          the one command for a clean tree: writes $(CONFIG) from configs/$(ARCH)_defconfig if it is'
	@echo '               missing (an existing one is never touched), then builds $(ISO). See docs/BUILDING.md'
	@echo '  iso          build $(ISO)'
	@echo '  run          boot the ISO in QEMU, always headless (-display none); ends with status 124'
	@echo '               (failure) unless the guest writes debug-exit 0x10 (status 33 = pass)'
	@echo '  debug        like run, and additionally waits for a debugger'
	@echo '  test         boot tests: axv-test on a boot-test ISO built in build/test; without axv-test:'
	@echo '               normal ISO + smoke.sh (banner check only). Any delegate failure makes make exit 2'
	@echo '               make test CASE=name[,name...] runs only those axv-test cases (tests/boot/cases/<name>.case;'
	@echo '               letters, digits, dashes); an unknown name lists the available cases; unset CASE runs all'
	@echo '  test-list    print the available axv-test case names'
	@echo '  test-iso     build the boot-test kernel+ISO in build/test (CFLAGS + TEST_CFLAGS=-DAX_BOOT_TEST=1);'
	@echo '               BOOT_TIMEOUT defaults to 0 for this build only; runs nothing'
	@echo '  release      clean normal ISO in $(BUILD)/release-work, the full test flow, then packaging into'
	@echo '               RELEASE_DIR/<version>/: ISO, SHA256SUMS, manifest.json, RELEASE-NOTES.md. Refuses a dirty'
	@echo '               tree unless ALLOW_DIRTY=1, and a HEAD that is not on origin/main unless ALLOW_UNPUSHED=1.'
	@echo '               Moves RELEASE_DIR/latest-good only when everything is green; RELEASE_DIR survives clean and'
	@echo '               distclean. Needs tests/boot/axv-test; CASE= is refused. Never overwrites a release'
	@echo '  release-check  two clean builds with the same SOURCE_DATE_EPOCH; compares kernel and ISO sha256'
	@echo '  modules      (stub: no modules yet, builds nothing)'
	@echo '  aarch64      build the AArch64 bring-up proof kernel in $(BUILD)/aarch64 (not part of iso/test)'
	@echo '  test-aarch64 boot it under qemu-system-aarch64 -M virt, headless; SKIPPED if the emulator is missing'
ifneq ($(wildcard userspace/Makefile.inc),)
	@echo '  userspace    build userspace programs'
	@echo '  musl         build the musl libc sysroot'
	@echo '  rootfs       build the root filesystem image'
endif
	@echo '  doctor       check that required host tools are installed'
	@echo '  version      regenerate $(BUILD)/generated/ax/version.h'
	@echo 'Cleaning:'
	@echo '  clean        remove $(BUILD)/ only'
	@echo '  distclean    clean, and remove $(CONFIG)'
	@echo
	@echo 'Variables (override as VAR=value): ARCH=$(ARCH) BUILD=$(BUILD) KERNEL=$(KERNEL)'
	@echo '  ISO=$(ISO) CONFIG=$(CONFIG) CC=$(CC) LD=$(LD) CFLAGS=$(CFLAGS) J=$(J) V=$(V)'
	@echo '  release only: RELEASE_DIR (output directory, default releases), SOURCE_DATE_EPOCH (default: HEAD commit time),'
	@echo '    ALLOW_DIRTY=1, ALLOW_UNPUSHED=1 (see release above)'
	@echo '  test only: TEST_BUILD (default BUILD/test), TEST_CFLAGS (default -DAX_BOOT_TEST=1), SMOKE_TIMEOUT (60)'
	@echo '  BOOT_TIMEOUT (seconds), if set in the environment, reaches mkiso.sh untouched; unset keeps the config value'
	@echo '  SMOKE_TIMEOUT and BOOT_TIMEOUT must be non-negative integers of at most 4 digits; unset or empty BOOT_TIMEOUT keeps the config value'
	@echo '  An ISO= override outside BUILD that already exists is used as-is by run/debug/test (smoke);'
	@echo '    make iso refuses to rebuild it (delete it yourself to rebuild)'
	@echo '  Changing CFLAGS, TEST_CFLAGS or BOOT_TIMEOUT rebuilds the kernel or ISO (.cflags.stamp, .isoflags.stamp in the build dir)'
	@echo '  Without tests/boot/axv-test, make test ends with: make test: SMOKE ONLY (banner check, axv-test missing)'
	@echo '  V=1 shows full commands. Parallel: make -j$(J)'
