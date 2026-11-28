/* SPDX-License-Identifier: MIT */
/* Host test: per-CPU active address space (kernel/mm/aspace.c, T005 aspace-cpu, L04-W08).
 * Real aspace.c + real pte.c, fake PMM/heap, fake CPU index and CR3. Forbidden-call counters prove that
 * ax_aspace_switch_cpu allocates, prints, locks and panics never. */
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <ax/paging.h>

static void __attribute__((constructor)) nocore(void) { prctl(PR_SET_DUMPABLE, 0); }

/* ---- fakes behind aspace.c's AX_HOST_TEST hooks ---- */
static uint32_t cur_cpu;
struct ax_aspace *ax_host_active_slot[4];
uint32_t ax_host_cpu(void) { return cur_cpu; }
static uint64_t cr3[4], cr3_writes[4];
uint64_t ax_host_cr3_read(void) { return cr3[cur_cpu]; }
static struct ax_aspace *slot_at_cr3_write, *expect_slot; static int slot_ok = 1;
void ax_host_cr3_write(uint64_t v)
{
	slot_at_cr3_write = ax_host_active_slot[cur_cpu];   /* ordering: the slot must already name the new space */
	if (slot_at_cr3_write != expect_slot) slot_ok = 0;
	(void)v;
	cr3[cur_cpu] = v; cr3_writes[cur_cpu]++;
}

/* forbidden-call counters: nonzero during a switch means a violation */
static unsigned n_alloc, n_free, n_page, n_panic, n_print, n_lock;
void *ax_alloc(size_t n) { n_alloc++; return calloc(1, n); }
void ax_free(void *p) { n_free++; free(p); }
uint64_t ax_page_alloc(unsigned order, uint32_t flags)
{
	n_page++; (void)flags;
	void *p = aligned_alloc(4096, 4096u << order);
	if (p) memset(p, 0, 4096u << order);
	return (uint64_t)(uintptr_t)p;       /* hhdm 0: phys == host pointer */
}
void ax_page_free(uint64_t phys, unsigned order) { (void)order; n_free++; free((void *)(uintptr_t)phys); }
static jmp_buf panic_jb; static int panic_armed;
void ax_panic(const char *fmt, ...) { (void)fmt; n_panic++; if (panic_armed) longjmp(panic_jb, 1); abort(); }
int printk(const char *fmt, ...) { (void)fmt; n_print++; return 0; }
void ax_spin_lock(void *l) { (void)l; n_lock++; }
void ax_spin_unlock(void *l) { (void)l; n_lock++; }

static int fails;
static struct ax_aspace *kern;
#define SW(x) do { struct ax_aspace *x_ = (x); expect_slot = x_ ? x_ : kern; ax_aspace_switch_cpu(x_); } while (0)
static void check(const char *n, int ok) { printf("AXV-TEST %s host-aspace_cpu.%s\n", ok ? "PASS" : "FAIL", n); if (!ok) fails++; }
static unsigned forbidden(void) { return n_alloc + n_free + n_page + n_panic + n_print + n_lock; }

int main(void)
{
	printf("AXV-TEST BEGIN host-aspace_cpu\n");
	static uint64_t kroot[512] __attribute__((aligned(4096)));
	cr3[0] = (uint64_t)(uintptr_t)kroot;            /* what "Limine" left on CPU 0 */
	check("paging_init", ax_paging_init(0) == 0);
	struct ax_aspace *k = ax_aspace_kernel(); kern = k;
	check("current_is_kernel_after_init", ax_aspace_current() == k && ax_aspace_active() == k);
	struct ax_aspace *a = ax_aspace_new(), *b = ax_aspace_new();
	check("new_spaces", a && b && a != b);

	/* switch rules, with the forbidden counters frozen */
	unsigned f0 = forbidden(); uint64_t w0 = cr3_writes[0];
	SW(k);
	check("switch_same_space_no_cr3_write", cr3_writes[0] == w0);
	SW(a);
	check("switch_other_writes_cr3_once", cr3_writes[0] == w0 + 1 && cr3[0] == ax_aspace_root_phys(a) && ax_aspace_current() == a);
	SW(a);
	check("switch_again_no_write", cr3_writes[0] == w0 + 1);
	SW(NULL);
	check("switch_null_is_kernel", ax_aspace_current() == k && cr3_writes[0] == w0 + 2 && cr3[0] == ax_aspace_root_phys(k));
	expect_slot = b; ax_aspace_switch(b);
	check("compat_switch_alias", ax_aspace_current() == b && cr3[0] == ax_aspace_root_phys(b));
	check("switch_takes_no_lock_alloc_print_panic", forbidden() == f0);

	check("slot_published_before_cr3_write", slot_ok);
	/* per-CPU independence; a fresh CPU's NULL slot reports kernel and writes once */
	cur_cpu = 1;
	check("fresh_cpu_reports_kernel", ax_aspace_current() == k);
	SW(k);
	check("fresh_cpu_first_switch_writes_even_to_kernel", cr3_writes[1] == 1 && cr3[1] == ax_aspace_root_phys(k));
	SW(a);
	check("cpu1_on_a", ax_aspace_current() == a);
	cur_cpu = 0;
	check("cpu0_unaffected_by_cpu1", ax_aspace_current() == b);
	check("cpu0_cr3_unchanged", cr3[0] == ax_aspace_root_phys(b));

	/* destroy rule */
	panic_armed = 1;
	int hit = 0;
	if (setjmp(panic_jb) == 0) ax_aspace_destroy(b); else hit = 1;
	check("destroy_active_here_panics", hit == 1);
	hit = 0;
	cur_cpu = 1;                                     /* a is active on cpu1; b only on cpu0 */
	unsigned p0 = n_panic;
	if (setjmp(panic_jb) == 0) ax_aspace_destroy(b); else hit = 1;
	check("destroy_space_active_only_on_other_cpu_allowed", hit == 0 && n_panic == p0);   /* stage 1: caller guarantee */
	/* negative control: destroying the space active on THIS cpu must still panic here */
	hit = 0;
	if (setjmp(panic_jb) == 0) ax_aspace_destroy(a); else hit = 1;
	check("negative_control_destroy_active_on_cpu1_panics", hit == 1);
	panic_armed = 0;
	ax_aspace_destroy(k);                            /* kernel space: ignored, never freed */
	check("destroy_kernel_space_ignored", ax_aspace_current() == a);
	cur_cpu = 0; SW(k);
	cur_cpu = 1; SW(k);
	ax_aspace_destroy(a);
	printf("AXV-TEST END host-aspace_cpu fail=%d\n", fails);
	return fails != 0;
}
