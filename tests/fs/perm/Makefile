# SPDX-License-Identifier: MIT
# Host tests for kernel/fs/perm. `make test` runs the dependency-free core test and the
# VFS+tmpfs integration test. FSROOT is the kernel/fs tree holding vfs/ and tmpfs/ (W01, W04);
# default is this repo, override when those branches are not merged yet:
#   make test FSROOT=/path/to/tree/kernel/fs KINC=/path/to/tree/kernel/include
HERE  := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
PERM  := $(HERE)../../../kernel/fs/perm
FSROOT ?= $(HERE)../../../kernel/fs
KINC   ?= $(HERE)../../../kernel/include
# every test binary links the no-core-dump constructor (see tests/fs/common/nodump_ctor.c); ASan must not dump either
NODUMP := $(HERE)../common/nodump_ctor.c
export ASAN_OPTIONS ?= abort_on_error=0:disable_coredump=1
export UBSAN_OPTIONS ?= print_stacktrace=1
BUILD  ?= $(HERE)build
CC ?= cc
CFLAGS = -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
test: $(BUILD)/test_perm $(BUILD)/test_perm_vfs
	$(BUILD)/test_perm
	$(BUILD)/test_perm_vfs
$(BUILD)/test_perm: $(HERE)test_perm.c $(PERM)/perm.c $(PERM)/perm.h
	@mkdir -p $(BUILD) && touch $(BUILD)/.axiovarn-build-owned
	$(CC) $(CFLAGS) -ffreestanding -I$(KINC) $(NODUMP) -o $@ $(HERE)test_perm.c $(PERM)/perm.c
$(BUILD)/test_perm_vfs: $(HERE)test_perm_vfs.c $(PERM)/perm.c $(PERM)/perm_vfs.c $(PERM)/perm.h $(PERM)/perm_vfs.h \
    $(wildcard $(FSROOT)/vfs/*.c) $(FSROOT)/tmpfs/tmpfs.c $(FSROOT)/tmpfs/tmpfs_vfs.c $(FSROOT)/tmpfs/test/host_alloc.c
	@mkdir -p $(BUILD) && touch $(BUILD)/.axiovarn-build-owned
	$(CC) -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
	  -I$(KINC) -I$(FSROOT)/include -I$(FSROOT)/tmpfs -I$(FSROOT)/tmpfs/test -I$(PERM) \
	  $(HERE)test_perm_vfs.c $(PERM)/perm.c $(PERM)/perm_vfs.c \
	  $(filter-out %/test_vfs.c,$(wildcard $(FSROOT)/vfs/*.c)) \
	  $(FSROOT)/tmpfs/tmpfs.c $(FSROOT)/tmpfs/tmpfs_vfs.c $(FSROOT)/tmpfs/test/host_alloc.c $(NODUMP) -o $@
# compile-only check: ABI header include order (abi_types.h before/after perm.h and vfs.h), -Wall -Wextra -Werror
abi-order:
	@mkdir -p $(BUILD) && touch $(BUILD)/.axiovarn-build-owned
	for f in a b c; do $(CC) -std=c11 -Wall -Wextra -Werror -pedantic -ffreestanding -I$(KINC) -I$(FSROOT)/include -I$(PERM) \
	  -c $(HERE)abi_order_$$f.c -o $(BUILD)/abi_order_$$f.o || exit 1; done; echo "abi-order: ok (3 translation units)"
clean:
	@$(HERE)../common/clean_owned.sh "$(BUILD)" .axiovarn-build-owned
clean-guard:
	$(HERE)../common/test_clean_guard.sh $(HERE)
.PHONY: clean-guard test clean abi-order
