# SPDX-License-Identifier: MIT
# Host unit tests. Plain gcc on Mother, no QEMU. Results are "host-tested, not QEMU-verified".
CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
KSRC ?= ../../kernel
OUT ?= .
IRQ_SRC := $(KSRC)/arch/x86_64/irq.c
OBJS := main.o test_idt.o test_gdt.o test_madt.o test_irq.o test_ioapic.o
ifneq ($(wildcard $(KSRC)/arch/x86_64/gdt_encode.c),)
OBJS += gdt_impl.o
GDT_DEF := -DHAVE_GDT
endif
ifneq ($(wildcard $(KSRC)/arch/x86_64/idt_gate.h),)
IDT_DEF := -DHAVE_IDT
endif
ifneq ($(wildcard $(KSRC)/arch/x86_64/acpi_madt.c),)
OBJS += madt_impl.o
MADT_DEF := -DHAVE_MADT
endif
ifneq ($(wildcard $(IRQ_SRC)),)
OBJS += irq_impl.o
IRQ_DEF := -DHAVE_IRQ
endif
IOAPIC_SRC := $(KSRC)/arch/x86_64/ioapic.c
ifneq ($(wildcard $(IOAPIC_SRC)),)
OBJS += ioapic_impl.o
IOAPIC_DEF := -DHAVE_IOAPIC
endif
OBJ = $(addprefix $(OUT)/,$(OBJS))
# Core dumps: host-tests links the shared non-dumpable constructor (tests/common/ax_nodump.c, built by
# make/hosttest.mk) by default. Opt out with NODUMP=0; a test that cannot link it must say why next to its rule.
NODUMP ?= 1
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
ifneq ($(NODUMP),0)
AX_NODUMP_SRC := $(ROOT)/tests/common/ax_nodump.c
AX_NODUMP_OBJ := $(OUT)/ax_nodump.o
include $(ROOT)/make/hosttest.mk
NODUMP_OBJ := $(AX_NODUMP_OBJ)
endif
.DEFAULT_GOAL := test
.PHONY: test clean
test: $(OUT)/host-tests
	$(OUT)/host-tests $(SUITE)
$(OUT)/host-tests: $(OBJ) $(NODUMP_OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(NODUMP_OBJ)
$(OUT)/%.o: %.c axtest.h
	$(CC) $(CFLAGS) -I$(KSRC)/include -idirafter stubs -c -o $@ $<
$(OUT)/test_gdt.o: test_gdt.c axtest.h
	$(CC) $(CFLAGS) $(GDT_DEF) -I$(KSRC)/include -idirafter stubs -c -o $@ $<
$(OUT)/test_idt.o: test_idt.c axtest.h
	$(CC) $(CFLAGS) $(IDT_DEF) -I$(KSRC)/arch/x86_64 -I$(KSRC)/include -idirafter stubs -c -o $@ $<
$(OUT)/test_madt.o: test_madt.c axtest.h
	$(CC) $(CFLAGS) $(MADT_DEF) -I$(KSRC)/arch/x86_64 -I$(KSRC)/include -idirafter stubs -c -o $@ $<
$(OUT)/gdt_impl.o: $(KSRC)/arch/x86_64/gdt_encode.c
	$(CC) $(CFLAGS) -I$(KSRC)/include -c -o $@ $<
$(OUT)/madt_impl.o: $(KSRC)/arch/x86_64/acpi_madt.c
	$(CC) $(CFLAGS) -c -o $@ $<
$(OUT)/test_irq.o: test_irq.c axtest.h
	$(CC) $(CFLAGS) $(IRQ_DEF) -I$(KSRC)/include -idirafter stubs -c -o $@ $<
$(OUT)/irq_impl.o: $(IRQ_SRC)
	$(CC) $(CFLAGS) -DAX_HOST_TEST -I$(KSRC)/include -idirafter stubs -c -o $@ $<
# The real driver and its suite are built with ioapic/rename.h (test_irq.c defines ax_ioapic_* stubs).
$(OUT)/test_ioapic.o: test_ioapic.c axtest.h ioapic/rename.h
	$(CC) $(CFLAGS) $(IOAPIC_DEF) -include ioapic/rename.h -I$(KSRC)/include -idirafter stubs -c -o $@ $<
$(OUT)/ioapic_impl.o: $(IOAPIC_SRC) ioapic/rename.h
	$(CC) $(CFLAGS) -DAX_IOAPIC_HOST -include ioapic/rename.h -I$(KSRC)/include -idirafter stubs -c -o $@ $<
clean:
	rm -f $(OUT)/host-tests $(OUT)/*.o
