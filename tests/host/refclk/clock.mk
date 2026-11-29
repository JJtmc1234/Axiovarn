# SPDX-License-Identifier: MIT
# Host tests for the refclk math and the clock logic against a fake CPU/PIT. Not QEMU.
#   make -C tests/host/refclk -f clock.mk test
CC ?= gcc
CFLAGS ?= -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined
KSRC ?= ../../../kernel
OUT ?= .
DEFS := -DAX_REFCLK_HOST_TEST -DAX_PIT_SPIN_LIMIT=100000ull -DAX_HPET_SPIN_LIMIT=100000ull
K := $(KSRC)/arch/x86_64
# control target needs a caller-owned AX_TMP
MUT ?= $(AX_TMP)/refclk-mut
LIBS := $(K)/pit.c $(K)/hpet.c $(K)/refclk_math.c
.PHONY: test control clean
test: $(OUT)/clock-test $(OUT)/math-test $(OUT)/soft-test
	$(OUT)/math-test | tail -1
	$(OUT)/clock-test
	$(OUT)/soft-test
$(OUT)/soft-test: test_soft.c fake_hw.c fake_hw.h $(K)/tsc.c $(LIBS) $(K)/refclk_hw.h
	$(CC) $(CFLAGS) $(DEFS) -pthread -I$(KSRC)/include -o $@ test_soft.c fake_hw.c $(K)/tsc.c $(LIBS)
# Negative controls: mutated copies of tsc.c must make the new tests FAIL (scratch under $(MUT)).
#  noidem: the early "already calibrated" return removed -> the "twice" cases fail.
#  nonatomic: soft_ns updated with plain += -> the two-thread test loses updates.
control: test_clock.c test_soft.c fake_hw.c fake_hw.h $(K)/tsc.c $(LIBS) $(K)/refclk_hw.h
	@test -n "$(AX_TMP)" || { echo "control: set AX_TMP to a caller-owned scratch dir"; exit 2; }
	mkdir -p $(MUT)
	sed -z 's/\tif (__atomic_load_n(&tsc_freq, __ATOMIC_ACQUIRE))\n\t\treturn 0;\n//' $(K)/tsc.c > $(MUT)/tsc_noidem.c
	cmp -s $(MUT)/tsc_noidem.c $(K)/tsc.c && { echo "noidem mutation did not apply"; exit 1; } || true
	$(CC) $(CFLAGS) $(DEFS) -I$(KSRC)/include -I$(K) -o $(MUT)/clock-noidem test_clock.c fake_hw.c $(MUT)/tsc_noidem.c $(LIBS)
	! $(MUT)/clock-noidem > $(MUT)/noidem.out 2>/dev/null
	grep -q 'FAIL refclk_clock.twice_' $(MUT)/noidem.out
	@echo "control noidem: FAILS as required: `grep -c FAIL $(MUT)/noidem.out` failing cases"
	sed 's/__atomic_add_fetch(&soft_ns, SOFT_STEP_NS, __ATOMIC_RELAXED)/(soft_ns += SOFT_STEP_NS)/' $(K)/tsc.c > $(MUT)/tsc_nonatomic.c
	cmp -s $(MUT)/tsc_nonatomic.c $(K)/tsc.c && { echo "nonatomic mutation did not apply"; exit 1; } || true
	$(CC) -std=gnu11 -O2 -Wall $(DEFS) -pthread -I$(KSRC)/include -I$(K) -o $(MUT)/soft-nonatomic test_soft.c fake_hw.c $(MUT)/tsc_nonatomic.c $(LIBS)
	! $(MUT)/soft-nonatomic 2> $(MUT)/nonatomic.err
	@cat $(MUT)/nonatomic.err; echo "control nonatomic: FAILS as required (updates lost)"
	rm -f $(MUT)/tsc_noidem.c $(MUT)/clock-noidem $(MUT)/noidem.out $(MUT)/tsc_nonatomic.c $(MUT)/soft-nonatomic $(MUT)/nonatomic.err
	-rmdir $(MUT)
$(OUT)/clock-test: test_clock.c ../nocore.h fake_hw.c fake_hw.h $(K)/pit.c $(K)/tsc.c $(K)/hpet.c $(K)/refclk_math.c $(K)/refclk_hw.h
	$(CC) $(CFLAGS) $(DEFS) -I$(KSRC)/include -o $@ test_clock.c fake_hw.c $(K)/pit.c $(K)/tsc.c $(K)/hpet.c $(K)/refclk_math.c
$(OUT)/math-test: test_refclk.c ../nocore.h $(K)/refclk_math.c
	$(CC) $(CFLAGS) -I$(KSRC)/include -o $@ test_refclk.c $(K)/refclk_math.c
clean:
	rm -f $(OUT)/clock-test $(OUT)/math-test $(OUT)/soft-test
