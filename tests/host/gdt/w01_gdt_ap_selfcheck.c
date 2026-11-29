/* SPDX-License-Identifier: MIT */
/* Host self-check for ax_gdt_ap_prepare. Build: gcc -DAX_ARCH_ENABLE_SMP=1 -Ikernel/include -I<dir with ax/percpu.h> this.c kernel/arch/x86_64/gdt.c kernel/arch/x86_64/gdt_encode.c (labelled "host", not QEMU). ax_gdt_ap_load runs lgdt and is NOT called here.
 * Mocks ax_alloc/ax_free/ax_kstack_alloc/ax_kstack_free with failure injection and a live-object count. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <ax/gdt.h>
#include <ax/percpu.h>

static int live, fail_at = -1, calls;
static void *ks[8];
static int fail_now(void) { return fail_at >= 0 && calls++ == fail_at; }
void *ax_alloc(size_t n) { if (fail_now()) return NULL; live++; return calloc(1, n); }
void ax_free(void *p) { if (p) { live--; free(p); } }
void *ax_kstack_alloc(size_t pages) { if (fail_now()) return NULL; live++; return aligned_alloc(4096, pages * 4096); }
void ax_kstack_free(void *s, size_t pages) { (void)pages; live--; free(s); }
struct ax_percpu ax_percpu_array[AX_MAX_CPUS];

static int fails;
#define CHECK(name, cond) do { int ok_ = !!(cond); printf("AXV-TEST %s host-gdtap.%s\n", ok_ ? "PASS" : "FAIL", name); if (!ok_) fails++; } while (0)

/* Release what a successful prepare built (the kernel never does: APs live forever). */
static void release(struct ax_percpu *q)
{
	ax_kstack_free((void *)(uintptr_t)(q->tss->ist[AX_IST_DF - 1] - AX_IST_STACK_SIZE), 4);
	ax_kstack_free((void *)(uintptr_t)(q->tss->ist[AX_IST_NMI - 1] - AX_IST_STACK_SIZE), 4);
	ax_kstack_free((void *)(uintptr_t)(q->tss->ist[AX_IST_MC - 1] - AX_IST_STACK_SIZE), 4);
	ax_free((char *)q->tss - 56);   /* glibc calloc is 16-aligned, so aligned block == raw block */
}

int main(void)
{
	prctl(PR_SET_DUMPABLE, 0);   /* no core dumps from host tests (Archie's rule) */
	(void)ks;
	printf("AXV-TEST BEGIN host-gdtap\n");
	static struct ax_percpu p;
	CHECK("einval_null", ax_gdt_ap_prepare(NULL) == -22);
	CHECK("prepare_ok", ax_gdt_ap_prepare(&p) == 0 && p.tss);
	struct ax_tss *t = p.tss;
	uint64_t *g = (uint64_t *)((char *)t - 56);
	CHECK("layout_assumption", sizeof(uint64_t) * 7 == 56);
	CHECK("gdt_codedata", g[0] == 0 && g[1] == 0x00AF9A000000FFFFULL && g[2] == 0x00CF92000000FFFFULL &&
	      g[3] == 0x00CFF2000000FFFFULL && g[4] == 0x00AFFA000000FFFFULL);
	uint64_t want[2];
	ax_gdt_tss_desc(want, (uint64_t)(uintptr_t)t, sizeof(*t) - 1);
	CHECK("gdt_tss_desc_points_at_own_tss", g[5] == want[0] && g[6] == want[1]);
	CHECK("tss_iomap", t->iomap_base == sizeof(*t));
	CHECK("tss_rsp_zero", t->rsp[0] == 0 && t->rsp[1] == 0 && t->rsp[2] == 0);
	CHECK("ist_df_nmi_mc_set_16k_distinct", t->ist[AX_IST_DF - 1] && t->ist[AX_IST_NMI - 1] && t->ist[AX_IST_MC - 1] &&
	      t->ist[AX_IST_DF - 1] != t->ist[AX_IST_NMI - 1] && t->ist[AX_IST_DF - 1] != t->ist[AX_IST_MC - 1] &&
	      t->ist[AX_IST_NMI - 1] != t->ist[AX_IST_MC - 1] &&
	      !(t->ist[AX_IST_DF - 1] & 0xFFF) && !(t->ist[AX_IST_NMI - 1] & 0xFFF) && !(t->ist[AX_IST_MC - 1] & 0xFFF));
	CHECK("ist_unused_zero", t->ist[3] == 0 && t->ist[6] == 0);
	CHECK("einval_twice", ax_gdt_ap_prepare(&p) == -22 && p.tss == t);

	/* failure injection: every allocation point must fail cleanly and leave nothing allocated */
	int live_before = live, ok = 1;
	for (int at = 0; at < 4; at++) {   /* the 4 allocations: block, then the 3 IST stacks */
		struct ax_percpu q; memset(&q, 0, sizeof q);
		fail_at = at; calls = 0;
		int rc = ax_gdt_ap_prepare(&q);
		ok &= (rc == -12 && q.tss == NULL && live == live_before);
	}
	fail_at = -1;
	CHECK("enomem_leaves_nothing", ok);
	struct ax_percpu r; memset(&r, 0, sizeof r);
	CHECK("retry_after_enomem", ax_gdt_ap_prepare(&r) == 0 && r.tss && r.tss != t);
	release(&p);
	release(&r);
	CHECK("all_released", live == 0);
	printf("AXV-TEST END host-gdtap fail=%d\n", fails);
	return fails != 0;
}
