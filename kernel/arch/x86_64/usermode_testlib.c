/* SPDX-License-Identifier: GPL-3.0-only */
/* TEST SCAFFOLDING ONLY (T008, L05-W12). See <ax/usermode_testlib.h>. One copy of the private-PML4 recipe that
 * usermode_selftest.c, usermode_inttest.c and (by hand) sched_user_selftest.c used to carry each. */
#include <ax/usermode_testlib.h>

#if defined(AX_USERMODE_TESTLIB) || defined(AX_USERMODE_SELFTEST) || defined(AX_USERMODE_INTTEST)
#include <ax/limine.h>

extern volatile struct limine_hhdm_request limine_hhdm_request;

#define PG_P 1ULL
#define PG_W 2ULL
#define PG_U 4ULL
#define PG_NX (1ULL << 63)
#define ADDR_MASK 0x000FFFFFFFFFF000ULL

static uint64_t pml4[512] __attribute__((aligned(4096)));
static uint64_t pdpt[512] __attribute__((aligned(4096)));
static uint64_t pd[512] __attribute__((aligned(4096)));
static uint64_t pt[512] __attribute__((aligned(4096)));
static uint8_t ucode_page[4096] __attribute__((aligned(4096)));
static uint8_t uro_page[4096] __attribute__((aligned(4096)));
static uint8_t ustack_pages[AX_TESTLIB_MAX_STACK][4096] __attribute__((aligned(4096)));

static uint64_t cr3_read(void) { uint64_t v; __asm__ volatile("movq %%cr3, %0" : "=r"(v)); return v; }

uint64_t ax_testlib_v2p(uint64_t va)
{
	uint64_t hhdm = limine_hhdm_request.response->offset;
	uint64_t *t = (uint64_t *)(hhdm + (cr3_read() & ADDR_MASK));
	static const int sh[4] = { 39, 30, 21, 12 };
	for (int l = 0; l < 4; l++) {
		uint64_t e = t[(va >> sh[l]) & 511];
		if (!(e & PG_P)) return 0;
		if (l == 3 || (e & 0x80)) {
			uint64_t m = (1ULL << sh[l]) - 1;
			return (e & ADDR_MASK & ~m) | (va & m);
		}
		t = (uint64_t *)(hhdm + (e & ADDR_MASK));
	}
	return 0;
}

int ax_testlib_map_user(const void *code, size_t len, unsigned nstack, struct ax_testlib_space *out)
{
	if (!code || !out || len > sizeof ucode_page || nstack < 1 || nstack > AX_TESTLIB_MAX_STACK)
		return -1;
	uint64_t hhdm = limine_hhdm_request.response->offset;
	uint64_t *cur = (uint64_t *)(hhdm + (cr3_read() & ADDR_MASK));
	for (int i = 256; i < 512; i++) pml4[i] = cur[i];          /* share the kernel half */

	uint32_t efer_lo, efer_hi;
	__asm__ volatile("rdmsr" : "=a"(efer_lo), "=d"(efer_hi) : "c"(0xC0000080u));
	uint64_t nx = ((efer_lo >> 11) & 1) ? PG_NX : 0;

	const uint8_t *src = code;
	for (size_t i = 0; i < len; i++) ucode_page[i] = src[i];

	uint64_t p_pdpt = ax_testlib_v2p((uint64_t)(uintptr_t)pdpt), p_pd = ax_testlib_v2p((uint64_t)(uintptr_t)pd);
	uint64_t p_pt = ax_testlib_v2p((uint64_t)(uintptr_t)pt), p_code = ax_testlib_v2p((uint64_t)(uintptr_t)ucode_page);
	uint64_t p_pml4 = ax_testlib_v2p((uint64_t)(uintptr_t)pml4);
	if (!p_pdpt || !p_pd || !p_pt || !p_code || !p_pml4) return -1;
	pml4[0] = p_pdpt | PG_P | PG_W | PG_U;
	pdpt[0] = p_pd | PG_P | PG_W | PG_U;
	pd[2]   = p_pt | PG_P | PG_W | PG_U;                        /* the 2 MiB region at 0x400000 */
	pt[0]   = p_code | PG_P | PG_U;                              /* R X */
	for (unsigned i = 0; i < nstack; i++) {
		uint64_t ps = ax_testlib_v2p((uint64_t)(uintptr_t)ustack_pages[i]);
		if (!ps) return -1;
		pt[1 + i] = ps | PG_P | PG_W | PG_U | nx;                /* R W, no exec */
	}
	__asm__ volatile("movq %0, %%cr3" : : "r"(p_pml4) : "memory");

	out->code_va = AX_TESTLIB_CODE_VA;
	out->stack_va = AX_TESTLIB_STACK_VA;
	out->stack_top = AX_TESTLIB_STACK_VA + (uint64_t)nstack * 4096;
	out->pml4_phys = p_pml4;
	out->code_page = ucode_page;
	for (unsigned i = 0; i < AX_TESTLIB_MAX_STACK; i++) out->stack_page[i] = i < nstack ? ustack_pages[i] : 0;
	out->nstack = nstack; out->ro_va = 0; out->ro_page = 0;
	return 0;
}

int ax_testlib_add_ro_page(struct ax_testlib_space *s)
{
	if (!s || !s->pml4_phys || s->nstack < 1 || s->nstack > AX_TESTLIB_MAX_STACK || s->ro_va) return -1;
	uint32_t efer_lo, efer_hi;
	__asm__ volatile("rdmsr" : "=a"(efer_lo), "=d"(efer_hi) : "c"(0xC0000080u));
	uint64_t nx = ((efer_lo >> 11) & 1) ? PG_NX : 0;
	for (size_t i = 0; i < sizeof uro_page; i++) uro_page[i] = 0;
	uint64_t pa = ax_testlib_v2p((uint64_t)(uintptr_t)uro_page);
	if (!pa) return -1;
	pt[1 + s->nstack] = pa | PG_P | PG_U | nx;      /* R only; a not-present -> present change needs no invlpg */
	s->ro_va = s->stack_top; s->ro_page = uro_page;
	return 0;
}
#endif
