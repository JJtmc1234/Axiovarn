# SPDX-License-Identifier: MIT
# userspace/init build unit. Freestanding: no libc, own _start. Included by userspace/Makefile.inc
# (BUILD is defined there). Output: $(BUILD)/userspace/init/init (the rootfs manifest path).
#   make userspace          builds init   |   make init   |   make init-check (HOST test, not QEMU)
INIT_DIR    := userspace/init
INIT_BUILD  := $(BUILD)/userspace/init
INIT_CC     ?= $(CC)
INIT_CFLAGS := -std=c11 -Os -Wall -Wextra -Werror -ffreestanding -fno-builtin \
  -fno-stack-protector -fno-pic -static -nostdlib -fno-asynchronous-unwind-tables \
  -fno-unwind-tables -fcf-protection=none -Ikernel/include
INIT_DEPS   := $(INIT_DIR)/init.c $(INIT_DIR)/sys.h kernel/include/ax/syscall.h

$(INIT_BUILD)/init: $(INIT_DEPS)
	@mkdir -p $(INIT_BUILD)
	@echo '  INIT    $@'
	@$(INIT_CC) $(INIT_CFLAGS) -o $@ $(INIT_DIR)/init.c

# Host test build: console/shell paths and limits overridden. NOT for real use.
$(INIT_BUILD)/init-hosttest: $(INIT_DEPS)
	@mkdir -p $(INIT_BUILD)
	@$(INIT_CC) $(INIT_CFLAGS) -DINIT_HOSTTEST -o $@ $(INIT_DIR)/init.c

.PHONY: init init-check
init: $(INIT_BUILD)/init
init-check: $(INIT_BUILD)/init $(INIT_BUILD)/init-hosttest
	sh $(INIT_DIR)/tests/run.sh $(INIT_BUILD)/init-hosttest
