# SPDX-License-Identifier: GPL-3.0-only
# Axiovarn console build rules (T007, L03-W13). Owner of this file: W13. Other workers: do not add
# your own kernel/console/Makefile.inc; follow the naming scheme below instead.
# Included by the top-level Makefile (L02) via -include $(wildcard kernel/*/Makefile.inc),
# after $(BUILD)/config.mk and before kernel/Makefile.inc (L06).
# This file only decides WHICH kernel/console/**.c files are built. L06's kernel/Makefile.inc owns
# compile/link rules (objects in $(BUILD)/kobj/console/) and globs every .c under kernel/, so it
# must apply:   KSRC := $(filter-out $(KSRC_EXCLUDE),$(KSRC))
#
# Naming scheme (path relative to kernel/console/):
#   serial_*.c                                  CONFIG_CONSOLE_SERIAL
#   fb_*.c font*.c term_*.c kbd_*.c             CONFIG_CONSOLE_FB   (fb.c itself is always built, L03 ruling)
#   fb_cursor*.c                                CONFIG_CONSOLE_FB_CURSOR (default n, in addition to CONSOLE_FB)
#   shell*.c                                    CONFIG_CONSOLE_SHELL
#   selftest/*_suite.c (in-kernel AXV-TEST)    CONFIG_CONSOLE_SELFTEST (symbol owned by W11)
#   test/ and tests/ (host tests, have main())  never part of the kernel
#   kbd_irq.c serial_irq.c (need ax/irq.h)      CONFIG_CONSOLE_IRQ (in addition to their serial/fb gate)
#   everything else (console.c inring.c utf8.c vtparse.c ldisc/*.c ...)  always built

CONSOLE_DIR := $(if $(KERNEL_DIR),$(KERNEL_DIR),kernel)/console

# find-style recursive wildcard
console_rwild = $(foreach d,$(wildcard $(1)/*),$(call console_rwild,$(d),$(2)) $(filter $(subst *,%,$(2)),$(d)))

CONSOLE_ALL_C        := $(call console_rwild,$(CONSOLE_DIR),*.c)
CONSOLE_HOST_TEST_C  := $(filter $(CONSOLE_DIR)/test/% $(CONSOLE_DIR)/tests/%,$(CONSOLE_ALL_C))
CONSOLE_SUITE_C      := $(filter $(CONSOLE_DIR)/selftest/%,$(CONSOLE_ALL_C))
CONSOLE_GATED_SERIAL := $(wildcard $(CONSOLE_DIR)/serial_*.c)
CONSOLE_GATED_FB     := $(wildcard $(CONSOLE_DIR)/fb_*.c $(CONSOLE_DIR)/font*.c \
                                   $(CONSOLE_DIR)/term_*.c $(CONSOLE_DIR)/kbd_*.c)
CONSOLE_GATED_FBCURSOR := $(wildcard $(CONSOLE_DIR)/fb_cursor*.c)
CONSOLE_GATED_SHELL  := $(wildcard $(CONSOLE_DIR)/shell*.c)

CONSOLE_GATED_IRQ    := $(CONSOLE_DIR)/kbd_irq.c $(CONSOLE_DIR)/serial_irq.c

# Host tests never go into the kernel.
KSRC_EXCLUDE += $(CONSOLE_HOST_TEST_C)

ifneq ($(CONFIG_CONSOLE_SERIAL),y)
KSRC_EXCLUDE += $(CONSOLE_GATED_SERIAL)
endif
ifneq ($(CONFIG_CONSOLE_FB),y)
KSRC_EXCLUDE += $(CONSOLE_GATED_FB)
endif
ifneq ($(CONFIG_CONSOLE_FB_CURSOR),y)
KSRC_EXCLUDE += $(CONSOLE_GATED_FBCURSOR)
endif
ifneq ($(CONFIG_CONSOLE_SHELL),y)
KSRC_EXCLUDE += $(CONSOLE_GATED_SHELL)
endif
ifneq ($(CONFIG_CONSOLE_SELFTEST),y)
KSRC_EXCLUDE += $(CONSOLE_SUITE_C)
endif
ifneq ($(CONFIG_CONSOLE_IRQ),y)
KSRC_EXCLUDE += $(CONSOLE_GATED_IRQ)
endif
