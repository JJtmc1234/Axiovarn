/* SPDX-License-Identifier: MIT */
/* Host suite for kernel/arch/x86_64/ioapic.c against a simulated register file and fake overrides.
 * Host-tested, NOT QEMU-verified. Never raises a signal; PR_SET_DUMPABLE 0 so a crash leaves no core. */
#include <sys/prctl.h>
#include "axtest.h"
static void __attribute__((constructor)) no_coredump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }
#ifndef HAVE_IOAPIC
int run_ioapic(void)
{
    AXT_BEGIN("host_ioapic");
    AXT_SKIP("implementation_not_available");
    AXT_END();
    return 0;
}
#else
#include <stdint.h>
#include <ax/ioapic.h>
#include <ax/irq.h>

/* ---- fakes the driver links against ---- */
static uint32_t regs[2][64];
static char fake_mmio[2][0x1000];
static int map_ok;
uint32_t ax_ioapic_hw_read(volatile uint8_t *base, uint8_t reg);
void ax_ioapic_hw_write(volatile uint8_t *base, uint8_t reg, uint32_t val);
static int which_io(volatile uint8_t *base) { return base == (volatile uint8_t *)fake_mmio[0] ? 0 : 1; }
uint32_t ax_ioapic_hw_read(volatile uint8_t *b, uint8_t r) { return regs[which_io(b)][r]; }
void ax_ioapic_hw_write(volatile uint8_t *b, uint8_t r, uint32_t v) { regs[which_io(b)][r] = v; }
uint32_t ax_lapic_id(void) { return 3; }
void *ax_mmio_map(uint64_t phys, size_t len) { (void)len; return map_ok ? fake_mmio[phys == 0xFEC00000 ? 0 : 1] : 0; }

#define RED_LOW(n)   regs[0][0x10 + 2 * (n)]
#define RED_HIGH(n)  regs[0][0x11 + 2 * (n)]
#define POL_LOW (1u << 13)
#define LEVEL   (1u << 15)
#define MASKED  (1u << 16)

