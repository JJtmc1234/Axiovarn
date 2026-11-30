/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * CPU exception handlers (vectors 0-31), register dump and ax_panic.
 * Owner: L04-W03.
 *
 * Panic output goes to COM1 first, through a private polled putc, so it
 * works before (or without) any serial driver. Called from W02's common
 * ISR entry as ax_exception_dispatch(); returning means iretq with the
 * possibly modified regs.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <ax/cpu.h>
#include <ax/exception.h>
#include <ax/log.h>
#include <ax/pf.h>
#include "arch_internal.h"
#include "panic_fmt.h"
#include "panic_addr.h"
#include "user_fault.h"

/* T034/T042 follow-up (L04-W03): hardened panic output. ON only when CONFIG_PANIC_HARDENED (Kconfig: default y when !DEBUG) or
 * -DAX_PANIC_HARDENED=1, and never in AX_BOOT_TEST builds (tests and the harness read the raw text). OFF = the code below compiles to
 * exactly the old output; every hardened branch is `if (AX_PANIC_HARD)` on a constant, so the old build is unchanged. */
#if (defined(AX_PANIC_HARDENED) || defined(CONFIG_PANIC_HARDENED)) && !defined(AX_BOOT_TEST)
#define AX_PANIC_HARD 1
#else
#define AX_PANIC_HARD 0
#endif
extern char __kernel_start[], __kernel_end[];

#define COM1 0x3F8

/* L03 console emergency writers (lock-free, no allocation). Weak so this builds without them.
 * The dump below ALSO writes COM1 itself (it must work before and without any console), so it
 * must not use a console path that writes the serial sink too: that doubled every character
 * ("AAXXIIOOVVAARRNN") once console_bringup attached a serial sink. ax_console_emergency_write_nonserial
 * skips serial sinks (framebuffer and others still get the text).
 * If the nonserial writer is absent (a console without it), the old writer is used: that is the
 * old behaviour, duplicate serial output included, and nothing here can tell whether a serial sink
 * is attached. */
extern void ax_console_emergency_write_nonserial(const char *s, size_t n)
	__attribute__((weak));
extern void ax_console_emergency_write(const char *s, size_t n)
	__attribute__((weak));

static void panic_putc(char c)
{
	if (ax_console_emergency_write_nonserial)
		ax_console_emergency_write_nonserial(&c, 1);
	else if (ax_console_emergency_write)
		ax_console_emergency_write(&c, 1);
	/* Bounded wait for THR empty so a dead UART cannot hang a panic. */
	for (int i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++)
		;
	outb(COM1, (uint8_t)c);
}

static void panic_puts(const char *s)
{
	for (; *s; s++) {
		if (*s == '\n')
			panic_putc('\r');
		panic_putc(*s);
	}
}

static void put_hex(uint64_t v, int digits)
{
	for (int i = digits - 1; i >= 0; i--)
		panic_putc("0123456789abcdef"[(v >> (i * 4)) & 0xf]);
}

