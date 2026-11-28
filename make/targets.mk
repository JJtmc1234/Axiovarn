# SPDX-License-Identifier: MIT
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

# ---- timeouts: digits only, at most 4 ---------------------------------------------------------------
# A bad SMOKE_TIMEOUT (abc, empty, 1.5) made smoke.sh run with NO timeout (hang); BOOT_TIMEOUT is read by
# mkiso.sh from the environment. Validate in make, before anything slow runs. Failure: message, exit 1
# (make exits 2). BOOT_TIMEOUT unset or empty means "keep the config value" (mkiso.sh semantics).
define ax_check_smoke_timeout
	@v=$(call ax_sq,$(SMOKE_TIMEOUT)); \
	case "$$v" in ""|*[!0-9]*) ok=0;; *) if [ "$${#v}" -le 4 ]; then ok=1; else ok=0; fi;; esac; \
	if [ "$$ok" -ne 1 ]; then \
		printf 'make test: SMOKE_TIMEOUT must be a non-negative integer of at most 4 digits, got %s\n' $(call ax_sq,$(SMOKE_TIMEOUT)) >&2; exit 1; \
	fi
endef
# $(call ax_check_boot_timeout,<target label>)
define ax_check_boot_timeout
	@if [ -n "$${BOOT_TIMEOUT+x}" ]; then v="$$BOOT_TIMEOUT"; \
		case "$$v" in *[!0-9]*) ok=0;; *) if [ "$${#v}" -le 4 ]; then ok=1; else ok=0; fi;; esac; \
		if [ "$$ok" -ne 1 ]; then \
			printf 'make %s: BOOT_TIMEOUT must be digits only (at most 4), got %s\n' $(call ax_sq,$(1)) "'$$v'" >&2; exit 1; \
		fi; \
	fi
endef
.PHONY: ax-check-smoke-timeout
ax-check-smoke-timeout:
	$(call ax_check_smoke_timeout)

# ---- flags stamps: CFLAGS/TEST_CFLAGS/BOOT_TIMEOUT changes must rebuild ------------------------------
# Small files in $(BUILD) holding the effective values; rewritten ONLY when the content changes (so mtimes
# stay put and nothing rebuilds needlessly). Contents are deterministic (no time, no host data).
#  .cflags.stamp  CC LD CFLAGS ASFLAGS LDFLAGS -> kernel objects and the kernel depend on it
#  .isoflags.stamp BOOT_TIMEOUT (env, unset vs value) LIMINE_DIR LIMINE_CONF -> the ISO depends on it
# (For `make test-iso` the sub-make has its own BUILD, so TEST_CFLAGS changes show up in CFLAGS there.)
AX_CFLAGS_STAMP  = $(BUILD)/.cflags.stamp
AX_ISOFLAGS_STAMP = $(BUILD)/.isoflags.stamp
.PHONY: ax-stamp-force
ax-stamp-force:

$(AX_CFLAGS_STAMP): ax-stamp-force
	@mkdir -p $(call ax_sq,$(BUILD)) && \
	printf '%s\n' 'CC=$(subst ','\'',$(CC))' 'LD=$(subst ','\'',$(LD))' 'CFLAGS=$(subst ','\'',$(CFLAGS))' \
		'ASFLAGS=$(subst ','\'',$(ASFLAGS))' 'LDFLAGS=$(subst ','\'',$(LDFLAGS))' > $(call ax_sq,$@.new) && \
	if cmp -s $(call ax_sq,$@.new) $(call ax_sq,$@); then rm -f $(call ax_sq,$@.new); else mv -f $(call ax_sq,$@.new) $(call ax_sq,$@); fi

$(AX_ISOFLAGS_STAMP): ax-stamp-force
	@mkdir -p $(call ax_sq,$(BUILD)) && \
	printf '%s\n' "BOOT_TIMEOUT=$${BOOT_TIMEOUT:-<unset>}" 'LIMINE_DIR=$(subst ','\'',$(LIMINE_DIR))' 'LIMINE_CONF=$(subst ','\'',$(LIMINE_CONF))' > $(call ax_sq,$@.new) && \
	if cmp -s $(call ax_sq,$@.new) $(call ax_sq,$@); then rm -f $(call ax_sq,$@.new); else mv -f $(call ax_sq,$@.new) $(call ax_sq,$@); fi

# Kernel objects and the kernel itself are rebuilt when the compile/link flags change. (KOBJ comes from
# kernel/Makefile.inc; absent => nothing to attach to, and the kernel rule stub reports "not yet available".)
$(KERNEL) $(KOBJ): $(AX_CFLAGS_STAMP)

