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

# Environment handed to delegate scripts (contract).
export ARCH BUILD KERNEL ISO CC LD
export AXV_ISO    = $(ISO)
export AXV_BUILD  = $(BUILD)
export AXV_CONFIG = $(CONFIG)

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

.DEFAULT_GOAL := help
.DELETE_ON_ERROR:
.SECONDARY:

# Config-derived variables (CONFIG_FOO=...) when present. Absent before `make defconfig`.
# Only included once .config exists, so `make help` etc. work before `make defconfig`.
ifneq ($(wildcard $(CONFIG)),)
-include $(AX_CONFIG_MK)
endif

# Component build rules (written by other teams). Objects land under $(BUILD)/.
# Tolerate their absence so the skeleton works standalone.
-include $(wildcard kernel/*/Makefile.inc)
-include kernel/Makefile.inc

# Delegation targets: iso run debug test modules clean distclean (written by L02-W06).
-include make/targets.mk

# Test-suite target for the build system itself (written by L02-W07).
-include tests/make/check-make.mk

.PHONY: all help doctor version defconfig menuconfig oldconfig config-check

all: $(KERNEL)

# version.h is generated before the kernel is built (order-only; the rule for $(KERNEL) lives in kernel/Makefile.inc).
$(KERNEL): | version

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
	@echo 'make: error: $(CONFIG) missing; run "make defconfig" first' >&2; exit 1

# Generated files follow .config. Grouped target (&:, make >= 4.3) so the recipe runs once under -j.
# genconfig.py rewrites an output only when its content changed (interface per L02-W05).
$(AX_CONFIG_MK) $(AX_AUTOCONF_H) &: $(CONFIG) scripts/genconfig.py
	@$(call ax_need,scripts/genconfig.py,L02-W05)
	$(call ax_say,GEN,$(AX_CONFIG_MK))
	$(Q)python3 scripts/genconfig.py --config $(CONFIG) --mk $(AX_CONFIG_MK) --header $(AX_AUTOCONF_H)

scripts/genconfig.py: ;

# The kernel is rebuilt when generated config content changes.
$(KERNEL): $(AX_AUTOCONF_H)

# ---- tools check and version stamp -----------------------------------------
doctor:
	@CC='$(CC)' LD='$(LD)' MAKE='$(MAKE)' scripts/check-tools.sh

# Runs on every build via the kernel's order-only dependency; version.sh is a no-op when unchanged.
version:
	@$(call ax_need,scripts/version.sh,L02-W10)
	$(Q)CONFIG='$(CONFIG)' BUILD='$(BUILD)' scripts/version.sh

# ---- help ----------------------------------------------------------------
help:
	@echo 'Axiovarn build system'
	@echo
	@echo 'Configuration:'
	@echo '  defconfig    write $(CONFIG) from configs/$(ARCH)_defconfig'
	@echo '  oldconfig    update $(CONFIG), keep answers, add new defaults'
	@echo '  menuconfig   interactive configuration'
	@echo 'Build and run (QEMU only):'
	@echo '  all          build $(KERNEL)'
	@echo '  iso          build $(ISO)'
	@echo '  run          boot the ISO in QEMU'
	@echo '  debug        boot the ISO in QEMU waiting for a debugger'
	@echo '  test         run the boot tests; any delegate failure makes make exit 2'
	@echo '  modules      (stub: no modules yet, builds nothing)'
	@echo '  doctor       check that required host tools are installed'
	@echo '  version      regenerate $(BUILD)/generated/ax/version.h'
	@echo 'Cleaning:'
	@echo '  clean        remove $(BUILD)/ only'
	@echo '  distclean    clean, and remove $(CONFIG)'
	@echo
	@echo 'Variables (override as VAR=value): ARCH=$(ARCH) BUILD=$(BUILD) KERNEL=$(KERNEL)'
	@echo '  ISO=$(ISO) CONFIG=$(CONFIG) CC=$(CC) LD=$(LD) CFLAGS=$(CFLAGS) J=$(J) V=$(V)'
	@echo '  V=1 shows full commands. Parallel: make -j$(J)'
