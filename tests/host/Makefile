# SPDX-License-Identifier: MIT
# Host unit tests. Plain gcc on Mother, no QEMU. Results are "host-tested, not QEMU-verified".
CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
KSRC ?= ../../kernel
OUT ?= .
IRQ_SRC := $(KSRC)/arch/x86_64/irq.c
OBJS := main.o test_idt.o test_gdt.o test_madt.o test_irq.o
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
OBJ = $(addprefix $(OUT)/,$(OBJS))
.PHONY: test clean
test: $(OUT)/host-tests
	$(OUT)/host-tests $(SUITE)
$(OUT)/host-tests: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ)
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
clean:
	rm -f $(OUT)/host-tests $(OUT)/*.o
