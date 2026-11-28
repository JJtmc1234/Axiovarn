/* SPDX-License-Identifier: GPL-3.0-only */
/* QEMU test: timer ticks taken in RING 3 reach ax_sched_tick, and (next step) the signal user-return hook runs on that
 * frame. L05-W09. Enable with CFLAGS=-DAX_PREEMPT_USER_SELFTEST LDFLAGS=--wrap=kmain (tests/qemu/preempt-user.sh).
 * NOT x2APIC-independent: needs KVM -cpu host (the xAPIC path needs ax_mmio_map, which does not exist yet).
 *
 * STEP 1 (this version): COEXISTENCE CHECK. L04's real IDT/LAPIC/timer bring-up + W08's scheduler (ax_sched_init,
 * ax_sched_arch_bind) + ax_preempt_init (installs ax_sched_tick as the tick hook) + W12's ax_usermode_init, with the
 * ring-3 program running as a REAL user thread (own kernel stack = RSP0), not as the boot/idle thread: a yield from a
 * ring-3 frame saves its context on RSP0, so RSP0 must be that thread's own stack (W12's warning).
 * The tick hook slot is single: ax_preempt_init installs ax_sched_tick, this file replaces it with a recorder that
 * chains to ax_sched_tick.
 *
 * Phase 1 limits that stay true (README-preempt.md): the hook edits the frame IN PLACE and returns the SAME pointer;
 * nothing here checks swapgs/GS (that is W12's usermode_inttest); the signal path is driven by this file, not by a
 * real signal layer.
 *
 * Scaffold below (private PML4, program page, v2p) is a copy of usermode_inttest.c at
 * agent/L05-W12-inttest 4d86170b2067ac902ddbbb0a3304b0e2aca71b29 (the minimal part), to be factored into a shared
 * test-only helper (agent/L05-W12-testlib) after ax_user_regs stage 1 lands. */
#ifdef AX_PREEMPT_USER_SELFTEST
#include <stdint.h>
#include <stddef.h>
#include <ax/sched.h>
#include <ax/preempt.h>
#include <ax/usermode.h>
#include <ax/arch_user.h>
#include <ax/gdt.h>
#include <ax/cpu.h>
#include <ax/time.h>
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/limine.h>

/* The hook receives L04's struct ax_regs *. W12's docs/USER-REGS-DESIGN.md says ax_user_regs has the identical 176-byte
 * layout; ax_user_regs stage 1 may rename or move the type, so pin exactly what this file relies on. */
_Static_assert(sizeof(struct ax_regs) == 176, "ax_regs size");
_Static_assert(offsetof(struct ax_regs, r13) == 16 && offsetof(struct ax_regs, r12) == 24, "ax_regs r13/r12");
_Static_assert(offsetof(struct ax_regs, rdx) == 88, "ax_regs rdx");
_Static_assert(offsetof(struct ax_regs, vector) == 120 && offsetof(struct ax_regs, error_code) == 128, "ax_regs vector/error_code");
_Static_assert(offsetof(struct ax_regs, rip) == 136 && offsetof(struct ax_regs, cs) == 144, "ax_regs rip/cs");
_Static_assert(offsetof(struct ax_regs, rflags) == 152 && offsetof(struct ax_regs, rsp) == 160 && offsetof(struct ax_regs, ss) == 168, "ax_regs rflags/rsp/ss");

void ax_idt_init(void);
void ax_exceptions_init(void);
void ax_pic_disable(void);
void ax_lapic_init(uint64_t hhdm_offset);
void ax_irq_init(void);
__attribute__((weak)) void *ax_mmio_map(uint64_t phys, size_t len) { (void)phys; (void)len; return 0; }

extern volatile struct limine_hhdm_request limine_hhdm_request;

#define WD_TICKS 1500                  /* 15 s at 100 Hz: fail instead of hanging */
#define MIN_RING3_TICKS 20
#define PG_P 1ULL
#define PG_W 2ULL
#define PG_U 4ULL
#define PG_NX (1ULL << 63)
#define UCODE_VA 0x400000ULL
#define USTACK_TOP 0x402000ULL
#define KSTK 16384

static uint64_t pml4[512] __attribute__((aligned(4096)));
static uint64_t pdpt[512] __attribute__((aligned(4096)));
static uint64_t pd[512] __attribute__((aligned(4096)));
static uint64_t pt[512] __attribute__((aligned(4096)));
static uint8_t ucode_page[4096] __attribute__((aligned(4096)));
static uint8_t ustack_page[4096] __attribute__((aligned(4096)));
static uint8_t boot_kstack[KSTK] __attribute__((aligned(16)));
static uint8_t ukstack[KSTK] __attribute__((aligned(16)));
static struct ax_thread uthr;

