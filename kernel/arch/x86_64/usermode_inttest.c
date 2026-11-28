/* SPDX-License-Identifier: MIT */
/* QEMU test: timer interrupts taken while ring 3 spins (T008, L05-W12). Enable with
 *   CFLAGS=-DAX_USERMODE_INTTEST LDFLAGS=--wrap=kmain   (tests/qemu/usermode-int.sh)
 * Exercises L04's real isr.S path for interrupts from ring 3 (swapgs on entry/exit, frame at TSS.RSP0, iretq
 * back to ring 3). Bring-up is the minimum the LAPIC timer needs (same route as W09's preempt selftest):
 * GDT, IDT, exceptions, PIC off, LAPIC (x2APIC, needs KVM -cpu host), IRQ table, timer. No scheduler.
 *
 * User program: sets 9 registers to markers, then spins ROUNDS x SPIN iterations re-checking every marker on every
 * iteration, one syscall between rounds, exit(0) at the end (exit(2) on a mismatch). The tick hook (kernel side, runs
 * with the interrupted frame) records, for ticks whose frame is ring 3: cs == 0x23, ss == 0x1b, IF set in rflags,
 * and rdmsr(GS_BASE) == the per-CPU block (so SWAPGS ran on entry). The syscall hook checks the same GS invariant in
 * the SYSCALL path. TEST SCAFFOLDING: private PML4 as in usermode_selftest.c.
 * Negative control (-DAX_USERMODE_INT_NEG): the tick hook flips a bit in the interrupted frame's saved r12; the user
 * program must notice (exit 2) and the run must FAIL. Negative control 2 (-DAX_USERMODE_INT_OLDSTAR): STAR is set back
 * to the old 0x10 base after ax_usermode_init; this is the original bug (measured on AMD under KVM: SYSRET leaves SS=0x18; vendor documentation not verified), the first interrupt
 * after a SYSRET takes #GP(0x18) in isr_common, the gp_hook prints it and the run ends in a panic (no PASS). Exit: isa-debug-exit 0x10 = pass (rc 33), 0x11 = fail (rc 35). */
#ifdef AX_USERMODE_INTTEST
#include <stdint.h>
#include <ax/usermode.h>
#include <ax/arch_user.h>
#include <ax/gdt.h>
#include <ax/cpu.h>
#include <ax/time.h>
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/limine.h>
#include <ax/exception.h>
#include <ax/lapic_timer.h>

void ax_idt_init(void);
void ax_exceptions_init(void);
void ax_pic_disable(void);
void ax_lapic_init(uint64_t hhdm_offset);
void ax_irq_init(void);
__attribute__((weak)) void *ax_mmio_map(uint64_t phys, size_t len) { (void)phys; (void)len; return 0; }

extern volatile struct limine_hhdm_request limine_hhdm_request;

#define ROUNDS 12
#define NSYS 300000u           /* phase 2 syscalls (handler enables interrupts) */
#define NSYS_S "300000"
#define FAST_HZ 10000u        /* AX_TIMER_MAX_HZ of lapic_timer.c (higher is rejected); LAPIC timer rate during phase 2 so ticks land inside the syscall exit window */
#define SPIN   60000000u
#define MIN_RING3_TICKS 20
#define PG_P 1ULL
#define PG_W 2ULL
#define PG_U 4ULL
#define PG_NX (1ULL << 63)
#define UCODE_VA 0x400000ULL
#define USTACK_TOP 0x402000ULL

static uint64_t pml4[512] __attribute__((aligned(4096)));
static uint64_t pdpt[512] __attribute__((aligned(4096)));
static uint64_t pd[512] __attribute__((aligned(4096)));
static uint64_t pt[512] __attribute__((aligned(4096)));
static uint8_t ucode_page[4096] __attribute__((aligned(4096)));
static uint8_t ustack_page[4096] __attribute__((aligned(4096)));
static uint8_t kstack[16384] __attribute__((aligned(16)));