# ---- ISO overrides outside BUILD are never rebuilt ---------------------------------------------------
# `make run ISO=/some/other.iso` used to rebuild that file from the normal kernel and overwrite it. Rule:
# an ISO that lies OUTSIDE $(BUILD) and already exists is used AS-IS: run/debug/test(smoke) do not depend on
# `iso` for it, and `make iso` refuses to rebuild it (an ISO that does not exist yet is built as usual).
ax_isodir        := $(abspath $(BUILD))/
ax_iso_external  := $(if $(filter $(ax_isodir)%,$(abspath $(ISO))),,yes)
ax_iso_asis      := $(and $(ax_iso_external),$(wildcard $(ISO)))
AX_ISO_DEP        = $(if $(ax_iso_asis),,iso)
# $(call ax_note_iso_asis,<target>): one stdout line when the ISO is used as-is.
define ax_note_iso_asis
	$(if $(ax_iso_asis),@printf 'make %s: using existing ISO %s as-is (outside BUILD=%s, not rebuilt)\n' $(call ax_sq,$(1)) $(call ax_sq,$(abspath $(ISO))) $(call ax_sq,$(BUILD)))
endef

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
# A set-but-EMPTY BOOT_TIMEOUT is unset before the delegate runs (mkiso.sh rejects an empty value;
# empty means "keep the config value").
# Optional 6th arg: env set name (AX_ENV_<name>). Optional 7th arg: a line printed LAST (stdout), pass or fail.
define ax_delegate
	@if [ ! -e $(call ax_sq,$(2)) ]; then \
		printf 'make %s: not yet available: %s does not exist (owner %s)\n' $(call ax_sq,$(1)) $(call ax_sq,$(2)) $(call ax_sq,$(3)) >&2; exit $(AX_MISSING_RC); \
	elif [ ! -x $(call ax_sq,$(2)) ]; then \
		printf 'make %s: not yet available: %s is not executable (owner %s)\n' $(call ax_sq,$(1)) $(call ax_sq,$(2)) $(call ax_sq,$(3)) >&2; exit $(AX_MISSING_RC); \
	fi; \
	if [ -z "$${BOOT_TIMEOUT-x}" ]; then unset BOOT_TIMEOUT; fi; \
	$(or $(AX_ENV_$(or $(6),$(1))),$(AX_DELEGATE_ENV)) $(call ax_sq,$(2)) $(4); rc=$$?; \
	if [ -n $(call ax_sq,$(5)) ] && [ "$$rc" -eq $(call ax_sq,$(5)) ]; then \
		printf 'guest reported pass (isa-debug-exit %s)\n' $(call ax_sq,$(5)); exit 0; \
	fi; \
	if [ "$$rc" -ne 0 ]; then printf 'make %s: %s exited with status %s\n' $(call ax_sq,$(1)) $(call ax_sq,$(2)) "$$rc" >&2; fi; \
	$(if $(7),printf '%s\n' $(call ax_sq,$(7));) \
	exit "$$rc"
endef

.PHONY: iso run debug test modules clean distclean test-iso

# $(KERNEL) is built by L06's kernel/Makefile.inc (via the top Makefile). If no rule exists
# yet, make stops with "No rule to make target": a clear failure, never a fake kernel.
$(ISO): $(KERNEL) $(wildcard boot/limine.conf) $(AX_ISOFLAGS_STAMP)
	$(if $(ax_iso_asis),@printf 'make iso: refusing to rebuild existing ISO %s: it is outside BUILD=%s (delete it yourself to rebuild)\n' $(call ax_sq,$(abspath $(ISO))) $(call ax_sq,$(BUILD)) >&2; exit 1)
	$(call ax_check_boot_timeout,iso)
	$(call ax_delegate,iso,$(MKISO_SH),$(MKISO_OWNER),)

iso: $(ISO)

# 33 = guest pass via isa-debug-exit ((0x10<<1)|1). Confirmed on a scratch kernel by L06-W04 (KVM boot: outl(0xf4,0x10) -> 33,
# outl(0xf4,0x00) -> 1); the real kernel has no debug-exit helper yet (ax_debug_exit coming). Status 1 is a FAIL, never a pass.
# Agents never open GUI windows: run/debug ALWAYS pass --headless (no option to turn it off here; a human
# can run scripts/run-qemu.sh directly). Without a guest debug-exit, a headless run ends with run-qemu.sh's
# own timeout, status 124: that is a FAILURE here and is never mapped to success.
run: $(AX_ISO_DEP)
	$(call ax_note_iso_asis,run)
	$(call ax_delegate,run,$(RUNQEMU_SH),$(RUNQEMU_OWNER),--iso $(call ax_abs,$(ISO)) --headless,33)

debug: $(AX_ISO_DEP)
	$(call ax_note_iso_asis,debug)
	$(call ax_delegate,debug,$(RUNQEMU_SH),$(RUNQEMU_OWNER),--iso $(call ax_abs,$(ISO)) --debug --headless,33)

