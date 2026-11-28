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

void ax_idt_init(void);
void ax_exceptions_init(void);
void ax_pic_disable(void);
void ax_lapic_init(uint64_t hhdm_offset);
void ax_irq_init(void);
__attribute__((weak)) void *ax_mmio_map(uint64_t phys, size_t len) { (void)phys; (void)len; return 0; }

extern volatile struct limine_hhdm_request limine_hhdm_request;

#define ROUNDS 12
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
	"	movl $60, %eax\n	xorl %edi, %edi\n	syscall\n	ud2\n"
	"9:	movl $60, %eax\n	movl $2, %edi\n	syscall\n	ud2\n"
	"axui_end:\n.popsection\n");
extern const uint8_t axui_start[], axui_end[];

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
static volatile uint32_t rounds_seen, sys_gs_bad, ss_reads, ss_bad;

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
		ticks_k++;
	}
	return f;
}

/* Diagnostic only: dump the iretq frame of a kernel #GP (the frame at r->rsp is what iretq was about to pop). */
static int gp_hook(struct ax_regs *r)
{
	const uint64_t *q = (const uint64_t *)(uintptr_t)r->rsp;
	printk("AXV-TEST gp: err=0x%lx rip=0x%lx cs=0x%lx rsp=0x%lx\n", r->error_code, r->rip, r->cs, r->rsp);
	printk("AXV-TEST gp: iretq frame rip=0x%lx cs=0x%lx rflags=0x%lx rsp=0x%lx ss=0x%lx\n", q[0], q[1], q[2], q[3], q[4]);
	printk("AXV-TEST gp: GS_BASE=0x%lx KERNEL_GS_BASE=0x%lx expected_percpu=0x%lx ticks=%u r3=%u\n",
	       rdmsr_(0xC0000101u), rdmsr_(0xC0000102u), expected_gs, ticks_total, ticks_r3);
	return 0;   /* not handled: default panic follows */
}

static ax_sysret_t sys_hook(ax_syscall_frame_t *f)
{
	if (rdmsr_(0xC0000101u) != expected_gs) sys_gs_bad++;
	if (f->nr == 41) {   /* the user program read %ss: 1st after the iretq entry, 2nd after one SYSRET */
		ss_reads++; if (f->arg[0] != AX_SEL_UDATA) ss_bad++;
		printk("AXV-TEST user ss selector=0x%lx\n", f->arg[0]); return 0;
	}
	if (f->nr == 39) {
		rounds_seen++;
		printk("AXV-TEST round left=%lu ticks=%u ring3_ticks=%u\n", f->arg[0], ticks_total, ticks_r3);
		return 0;
	}
	if (f->nr == 60) {
		int ok = f->arg[0] == 0 && rounds_seen == ROUNDS && ticks_r3 >= MIN_RING3_TICKS &&
		         !bad_cs && !bad_ss && !bad_if && !bad_gs && !sys_gs_bad && ss_reads == 2 && !ss_bad;
		printk("AXV-TEST usermode_int exit=%lu rounds=%u ticks=%u ring3=%u kernel=%u bad_cs=%u bad_ss=%u bad_if=%u bad_gs=%u sys_gs_bad=%u ss_reads=%u ss_bad=%u\n",
		       f->arg[0], rounds_seen, ticks_total, ticks_r3, ticks_k, bad_cs, bad_ss, bad_if, bad_gs, sys_gs_bad, ss_reads, ss_bad);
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
