/* SPDX-License-Identifier: MIT */
/* Host test only: test_irq.c already defines stubs named ax_ioapic_*, so the real driver and its
 * test are compiled with these names (-include) to avoid duplicate symbols in host-tests. */
#define ax_ioapic_add          host_ioapic_add
#define ax_ioapic_add_override host_ioapic_add_override
#define ax_ioapic_init         host_ioapic_init
#define ax_ioapic_route        host_ioapic_route
#define ax_ioapic_mask         host_ioapic_mask
#define ax_ioapic_unmask       host_ioapic_unmask
#define ax_ioapic_isa_to_gsi   host_ioapic_isa_to_gsi
#define ax_ioapic_has_override host_ioapic_has_override