int run_ioapic(void)
{
    AXT_BEGIN("host_ioapic");

    /* Before anything is added there is no override. */
    AXT_EQ("has_override_empty_gsi2", ax_ioapic_has_override(2), 0);
    AXT_EQ("has_override_empty_gsi9", ax_ioapic_has_override(9), 0);

    /* Typical QEMU q35 MADT: ISA 0 -> GSI 2 (flags 0), ISA 9 -> GSI 9 level/active-low. */
    AXT_EQ("add_override_pit",  ax_ioapic_add_override(0, 2, 0), 0);
    AXT_EQ("add_override_sci",  ax_ioapic_add_override(9, 9, AX_MPS_POL_LOW | AX_MPS_TRIG_LEVEL), 0);
    AXT_EQ("add_override_bad_source", ax_ioapic_add_override(16, 0, 0), -1);

    /* has_override is keyed by GSI, not by ISA source. */
    AXT_EQ("has_override_remapped_target_gsi2", ax_ioapic_has_override(2), 1);
    AXT_EQ("has_override_source_irq0_is_not_a_gsi_entry", ax_ioapic_has_override(0), 0);
    /* identity entries count */
    AXT_EQ("has_override_identity_sci_gsi9", ax_ioapic_has_override(9), 1);
    /* no entry for COM1's GSI 4, nor an unrelated GSI, nor huge values */
    AXT_EQ("has_override_none_gsi4", ax_ioapic_has_override(4), 0);
    AXT_EQ("has_override_none_gsi15", ax_ioapic_has_override(15), 0);
    AXT_EQ("has_override_none_gsi16", ax_ioapic_has_override(16), 0);
    AXT_EQ("has_override_none_max", ax_ioapic_has_override(0xFFFFFFFFu), 0);

    /* identity entry with flags 0 ("conforms to bus") still counts */
    AXT_EQ("add_override_identity_flags0", ax_ioapic_add_override(1, 1, 0), 0);
    AXT_EQ("has_override_identity_flags0", ax_ioapic_has_override(1), 1);
    /* ISA source remapped to a GSI >= 16 */
    AXT_EQ("add_override_to_gsi20", ax_ioapic_add_override(5, 20, 0), 0);
    AXT_EQ("has_override_gsi20", ax_ioapic_has_override(20), 1);
    AXT_EQ("has_override_source5_not_gsi", ax_ioapic_has_override(5), 0);
    /* one entry per ISA source, the last add wins: moving source 5 away from GSI 20 */
    AXT_EQ("add_override_replace", ax_ioapic_add_override(5, 7, 0), 0);
    AXT_EQ("has_override_replaced_old_gsi20", ax_ioapic_has_override(20), 0);
    AXT_EQ("has_override_replaced_new_gsi7", ax_ioapic_has_override(7), 1);
    AXT_EQ("isa_to_gsi_unchanged_by_query", ax_ioapic_isa_to_gsi(0), 2);
    AXT_EQ("isa_to_gsi_identity", ax_ioapic_isa_to_gsi(4), 4);

    /* Driver behaviour around it: add, init (mapping must come from ax_mmio_map), route, mask. */
    regs[0][1] = 23u << 16;   /* 24 pins */
    regs[1][1] = 7u << 16;    /* 8 pins */
    AXT_EQ("add_first",  ax_ioapic_add(0, 0xFEC00000, 0), 0);
    AXT_EQ("add_second", ax_ioapic_add(1, 0xFEC01000, 24), 0);
    AXT_EQ("add_dup_base_rejected", ax_ioapic_add(2, 0xFEC01000, 40), -1);
    AXT_EQ("route_before_init_rejected", ax_ioapic_route(1, 0x41, 0), -1);
    AXT_EQ("init_fails_without_mmio_map", ax_ioapic_init(0), -1);
    AXT_EQ("route_still_rejected_after_failed_init", ax_ioapic_route(1, 0x41, 0), -1);
    AXT_EQ("has_override_works_before_init", ax_ioapic_has_override(9), 1);
    map_ok = 1;
    AXT_EQ("init_ok", ax_ioapic_init(0), 0);
    int all_masked = 1;
    for (int p = 0; p < 24; p++) if (!(RED_LOW(p) & MASKED)) all_masked = 0;
    AXT_EQ("init_masks_all_pins", all_masked, 1);
    AXT_EQ("has_override_works_after_init", ax_ioapic_has_override(2), 1);

    /* FROM_MADT on GSI 2 (override flags 0) -> edge, active high, unmasked, dest = BSP id 3 */
    AXT_EQ("route_from_madt_pit", ax_ioapic_route(2, 0x20, AX_IOAPIC_FROM_MADT), 0);
    AXT_EQ("route_from_madt_pit_low", RED_LOW(2), 0x20);
    AXT_EQ("route_from_madt_pit_dest", RED_HIGH(2), 3u << 24);
    /* FROM_MADT on the SCI override -> level, active low */
    AXT_EQ("route_from_madt_sci", ax_ioapic_route(9, 0x29, AX_IOAPIC_FROM_MADT), 0);
    AXT_EQ("route_from_madt_sci_low", RED_LOW(9), 0x29 | LEVEL | POL_LOW);
    /* The case this API exists for: GSI below 16 with NO override. FROM_MADT gives the ISA default
       (edge, active high); a caller that knows better (SCI on real hardware) picks flags itself. */
    AXT_EQ("no_override_gsi4_has_override_0", ax_ioapic_has_override(4), 0);
    AXT_EQ("route_from_madt_no_override_is_edge_high", ax_ioapic_route(4, 0x34, AX_IOAPIC_FROM_MADT), 0);
    AXT_EQ("route_from_madt_no_override_low", RED_LOW(4), 0x34);
    AXT_EQ("caller_chosen_level_low", ax_ioapic_route(4, 0x34, AX_IOAPIC_LEVEL | AX_IOAPIC_ACTIVE_LOW), 0);
    AXT_EQ("caller_chosen_level_low_low", RED_LOW(4), 0x34 | LEVEL | POL_LOW);
    /* explicit flags, second IOAPIC, masked, unmask/mask */
    AXT_EQ("route_second_ioapic_masked",
           ax_ioapic_route(30, 0x50, AX_IOAPIC_LEVEL | AX_IOAPIC_ACTIVE_LOW | AX_IOAPIC_MASKED), 0);
    AXT_EQ("route_second_ioapic_masked_low", regs[1][0x10 + 12], 0x50 | LEVEL | POL_LOW | MASKED);
    AXT_EQ("unmask", ax_ioapic_unmask(30), 0);
    AXT_EQ("unmask_cleared", regs[1][0x10 + 12] & MASKED, 0);
    AXT_EQ("mask", ax_ioapic_mask(30), 0);
    AXT_EQ("mask_set", regs[1][0x10 + 12] & MASKED, MASKED);
    AXT_EQ("route_past_last_pin_rejected", ax_ioapic_route(32, 0x50, 0), -1);
    AXT_EQ("route_exception_vector_rejected", ax_ioapic_route(5, 16, 0), -1);

    AXT_END();
    return axt.fail ? 1 : 0;
}
#endif
