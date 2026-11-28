/* SPDX-License-Identifier: GPL-3.0-only */
/* CPU-side paging support: PAT, NX, CR0.WP, CR4.PGE, CPUID probe, TLB flush.
 * T005, owner L04-W05. See ax/mm_cpu.h. UNVERIFIED until run in QEMU.
 * Self-contained (private cpuid/msr/cr helpers) so it builds standalone. */
#include <ax/mm_cpu.h>

#define MSR_IA32_PAT   0x277
#define MSR_EFER       0xC0000080
#define EFER_NXE       (1ull << 11)
#define CR0_WP         (1ull << 16)
#define CR4_PGE        (1ull << 7)
#define CR4_SMEP       (1ull << 20)   /* supervisor mode execution prevention (T034 F3) */

/* IA32_PAT: one byte per entry. 0 UC, 1 WC, 4 WT, 5 WP, 6 WB, 7 UC-. */
#define PAT_UC   0x00ull
#define PAT_WC   0x01ull
#define PAT_WT   0x04ull
#define PAT_WP   0x05ull
#define PAT_WB   0x06ull
#define PAT_UCM  0x07ull
#define PAT_VALUE ( (PAT_WB) | (PAT_WT << 8) | (PAT_UCM << 16) | (PAT_UC << 24) | \
                    (PAT_WP << 32) | (PAT_WC << 40) | (PAT_UCM << 48) | (PAT_UC << 56) )

static struct ax_mm_cpu_caps caps;
static bool probed;
bool ax_mm_cpu_nx_enabled;

static inline void cpuid_(uint32_t leaf, uint32_t sub, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
	__asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}

static inline uint64_t rdmsr_(uint32_t msr)
{
	uint32_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr_(uint32_t msr, uint64_t v)
{
	__asm__ volatile("wrmsr" :: "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)) : "memory");
}

static inline uint64_t cr0_read(void)  { uint64_t v; __asm__ volatile("mov %%cr0, %0" : "=r"(v)); return v; }
static inline void cr0_write(uint64_t v) { __asm__ volatile("mov %0, %%cr0" :: "r"(v) : "memory"); }
static inline uint64_t cr4_read(void)  { uint64_t v; __asm__ volatile("mov %%cr4, %0" : "=r"(v)); return v; }
static inline void cr4_write(uint64_t v) { __asm__ volatile("mov %0, %%cr4" :: "r"(v) : "memory"); }

uint64_t ax_pte_cache_bits(enum ax_cache_type type, bool large)
{
	uint64_t pat = large ? AX_PTE_PAT_LARGE : AX_PTE_PAT_4K;
	switch (type) {
	case AX_CACHE_WB:      return 0;
	case AX_CACHE_WC:      return pat | AX_PTE_PWT;
	case AX_CACHE_UCMINUS: return AX_PTE_PCD;
	case AX_CACHE_UC:      return AX_PTE_PCD | AX_PTE_PWT;
	case AX_CACHE_WP:      return pat;
	case AX_CACHE_WT:      return AX_PTE_PWT;
	}
	return 0;
}

void ax_mm_cpu_probe(void)
{
	uint32_t a, b, c, d, maxstd, maxext;

	caps = (struct ax_mm_cpu_caps){ .phys_bits = 36, .virt_bits = 48 };

	cpuid_(0, 0, &maxstd, &b, &c, &d);
	cpuid_(1, 0, &a, &b, &c, &d);
	caps.pat = d & (1u << 16);
	caps.pge = d & (1u << 13);
	caps.pcid = c & (1u << 17);
	if (maxstd >= 7) {
		cpuid_(7, 0, &a, &b, &c, &d);
		caps.invpcid = b & (1u << 10);
	}

	cpuid_(0x80000000u, 0, &maxext, &b, &c, &d);
	if (maxext >= 0x80000001u) {
		cpuid_(0x80000001u, 0, &a, &b, &c, &d);
		caps.nx = d & (1u << 20);
		caps.page1g = d & (1u << 26);
	}
	if (maxext >= 0x80000008u) {
		cpuid_(0x80000008u, 0, &a, &b, &c, &d);
		caps.phys_bits = a & 0xFF;
		caps.virt_bits = (a >> 8) & 0xFF;
	}
	probed = true;
}

const struct ax_mm_cpu_caps *ax_mm_cpu_caps(void)
{
	if (!probed)
		ax_mm_cpu_probe();
	return &caps;
}

int ax_mm_cpu_init(void)
{
	if (!probed)
		return -2;

	if (caps.nx) {
		uint64_t efer = rdmsr_(MSR_EFER);
		if (!(efer & EFER_NXE))
			wrmsr_(MSR_EFER, efer | EFER_NXE);
		ax_mm_cpu_nx_enabled = true;
	}

	cr0_write(cr0_read() | CR0_WP);          /* supervisor honours read-only pages */

	if (caps.pge)
		cr4_write(cr4_read() | CR4_PGE);

	/* T034 F3: SMEP. Ring 0 then faults (#PF, I/D bit) if it fetches an instruction from a user page.
	 * Nothing in the kernel executes user memory. SMAP (CR4 bit 21) is NOT enabled here: it needs clac at
	 * every kernel entry first (isr.S), see docs/wx-nx-audit.md F4. APs must call this too once SMP exists. */
	{
		uint32_t a, b, c, d, maxstd;

		cpuid_(0, 0, &maxstd, &b, &c, &d);
		if (maxstd >= 7) {
			cpuid_(7, 0, &a, &b, &c, &d);
			if (b & (1u << 7))
				cr4_write(cr4_read() | CR4_SMEP);
		}
	}

	int rc = 0;
	if (caps.pat)
		wrmsr_(MSR_IA32_PAT, PAT_VALUE);
	else
		rc = -1;

	/* Memory types changed: write back and invalidate caches, drop stale translations. */
	__asm__ volatile("wbinvd" ::: "memory");
	ax_tlb_flush_all_local();
	return rc;
}

void ax_tlb_flush_all_local(void)
{
	uint64_t cr4 = cr4_read();
	if (cr4 & CR4_PGE) {
		cr4_write(cr4 & ~CR4_PGE);   /* clearing PGE flushes all TLB entries incl. global */
		cr4_write(cr4);
	} else {
		ax_tlb_flush_local();
	}
}

void ax_tlb_flush_page(uint64_t virt)
{
	ax_invlpg(virt);
}
