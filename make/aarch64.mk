# SPDX-License-Identifier: GPL-3.0-only
# make/aarch64.mk: AArch64 bring-up proof (T041). Owner: L14-W09 (build side), L14-W05 (runner, kernel/arch/aarch64).
# Optional include from the top Makefile, after make/targets.mk (an absent file is fine).
#
# Goals (both .PHONY, neither is a prerequisite of all, iso, test, run, debug or release):
#   aarch64        build the AArch64 proof kernel: tests/aarch64/run.sh --build-only
#   test-aarch64   build it, boot it under qemu-system-aarch64 -M virt (TCG, -display none) and judge the serial log
#                  (markers AND QEMU status 0). Prints "make test-aarch64: SKIPPED (qemu-system-aarch64 not found)"
#                  and exits 0 when the emulator is not installed; never a pass.
#
# Isolation from the x86-64 build: no x86 .config, config.mk, autoconf.h, ISO or kernel.elf is read or written. All output
# goes to $(AARCH64_BUILD) (default $(BUILD)/aarch64, so `make clean` already removes it). Only AARCH64_* variables are set
# here, with ?=; CC, LD, CFLAGS, LDFLAGS and the `origin CC` block of the top Makefile are not touched. These goals are
# listed in ax_nocfg (top Makefile), so the x86 build/config.mk is neither included nor regenerated for them, and they
# never get a parse-time "no .config" error. ax-aarch64-test-run is the internal goal of the test-aarch64 recipe.
# The recipes delete nothing. Delegation uses ax_delegate and ax_abs from make/targets.mk.

AARCH64_BUILD  ?= $(BUILD)/aarch64
AARCH64_RUNNER ?= tests/aarch64/run.sh
AARCH64_OWNER  ?= L14-W05
AARCH64_QEMU   ?= qemu-system-aarch64

# Environment handed to the runner (absolute paths only). The ax_delegate macro looks up AX_ENV_<target>.
AX_ENV_aarch64      = AXV_BUILD=$(call ax_abs,$(BUILD)) AARCH64_BUILD=$(call ax_abs,$(AARCH64_BUILD))
AX_ENV_test-aarch64 = AXV_BUILD=$(call ax_abs,$(BUILD)) AARCH64_BUILD=$(call ax_abs,$(AARCH64_BUILD))

.PHONY: aarch64 test-aarch64 ax-aarch64-test-run

aarch64:
	$(call ax_delegate,aarch64,$(AARCH64_RUNNER),$(AARCH64_OWNER),--build-only)

# The emulator check is inside the recipe: a missing emulator is a loud SKIPPED line and exit 0 (an exit status of 77 from a
# delegate would make make print "exited with status 77" and exit 2). A missing runner is still an error (exit 69).
test-aarch64:
	@if command -v $(call ax_sq,$(AARCH64_QEMU)) >/dev/null 2>&1; then \
		$(MAKE) --no-print-directory ax-aarch64-test-run; \
	else \
		echo 'make test-aarch64: SKIPPED (qemu-system-aarch64 not found)'; \
	fi

ax-aarch64-test-run:
	$(call ax_delegate,test-aarch64,$(AARCH64_RUNNER),$(AARCH64_OWNER),)