/* User program: markers in 9 registers, 4 rounds of a long spin that re-checks every marker, one report syscall (39)
 * per round, exit(0) at the end, exit(2) on a mismatch. */
__asm__(
	".pushsection .rodata\n.global axpu_start\n.global axpu_end\naxpu_start:\n"
	"	movq $0x1111, %rbx\n	movq $0x2222, %rbp\n	movq $0x3333, %r12\n	movq $0x4444, %r13\n"
	"	movq $0x5555, %r14\n	movq $0x6666, %r15\n	movq $0x7777, %r8\n	movq $0x8888, %r9\n	movq $0x9999, %r10\n"
	"	pushq $4\n"
	"1:	movl $300000000, %esi\n"
	"2:	cmpq $0x1111, %rbx\n	jne 9f\n	cmpq $0x2222, %rbp\n	jne 9f\n	cmpq $0x3333, %r12\n	jne 9f\n"
	"	cmpq $0x4444, %r13\n	jne 9f\n	cmpq $0x5555, %r14\n	jne 9f\n	cmpq $0x6666, %r15\n	jne 9f\n"
	"	cmpq $0x7777, %r8\n	jne 9f\n	cmpq $0x8888, %r9\n	jne 9f\n	cmpq $0x9999, %r10\n	jne 9f\n"
	"	decl %esi\n	jnz 2b\n"
	"	movl $39, %eax\n	movq (%rsp), %rdi\n	syscall\n"
	"	subq $1, (%rsp)\n	jnz 1b\n"
	"	movl $60, %eax\n	xorl %edi, %edi\n	syscall\n	ud2\n"
	"9:	movl $60, %eax\n	movl $2, %edi\n	syscall\n	ud2\n"
	"axpu_end:\n.popsection\n");
extern const uint8_t axpu_start[], axpu_end[];

