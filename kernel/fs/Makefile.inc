# SPDX-License-Identifier: GPL-3.0-only
# kernel/fs/Makefile.inc - kernel build fragment for the filesystem code (T009, L07).
# Convention (kernel/Makefile.inc, L06): append-only, no compile rules, never sets CC/CFLAGS/LDFLAGS or the
# default goal. kernel/Makefile.inc globs kernel/**/*.c itself, so this fragment only says whether the
# filesystem code is part of the kernel image.
#
# Default OFF: the fs code is host-tested only and not wired into the kernel yet (no heap/log/time binders).
# Switch on with AXFS_KERNEL=1. The fs HEADERS (kernel/fs/include and kernel/fs/*/include, e.g. <axfs/perm.h>) are on
# the include path of every kernel object regardless, so other subsystems (AX_PROC_ENABLE) can include them.
# The host test-harness variables formerly here live in kernel/fs/host.mk.
# `override`: `make test` passes CFLAGS on the command line, which beats a plain +=
%.o: override CFLAGS += -I$(or $(KERNEL_DIR),kernel)/fs/include \
    $(foreach d,$(wildcard $(or $(KERNEL_DIR),kernel)/fs/*/include),-I$(d))
ifneq ($(AXFS_KERNEL),1)
KSRC_EXCLUDE += $(shell find $(or $(KERNEL_DIR),kernel)/fs -name '*.c' 2>/dev/null)
else
# host-only helpers (libc users) stay out even when the fs is on
KSRC_EXCLUDE += $(shell find $(or $(KERNEL_DIR),kernel)/fs -path '*/host/*' -name '*.c' 2>/dev/null)
endif
