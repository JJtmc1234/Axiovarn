# SPDX-License-Identifier: MIT
# tmpfs build and host tests. Run from anywhere: make -C kernel/fs/tmpfs test
# AXINC must contain ax/alloc.h, ax/log.h and axfs/vfs.h (kernel/include + kernel/fs/include in the tree).
HERE    := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
AXINC   ?= -I$(HERE)../../include -I$(HERE)../include
BUILD   ?= $(HERE)build
KCFLAGS := -std=c11 -Wall -Wextra -Werror -O2 -g -ffreestanding -fno-builtin \
           -fno-tree-loop-distribute-patterns -fno-stack-protector $(AXINC) -I$(HERE)
HCFLAGS := -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined $(AXINC) -I$(HERE)

all: $(BUILD)/tmpfs.o $(BUILD)/tmpfs_vfs.o

$(BUILD)/%.o: $(HERE)%.c $(HERE)tmpfs.h
	@mkdir -p $(BUILD) && touch $(BUILD)/.axiovarn-build-owned
	$(CC) $(KCFLAGS) -c $< -o $@

# the kernel objects must not need libc: only ax_alloc/ax_free (and VFS hooks for the adapter)
check-undef: all
	@echo "undefined symbols in tmpfs.o:"; nm -u $(BUILD)/tmpfs.o
	@echo "undefined symbols in tmpfs_vfs.o:"; nm -u $(BUILD)/tmpfs_vfs.o

# core tests compile tmpfs.c with ASan/UBSan, the same source as the kernel object
$(BUILD)/test_tmpfs: $(HERE)test/test_tmpfs.c $(HERE)test/host_alloc.c $(HERE)tmpfs.c $(HERE)tmpfs.h
	@mkdir -p $(BUILD) && touch $(BUILD)/.axiovarn-build-owned
	$(CC) $(HCFLAGS) $(HERE)test/test_tmpfs.c $(HERE)test/host_alloc.c $(HERE)tmpfs.c $(HERE)../test/test_nodump.c -o $@

test: $(BUILD)/test_tmpfs
	$(BUILD)/test_tmpfs

# clean removes only what this Makefile built, by name, and only from a BUILD that holds the sentinel it created
# (BUILD can be overridden: a wrong BUILD must never be wiped).
PRODUCTS := tmpfs.o tmpfs_vfs.o test_tmpfs test_integration
clean:
	@if [ -d "$(BUILD)" ]; then \
	  [ -f "$(BUILD)/.axiovarn-build-owned" ] || { echo "refusing to clean $(BUILD): no .axiovarn-build-owned sentinel (not a build directory of this Makefile)" >&2; exit 1; }; \
	  for f in $(PRODUCTS); do rm -f -- "$(BUILD)/$$f"; done; rm -f -- "$(BUILD)/.axiovarn-build-owned"; rmdir "$(BUILD)" 2>/dev/null || true; \
	fi
test-clean:
	sh $(HERE)../test_clean_guard.sh $(HERE) all tmpfs.o tmpfs_vfs.o
.PHONY: test-clean
.PHONY: all test clean check-undef

# integration: tmpfs through the real VFS core. VFSDIR points at W01's kernel/fs/vfs (default: ../vfs).
VFSDIR ?= $(HERE)../vfs
$(BUILD)/test_integration: $(HERE)test/test_integration.c $(HERE)test/host_alloc.c $(HERE)tmpfs.c \
                           $(HERE)tmpfs_vfs.c $(HERE)tmpfs.h $(wildcard $(VFSDIR)/*.c)
	@mkdir -p $(BUILD) && touch $(BUILD)/.axiovarn-build-owned
	$(CC) $(HCFLAGS) $(filter %.c,$^) $(HERE)../test/test_nodump.c -o $@

test-integration: $(BUILD)/test_integration
	$(BUILD)/test_integration
.PHONY: test-integration
