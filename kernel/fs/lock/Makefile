# SPDX-License-Identifier: MIT
# lock manager build and host tests: make -C kernel/fs/lock test
# AXINC: ax/alloc.h ax/log.h ax/time_now.h and axfs/vfs.h (only vfs.h's error codes are used).
HERE    := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
AXINC   ?= -I$(HERE)../../include -I$(HERE)../include
BUILD   ?= $(HERE)build
KCFLAGS := -std=c11 -Wall -Wextra -Werror -O2 -g -ffreestanding -fno-builtin \
           -fno-tree-loop-distribute-patterns -fno-stack-protector $(AXINC) -I$(HERE)../include -I$(HERE)
HCFLAGS := -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined $(AXINC) -I$(HERE)../include -I$(HERE)

all: $(BUILD)/lock.o
$(BUILD)/lock.o: $(HERE)lock.c $(HERE)lock.h
	@mkdir -p $(BUILD)
	$(CC) $(KCFLAGS) -c $< -o $@

check-undef: all
	nm -u $(BUILD)/lock.o

$(BUILD)/test_lock: $(HERE)test/test_lock.c $(HERE)test/host_alloc.c $(HERE)lock.c $(HERE)lock.h
	@mkdir -p $(BUILD)
	$(CC) $(HCFLAGS) $(filter %.c,$^) -o $@

test: $(BUILD)/test_lock
	$(BUILD)/test_lock

clean:
	rm -rf $(BUILD)
.PHONY: all test clean check-undef

# lock release through the real VFS close hooks, with tmpfs underneath (read-only use of ../tmpfs)
VFSDIR  ?= $(HERE)../vfs
TMPFSDIR ?= $(HERE)../tmpfs
$(BUILD)/test_lock_vfs: $(HERE)test/test_lock_vfs.c $(HERE)test/host_alloc.c $(HERE)lock.c $(HERE)lock_vfs.c \
                        $(HERE)lock.h $(HERE)lock_vfs.h $(TMPFSDIR)/tmpfs.c $(TMPFSDIR)/tmpfs_vfs.c \
                        $(wildcard $(VFSDIR)/*.c)
	@mkdir -p $(BUILD)
	$(CC) $(HCFLAGS) -I$(TMPFSDIR) $(filter %.c,$^) -o $@

test-vfs: $(BUILD)/test_lock_vfs
	$(BUILD)/test_lock_vfs
.PHONY: test-vfs
