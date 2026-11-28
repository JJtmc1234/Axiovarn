/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/cpu.h - x86-64 CPU register frame and primitive instructions.
 * Owner: L04-W14. Contract: agents/L04/PLAN-T006.md. */
#ifndef AX_CPU_H
#define AX_CPU_H

#include <stdint.h>
#include <stddef.h>

/*
 * Frame built by the common ISR stub (L04-W02, isr.S) and passed by pointer
 * to every exception/IRQ handler. Field order is the memory order, lowest
 * address first. The stub pushes, in this order: ss, rsp, rflags, cs, rip
 * (CPU), error_code (CPU or a dummy 0 pushed by the stub), vector (stub),
 * then rax, rbx, rcx, rdx, rsi, rdi, rbp, r8..r15 so r15 ends up first.
 * Layout is ABI between isr.S and C: do not reorder without telling W02/W03.
 */
struct ax_regs {
	uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
	uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
	uint64_t vector;      /* 0..255 */
	uint64_t error_code;  /* 0 when the CPU pushes none */
	uint64_t rip, cs, rflags, rsp, ss;
};

/* ax_log() and the noreturn ax_panic() come from L06's kernel/include/ax/log.h.
 * That header is not duplicated here; build with the L06 tree (or merged main). */
#include <ax/log.h>

static inline void outb(uint16_t port, uint8_t v)
{ __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline uint8_t inb(uint16_t port)
{ uint8_t v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void ax_outb(uint16_t port, uint8_t v)
{ __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline uint8_t ax_inb(uint16_t port)
{ uint8_t v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }

static inline uint64_t ax_rdmsr(uint32_t msr)
{
	uint32_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
	return ((uint64_t)hi << 32) | lo;
}
static inline void ax_wrmsr(uint32_t msr, uint64_t v)
{ __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32))); }

static inline uint64_t rdmsr(uint32_t msr) { return ax_rdmsr(msr); }
static inline void wrmsr(uint32_t msr, uint64_t v) { ax_wrmsr(msr, v); }

static inline void ax_cli(void) { __asm__ volatile("cli" : : : "memory"); }
static inline void ax_sti(void) { __asm__ volatile("sti" : : : "memory"); }
static inline void ax_hlt(void) { __asm__ volatile("hlt"); }
static inline uint64_t ax_read_cr2(void)
{ uint64_t v; __asm__ volatile("mov %%cr2, %0" : "=r"(v)); return v; }
static inline uint64_t ax_read_cr3(void)
{ uint64_t v; __asm__ volatile("mov %%cr3, %0" : "=r"(v)); return v; }
static inline uint64_t ax_rdtsc(void)
{
	uint32_t lo, hi;
	__asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
	return ((uint64_t)hi << 32) | lo;
}

#endif
