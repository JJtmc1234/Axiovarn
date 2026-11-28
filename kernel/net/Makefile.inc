# SPDX-License-Identifier: GPL-3.0-only
# kernel/net/Makefile.inc - kernel build fragment for the socket layer (T033 stage 1, S0, L10-W02).
# Convention (kernel/Makefile.inc, L06): append-only, no compile rules of its own, never sets CC/LD/the default goal.
# kernel/Makefile.inc globs kernel/**/*.c itself, so this fragment only says whether kernel/net is part of the image.
#
# Default OFF: AX_NET_ENABLE is unset or not 1 -> every kernel/net/**/*.c is added to KSRC_EXCLUDE and the default
# kernel image is byte-for-byte what it was without this directory. Switch on with AX_NET_ENABLE=1.
# The $(or $(KERNEL_DIR),kernel) form is the same as kernel/fs/Makefile.inc, so the fragment also works on a copy of
# the tree (the gate test in tests/host/net/gate_test.sh relies on that).
ifneq ($(AX_NET_ENABLE),1)
KSRC_EXCLUDE += $(shell find $(or $(KERNEL_DIR),kernel)/net -name '*.c' 2>/dev/null)
else
# `override` so a command-line CFLAGS (as the QEMU ring-3 harness passes) cannot drop these; the same shape as L07's
# fix for kernel/fs (tag l07-stage1b2). -DAX_NET_ENABLE=1 is what kernel/net headers check (condition 4: nothing in
# kernel/net compiles outside the gate). kernel/fs/include is needed once S1 uses the VFS headers.
$(or $(BUILD),build)/kobj/net/%.o: override CFLAGS += -DAX_NET_ENABLE=1 -I$(or $(KERNEL_DIR),kernel)/net \
    -I$(or $(KERNEL_DIR),kernel)/fs/include
endif
