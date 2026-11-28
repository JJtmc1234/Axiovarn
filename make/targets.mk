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

# `make test` builds a separate kernel+ISO with TEST_CFLAGS in TEST_BUILD (never mixed with $(BUILD)),
# then runs tests/boot/axv-test on it. BOOT_TIMEOUT, if the user sets it, reaches axv-test untouched
# through the environment (no default is invented here).
TEST_BUILD  ?= $(BUILD)/test
TEST_CFLAGS ?= -DAX_BOOT_TEST=1

# Exit status used when a delegate is missing (EX_UNAVAILABLE). Never 0.
AX_MISSING_RC ?= 69

# Shell-safe single quoting of any value (handles embedded single quotes): $(call ax_sq,<value>)
ax_sq = '$(subst ','\'',$(1))'

# Absolute path of a value, resolved by the shell at run time (handles spaces; the path need not exist).
# Delegates may chdir (axv-test runs its cases under tests/boot/cases), so they get ABSOLUTE paths.
ax_abs = "$$(realpath -m -- $(call ax_sq,$(1)))"

# Env handed to every delegate (all paths absolute).
AX_DELEGATE_ENV = ISO=$(call ax_abs,$(ISO)) KERNEL=$(call ax_abs,$(KERNEL)) BUILD=$(call ax_abs,$(BUILD)) \
                  AXV_ISO=$(call ax_abs,$(ISO)) AXV_BUILD=$(call ax_abs,$(BUILD)) AXV_CONFIG=$(call ax_abs,$(CONFIG))

# Env for `make test`: the test ISO/kernel under TEST_BUILD, BUILD (run dirs) stays the normal one.
AX_ENV_test = ISO=$(call ax_abs,$(TEST_BUILD)/axiovarn.iso) KERNEL=$(call ax_abs,$(TEST_BUILD)/kernel.elf) \
              BUILD=$(call ax_abs,$(BUILD)) AXV_ISO=$(call ax_abs,$(TEST_BUILD)/axiovarn.iso) \
              AXV_BUILD=$(call ax_abs,$(BUILD)) AXV_CONFIG=$(call ax_abs,$(CONFIG))

# $(call ax_check_script,<target>,<script>,<owner>): fail fast with "not yet available" if missing.
define ax_check_script
	@if [ ! -e $(call ax_sq,$(2)) ]; then \
		printf 'make %s: not yet available: %s does not exist (owner %s)\n' $(call ax_sq,$(1)) $(call ax_sq,$(2)) $(call ax_sq,$(3)) >&2; exit $(AX_MISSING_RC); \
	elif [ ! -x $(call ax_sq,$(2)) ]; then \
		printf 'make %s: not yet available: %s is not executable (owner %s)\n' $(call ax_sq,$(1)) $(call ax_sq,$(2)) $(call ax_sq,$(3)) >&2; exit $(AX_MISSING_RC); \
	fi
endef

# $(call ax_delegate,<target>,<script>,<owner>,<args>[,<guest-pass-code>])
# <args> must already be shell-quoted by the caller (use ax_sq / ax_abs).
# Missing/non-executable script: "make <t>: not yet available: <path> does not exist|is not executable (owner Lxx)".
# Delegate failure: "make <t>: <script> exited with status N". NOTE: make's own "Error N" line is NOT the
# delegate's code (make exits 2); the real code is on the "exited with status N" line.
# Optional 5th arg: a status treated as success with "guest reported pass (isa-debug-exit N)".
# Used for run/debug only (run-qemu.sh documents 33 = guest pass); never for test.
define ax_delegate
	@if [ ! -e $(call ax_sq,$(2)) ]; then \
		printf 'make %s: not yet available: %s does not exist (owner %s)\n' $(call ax_sq,$(1)) $(call ax_sq,$(2)) $(call ax_sq,$(3)) >&2; exit $(AX_MISSING_RC); \
	elif [ ! -x $(call ax_sq,$(2)) ]; then \
		printf 'make %s: not yet available: %s is not executable (owner %s)\n' $(call ax_sq,$(1)) $(call ax_sq,$(2)) $(call ax_sq,$(3)) >&2; exit $(AX_MISSING_RC); \
	fi; \
	$(or $(AX_ENV_$(or $(6),$(1))),$(AX_DELEGATE_ENV)) $(call ax_sq,$(2)) $(4); rc=$$?; \
	if [ -n $(call ax_sq,$(5)) ] && [ "$$rc" -eq $(call ax_sq,$(5)) ]; then \
		printf 'guest reported pass (isa-debug-exit %s)\n' $(call ax_sq,$(5)); exit 0; \
	fi; \
	if [ "$$rc" -ne 0 ]; then printf 'make %s: %s exited with status %s\n' $(call ax_sq,$(1)) $(call ax_sq,$(2)) "$$rc" >&2; fi; \
	exit "$$rc"
