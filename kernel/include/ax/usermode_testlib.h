/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/usermode_testlib.h - TEST SCAFFOLDING ONLY: a private user address space for QEMU selftests (T008, L05-W12).
 * Until T005 gives real address spaces, one private PML4 (kernel half shared with the live one), one user code page at
 * AX_TESTLIB_CODE_VA and 1..AX_TESTLIB_MAX_STACK stack pages right above it. The implementation (usermode_testlib.c) is
 * compiled to nothing unless one of AX_USERMODE_TESTLIB, AX_USERMODE_SELFTEST or AX_USERMODE_INTTEST is defined, so a normal
 * kernel never contains it. A test that defines only its own selftest macro must define AX_USERMODE_TESTLIB. */
#ifndef AX_USERMODE_TESTLIB_H
#define AX_USERMODE_TESTLIB_H

#include <stddef.h>
#include <stdint.h>

#define AX_TESTLIB_CODE_VA    0x400000ULL
#define AX_TESTLIB_STACK_VA   0x401000ULL      /* first stack page; page i is at STACK_VA + i * 4096 */
#define AX_TESTLIB_MAX_STACK  6

struct ax_testlib_space {
	uint64_t code_va;          /* AX_TESTLIB_CODE_VA */
	uint64_t stack_va;         /* lowest stack page */
	uint64_t stack_top;        /* stack_va + nstack * 4096: the initial user rsp for page-aligned top-of-stack */
	uint64_t pml4_phys;
	uint8_t *code_page;        /* kernel pointer to the code page (4096 bytes); more programs may be placed after code */
	uint8_t *stack_page[AX_TESTLIB_MAX_STACK];   /* kernel pointers to each stack page, to read what ring 3 wrote */
	unsigned nstack;           /* set by ax_testlib_map_user */
	uint64_t ro_va;            /* 0 until ax_testlib_add_ro_page: the user-READ-ONLY page (= stack_top) */
	uint8_t *ro_page;          /* kernel alias of it (writable from the kernel) */
};

/* Copy code (len <= 4096) to the code page (R X), map nstack pages (1..AX_TESTLIB_MAX_STACK, R W, no exec if EFER.NXE) and
 * load the new CR3. Call after ax_gdt_init(), with the IDT you want already installed (the kernel half is shared, so it
 * stays valid). Returns 0, or -1 if an argument is out of range or a table address cannot be resolved. */
int ax_testlib_map_user(const void *code, size_t len, unsigned nstack, struct ax_testlib_space *out);

/* OPTIONAL, after ax_testlib_map_user: map one extra page at s->stack_top that user mode can only READ (present, user, not writable,
 * no exec); s->ro_va is its user va, s->ro_page the kernel alias to fill it through. 4096 zero bytes at first. Returns 0 or -1.
 * Not touched by the selftests that do not call it. A ring-3 write to it takes a #PF with the W bit set (exercised by W09's preempt-user test). */
int ax_testlib_add_ro_page(struct ax_testlib_space *s);

/* Kernel virtual -> physical through the live tables (0 if unmapped). */
uint64_t ax_testlib_v2p(uint64_t kva);

#endif
