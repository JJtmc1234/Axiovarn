/* ax/arch.h - architecture entry point. Owner: L04-W14. */
#ifndef AX_ARCH_H
#define AX_ARCH_H

/* Called by kmain (L06) after serial_init and with ax_boot_info() valid, IF=0.
 * Order: gdt -> idt -> exceptions -> acpi_madt -> pic_disable -> lapic ->
 * ioapic -> irq -> clock calibrate -> lapic timer -> sti. Returns with IF=1. */
void arch_init(void);

#endif
