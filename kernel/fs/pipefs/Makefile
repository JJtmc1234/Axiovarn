# SPDX-License-Identifier: MIT
# pipefs build and host tests: make -C kernel/fs/pipefs test
# AXINC: ax/alloc.h ax/log.h ax/time_now.h and axfs/vfs.h. VFSDIR: W01's kernel/fs/vfs (VFS core sources).
HERE    := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
AXINC   ?= -I$(HERE)../../include -I$(HERE)../include
BUILD   ?= $(HERE)build
VFSDIR  ?= $(HERE)../vfs
KCFLAGS := -std=c11 -Wall -Wextra -Werror -O2 -g -ffreestanding -fno-builtin \
           -fno-tree-loop-distribute-patterns -fno-stack-protector $(AXINC) -I$(HERE)../include -I$(HERE)
HCFLAGS := -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined $(AXINC) -I$(HERE)../include -I$(HERE)

all: $(BUILD)/pipefs.o
$(BUILD)/pipefs.o: $(HERE)pipefs.c $(HERE)pipefs.h
	@mkdir -p $(BUILD)
	$(CC) $(KCFLAGS) -c $< -o $@

check-undef: all
	nm -u $(BUILD)/pipefs.o

$(BUILD)/test_pipefs: $(HERE)test/test_pipefs.c $(HERE)test/host_alloc.c $(HERE)pipefs.c $(HERE)pipefs.h \
                      $(wildcard $(VFSDIR)/*.c)
	@mkdir -p $(BUILD)
	$(CC) $(HCFLAGS) $(filter %.c,$^) -o $@

test: $(BUILD)/test_pipefs
	$(BUILD)/test_pipefs

clean:
	rm -rf $(BUILD)
.PHONY: all test clean check-undef
