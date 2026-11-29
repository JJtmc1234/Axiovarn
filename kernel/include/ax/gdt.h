/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/gdt.h - GDT and TSS interface (T006, L04-W01). x86-64 only. */
#ifndef AX_GDT_H
#define AX_GDT_H

#include <stdint.h>

/* Segment selectors. User order (data before code) is what SYSRET needs: STAR[63:48] = 0x13 (user base 0x10 with RPL 3),
 * so SYSRET yields SS = 0x1b and CS = 0x23. With base 0x10, SS came back 0x18 (RPL 0) and the next ring-3 iretq
 * faulted #GP(0x18); observed in QEMU by L05-W12. The vendor RPL behaviour is from memory, unverified against the manuals. */
#define AX_SEL_NULL    0x00
#define AX_SEL_KCODE   0x08
#define AX_SEL_KDATA   0x10
#define AX_SEL_UDATA   (0x18 | 3)
#define AX_SEL_UCODE   (0x20 | 3)
#define AX_SEL_TSS     0x28   /* 16 byte system descriptor, occupies slots 5 and 6 */

/* IST indices to put in the IDT gate "ist" field (1..7, 0 = no stack switch). */
#define AX_IST_DF      1      /* #DF double fault */
#define AX_IST_NMI     2      /* NMI */
#define AX_IST_MC      3      /* #MC machine check (vector 18): own stack, it can hit in the SYSCALL window */
#define AX_IST_STACK_SIZE 16384

/* IST index for an IDT gate of this vector (0 = no stack switch). Pure, so host tests can check all 256. */
static inline uint8_t ax_gdt_ist_for_vector(unsigned vector)
{
	switch (vector) {
	case 2:  return AX_IST_NMI;
	case 8:  return AX_IST_DF;
	case 18: return AX_IST_MC;
	default: return 0;
	}
}

struct ax_tss {
	uint32_t reserved0;
	uint64_t rsp[3];          /* rsp0..rsp2 */
	uint64_t reserved1;
	uint64_t ist[7];          /* ist[0] is IST1 */
	uint64_t reserved2;
	uint16_t reserved3;
	uint16_t iomap_base;
} __attribute__((packed));

/* Pure encoders, exposed so host tests can check them. */
uint64_t ax_gdt_seg_desc(uint32_t base, uint32_t limit, uint8_t access, uint8_t flags);
void     ax_gdt_tss_desc(uint64_t out[2], uint64_t base, uint32_t limit);

/* Build and load the GDT, reload segments, load TR. Call once on the BSP, interrupts off. */
void ax_gdt_init(void);

/* Kernel stack used on ring 3 -> ring 0 transitions. Call on every context switch to a user thread. */
void ax_gdt_set_rsp0(uint64_t rsp0);

/* Top (initial rsp) of an IST stack, ist = 1..7 as used by AX_IST_*. 0 if unused. */
uint64_t ax_gdt_ist_top(int ist);

/* ---- SMP (T034) ----
 * Only with AX_ARCH_ENABLE_SMP=1 (default 0), so the default kernel does not change. Needs ax/percpu.h
 * (struct ax_percpu has a `tss` field). */
#if defined(AX_ARCH_ENABLE_SMP) && AX_ARCH_ENABLE_SMP
struct ax_percpu;

/* BSP side, any time after ax_kstack_alloc and ax_alloc work. Builds a private 7-slot GDT (same
 * descriptors as the BSP's, own TSS descriptor), a zeroed TSS with iomap_base = sizeof(tss) and its own
 * #DF and NMI IST stacks (AX_IST_STACK_SIZE each, from ax_kstack_alloc, guard page below). Sets p->tss.
 * Returns 0, or -12 (ENOMEM) / -22 (EINVAL: p NULL or p->tss already set) leaving nothing allocated.
 * Loads nothing on the calling CPU. */
int ax_gdt_ap_prepare(struct ax_percpu *p);

/* AP side, IF = 0, on the AP: lgdt of the GDT built by ax_gdt_ap_prepare(p), reload CS (lretq) and
 * DS/ES/SS, zero FS/GS, ltr AX_SEL_TSS. The caller must run ax_percpu_install(p) AFTERWARDS: loading the
 * null selector into GS wipes the GS base. p->tss must come from ax_gdt_ap_prepare. */
void ax_gdt_ap_load(struct ax_percpu *p);
#endif /* AX_ARCH_ENABLE_SMP */

#if defined(AX_ARCH_ENABLE_SMP) && AX_ARCH_ENABLE_SMP
/* The BSP's static TSS, for ax_percpu_claim(lapic_id, ax_gdt_bsp_tss()) on index 0 (T034). Exists only
 * with AX_ARCH_ENABLE_SMP=1, so the default image does not change. */
struct ax_tss *ax_gdt_bsp_tss(void);
#endif

#endif