# test-iso: sub-make builds the boot-test kernel+ISO in TEST_BUILD (own objects, same .config) and runs
# nothing. BOOT_TIMEOUT defaults to 0 for THIS build only (env or command line still wins); axv-test later
# sees the user's BOOT_TIMEOUT, not this default. A failed sub-make fails the target (make exits 2; the real
# status is on the "exited with status N" line). The axv-test fail-fast check is a prerequisite of test-iso
# only when `test` is a goal, so a plain `make test-iso` does not need axv-test.
.PHONY: ax-axv-test-ready
ax-axv-test-ready:
	$(call ax_check_script,test,$(AXV_TEST),$(AXV_OWNER))

test-iso: $(if $(filter test,$(MAKECMDGOALS)),ax-axv-test-ready ax-check-cases)
	$(call ax_check_boot_timeout,test-iso)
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

# ---- running ONE (or a few) axv-test case(s): make test CASE=kernel-smp[,other] -----------------------
# CASE: comma or space separated case names. Each must be letters, digits and dashes only (no paths, no
# shell characters) and match $(CASES_DIR)/<name>.case. Checked BEFORE anything is built; an unknown or
# malformed name lists the available cases and fails (make exits 2). CASE unset: axv-test gets no case
# arguments and runs every case in its default directory, exactly as before.
CASES_DIR ?= $(dir $(AXV_TEST))cases
ax_comma := ,
AX_CASE_NAMES = $(strip $(subst $(ax_comma), ,$(CASE)))
AX_CASE_ARGS  = $(foreach n,$(AX_CASE_NAMES),$(call ax_abs,$(CASES_DIR)/$(n).case))

define ax_check_cases
	@dir=$(call ax_sq,$(CASES_DIR)); names=$(call ax_sq,$(AX_CASE_NAMES)); \
	avail=$$(for f in "$$dir"/*.case; do [ -e "$$f" ] && basename "$$f" .case; done | sort | tr '\n' ' '); \
	if [ -z "$$names" ]; then \
		printf 'make test: CASE is empty (give case names, e.g. CASE=kernel-smp); available cases: %s\n' "$$avail" >&2; exit 1; \
	fi; \
	set -f; \
	for n in $$names; do \
		case "$$n" in \
			*[!A-Za-z0-9-]*) printf 'make test: bad case name %s: use letters, digits and dashes only; available cases: %s\n' "'$$n'" "$$avail" >&2; exit 1;; \
		esac; \
		if [ ! -f "$$dir/$$n.case" ]; then \
			printf 'make test: unknown case %s; available cases: %s\n' "'$$n'" "$$avail" >&2; exit 1; \
		fi; \
	done
endef

.PHONY: ax-check-cases ax-no-case-fallback test-list
ax-check-cases:
	$(if $(strip $(CASE)),$(call ax_check_cases),@:)

ax-no-case-fallback:
	$(if $(strip $(CASE)),@printf 'make test: CASE=%s needs tests/boot/axv-test (not available); the smoke fallback cannot run single cases\n' $(call ax_sq,$(CASE)) >&2; exit 1,@:)

# Prints the available case names, one per line (no build, no QEMU).
test-list:
	@dir=$(call ax_sq,$(CASES_DIR)); \
	if [ ! -d "$$dir" ]; then printf 'make test-list: not yet available: %s does not exist (owner %s)\n' "$$dir" $(call ax_sq,$(AXV_OWNER)) >&2; exit $(AX_MISSING_RC); fi; \
	for f in "$$dir"/*.case; do [ -e "$$f" ] && basename "$$f" .case; done | sort

ifeq ($(wildcard $(AXV_TEST)),)
AX_SMOKE_ONLY_MSG = make test: SMOKE ONLY (banner check, axv-test missing)
test: ax-no-case-fallback ax-check-smoke-timeout $(AX_ISO_DEP)
	$(call ax_check_script,test,$(SMOKE_SH),$(SMOKE_OWNER))
	$(call ax_check_boot_timeout,test)
	@mkdir -p $(call ax_abs,$(BUILD)/test-run)
	@echo "make test: axv-test not available, using smoke.sh (banner check only)"
	$(call ax_note_iso_asis,test)
	$(call ax_delegate,test,$(SMOKE_SH),$(SMOKE_OWNER),-i $(call ax_abs,$(ISO)) -t $(call ax_sq,$(SMOKE_TIMEOUT)) -l $(call ax_abs,$(BUILD)/test-run/smoke.log),,smoke,$(AX_SMOKE_ONLY_MSG))
else
# `make test` (axv-test present) = fail-fast check of axv-test, then test-iso, then axv-test.
test: ax-axv-test-ready ax-check-cases test-iso
	$(call ax_delegate,test,$(AXV_TEST),$(AXV_OWNER),$(AX_CASE_ARGS))
endif

# APPROVED STUB (L02): there are no loadable modules yet.
modules:
	@echo "make modules: STUB. There are no loadable modules yet, so nothing was built."

clean:
	rm -rf -- $(call ax_sq,$(BUILD))

# Removes build/ and the generated config. Never source files.
distclean: clean
	rm -f -- $(call ax_sq,$(CONFIG))

# Release pipeline (T036): make release, make release-check.
-include make/release.mk