__asm__(
	".pushsection .rodata\n.global axui_start\n.global axui_end\naxui_start:\n"
	"	movl %ss, %edi\n	movl $41, %eax\n	syscall\n"          /* SS as entered via iretq */
	"	movl %ss, %edi\n	movl $41, %eax\n	syscall\n"          /* SS after one SYSRET */
	"	movq $0x1111, %rbx\n	movq $0x2222, %rbp\n	movq $0x3333, %r12\n	movq $0x4444, %r13\n"
	"	movq $0x5555, %r14\n	movq $0x6666, %r15\n	movq $0x7777, %r8\n	movq $0x8888, %r9\n	movq $0x9999, %r10\n"
	"	pushq $" "12" "\n"                           /* rounds left, in memory [rsp] */
	"1:	movl $60000000, %esi\n"
	"2:	cmpq $0x1111, %rbx\n	jne 9f\n	cmpq $0x2222, %rbp\n	jne 9f\n	cmpq $0x3333, %r12\n	jne 9f\n"
	"	cmpq $0x4444, %r13\n	jne 9f\n	cmpq $0x5555, %r14\n	jne 9f\n	cmpq $0x6666, %r15\n	jne 9f\n"
	"	cmpq $0x7777, %r8\n	jne 9f\n	cmpq $0x8888, %r9\n	jne 9f\n	cmpq $0x9999, %r10\n	jne 9f\n"
	"	decl %esi\n	jnz 2b\n"
	"	movl $39, %eax\n	movq (%rsp), %rdi\n	syscall\n"          /* round done: report */
	"	subq $1, (%rsp)\n	jnz 1b\n"
	"	movq $" NSYS_S ", (%rsp)\n"                                   /* phase 2: syscalls whose handler leaves IF=1 */
	"3:	movl $42, %eax\n	syscall\n"
	"	cmpq $0x1111, %rbx\n	jne 9f\n	cmpq $0x2222, %rbp\n	jne 9f\n	cmpq $0x3333, %r12\n	jne 9f\n"
	"	cmpq $0x4444, %r13\n	jne 9f\n	cmpq $0x5555, %r14\n	jne 9f\n	cmpq $0x6666, %r15\n	jne 9f\n"
	"	cmpq $0x7777, %r8\n	jne 9f\n	cmpq $0x8888, %r9\n	jne 9f\n	cmpq $0x9999, %r10\n	jne 9f\n"
	"	subq $1, (%rsp)\n	jnz 3b\n"
	"	movl $43, %eax\n	syscall\n"                                    /* phase 3: kernel resumes us via ax_enter_user_frame */
	/* phase 4: the handler (nr 46) writes IOPL/NT/RF/VM/AC/VIF/VIP/ID into user_flags; report what ring 3 really has (nr 47) */
	"	movl $46, %eax\n	syscall\n"
	"	pushfq\n	popq %rdi\n	movl %cs, %esi\n	movl %ss, %edx\n	movl $47, %eax\n	syscall\n"
	/* phase 5: the handler (nr 48) sets a NON-CANONICAL user_ip: the kernel must not fault in ring 0; ring 3 takes #GP and the
	 * hook resumes us at axui_rec */
	"	movl $48, %eax\n	syscall\n	ud2\n"
	"axui_rec:	movl $49, %eax\n	syscall\n"
	"	movl $60, %eax\n	xorl %edi, %edi\n	syscall\n	ud2\n"
	"9:	movl $60, %eax\n	movl $2, %edi\n	syscall\n	ud2\n"
	"axui_end:\n.popsection\n");
extern const uint8_t axui_start[], axui_end[], axui_rec[];

