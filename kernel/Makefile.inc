# SPDX-License-Identifier: GPL-3.0-only
# Axiovarn kernel build rules (L06-W01). Included by the top-level Makefile,
# or run standalone: make -f kernel/Makefile.inc build/kernel.elf
# CC, LD, CFLAGS, LDFLAGS, BUILD are overridable (make VAR=... or environment).

BUILD      ?= build
KERNEL     ?= $(BUILD)/kernel.elf
KERNEL_DIR ?= kernel
# Target architecture of the kernel being built. Only kernel/arch/$(KARCH) is compiled in;
# every other kernel/arch/<name>/ is dropped from KSRC and KASM below.
KARCH      ?= x86_64
KLINKER    ?= $(KERNEL_DIR)/arch/$(KARCH)/linker.ld

CC ?= clang
LD ?= ld.lld
# Make's built-in CC=cc / LD=ld defaults must not win over ours.
ifeq ($(origin CC),default)
CC := clang
endif
ifeq ($(origin LD),default)
LD := ld.lld
endif

KTARGET ?= x86_64-unknown-none-elf

# Per-architecture compiler flags. The default for x86_64 is exactly the flag group this file
# always used, in the same position on the command line. Another arch sets KARCH_CFLAGS itself
# (command line or its own fragment); it is empty if nobody does.
KARCH_CFLAGS_x86_64 := -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel
KARCH_CFLAGS ?= $(KARCH_CFLAGS_$(KARCH))

KCFLAGS_BASE := --target=$(KTARGET) -std=gnu11 -ffreestanding -fno-stack-protector \
    -fno-pic -fno-pie -fno-builtin $(KARCH_CFLAGS) \
    -Wall -Wextra -O2 -g -MMD -MP -I$(KERNEL_DIR)/include
CFLAGS  ?=
# Config feed from the top-level Makefile (L02): -I$(BUILD)/generated -include ax/autoconf.h
AX_CONFIG_CFLAGS ?=
KLDFLAGS_BASE := -nostdlib -static -z max-page-size=0x1000 -T $(KLINKER) --no-dynamic-linker --fatal-warnings
LDFLAGS ?=

# Per-subsystem fragments (kernel/<subdir>/Makefile.inc) may set KSRC_EXCLUDE (paths as
# printed by find, e.g. kernel/console/fb_x.c). The top Makefile normally includes them
# before this file; include any it has not (standalone use), never twice.
-include $(filter-out $(MAKEFILE_LIST),$(wildcard $(KERNEL_DIR)/*/Makefile.inc))

KSRC := $(shell find $(KERNEL_DIR) -name '*.c' 2>/dev/null | sort)
# Host tests live under tests/ or test/ directories and may define main(); never build
# them into the kernel unless KSRC_INCLUDE_TESTS=1.
ifneq ($(KSRC_INCLUDE_TESTS),1)
KSRC_TESTDIRS = $(foreach f,$(1),$(if $(filter tests test,$(subst /, ,$(dir $(f)))),$(f)))
endif
KSRC := $(filter-out $(KSRC_EXCLUDE) $(call KSRC_TESTDIRS,$(KSRC)),$(KSRC))
# Assembly (*.S, run through the C preprocessor). Objects are named foo.S.o so that
# foo.c and foo.S cannot collide. KSRC_EXCLUDE applies to them too.
KASM := $(shell find $(KERNEL_DIR) -name '*.S' 2>/dev/null | sort)
KASM := $(filter-out $(KSRC_EXCLUDE) $(call KSRC_TESTDIRS,$(KASM)),$(KASM))
# Drop every other architecture's directory (kernel/arch/<name>/**, name != $(KARCH)).
KARCH_OTHER := $(filter-out $(KERNEL_DIR)/arch/$(KARCH),$(wildcard $(KERNEL_DIR)/arch/*))
KSRC := $(filter-out $(addsuffix /%,$(KARCH_OTHER)),$(KSRC))
KASM := $(filter-out $(addsuffix /%,$(KARCH_OTHER)),$(KASM))
KOBJ := $(patsubst $(KERNEL_DIR)/%.c,$(BUILD)/kobj/%.o,$(KSRC)) \
        $(patsubst $(KERNEL_DIR)/%.S,$(BUILD)/kobj/%.S.o,$(KASM))
KASFLAGS_BASE := --target=$(KTARGET) -x assembler-with-cpp -D__ASSEMBLY__ -ffreestanding \
    -fno-pic -fno-pie -g -MMD -MP -I$(KERNEL_DIR)/include
ASFLAGS ?=

$(BUILD)/kobj/%.o: $(KERNEL_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(KCFLAGS_BASE) $(CFLAGS) $(AX_CONFIG_CFLAGS) -c $< -o $@

$(BUILD)/kobj/%.S.o: $(KERNEL_DIR)/%.S
	@mkdir -p $(dir $@)
	$(CC) $(KASFLAGS_BASE) $(ASFLAGS) $(AX_CONFIG_CFLAGS) -c $< -o $@

$(KERNEL): $(KOBJ) $(KLINKER)
	@test -n "$(KOBJ)" || { echo "error: no .c or .S files under $(KERNEL_DIR)/" >&2; exit 1; }
	@mkdir -p $(dir $@)
	$(LD) $(KLDFLAGS_BASE) $(LDFLAGS) $(KOBJ) -o $@

.PHONY: kernel
kernel: $(KERNEL)

-include $(KOBJ:.o=.d)
