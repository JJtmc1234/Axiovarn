/* SPDX-License-Identifier: GPL-3.0-only */
/* GDT, TSS and IST stacks for x86-64 (T006, L04-W01).
 * Single CPU (BSP) for now: one GDT, one TSS. Per-CPU copies come with SMP. */
#include <ax/gdt.h>
#if defined(AX_ARCH_ENABLE_SMP) && AX_ARCH_ENABLE_SMP
#include <stddef.h>
#include <ax/alloc.h>
#include <ax/paging.h>
#include <ax/percpu.h>
#endif

#define ACC_PRESENT  0x80
#define ACC_DPL3     0x60
#define ACC_CODEDATA 0x10
#define ACC_EXEC     0x08
#define ACC_RW       0x02
#define FLG_LONG     0x2   /* L bit */
#define FLG_DB       0x4   /* D/B bit */
#define FLG_GRAN     0x8   /* 4K granularity */

#define GDT_SLOTS 7        /* null, kcode, kdata, udata, ucode, tss lo, tss hi */

static uint64_t gdt[GDT_SLOTS] __attribute__((aligned(16)));
static struct ax_tss tss __attribute__((aligned(16)));
static uint8_t ist_stack_df[AX_IST_STACK_SIZE] __attribute__((aligned(16)));
static uint8_t ist_stack_nmi[AX_IST_STACK_SIZE] __attribute__((aligned(16)));
/* IST3 (#MC). KNOWN LIMIT: like IST1/IST2 these BSP stacks are static BSS with no guard page. */
static uint8_t ist_stack_mc[AX_IST_STACK_SIZE] __attribute__((aligned(16)));

struct gdtr { uint16_t limit; uint64_t base; } __attribute__((packed));

uint64_t ax_gdt_ist_top(int ist)
{
	if (ist < 1 || ist > 7)
		return 0;
	return tss.ist[ist - 1];
}

#if defined(AX_ARCH_ENABLE_SMP) && AX_ARCH_ENABLE_SMP
struct ax_tss *ax_gdt_bsp_tss(void)
{
	return &tss;
}
#endif

void ax_gdt_set_rsp0(uint64_t rsp0)
{
	tss.rsp[0] = rsp0;
}

void ax_gdt_init(void)
{
	/* Long mode ignores base/limit for code/data; keep them zero/max like convention. */
	gdt[0] = 0;
	gdt[1] = ax_gdt_seg_desc(0, 0xFFFFF, ACC_PRESENT | ACC_CODEDATA | ACC_EXEC | ACC_RW, FLG_GRAN | FLG_LONG);
	gdt[2] = ax_gdt_seg_desc(0, 0xFFFFF, ACC_PRESENT | ACC_CODEDATA | ACC_RW, FLG_GRAN | FLG_DB);
	gdt[3] = ax_gdt_seg_desc(0, 0xFFFFF, ACC_PRESENT | ACC_DPL3 | ACC_CODEDATA | ACC_RW, FLG_GRAN | FLG_DB);
	gdt[4] = ax_gdt_seg_desc(0, 0xFFFFF, ACC_PRESENT | ACC_DPL3 | ACC_CODEDATA | ACC_EXEC | ACC_RW, FLG_GRAN | FLG_LONG);

	for (unsigned i = 0; i < sizeof(tss); i++)
		((volatile uint8_t *)&tss)[i] = 0;
	tss.ist[AX_IST_DF - 1]  = (uint64_t)(uintptr_t)(ist_stack_df + AX_IST_STACK_SIZE);
	tss.ist[AX_IST_NMI - 1] = (uint64_t)(uintptr_t)(ist_stack_nmi + AX_IST_STACK_SIZE);
	tss.ist[AX_IST_MC - 1]  = (uint64_t)(uintptr_t)(ist_stack_mc + AX_IST_STACK_SIZE);
	tss.iomap_base = sizeof(tss);   /* no I/O bitmap: ring 3 port access faults */

	ax_gdt_tss_desc(&gdt[AX_SEL_TSS / 8], (uint64_t)(uintptr_t)&tss, sizeof(tss) - 1);

	struct gdtr r = { sizeof(gdt) - 1, (uint64_t)(uintptr_t)gdt };
	__asm__ volatile(
		"lgdt %0\n\t"
		"pushq %1\n\t"
		"leaq 1f(%%rip), %%rax\n\t"
		"pushq %%rax\n\t"
		"lretq\n"
		"1:\n\t"
		"movw %2, %%ax\n\t"
		"movw %%ax, %%ds\n\t"
		"movw %%ax, %%es\n\t"
		"movw %%ax, %%ss\n\t"
		"xorl %%eax, %%eax\n\t"
		"movw %%ax, %%fs\n\t"
		"movw %%ax, %%gs\n\t"
		:
		: "m"(r), "i"((uint64_t)AX_SEL_KCODE), "i"((uint16_t)AX_SEL_KDATA)
		: "rax", "memory");

	__asm__ volatile("ltr %0" : : "r"((uint16_t)AX_SEL_TSS) : "memory");
}

