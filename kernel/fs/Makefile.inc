# SPDX-License-Identifier: GPL-3.0-only
# kernel/fs/Makefile.inc - kernel build fragment for the filesystem code (T009, L07).
# Convention (kernel/Makefile.inc, L06): append-only, no compile rules, never sets CC/CFLAGS/LDFLAGS or the
# default goal. kernel/Makefile.inc globs kernel/**/*.c itself, so this fragment only says whether the
# filesystem code is part of the kernel image.
#
# Default OFF: the fs code is host-tested only and not wired into the kernel yet (no heap/log/time binders,
# kernel/fs/include is not on the kernel include path). Switch on with AXFS_KERNEL=1.
# The host test-harness variables formerly here live in kernel/fs/host.mk.
ifneq ($(AXFS_KERNEL),1)
KSRC_EXCLUDE += $(shell find $(or $(KERNEL_DIR),kernel)/fs -name '*.c' 2>/dev/null)
else
# host-only helpers (libc users) stay out even when the fs is on
KSRC_EXCLUDE += $(shell find $(or $(KERNEL_DIR),kernel)/fs -path '*/host/*' -name '*.c' 2>/dev/null)
$(or $(BUILD),build)/kobj/fs/%.o: CFLAGS += -I$(or $(KERNEL_DIR),kernel)/fs/include \
    $(foreach d,$(wildcard $(or $(KERNEL_DIR),kernel)/fs/*/include),-I$(d))
endif