static void put_dec(uint64_t v)
{
	char buf[21];
	int n = 0;

	do { buf[n++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (n)
		panic_putc(buf[--n]);
}

static void pa_sink(void *ctx, char c)
{
	(void)ctx;
	panic_putc(c);
}

/* Hardened rendering of one value (see panic_addr.h). Only reached when AX_PANIC_HARD. */
static void put_pa(uint64_t v, enum ax_pa_kind kind, int with0x)
{
	ax_pa_put(pa_sink, 0, v, kind, (uint64_t)(uintptr_t)__kernel_start, (uint64_t)(uintptr_t)__kernel_end, with0x);
}

/* Minimal printf: grammar and rules in panic_fmt.h. */
static void panic_vprintf(const char *f, va_list ap)
{
	ax_pfmt_vformat(panic_putc, f, ap);
}

static const char *const exc_names[32] = {
	"#DE Divide Error", "#DB Debug", "NMI Non-Maskable Interrupt",
	"#BP Breakpoint", "#OF Overflow", "#BR Bound Range Exceeded",
	"#UD Invalid Opcode", "#NM Device Not Available", "#DF Double Fault",
	"Coprocessor Segment Overrun", "#TS Invalid TSS",
	"#NP Segment Not Present", "#SS Stack-Segment Fault",
	"#GP General Protection Fault", "#PF Page Fault", "Reserved (15)",
	"#MF x87 Floating-Point", "#AC Alignment Check", "#MC Machine Check",
	"#XM SIMD Floating-Point", "#VE Virtualization Exception",
	"#CP Control Protection", "Reserved (22)", "Reserved (23)",
	"Reserved (24)", "Reserved (25)", "Reserved (26)", "Reserved (27)",
	"#HV Hypervisor Injection", "#VC VMM Communication",
	"#SX Security Exception", "Reserved (31)",
};

const char *ax_exception_name(unsigned vector)
{
	return vector < 32 ? exc_names[vector] : "Unknown";
}

/* kinds: bit i set = value i is address-like (hardened: masked per panic_addr.h); bit 4+i set = physical address. */
static void reg_line(const char *a, uint64_t va, const char *b, uint64_t vb,
		     const char *c, uint64_t vc, const char *d, uint64_t vd, unsigned kinds)
{
	const char *n[4] = { a, b, c, d };
	uint64_t v[4] = { va, vb, vc, vd };

	for (int i = 0; i < 4; i++) {
		panic_puts(n[i]);
		panic_puts("=");
		if (AX_PANIC_HARD && (kinds & (0x11u << i)))
			put_pa(v[i], (kinds & (0x10u << i)) ? AX_PA_PHYS : AX_PA_VALUE, 0);
		else
			put_hex(v[i], 16);
		panic_puts(i < 3 ? " " : "\n");
	}
}

void ax_dump_regs(const struct ax_regs *r)
{
	uint64_t cr0, cr2, cr3, cr4;

	__asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
	__asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
	__asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
	__asm__ volatile("mov %%cr4, %0" : "=r"(cr4));

	reg_line("RAX", r->rax, "RBX", r->rbx, "RCX", r->rcx, "RDX", r->rdx, 0xF);
	reg_line("RSI", r->rsi, "RDI", r->rdi, "RBP", r->rbp, "RSP", r->rsp, 0xF);
	reg_line("R8 ", r->r8,  "R9 ", r->r9,  "R10", r->r10, "R11", r->r11, 0xF);
	reg_line("R12", r->r12, "R13", r->r13, "R14", r->r14, "R15", r->r15, 0xF);
	reg_line("RIP", r->rip, "RFL", r->rflags, "CS ", r->cs, "SS ", r->ss, 0x1);
	reg_line("CR0", cr0, "CR2", cr2, "CR3", cr3, "CR4", cr4, 0x2 | 0x40);
	panic_puts("VEC=");
	put_dec(r->vector);
	panic_puts(" ERR=0x");
	put_hex(r->error_code, 16);
	panic_puts("\n");
}

static void dump_pf(const struct ax_regs *r)
{
	uint64_t cr2;
	uint64_t e = r->error_code;

	__asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
	if (AX_PANIC_HARD) {
		panic_puts("page fault at ");
		put_pa(cr2, AX_PA_VALUE, 1);
	} else {
		panic_puts("page fault at 0x");
		put_hex(cr2, 16);
	}
	panic_puts((e & 1) ? " (protection violation)" : " (page not present)");
	panic_puts((e & 2) ? ", write" : ", read");
	panic_puts((e & 4) ? ", user" : ", supervisor");
	if (e & 8)
		panic_puts(", reserved bit set");
	if (e & 16)
		panic_puts(", instruction fetch");
	panic_puts("\n");
}

static void dump_selector_error(const struct ax_regs *r)
{
	uint64_t e = r->error_code;
	static const char *const tbl[4] = { "GDT", "IDT", "LDT", "IDT" };

	if (!e)
		return;
	panic_puts("selector error code: table=");
	panic_puts(tbl[(e >> 1) & 3]);
	panic_puts(" index=");
	put_dec(e >> 3);
	panic_puts((e & 1) ? " (external)\n" : "\n");
}

static void dump_stack(const struct ax_regs *r)
{
	/* Raw top-of-stack words, only for kernel faults with a canonical rsp. */
	if ((r->cs & 3) || (r->rsp & 7) ||
	    ((r->rsp >> 47) != 0 && (r->rsp >> 47) != 0x1ffff))
		return;
	panic_puts("stack:\n");
	const uint64_t *sp = (const uint64_t *)r->rsp;
	for (int i = 0; i < 8; i++) {
		panic_puts("  ");
		if (AX_PANIC_HARD) {
			panic_puts("sp+0x");
			put_hex((uint64_t)i * 8, 2);
			panic_puts(": ");
			put_pa(sp[i], AX_PA_VALUE, 0);
		} else {
			put_hex((uint64_t)(uintptr_t)(sp + i), 16);
			panic_puts(": ");
			put_hex(sp[i], 16);
		}
		panic_puts("\n");
	}
}

/* Panic nesting guard: a fault inside the panic path must not recurse. */
static volatile int panicking;

__attribute__((noreturn)) static void halt_forever(void)
{
	for (;;)
		__asm__ volatile("cli; hlt");
}

static void panic_begin(void)
{
	__asm__ volatile("cli");
	if (panicking) {
		panic_puts("\n*** PANIC inside panic path, halting ***\n");
		halt_forever();
	}
	panicking = 1;
	panic_puts("\n*** AXIOVARN KERNEL PANIC ***\n");
}

/* Dump to serial (and emergency console), then hand over to ax_panic()
 * (L06 panic.c, declared in ax/log.h) which halts. */
__attribute__((noreturn)) void ax_exception_panic(const struct ax_regs *r,
						  const char *fmt, ...)
{
	va_list ap;
	unsigned v = (unsigned)r->vector;

	panic_begin();
	va_start(ap, fmt);
	panic_vprintf(fmt, ap);
	va_end(ap);
	panic_puts("\n");
	ax_dump_regs(r);
	dump_stack(r);
	if (AX_PANIC_HARD) {
		char rb[24];

		ax_pa_render(rb, sizeof rb, r->rip, AX_PA_VALUE, (uint64_t)(uintptr_t)__kernel_start, (uint64_t)(uintptr_t)__kernel_end, 1);
		ax_panic("unrecoverable CPU exception %u (%s) at rip=%s", v, ax_exception_name(v), rb);
	}
	ax_panic("unrecoverable CPU exception %u (%s) at rip=%p", v,
		 ax_exception_name(v), (void *)r->rip);
}

static ax_exception_hook_fn hooks[32];

int ax_exception_set_hook(unsigned vector, ax_exception_hook_fn fn)
{
	if (vector >= 32)
		return -1;
	hooks[vector] = fn;
	return 0;
}

/* Called by the common ISR entry for vectors 0..31. */
void ax_exception_dispatch(struct ax_regs *r)
{
	unsigned v = (unsigned)r->vector;

	if (v >= 32)
		ax_exception_panic(r, "exception dispatch got bad vector %u", v);

	/* A registered hook (tests, future recovery code) may resolve it. */
	if (hooks[v] && hooks[v](r))
		return;

	/* Ring-3 faults go to the user-fault hook (weak default: not handled, so #BP below still logs and resumes). #PF is offered
	 * after ax_pf_handle, below. Routing table: user_fault.h. */
	if (v != 14 && ax_uf_dispatch(ax_exception_user_fault_hook, ax_read_cr2, r, r->cs, v, r->error_code))
		return;

	switch (v) {
	case 3: /* #BP: report and resume after the int3. */
		if (AX_PANIC_HARD) {
			panic_puts("[exception] #BP at rip=");
			put_pa(r->rip, AX_PA_VALUE, 1);
		} else {
			panic_puts("[exception] #BP at rip=0x");
			put_hex(r->rip, 16);
		}
		panic_puts("\n");
		return;
	case 14:
		if (ax_pf_handle(r))
			return;   /* handler or fixup resolved it */
		if (ax_uf_dispatch(ax_exception_user_fault_hook, ax_read_cr2, r, r->cs, v, r->error_code))
			return;   /* ring-3 fault handled by the user-fault hook */
		panic_begin();
		panic_puts("EXCEPTION #PF Page Fault\n");
		dump_pf(r);
		ax_dump_regs(r);
		dump_stack(r);
		if (AX_PANIC_HARD) {
			char rb[24];

			ax_pa_render(rb, sizeof rb, r->rip, AX_PA_VALUE, (uint64_t)(uintptr_t)__kernel_start, (uint64_t)(uintptr_t)__kernel_end, 1);
			ax_panic("unrecoverable #PF at rip=%s", rb);
		}
		ax_panic("unrecoverable #PF at rip=%p", (void *)r->rip);
	case 13:
	case 10:
	case 11:
	case 12:
		panic_begin();
		panic_puts("EXCEPTION ");
		panic_puts(exc_names[v]);
		panic_puts("\n");
		dump_selector_error(r);
		ax_dump_regs(r);
		dump_stack(r);
		if (AX_PANIC_HARD) {
			char rb[24];

			ax_pa_render(rb, sizeof rb, r->rip, AX_PA_VALUE, (uint64_t)(uintptr_t)__kernel_start, (uint64_t)(uintptr_t)__kernel_end, 1);
			ax_panic("unrecoverable %s at rip=%s", exc_names[v], rb);
		}
		ax_panic("unrecoverable %s at rip=%p", exc_names[v],
			 (void *)r->rip);
	default:
		ax_exception_panic(r, "EXCEPTION %s", exc_names[v]);
	}
}

/* Called by arch_init() after the IDT is loaded. The vector 0..31 gates
 * already point at W02's stubs, which call ax_exception_dispatch(); this
 * only resets handler state so a re-init is clean. */
void ax_exceptions_init(void)
{
	for (int i = 0; i < 32; i++)
		hooks[i] = 0;
	panicking = 0;
}