/* ---- SMP (T034): one GDT + TSS per AP, built by the BSP, loaded by the AP ---- */
#if defined(AX_ARCH_ENABLE_SMP) && AX_ARCH_ENABLE_SMP

/* The BSP's ax_gdt_init above is deliberately left as it was, so that the default image does not change.
 * These two helpers repeat its descriptor fill and its lgdt/lretq/ltr sequence for the APs. */
static void ap_gdt_fill(uint64_t *g, struct ax_tss *t)
{
	g[0] = 0;
	g[1] = ax_gdt_seg_desc(0, 0xFFFFF, ACC_PRESENT | ACC_CODEDATA | ACC_EXEC | ACC_RW, FLG_GRAN | FLG_LONG);
	g[2] = ax_gdt_seg_desc(0, 0xFFFFF, ACC_PRESENT | ACC_CODEDATA | ACC_RW, FLG_GRAN | FLG_DB);
	g[3] = ax_gdt_seg_desc(0, 0xFFFFF, ACC_PRESENT | ACC_DPL3 | ACC_CODEDATA | ACC_RW, FLG_GRAN | FLG_DB);
	g[4] = ax_gdt_seg_desc(0, 0xFFFFF, ACC_PRESENT | ACC_DPL3 | ACC_CODEDATA | ACC_EXEC | ACC_RW, FLG_GRAN | FLG_LONG);
	ax_gdt_tss_desc(&g[AX_SEL_TSS / 8], (uint64_t)(uintptr_t)t, sizeof(*t) - 1);
}

static void ap_gdt_load(uint64_t *g)
{
	struct gdtr r = { (uint16_t)(GDT_SLOTS * sizeof(uint64_t) - 1), (uint64_t)(uintptr_t)g };
	__asm__ volatile(
		"lgdt %0\n\t"
		"pushq %1\n\t"
		"leaq 1f(%%rip), %%rax\n\t"
		"pushq %%rax\n\t"
		"lretq\n"
		"1:\n\t"
		"movw %2, %%ax\n\t"
		"movw %%ax, %%ds\n\t"
		"movw %%ax, %%es\n\t"
		"movw %%ax, %%ss\n\t"
		"xorl %%eax, %%eax\n\t"
		"movw %%ax, %%fs\n\t"
		"movw %%ax, %%gs\n\t"
		:
		: "m"(r), "i"((uint64_t)AX_SEL_KCODE), "i"((uint16_t)AX_SEL_KDATA)
		: "rax", "memory");

	__asm__ volatile("ltr %0" : : "r"((uint16_t)AX_SEL_TSS) : "memory");
}

struct ap_gdt {
	uint64_t gdt[GDT_SLOTS];
	struct ax_tss tss;
};

#define IST_PAGES (AX_IST_STACK_SIZE / 4096)
_Static_assert(AX_IST_STACK_SIZE % 4096 == 0, "IST stacks are whole pages");

int ax_gdt_ap_prepare(struct ax_percpu *p)
{
	if (!p || p->tss)
		return -22;
	/* ax_alloc gives zeroed memory but no stated alignment: over-allocate and align to 16. */
	void *raw = ax_alloc(sizeof(struct ap_gdt) + 16);
	if (!raw)
		return -12;
	struct ap_gdt *b = (struct ap_gdt *)(((uintptr_t)raw + 15) & ~(uintptr_t)15);
	void *df = ax_kstack_alloc(IST_PAGES);
	void *nmi = df ? ax_kstack_alloc(IST_PAGES) : NULL;
	void *mc = nmi ? ax_kstack_alloc(IST_PAGES) : NULL;
	if (!df || !nmi || !mc) {
		if (nmi)
			ax_kstack_free(nmi, IST_PAGES);
		if (df)
			ax_kstack_free(df, IST_PAGES);
		ax_free(raw);
		return -12;
	}
	for (unsigned i = 0; i < sizeof(b->tss); i++)
		((volatile uint8_t *)&b->tss)[i] = 0;
	b->tss.ist[AX_IST_DF - 1]  = (uint64_t)(uintptr_t)df + AX_IST_STACK_SIZE;
	b->tss.ist[AX_IST_NMI - 1] = (uint64_t)(uintptr_t)nmi + AX_IST_STACK_SIZE;
	b->tss.ist[AX_IST_MC - 1]  = (uint64_t)(uintptr_t)mc + AX_IST_STACK_SIZE;
	b->tss.iomap_base = sizeof(b->tss);
	ap_gdt_fill(b->gdt, &b->tss);
	p->tss = &b->tss;
	return 0;
}

void ax_gdt_ap_load(struct ax_percpu *p)
{
	struct ap_gdt *b = (struct ap_gdt *)((char *)p->tss - offsetof(struct ap_gdt, tss));
	ap_gdt_load(b->gdt);
}
#endif /* AX_ARCH_ENABLE_SMP */
