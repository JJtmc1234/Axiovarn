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
	@mkdir -p $(BUILD) && touch $(BUILD)/.axiovarn-build-owned
	$(CC) $(KCFLAGS) -c $< -o $@

check-undef: all
	nm -u $(BUILD)/lock.o

$(BUILD)/test_lock: $(HERE)test/test_lock.c $(HERE)test/host_alloc.c $(HERE)lock.c $(HERE)lock.h
	@mkdir -p $(BUILD) && touch $(BUILD)/.axiovarn-build-owned
	$(CC) $(HCFLAGS) $(filter %.c,$^) $(HERE)../test/test_nodump.c -o $@

test: $(BUILD)/test_lock
	$(BUILD)/test_lock

# clean removes only what this Makefile built, by name, and only from a BUILD that holds the sentinel it created
# (BUILD can be overridden: a wrong BUILD must never be wiped).
PRODUCTS := lock.o test_lock test_lock_vfs
clean:
	@if [ -d "$(BUILD)" ]; then \
	  [ -f "$(BUILD)/.axiovarn-build-owned" ] || { echo "refusing to clean $(BUILD): no .axiovarn-build-owned sentinel (not a build directory of this Makefile)" >&2; exit 1; }; \
	  for f in $(PRODUCTS); do rm -f -- "$(BUILD)/$$f"; done; rm -f -- "$(BUILD)/.axiovarn-build-owned"; rmdir "$(BUILD)" 2>/dev/null || true; \
	fi
test-clean:
	sh $(HERE)../test_clean_guard.sh $(HERE) all lock.o
.PHONY: test-clean
.PHONY: all test clean check-undef

# lock release through the real VFS close hooks, with tmpfs underneath (read-only use of ../tmpfs)
VFSDIR  ?= $(HERE)../vfs
TMPFSDIR ?= $(HERE)../tmpfs
$(BUILD)/test_lock_vfs: $(HERE)test/test_lock_vfs.c $(HERE)test/host_alloc.c $(HERE)lock.c $(HERE)lock_vfs.c \
                        $(HERE)lock.h $(HERE)lock_vfs.h $(TMPFSDIR)/tmpfs.c $(TMPFSDIR)/tmpfs_vfs.c \
                        $(wildcard $(VFSDIR)/*.c)
	@mkdir -p $(BUILD) && touch $(BUILD)/.axiovarn-build-owned
	$(CC) $(HCFLAGS) -I$(TMPFSDIR) $(filter %.c,$^) $(HERE)../test/test_nodump.c -o $@

test-vfs: $(BUILD)/test_lock_vfs
	$(BUILD)/test_lock_vfs
.PHONY: test-vfs