static inline void outb_(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static uint64_t hhdm;
static uint64_t cr3_read(void) { uint64_t v; __asm__ volatile("movq %%cr3, %0" : "=r"(v)); return v; }
static uint64_t v2p(uint64_t va)
{
	uint64_t *t = (uint64_t *)(hhdm + (cr3_read() & 0x000FFFFFFFFFF000ULL));
	static const int sh[4] = { 39, 30, 21, 12 };
	for (int l = 0; l < 4; l++) {
		uint64_t e = t[(va >> sh[l]) & 511];
		if (!(e & PG_P)) return 0;
		if (l == 3 || (e & 0x80)) { uint64_t m = (1ULL << sh[l]) - 1; return (e & 0x000FFFFFFFFFF000ULL & ~m) | (va & m); }
		t = (uint64_t *)(hhdm + (e & 0x000FFFFFFFFFF000ULL));
	}
	return 0;
}

static int pass, fail;
static void result(const char *name, int ok)
{
	printk("AXV-TEST %s preempt_user.%s\n", ok ? "PASS" : "FAIL", name);
	if (ok) pass++; else fail++;
}
static void finish(void)
{
	printk("AXV-TEST END preempt_user pass=%d fail=%d skip=0\n", pass, fail);
	outb_(0xf4, fail ? 0x11 : 0x10);
	for (;;) __asm__ volatile("cli; hlt");
}

/* Counters written in the tick path (IF=0, no printk there: the serial driver is not reentrant). */
static volatile uint32_t ticks_total, ticks_r3, ticks_k, r3_cur_ok, r3_stack_ok, r3_cs_ok, r3_rsp0_not_boot;

/* Recorder wrapped around ax_sched_tick: the single tick-hook slot. */
static struct ax_regs *tick_rec(struct ax_regs *f)
{
	ticks_total++;
	if ((f->cs & 3) == 3) {
		ticks_r3++;
		struct ax_thread *t = ax_sched_current();
		if (t == &uthr) r3_cur_ok++;
		if ((uint64_t)(uintptr_t)f >= t->kstack_top - KSTK && (uint64_t)(uintptr_t)f < t->kstack_top) r3_stack_ok++;   /* frame on the thread's own kstack */
		if ((uint64_t)(uintptr_t)f < (uint64_t)(uintptr_t)boot_kstack || (uint64_t)(uintptr_t)f >= (uint64_t)(uintptr_t)(boot_kstack + KSTK)) r3_rsp0_not_boot++;
		if (f->cs == AX_SEL_UCODE && f->ss == AX_SEL_UDATA) r3_cs_ok++;
	} else {
		ticks_k++;
	}
	if (ticks_total > WD_TICKS) {
		printk("AXV-TEST FAIL preempt_user.watchdog (no exit after %d ticks; ring3 ticks=%u)\n", WD_TICKS, (unsigned)ticks_r3);
		fail++; finish();
	}
	return ax_sched_tick(f);
}

static volatile uint32_t rounds_seen;
static ax_sysret_t sys_hook(ax_syscall_frame_t *f)
{
	if (f->nr == 39) { rounds_seen++; return 0; }
	if (f->nr == 60) {
		uint32_t n = ticks_r3;
		printk("preempt_user: exit=%lu rounds=%u ticks=%u ring3=%u kernel=%u cur_ok=%u stack_ok=%u cs_ok=%u not_boot=%u\n",
		       (unsigned long)f->arg[0], (unsigned)rounds_seen, (unsigned)ticks_total, (unsigned)n, (unsigned)ticks_k,
		       (unsigned)r3_cur_ok, (unsigned)r3_stack_ok, (unsigned)r3_cs_ok, (unsigned)r3_rsp0_not_boot);
		result("user-program-exit-0-markers-intact", f->arg[0] == 0 && rounds_seen == 4);
		result("ring3-ticks-seen", n >= MIN_RING3_TICKS);
		result("ring3-tick-current-is-user-thread", n > 0 && r3_cur_ok == n);
		result("ring3-frame-on-user-thread-kstack", n > 0 && r3_stack_ok == n && r3_rsp0_not_boot == n);
		result("ring3-frame-cs-ss-user", n > 0 && r3_cs_ok == n);
		finish();
	}
	return -38;
}

static void user_entry(void *arg) { ax_enter_user(UCODE_VA, (uint64_t)(uintptr_t)arg); }

void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (preempt-user selftest build)\n");
	printk("AXV-TEST BEGIN preempt_user\n");
	ax_gdt_init(); ax_idt_init(); ax_exceptions_init();
	ax_pic_disable();
	ax_lapic_init(0);
	ax_irq_init();
	ax_timer_init();

	hhdm = limine_hhdm_request.response->offset;
	uint64_t *cur = (uint64_t *)(hhdm + (cr3_read() & 0x000FFFFFFFFFF000ULL));
	for (int i = 256; i < 512; i++) pml4[i] = cur[i];
	uint64_t efer; { uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u)); efer = ((uint64_t)hi << 32) | lo; }
	uint64_t nx = ((efer >> 11) & 1) ? PG_NX : 0;
	for (size_t i = 0; i < (size_t)(axpu_end - axpu_start); i++) ucode_page[i] = axpu_start[i];
	pml4[0] = v2p((uint64_t)(uintptr_t)pdpt) | PG_P | PG_W | PG_U;
	pdpt[0] = v2p((uint64_t)(uintptr_t)pd) | PG_P | PG_W | PG_U;
	pd[2]   = v2p((uint64_t)(uintptr_t)pt) | PG_P | PG_W | PG_U;
	pt[0]   = v2p((uint64_t)(uintptr_t)ucode_page) | PG_P | PG_U;
	pt[1]   = v2p((uint64_t)(uintptr_t)ustack_page) | PG_P | PG_W | PG_U | nx;
	__asm__ volatile("movq %0, %%cr3" : : "r"(v2p((uint64_t)(uintptr_t)pml4)) : "memory");

	ax_usermode_set_dispatch_hook(sys_hook);
	ax_usermode_init((uint64_t)(uintptr_t)(boot_kstack + KSTK));   /* RSP0 = boot stack until the first switch to the user thread */
	ax_sched_init();
	ax_sched_arch_bind();                  /* RSP0 / FS base / FPU follow has_user threads */
	ax_preempt_init();                     /* installs ax_sched_tick as the tick hook ... */
	ax_timer_set_tick_hook(tick_rec);      /* ... the recorder replaces it (single slot) and chains to it */

	struct ax_thread *t = ax_thread_create_static(&uthr, ukstack, sizeof ukstack, "ucpu", user_entry, (void *)USTACK_TOP);
	result("user-thread-created", t == &uthr);
	if (!t) finish();
	ax_thread_set_user(t, 0);
	result("user-thread-own-kstack", t->kstack_top == (uint64_t)(uintptr_t)(ukstack + sizeof ukstack) && t->kstack_top != (uint64_t)(uintptr_t)(boot_kstack + KSTK));
	printk("preempt_user: entering ring 3 as a real user thread, hz=%u\n", (unsigned)ax_timer_hz());
	ax_sti();
	for (;;) ax_sched_yield();             /* idle: lets the user thread run; it never returns to us */
}
#endif