static inline void outb_(uint16_t p, uint8_t v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline uint64_t rdmsr_(uint32_t m) { uint32_t lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((uint64_t)hi << 32) | lo; }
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

static volatile uint64_t expected_gs;            /* the per-CPU block, read from KERNEL_GS_BASE before entering ring 3 */
static volatile uint32_t ticks_total, ticks_r3, ticks_k, bad_cs, bad_ss, bad_if, bad_gs;
static volatile uint32_t rounds_seen, sys_gs_bad, ss_reads, ss_bad, ph2_calls, bad_gs_k, bad_krsp, db_steps, db_bad, db_bad_if, ph3_enter, ph3_bad, ph3_bad_if, ph3_on, ph4_reports, ph4_bad, ph5_armed, ph5_gp, ph5_kgp, ph5_rec;
static volatile uint64_t ph5_vec, ph4_flags, ph4_cs, ph4_ss, ph5_rip, ph5_err, ph5_rfl, ph5_cs;

/* Tick hook: runs in the IRQ path with IF=0, must not printk (serial is not reentrant). */
static struct ax_regs *tick_hook(struct ax_regs *f)
{
	ticks_total++;
	if ((f->cs & 3) == 3) {
		ticks_r3++;
		if (f->cs != AX_SEL_UCODE) bad_cs++;
		if (f->ss != AX_SEL_UDATA) bad_ss++;
		if (!(f->rflags & 0x200)) bad_if++;
		if (rdmsr_(0xC0000101u) != expected_gs) bad_gs++;
#ifdef AX_USERMODE_INT_NEG
		if (ticks_r3 == 1) f->r12 ^= 1;           /* corrupt the saved user r12: user must notice */
#endif
	} else {
		ticks_k++;   /* taken inside a syscall handler that enabled interrupts: kernel GS, kernel stack */
		if (rdmsr_(0xC0000101u) != expected_gs) bad_gs_k++;
		if (f->rsp < 0xffff800000000000ULL) bad_krsp++;   /* a kernel-mode interrupt running on a user stack */
	}
	return f;
}

/* Diagnostic only: dump the iretq frame of a kernel #GP (the frame at r->rsp is what iretq was about to pop). */
/* Phase 5: the process takes a fault in ring 3 at the safe rip (the kernel survived to get here); resume it at axui_rec. */
static int ph5_fault(struct ax_regs *r)
{
	ph5_gp++; ph5_vec = r->vector; ph5_rip = r->rip; ph5_err = r->error_code; ph5_rfl = r->rflags; ph5_cs = r->cs;
	r->rip = UCODE_VA + (uint64_t)(axui_rec - axui_start);
	return 1;
}
static int pf_hook(struct ax_regs *r)
{
	if (ph5_armed && (r->cs & 3) == 3) return ph5_fault(r);
	return 0;
}

static int gp_hook(struct ax_regs *r)
{
	if (ph5_armed && (r->cs & 3) == 3) return ph5_fault(r);
	if (ph5_armed) {   /* a #GP in RING 0 during phase 5: the kernel faulted on the bad frame. Verdict, not a panic. */
		printk("AXV-TEST FAIL usermode_int.kernel_gp_on_noncanonical_rip rip=0x%lx err=0x%lx\n", r->rip, r->error_code);
		outb_(0xf4, 0x11);
	}
	const uint64_t *q = (const uint64_t *)(uintptr_t)r->rsp;
	printk("AXV-TEST gp: err=0x%lx rip=0x%lx cs=0x%lx rsp=0x%lx\n", r->error_code, r->rip, r->cs, r->rsp);
	printk("AXV-TEST gp: iretq frame rip=0x%lx cs=0x%lx rflags=0x%lx rsp=0x%lx ss=0x%lx\n", q[0], q[1], q[2], q[3], q[4]);
	printk("AXV-TEST gp: GS_BASE=0x%lx KERNEL_GS_BASE=0x%lx expected_percpu=0x%lx ticks=%u r3=%u\n",
	       rdmsr_(0xC0000101u), rdmsr_(0xC0000102u), expected_gs, ticks_total, ticks_r3);
	return 0;   /* not handled: default panic follows */
}

/* #DB (single-step) hook: deterministic scan of the syscall exit path. The test handler sets TF just before it returns,
 * so every instruction of the C epilogue and of the stub's exit traps here (kernel CS). A boundary is "dangerous" when an
 * interrupt taken there would misbehave: the user rsp is already loaded (rsp in the user half) or SWAPGS already ran
 * (GS_BASE != per-CPU block). An interrupt can only arrive at a boundary where IF=1, so with the stub's cli every dangerous
 * boundary must have IF=0 (db_bad_if == 0), and without it db_bad_if > 0. db_bad > 0 proves the scan really sees those
 * boundaries. */
static int db_hook(struct ax_regs *r)
{
	if ((r->cs & 3) == 0) {
		db_steps++;
		if (r->rsp < 0xffff800000000000ULL || rdmsr_(0xC0000101u) != expected_gs) {
			db_bad++;
			if (r->rflags & 0x200) db_bad_if++;
			if (ph3_on) { ph3_bad++; if (r->rflags & 0x200) ph3_bad_if++; }
		}
	}
	return 1;
}

static ax_sysret_t sys_hook(ax_syscall_frame_t *f)
{
	if (rdmsr_(0xC0000101u) != expected_gs) sys_gs_bad++;
	if (f->nr == 41) {   /* the user program read %ss: 1st after the iretq entry, 2nd after one SYSRET */
		ss_reads++; if (f->arg[0] != AX_SEL_UDATA) ss_bad++;
		printk("AXV-TEST user ss selector=0x%lx\n", f->arg[0]); return 0;
	}
	if (f->nr == 42) {   /* TEST ONLY: leave interrupts enabled on return, as a blocking syscall's wait binder would */
		if (ph2_calls++ == 0) ax_lapic_timer_set_hz(FAST_HZ);
		__asm__ volatile("sti" : : : "memory");
		if ((ph2_calls & 1023) == 1)   /* every 1024th call: single-step the rest of the return path (see db_hook) */
			__asm__ volatile("pushfq\n\torq $0x100, (%%rsp)\n\tpopfq" : : : "memory", "cc");
		return 0;
	}
	if (f->nr == 43) {   /* phase 3: resume the user program through ax_enter_user_frame, called with IF=1 and single-stepped */
		static ax_syscall_frame_t child;
		const uint64_t *src = (const uint64_t *)f; uint64_t *dst = (uint64_t *)&child;
		for (size_t i = 0; i < sizeof child / 8; i++) dst[i] = src[i];
		ph3_enter++; ph3_on = 1;
		__asm__ volatile("sti\n\tpushfq\n\torq $0x100, (%%rsp)\n\tpopfq" : : : "memory", "cc");
		ax_enter_user_frame(&child, f->user_sp);    /* never returns; rax = 0 in the user program */
	}
	if (f->nr == 46) {   /* every privileged rflags bit a handler could write: IOPL NT RF VM AC VIF VIP ID */
		f->user_flags |= 0x3000ULL | 0x4000ULL | 0x10000ULL | 0x20000ULL | 0x40000ULL | 0x80000ULL | 0x100000ULL | 0x200000ULL;
		return 0;
	}
	if (f->nr == 47) {
		ph4_reports++; ph4_flags = f->arg[0]; ph4_cs = f->arg[1]; ph4_ss = f->arg[2];
		if ((f->arg[0] & ~(AX_USER_RFLAGS_KEEP | AX_USER_RFLAGS)) || !(f->arg[0] & 0x200) || f->arg[1] != AX_SEL_UCODE || f->arg[2] != AX_SEL_UDATA) ph4_bad++;
		return 0;
	}
	if (f->nr == 48) {
		f->user_ip = 0x0000800000000000ULL;   /* first non-canonical address */
		f->user_flags |= 0x40000ULL;          /* and a dirty flag: the iretq slow path must not trust it either */
		ph5_armed = 1;
		return 0;
	}
	if (f->nr == 49) { ph5_rec++; ph5_armed = 0; return 0; }
	if (f->nr == 39) {
		rounds_seen++;
		printk("AXV-TEST round left=%lu ticks=%u ring3_ticks=%u\n", f->arg[0], ticks_total, ticks_r3);
		return 0;
	}
	if (f->nr == 60) {
		int ok = f->arg[0] == 0 && rounds_seen == ROUNDS && ticks_r3 >= MIN_RING3_TICKS && ph2_calls == NSYS && ticks_k > 0 && !bad_gs_k && !bad_krsp && db_steps > 0 && db_bad > 0 && !db_bad_if && ph3_enter == 1 && ph3_bad > 0 && !ph3_bad_if &&
		         ph4_reports == 1 && !ph4_bad && ph5_gp == 1 && !ph5_kgp && ph5_rec == 1 && ph5_rip == AX_USER_SAFE_RIP &&
		         !bad_cs && !bad_ss && !bad_if && !bad_gs && !sys_gs_bad && ss_reads == 2 && !ss_bad;
		printk("AXV-TEST usermode_int exit=%lu rounds=%u ticks=%u ring3=%u kernel=%u bad_cs=%u bad_ss=%u bad_if=%u bad_gs=%u sys_gs_bad=%u ss_reads=%u ss_bad=%u ph2=%u bad_gs_k=%u bad_krsp=%u db_steps=%u db_bad=%u db_bad_if=%u ph3=%u ph3_bad=%u ph3_bad_if=%u\n",
		       f->arg[0], rounds_seen, ticks_total, ticks_r3, ticks_k, bad_cs, bad_ss, bad_if, bad_gs, sys_gs_bad, ss_reads, ss_bad, ph2_calls, bad_gs_k, bad_krsp, db_steps, db_bad, db_bad_if, ph3_enter, ph3_bad, ph3_bad_if);
		printk("AXV-TEST sanitise: user flags=0x%lx cs=0x%lx ss=0x%lx bad=%u | noncanonical rip: ring-3 fault vec=%lu n=%u rip=0x%lx err=0x%lx cs=0x%lx frame rflags=0x%lx recovered=%u kernel_gp=%u\n",
		       ph4_flags, ph4_cs, ph4_ss, ph4_bad, ph5_vec, ph5_gp, ph5_rip, ph5_err, ph5_cs, ph5_rfl, ph5_rec, ph5_kgp);
		if (ph4_bad) printk("AXV-TEST FAIL usermode_int.rflags_not_sanitised flags=0x%lx cs=0x%lx ss=0x%lx\n", ph4_flags, ph4_cs, ph4_ss);
		if (ph5_gp != 1 || ph5_rip != AX_USER_SAFE_RIP) printk("AXV-TEST FAIL usermode_int.noncanonical_rip_not_replaced n=%u rip=0x%lx vec=%lu\n", ph5_gp, ph5_rip, ph5_vec);
		printk("AXV-TEST %s usermode_int.ring3_timer_interrupts\n", ok ? "PASS" : "FAIL");
		printk("AXV-TEST END usermode_int\n");
		outb_(0xf4, ok ? 0x10 : 0x11);
		for (;;) __asm__ volatile("cli; hlt");
	}
	return -38;
}

void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (usermode interrupt test build)\n");
	printk("AXV-TEST BEGIN usermode_int\n");
	ax_gdt_init(); ax_idt_init(); ax_exceptions_init();
	ax_pic_disable();
	ax_lapic_init(0);
	ax_irq_init();
	ax_timer_init();
	ax_timer_set_tick_hook(tick_hook);
	ax_exception_set_hook(13, gp_hook);
	ax_exception_set_hook(1, db_hook);
	ax_exception_set_hook(14, pf_hook);

	hhdm = limine_hhdm_request.response->offset;
	uint64_t *cur = (uint64_t *)(hhdm + (cr3_read() & 0x000FFFFFFFFFF000ULL));
	for (int i = 256; i < 512; i++) pml4[i] = cur[i];
	uint64_t efer = rdmsr_(0xC0000080u);
	uint64_t nx = ((efer >> 11) & 1) ? PG_NX : 0;
	for (size_t i = 0; i < (size_t)(axui_end - axui_start); i++) ucode_page[i] = axui_start[i];
	pml4[0] = v2p((uint64_t)(uintptr_t)pdpt) | PG_P | PG_W | PG_U;
	pdpt[0] = v2p((uint64_t)(uintptr_t)pd) | PG_P | PG_W | PG_U;
	pd[2]   = v2p((uint64_t)(uintptr_t)pt) | PG_P | PG_W | PG_U;
	pt[0]   = v2p((uint64_t)(uintptr_t)ucode_page) | PG_P | PG_U;
	pt[1]   = v2p((uint64_t)(uintptr_t)ustack_page) | PG_P | PG_W | PG_U | nx;
	__asm__ volatile("movq %0, %%cr3" : : "r"(v2p((uint64_t)(uintptr_t)pml4)) : "memory");

	ax_usermode_set_dispatch_hook(sys_hook);
	ax_usermode_init((uint64_t)(uintptr_t)(kstack + sizeof kstack));
#ifdef AX_USERMODE_INT_OLDSTAR
	__asm__ volatile("wrmsr" : : "c"(0xC0000081u), "a"(0u), "d"((0x10u << 16) | 0x08u));   /* old STAR: base 0x10, no RPL */
#endif
	expected_gs = rdmsr_(0xC0000102u);            /* KERNEL_GS_BASE holds the per-CPU block until the first SWAPGS */
	printk("AXV-TEST entering ring 3 with interrupts on: percpu=0x%lx hz=%u\n", expected_gs, (unsigned)ax_timer_hz());
	ax_sti();
	ax_enter_user(UCODE_VA, USTACK_TOP);
}
#endif
