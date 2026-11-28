# SPDX-License-Identifier: MIT
# Host tests for T008 (L05-W14). `make check` builds and runs them with the host gcc.
# ROOT = tree holding kernel/ (default: this repo). Each component can come from a different tree
# while the branches are not merged:  make check ROOT_SCHED=... ROOT_SYSCALL=... ROOT_PROC=... ROOT_EXEC=...
# Scratch trees belong under a private mktemp -d under ~/.cache/axiovarn/, never /tmp. Nothing here spawns background jobs.
ROOT         ?= ../../..
ROOT_SCHED   ?= $(ROOT)
ROOT_SYSCALL ?= $(ROOT)
ROOT_PROC    ?= $(ROOT)
ROOT_EXEC    ?= $(ROOT)
CC   ?= gcc
CFLAGS += $(EXTRA_CFLAGS) -std=gnu11 -g -Wall -Wextra -fno-omit-frame-pointer
SAN  := -fsanitize=address,undefined -fno-sanitize-recover=undefined
OUT  := out
FUZZ ?= 200000
TESTS := test_sched test_syscall test_elf_adv test_dispatch_adv test_procinfo_adv test_procinfo_adv_plain

# Every test binary links the shared non-dumpable constructor (tests/common/ax_nodump.c), so a crash can never leave a core
# dump / desktop popup. run.sh passes NODUMP_OBJ=$AX_NODUMP_OBJ (run-all builds it once); standalone `make` builds its own.
COMMON_NODUMP := ../../common/ax_nodump.c
NODUMP_OBJ ?= $(OUT)/ax_nodump.o
$(OUT)/ax_nodump.o: $(COMMON_NODUMP)
	@mkdir -p $(OUT)
	$(CC) -O2 -c -o $@ $(COMMON_NODUMP)

.PHONY: check clean
check:
	@rc=0; for t in $(TESTS); do echo "== $$t"; if ! $(MAKE) -s $(OUT)/$$t; then echo "AXV-TEST FAIL $$t.build build or link failed"; rc=1; continue; fi; if [ $$t = test_elf_adv ]; then timeout 300 $(OUT)/$$t $(FUZZ) || rc=1; else timeout 120 $(OUT)/$$t || rc=1; fi; done; exit $$rc

$(OUT)/test_sched: test_sched.c t.h $(ROOT_SCHED)/kernel/sched/sched.c $(ROOT_SCHED)/kernel/sched/switch.c $(NODUMP_OBJ)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -O1 -I$(ROOT_SCHED)/kernel/include -DAX_HOST_TEST -o $@ test_sched.c $(ROOT_SCHED)/kernel/sched/sched.c $(ROOT_SCHED)/kernel/sched/switch.c $(NODUMP_OBJ)

$(OUT)/test_syscall: test_syscall.c t.h $(ROOT_SYSCALL)/kernel/syscall/dispatch.c $(NODUMP_OBJ)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -O1 -I$(ROOT_SYSCALL)/kernel/include -o $@ test_syscall.c $(ROOT_SYSCALL)/kernel/syscall/dispatch.c $(NODUMP_OBJ)

$(OUT)/test_elf_adv: test_elf_adv.c t.h $(ROOT_EXEC)/kernel/exec/elf.c $(NODUMP_OBJ)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -O1 $(SAN) -I$(ROOT_EXEC)/kernel/include -o $@ test_elf_adv.c $(ROOT_EXEC)/kernel/exec/elf.c $(NODUMP_OBJ)

SYS_SRC = $(addprefix $(ROOT_SYSCALL)/kernel/syscall/,dispatch.c usercopy.c handlers.c)
$(OUT)/test_dispatch_adv: test_dispatch_adv.c t.h fakeuser.h $(SYS_SRC) $(NODUMP_OBJ)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -O1 $(SAN) -I$(ROOT_SYSCALL)/kernel/include -I$(ROOT_PROC)/kernel/include -o $@ test_dispatch_adv.c $(SYS_SRC) $(NODUMP_OBJ)

PROC_SRC = $(addprefix $(ROOT_PROC)/kernel/proc/,proc.c proc_path.c proc_syscall.c proc_info.c tests/fake_normalize.c) $(wildcard $(addprefix $(ROOT_PROC)/kernel/proc/,proc_pgrp.c proc_sig.c)) stub_fs.c
PROC_INC = -Istub -I$(ROOT_PROC)/kernel/proc/tests/include -I$(ROOT_SYSCALL)/kernel/include -I$(ROOT_PROC)/kernel/include
$(OUT)/test_procinfo_adv: test_procinfo_adv.c t.h fakeuser.h $(SYS_SRC) $(PROC_SRC) $(NODUMP_OBJ)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -O1 $(SAN) $(PROC_INC) -o $@ test_procinfo_adv.c $(SYS_SRC) $(PROC_SRC) $(NODUMP_OBJ)
# Same test without sanitizers at -O0: needed to see uninitialised-stack leaks (sanitizer frames hide them).
$(OUT)/test_procinfo_adv_plain: test_procinfo_adv.c t.h fakeuser.h $(SYS_SRC) $(PROC_SRC) $(NODUMP_OBJ)
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -O0 $(PROC_INC) -o $@ test_procinfo_adv.c $(SYS_SRC) $(PROC_SRC) $(NODUMP_OBJ)

clean:
	@# remove only what this Makefile builds; never the whole (possibly caller-supplied) OUT dir
	rm -f $(addprefix $(OUT)/,$(TESTS)) $(OUT)/ax_nodump.o
	-rmdir $(OUT) 2>/dev/null
