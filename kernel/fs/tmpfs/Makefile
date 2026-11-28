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
	@mkdir -p $(BUILD)
	$(CC) $(KCFLAGS) -c $< -o $@

# the kernel objects must not need libc: only ax_alloc/ax_free (and VFS hooks for the adapter)
check-undef: all
	@echo "undefined symbols in tmpfs.o:"; nm -u $(BUILD)/tmpfs.o
	@echo "undefined symbols in tmpfs_vfs.o:"; nm -u $(BUILD)/tmpfs_vfs.o

# core tests compile tmpfs.c with ASan/UBSan, the same source as the kernel object
$(BUILD)/test_tmpfs: $(HERE)test/test_tmpfs.c $(HERE)test/host_alloc.c $(HERE)tmpfs.c $(HERE)tmpfs.h
	@mkdir -p $(BUILD)
	$(CC) $(HCFLAGS) $(HERE)test/test_tmpfs.c $(HERE)test/host_alloc.c $(HERE)tmpfs.c -o $@

test: $(BUILD)/test_tmpfs
	$(BUILD)/test_tmpfs

clean:
	rm -rf $(BUILD)
.PHONY: all test clean check-undef

# integration: tmpfs through the real VFS core. VFSDIR points at W01's kernel/fs/vfs (default: ../vfs).
VFSDIR ?= $(HERE)../vfs
$(BUILD)/test_integration: $(HERE)test/test_integration.c $(HERE)test/host_alloc.c $(HERE)tmpfs.c \
                           $(HERE)tmpfs_vfs.c $(HERE)tmpfs.h $(wildcard $(VFSDIR)/*.c)
	@mkdir -p $(BUILD)
	$(CC) $(HCFLAGS) $(filter %.c,$^) -o $@

test-integration: $(BUILD)/test_integration
	$(BUILD)/test_integration
.PHONY: test-integration
