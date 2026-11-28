# SPDX-License-Identifier: MIT
# Host build of the AXV-TEST programs. NOT the final Axiovarn build.
# Override CC/CFLAGS to use W03's musl toolchain when it lands, e.g.
#   make CC=<musl cc> CFLAGS='-static -O2 ...'
# Default is the host gcc, static (glibc): proves the tests compile and the
# checks are real, but says nothing about musl or Axiovarn.
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -static -fno-pie -no-pie
LDLIBS ?=
OUT ?= build
TESTS = hello argv_env malloc_free string errno_test stdio sigstatus axv-run-tests

all: $(addprefix $(OUT)/,$(TESTS))
$(OUT)/axv-run-tests: runner.c
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)
$(OUT)/%: %.c axv_test.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)
clean:
	rm -f $(addprefix $(OUT)/,$(TESTS))
.PHONY: all clean
