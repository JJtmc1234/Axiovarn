# SPDX-License-Identifier: MIT
# userspace/ai/Makefile (T040 phase 0, owner L13-W06). Standalone, no libraries beyond libc.
#
#   make -C userspace/ai all     build build/axai and build/aictl
#   make -C userspace/ai test    build, then run tests/test_*.c and tests/test_*.sh (sorted)
#   make -C userspace/ai clean   remove userspace/ai/build
#
# HOOK STATUS: this Makefile is NOT included by the top level Makefile or by
# userspace/Makefile.inc. Those belong to L02 and L05, so no hook was added here.
# If wanted, the minimal safe hook is one line in userspace/Makefile.inc (L05):
#   ai-phase0: ; $(MAKE) -C userspace/ai all test
# Nothing in the OS build depends on this directory (AI stays optional).
#
# Link lines: axai = axai.o aicfg.o nodump.o ; aictl = aictl.o aicfg.o store.o nodump.o.
# nodump.o (tests/support/nodump.c) sets PR_SET_DUMPABLE 0 before main in every host-test binary
# and in the phase 0 axai and aictl builds, so a crash cannot raise a core dump popup.
# Every C test links all non-main objects. Tests are HOST-TESTED only (host scratch
# --root dirs), never run inside Axiovarn or QEMU. Shell tests get AI_BUILD, AXAI,
# AICTL and AI_DIR in the environment. A missing rg or nm fails the test target.

CC      ?= cc
CFLAGS  ?= -O1 -g
AIFLAGS := -std=c11 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -Iinclude
B       := build

NODUMP     := $(B)/nodump.o
LIB_OBJ    := $(B)/aicfg.o $(B)/store.o $(NODUMP)
C_TESTS    := $(sort $(wildcard tests/test_*.c))
SH_TESTS   := $(sort $(wildcard tests/test_*.sh))
C_TEST_BIN := $(patsubst tests/%.c,$(B)/tests/%,$(C_TESTS))

.PHONY: all test clean check-tools
all: $(B)/axai $(B)/aictl

$(B)/%.o: src/%.c | $(B)
	$(CC) $(AIFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(B)/axai: $(B)/axai.o $(B)/aicfg.o $(NODUMP)
	$(CC) $(AIFLAGS) $(CFLAGS) $^ -o $@

$(B)/aictl: $(B)/aictl.o $(B)/aicfg.o $(B)/store.o $(NODUMP)
	$(CC) $(AIFLAGS) $(CFLAGS) $^ -o $@

$(B)/tests/%: tests/%.c $(LIB_OBJ) | $(B)/tests
	$(CC) $(AIFLAGS) $(CFLAGS) -MMD -MP $< $(LIB_OBJ) -o $@

$(B)/nodump.o: tests/support/nodump.c | $(B)
	$(CC) $(AIFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(B) $(B)/tests:
	mkdir -p $@

check-tools:
	@for t in rg nm; do \
	  command -v $$t >/dev/null 2>&1 || { echo "FAIL: required tool '$$t' not found (needed by test_independence.sh)"; exit 1; }; \
	done

# Runs every test in sorted order (compiled C tests and shell tests mixed by name),
# continues after a failure, then fails if any failed or if no test was found.
test: check-tools all $(C_TEST_BIN)
	@fail=0; n=0; \
	export AI_BUILD="$(CURDIR)/$(B)" AXAI="$(CURDIR)/$(B)/axai" AICTL="$(CURDIR)/$(B)/aictl" AI_DIR="$(CURDIR)"; \
	for t in $$(printf '%s\n' $(C_TESTS) $(SH_TESTS) | sort); do \
	  n=$$((n+1)); echo "== $$t (HOST-TESTED)"; \
	  case $$t in \
	    *.sh) bash $$t ;; \
	    *.c)  $(B)/tests/$$(basename $$t .c) ;; \
	  esac || { echo "FAIL: $$t"; fail=$$((fail+1)); }; \
	done; \
	if [ $$n -eq 0 ]; then echo "FAIL: no tests found"; exit 1; fi; \
	if [ $$fail -ne 0 ]; then echo "FAIL: $$fail of $$n tests failed"; exit 1; fi; \
	echo "OK: $$n tests passed (HOST-TESTED, not run in Axiovarn/QEMU)"

clean:
	$(RM) -r $(B)

-include $(wildcard $(B)/*.d $(B)/tests/*.d)
