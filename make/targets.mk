# make/targets.mk: delegation targets for T002. Owner: L02-W06. Included by the top Makefile (L02-W01).
# Every variable below uses ?= so the top Makefile's values win; defaults match the T002 contract.

BUILD   ?= build
KERNEL  ?= $(BUILD)/kernel.elf
ISO     ?= $(BUILD)/axiovarn.iso
CONFIG  ?= .config

# Delegate scripts (overridable) and the team that owns each one.
MKISO_SH     ?= scripts/mkiso.sh
RUNQEMU_SH   ?= scripts/run-qemu.sh
AXV_TEST     ?= tests/boot/axv-test
MKISO_OWNER  ?= L06
RUNQEMU_OWNER ?= L06
AXV_OWNER    ?= L08

# Exit status used when a delegate is missing (EX_UNAVAILABLE). Never 0.
AX_MISSING_RC ?= 69

# Env handed to every delegate.
AX_DELEGATE_ENV = ISO='$(ISO)' KERNEL='$(KERNEL)' BUILD='$(BUILD)' \
                  AXV_ISO='$(ISO)' AXV_BUILD='$(BUILD)' AXV_CONFIG='$(CONFIG)'

# $(call ax_delegate,<target>,<script>,<owner>,<args>[,<guest-pass-code>])
# Optional 5th arg: a status treated as success with the message "guest reported pass
# (isa-debug-exit N)". Used for run/debug only (run-qemu.sh documents 33 = guest pass); never for test.
# Fails with "not yet available (owner Lxx)" if the script is missing or not executable.
# Otherwise runs it; a non-zero status is reported with the exact code (make itself can only
# exit 2 after a failed recipe, so the code is named in the message).
define ax_delegate
	@if [ ! -e '$(2)' ]; then \
		echo "make $(1): not yet available: $(2) does not exist (owner $(3))" >&2; exit $(AX_MISSING_RC); \
	elif [ ! -x '$(2)' ]; then \
		echo "make $(1): not yet available: $(2) is not executable (owner $(3))" >&2; exit $(AX_MISSING_RC); \
	fi; \
	$(AX_DELEGATE_ENV) '$(2)' $(4); rc=$$?; \
	if [ -n '$(5)' ] && [ $$rc -eq '$(5)' ]; then echo "guest reported pass (isa-debug-exit $(5))"; exit 0; fi; \
	if [ $$rc -ne 0 ]; then echo "make $(1): $(2) exited with status $$rc" >&2; fi; \
	exit $$rc
endef

.PHONY: iso run debug test modules clean distclean

# $(KERNEL) is built by L06's kernel/Makefile.inc (via the top Makefile). If no rule exists
# yet, make stops with "No rule to make target": a clear failure, never a fake kernel.
$(ISO): $(KERNEL)
	$(call ax_delegate,iso,$(MKISO_SH),$(MKISO_OWNER),)

iso: $(ISO)

# 33 = guest pass via isa-debug-exit (documented in scripts/run-qemu.sh header).
run: iso
	$(call ax_delegate,run,$(RUNQEMU_SH),$(RUNQEMU_OWNER),--iso '$(ISO)',33)

debug: iso
	$(call ax_delegate,debug,$(RUNQEMU_SH),$(RUNQEMU_OWNER),--iso '$(ISO)' --debug,33)

test: iso
	$(call ax_delegate,test,$(AXV_TEST),$(AXV_OWNER),)

# APPROVED STUB (L02): there are no loadable modules yet.
modules:
	@echo "make modules: STUB. There are no loadable modules yet, so nothing was built."

clean:
	rm -rf -- '$(BUILD)'

# Removes build/ and the generated config. Never source files.
distclean: clean
	rm -f -- '$(CONFIG)'