endef

.PHONY: iso run debug test modules clean distclean test-iso

# $(KERNEL) is built by L06's kernel/Makefile.inc (via the top Makefile). If no rule exists
# yet, make stops with "No rule to make target": a clear failure, never a fake kernel.
$(ISO): $(KERNEL) $(wildcard boot/limine.conf)
	$(call ax_delegate,iso,$(MKISO_SH),$(MKISO_OWNER),)

iso: $(ISO)

# 33 = guest pass via isa-debug-exit ((0x10<<1)|1). Confirmed on a scratch kernel by L06-W04 (KVM boot: outl(0xf4,0x10) -> 33,
# outl(0xf4,0x00) -> 1); the real kernel has no debug-exit helper yet (ax_debug_exit coming). Status 1 is a FAIL, never a pass.
# Agents never open GUI windows: run/debug ALWAYS pass --headless (no option to turn it off here; a human
# can run scripts/run-qemu.sh directly). Without a guest debug-exit, a headless run ends with run-qemu.sh's
# own timeout, status 124: that is a FAILURE here and is never mapped to success.
run: iso
	$(call ax_delegate,run,$(RUNQEMU_SH),$(RUNQEMU_OWNER),--iso $(call ax_abs,$(ISO)) --headless,33)

debug: iso
	$(call ax_delegate,debug,$(RUNQEMU_SH),$(RUNQEMU_OWNER),--iso $(call ax_abs,$(ISO)) --debug --headless,33)

# test-iso: sub-make builds the boot-test kernel+ISO in TEST_BUILD (own objects, same .config) and runs
# nothing. BOOT_TIMEOUT defaults to 0 for THIS build only (env or command line still wins); axv-test later
# sees the user's BOOT_TIMEOUT, not this default. A failed sub-make fails the target (make exits 2; the real
# status is on the "exited with status N" line). The axv-test fail-fast check is a prerequisite of test-iso
# only when `test` is a goal, so a plain `make test-iso` does not need axv-test.
.PHONY: ax-axv-test-ready
ax-axv-test-ready:
	$(call ax_check_script,test,$(AXV_TEST),$(AXV_OWNER))

test-iso: $(if $(filter test,$(MAKECMDGOALS)),ax-axv-test-ready)
	@BOOT_TIMEOUT="$${BOOT_TIMEOUT-0}" $(MAKE) BUILD=$(call ax_sq,$(TEST_BUILD)) KERNEL=$(call ax_sq,$(TEST_BUILD)/kernel.elf) \
		ISO=$(call ax_sq,$(TEST_BUILD)/axiovarn.iso) CFLAGS=$(call ax_sq,$(CFLAGS) $(TEST_CFLAGS)) iso; rc=$$?; \
	if [ "$$rc" -ne 0 ]; then \
		printf 'make test-iso: building the boot-test ISO in %s failed (sub-make exited with status %s)\n' $(call ax_sq,$(TEST_BUILD)) "$$rc" >&2; exit 1; \
	fi

# Fallback while L08's harness is not merged: when $(AXV_TEST) does not exist, `make test` builds the normal
# ISO and runs L06's smoke test (banner check only; exit 0 pass, 1 fail, 2 timeout). If $(AXV_TEST) exists
# (even if not executable) the full flow below is used, so a broken harness is reported, never silently skipped.
SMOKE_SH    ?= tests/boot/smoke.sh
SMOKE_OWNER ?= L06
SMOKE_TIMEOUT ?= 60
ifeq ($(wildcard $(AXV_TEST)),)
test: iso
	$(call ax_check_script,test,$(SMOKE_SH),$(SMOKE_OWNER))
	@mkdir -p $(call ax_abs,$(BUILD)/test-run)
	@echo "make test: axv-test not available, using smoke.sh (banner check only)"
	$(call ax_delegate,test,$(SMOKE_SH),$(SMOKE_OWNER),-i $(call ax_abs,$(ISO)) -t $(call ax_sq,$(SMOKE_TIMEOUT)) -l $(call ax_abs,$(BUILD)/test-run/smoke.log),,smoke)
else
# `make test` (axv-test present) = fail-fast check of axv-test, then test-iso, then axv-test.
test: ax-axv-test-ready test-iso
	$(call ax_delegate,test,$(AXV_TEST),$(AXV_OWNER),)
endif

# APPROVED STUB (L02): there are no loadable modules yet.
modules:
	@echo "make modules: STUB. There are no loadable modules yet, so nothing was built."

clean:
	rm -rf -- $(call ax_sq,$(BUILD))

# Removes build/ and the generated config. Never source files.
distclean: clean
	rm -f -- $(call ax_sq,$(CONFIG))
