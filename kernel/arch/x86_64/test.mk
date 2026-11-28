# Include from kernel/arch/x86_64/Makefile.inc (W14) when selftests are wanted.
# Usage: make CONFIG_AXV_SELFTEST=y ; kernel entry calls ax_arch_selftest().
ifeq ($(CONFIG_AXV_SELFTEST),y)
ARCH_X86_64_OBJS += test_x86_64.o test_exceptions.o test_lapic.o test_spurious.o test_timer.o test_ioapic.o
CFLAGS += -DAXV_SELFTEST=1
endif
