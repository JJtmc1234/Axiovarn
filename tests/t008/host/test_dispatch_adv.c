/* SPDX-License-Identifier: MIT */
/* Independent test of the syscall dispatcher, writev, and native slot 4096, written from
 * docs/SYSCALL-KERNEL.md (sections 3-5, 10, 15) and W01's ABI before reading W10's tests.
 * Uses the REAL dispatch.c/usercopy.c/handlers.c with a fake user address space and a recording console.
 * HOST-TESTED only (ASan+UBSan). */
/* Dual mode: host (ASan+UBSan) or in-kernel under QEMU (-DAX_QEMU, entry dispatch_adv_main()). */
#include <ax/syscall_dispatch.h>
#include <ax/abi_types.h>
#ifdef AX_QEMU
#include <ax/string.h>
#include "../qemu/tq.h"
#else
#include <stdio.h>
#include <stdlib.h>
#include "t.h"
#endif
#include "fakeuser.h"

/* recording console */
static uint8_t con[1 << 20]; static size_t con_n; static long con_calls; static int64_t con_limit = -1; /* max bytes per call, <0 unlimited */
static int64_t cw(const void *b, size_t n)
{ con_calls++; size_t k = (con_limit >= 0 && (size_t)con_limit < n) ? (size_t)con_limit : n;
  if (con_n + k > sizeof con) { k = sizeof con - con_n; }
  memcpy(con + con_n, b, k); con_n += k; return (int64_t)k; }
static int unk_n; static uint64_t unk_last;
static void unk(uint64_t nr) { unk_n++; unk_last = nr; }
static long pi_calls; static uint32_t pi_after; static uint64_t pi_buf, pi_bytes, pi_flags;
static int64_t pi(uint32_t a, uint64_t b, uint64_t n, uint64_t f) { pi_calls++; pi_after = a; pi_buf = b; pi_bytes = n; pi_flags = f; return 7; }
static int64_t gp(void) { return 1; }

static ax_syscall_ops_t ops = { .arch_copy_from_user = fu_copy_from, .arch_copy_to_user = fu_copy_to, .unknown_syscall = unk,
	.console_write = cw, .procinfo = pi, .getpid = gp };

static int64_t sc(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2)
{ ax_syscall_frame_t f; memset(&f, 0, sizeof f); f.nr = nr; f.arg[0] = a0; f.arg[1] = a1; f.arg[2] = a2; return ax_syscall_dispatch(&f); }
static void reset(void) { con_n = 0; con_calls = 0; con_limit = -1; to_user_calls = from_user_calls = 0; pi_calls = 0; memset(um, 0, sizeof um); }
static void put_iov(unsigned i, uint64_t base, uint64_t len) { struct ax_iovec v = { (void *)(uintptr_t)base, len }; memcpy(um + 0x8000 + i * 16, &v, 16); }
#define IOV UBASE + 0x8000
#define W 20 /* writev */

int dispatch_adv_main(void)
{
	t_begin("dispatch_adv");
	ax_syscall_init(&ops);

	/* ---- table shape ---- */
	const ax_syscall_entry_t *e4096 = ax_syscall_lookup(4096);
	T_CHECK("native4096_registered", e4096 != NULL);
	T_CHECK("native4096_flag_native", e4096 && (e4096->flags & AX_SCF_NATIVE));
	T_CHECK("native4096_name", e4096 && e4096->name && strcmp(e4096->name, "ax_procinfo") == 0);
	T_CHECK("native4097_not_registered", ax_syscall_lookup(4097) == NULL);
	T_CHECK("native_other_slots_empty", ax_syscall_lookup(4095) == NULL && ax_syscall_lookup(8191) == NULL && ax_syscall_lookup(8192) == NULL);
	T_CHECK("writev_registered_at_20", ax_syscall_lookup(20) != NULL);
	T_CHECK("getpid_registered_at_39", ax_syscall_lookup(39) != NULL);

	/* ---- ENOSYS policy and 64-bit nr aliasing ---- */
	int ok = 1; uint64_t bad[] = { 512, 1000, 4095, 4097, 8191, 8192, 8193, 0x10000, 0xFFFFFFFFULL,
		0x100000000ULL, 0x100000000ULL + 20, 0x100000000ULL + 39, 0x100000000ULL + 4096, 0x100000000ULL + 1, 0x200000014ULL,
		0x8000000000000000ULL, 0x8000000000000000ULL | 20, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFF000ULL | 20 };
	reset(); pi_calls = 0;
	for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) if (sc(bad[i], 0, 0, 0) != -AX_ENOSYS) { ok = 0; printf("# nr %#llx did not return ENOSYS\n", (unsigned long long)bad[i]); }
	T_CHECK("enosys_unassigned_reserved_and_aliased", ok);
	T_CHECK("alias_never_reaches_backends", pi_calls == 0 && con_calls == 0);
	unk_n = 0; sc(512, 0, 0, 0); sc(4095, 0, 0, 0); sc(0x100000027ULL, 0, 0, 0); sc(8192, 0, 0, 0);
	T_CHECK("reserved_and_out_of_range_silent_no_hook", unk_n == 0);
	/* a hole inside the Linux table: find one that is not registered */
	uint32_t hole = 0; for (uint32_t n = 0; n < 512; n++) if (!ax_syscall_lookup(n)) { hole = n; break; }
	T_CHECK("linux_table_has_a_hole_for_the_test", hole != 0 || !ax_syscall_lookup(0));
	unk_n = 0; int64_t r1 = sc(hole, 0, 0, 0), r2 = sc(hole, 0, 0, 0);
	T_CHECK("hole_returns_enosys", r1 == -AX_ENOSYS && r2 == -AX_ENOSYS);
	T_CHECK("hole_hook_fires_once_with_nr", unk_n == 1 && unk_last == hole);
	unk_n = 0; sc(4200, 0, 0, 0); sc(4200, 0, 0, 0);
	T_CHECK("native_hole_hook_once", unk_n == 1 && unk_last == 4200);

	/* ---- native 4096 arguments ---- */
	reset();
	T_CHECK("p4096_dispatches_ok", sc(4096, 5, UBASE, 160) == 7 && pi_calls == 1);
	T_CHECK("p4096_args_forwarded", pi_after == 5 && pi_buf == UBASE && pi_bytes == 160 && pi_flags == 0);
	{ ax_syscall_frame_t f; memset(&f, 0, sizeof f); f.nr = 4096; f.arg[0] = 1; f.arg[1] = UBASE; f.arg[2] = 80; f.arg[3] = 1; pi_calls = 0;
	  T_CHECK("p4096_flags_nonzero_einval", ax_syscall_dispatch(&f) == -AX_EINVAL && pi_calls == 0); }
	pi_calls = 0;
	T_CHECK("p4096_after_pid_over_u32_einval", sc(4096, 0x100000000ULL, UBASE, 80) == -AX_EINVAL && pi_calls == 0);
	T_CHECK("p4096_after_pid_max_u32_ok", sc(4096, 0xFFFFFFFFULL, UBASE, 80) == 7 && pi_after == 0xFFFFFFFFu);
	T_CHECK("p4096_after_pid_alias_not_truncated", (pi_calls = 0, sc(4096, 0x100000005ULL, UBASE, 80) == -AX_EINVAL && pi_calls == 0));
	T_CHECK("p4096_buffer_past_user_top_efault", (pi_calls = 0, sc(4096, 0, AX_USER_TOP - 8, 80) == -AX_EFAULT && pi_calls == 0));
	T_CHECK("p4096_buffer_wrap_efault", (pi_calls = 0, sc(4096, 0, 0xFFFFFFFFFFFFFFF0ULL, 80) == -AX_EFAULT && pi_calls == 0));
	T_CHECK("p4096_kernel_pointer_efault", (pi_calls = 0, sc(4096, 0, 0xFFFF800000000000ULL, 80) == -AX_EFAULT && pi_calls == 0));
	T_CHECK("p4096_len_overflow_efault", (pi_calls = 0, sc(4096, 0, UBASE, 0xFFFFFFFFFFFFFFFFULL) == -AX_EFAULT && pi_calls == 0));
	{ ax_syscall_ops_t saved = ops; ops.procinfo = NULL; ax_syscall_init(&ops);
	  T_CHECK("p4096_no_backend_enosys", sc(4096, 0, UBASE, 80) == -AX_ENOSYS);
	  ops = saved; ax_syscall_init(&ops); }

	/* ---- writev: basics ---- */
	const char *A = "hello ", *B = "world";
	reset(); memcpy(um + 0x100, A, 6); memcpy(um + 0x200, B, 5);
	put_iov(0, UBASE + 0x100, 6); put_iov(1, UBASE + 0x200, 5);
	T_CHECK("writev_two_iovecs_total", sc(W, 1, IOV, 2) == 11);
	T_CHECK("writev_output_order_and_content", con_n == 11 && memcmp(con, "hello world", 11) == 0);
	reset(); memcpy(um + 0x100, A, 6); put_iov(0, UBASE + 0x100, 6);
	T_CHECK("writev_fd2_reaches_console", sc(W, 2, IOV, 1) == 6 && con_n == 6);
	reset(); put_iov(0, UBASE + 0x100, 6);
	T_CHECK("writev_bad_fd_ebadf", sc(W, 7, IOV, 1) == -AX_EBADF && con_n == 0);
	reset();
	T_CHECK("writev_cnt0_returns0", sc(W, 1, IOV, 0) == 0 && con_n == 0);
	reset(); put_iov(0, UBASE + 0x100, 0); put_iov(1, 0xDEADBEEFDEADULL, 0); put_iov(2, UBASE + 0x100, 0);
	T_CHECK("writev_zero_len_entries_garbage_base_skipped", sc(W, 1, IOV, 3) == 0 && con_n == 0);
	reset(); memcpy(um + 0x100, A, 6); memcpy(um + 0x200, B, 5);
	put_iov(0, UBASE + 0x100, 6); put_iov(1, 0xFFFF800000001000ULL, 0); put_iov(2, UBASE + 0x200, 5);
	T_CHECK("writev_zero_len_kernel_base_between_entries", sc(W, 1, IOV, 3) == 11 && con_n == 11 && memcmp(con, "hello world", 11) == 0);

	/* ---- writev: limits ---- */
	reset(); for (unsigned i = 0; i < 1024; i++) { um[0x100 + i % 8] = 'x'; put_iov(i, UBASE + 0x100, 1); }
	/* 1024 iovecs need 16 KiB: 0x8000..0xC000 fits in the window */
	T_CHECK("writev_1024_iovecs_ok", sc(W, 1, IOV, 1024) == 1024 && con_n == 1024);
	reset(); put_iov(0, UBASE + 0x100, 1);
	T_CHECK("writev_1025_iovecs_einval", sc(W, 1, IOV, 1025) == -AX_EINVAL && con_n == 0);
	T_CHECK("writev_cnt_2^32_plus_1_einval_not_truncated", sc(W, 1, IOV, 0x100000001ULL) == -AX_EINVAL && con_n == 0);
	T_CHECK("writev_cnt_negative_einval", sc(W, 1, IOV, 0xFFFFFFFFFFFFFFFFULL) == -AX_EINVAL && con_n == 0);

	/* ---- writev: pointer validation ---- */
	reset(); from_user_calls = 0;
	T_CHECK("writev_iov_array_past_user_top_efault_upfront", sc(W, 1, AX_USER_TOP - 16, 2) == -AX_EFAULT && con_n == 0 && from_user_calls == 0);
	reset();
	T_CHECK("writev_iov_array_kernel_ptr_efault", sc(W, 1, 0xFFFF800000000000ULL, 1) == -AX_EFAULT && con_n == 0);
	reset();
	T_CHECK("writev_iov_array_unmapped_efault", sc(W, 1, UBASE + USIZE + 0x1000, 1) == -AX_EFAULT && con_n == 0);
	reset(); put_iov(0, UBASE + 0x100, 1);
	T_CHECK("writev_iov_array_straddles_range_end_efault_nothing_written", sc(W, 1, AX_USER_TOP - 8, 1) == -AX_EFAULT && con_n == 0);
	reset(); put_iov(0, 0xFFFF800000001000ULL, 5);
	T_CHECK("writev_buf_kernel_ptr_efault", sc(W, 1, IOV, 1) == -AX_EFAULT && con_n == 0);
	reset(); put_iov(0, AX_USER_TOP - 1, 2);
	T_CHECK("writev_buf_wraps_top_efault", sc(W, 1, IOV, 1) == -AX_EFAULT && con_n == 0);
	reset(); put_iov(0, UBASE + USIZE + 0x100, 4);
	T_CHECK("writev_buf_valid_range_unmapped_efault", sc(W, 1, IOV, 1) == -AX_EFAULT && con_n == 0);
	reset(); put_iov(0, 0x1000, 0xFFFFFFFFFFFFFFFFULL);
	T_CHECK("writev_len_huge_efault_or_einval_no_output", sc(W, 1, IOV, 1) < 0 && con_n == 0);

	/* ---- writev: partial success, overflow, short writes, chunking ---- */
	reset(); memcpy(um + 0x100, A, 6); put_iov(0, UBASE + 0x100, 6); put_iov(1, 0xFFFF800000001000ULL, 5);
	T_CHECK("writev_fault_after_bytes_returns_count", sc(W, 1, IOV, 2) == 6 && con_n == 6);
	reset(); put_iov(0, 0xFFFF800000001000ULL, 5);
	T_CHECK("writev_fault_on_first_byte_efault", sc(W, 1, IOV, 1) == -AX_EFAULT && con_n == 0);
	reset(); put_iov(0, UBASE + 0x100, 0x4000000000000000ULL); put_iov(1, UBASE + 0x100, 0x4000000000000000ULL); put_iov(2, UBASE + 0x100, 0x4000000000000000ULL);
	{ int64_t r = sc(W, 1, IOV, 3);
	  printf("# info: writev with total length > INT64_MAX (3 x 2^62) returned %lld after %zu console bytes (Linux: -EINVAL before any I/O)\n", (long long)r, con_n);
	  T_CHECK("writev_total_overflow_int64_rejected_no_output", (r == -AX_EINVAL || r == -AX_EFAULT) && con_n == 0); }
	reset(); put_iov(0, UBASE + 0x100, 0x7FFFFFFFFFFFFFFFULL); put_iov(1, UBASE + 0x100, 1);
	{ int64_t r = sc(W, 1, IOV, 2);
	  printf("# info: writev INT64_MAX + 1 returned %lld after %zu console bytes\n", (long long)r, con_n);
	  T_CHECK("writev_total_exactly_over_int64_max_rejected_no_output", (r == -AX_EINVAL || r == -AX_EFAULT) && con_n == 0); }
	reset(); memcpy(um + 0x100, A, 6); memcpy(um + 0x200, B, 5); put_iov(0, UBASE + 0x100, 6); put_iov(1, UBASE + 0x200, 5);
	con_limit = 3;
	{ int64_t r = sc(W, 1, IOV, 2);
	  T_CHECK("writev_short_write_stops_the_call", r == 3 && con_n == 3 && memcmp(con, "hel", 3) == 0); }
	/* a single large iovec crosses the bounce-buffer size: bytes must arrive complete and in order */
	reset(); for (unsigned i = 0; i < 10000; i++) um[0x1000 + i] = (uint8_t)(i * 7 + 1);
	put_iov(0, UBASE + 0x1000, 10000);
	{ int64_t r = sc(W, 1, IOV, 1); int same = con_n == 10000;
	  for (unsigned i = 0; same && i < 10000; i++) if (con[i] != (uint8_t)(i * 7 + 1)) same = 0;
	  T_CHECK("writev_large_iovec_chunked_intact", r == 10000 && same); }
	/* iov array read once: modifying user memory after the call must not matter (no re-read) */
	reset(); memcpy(um + 0x100, A, 6); put_iov(0, UBASE + 0x100, 6);
	{ long before = from_user_calls; sc(W, 1, IOV, 1); T_CHECK("writev_user_memory_is_read_via_copy_helper", from_user_calls > before); }

	/* iovec array valid range but its 2nd entry sits on an unmapped page: first entry's bytes were written -> count */
	reset(); memcpy(um + 0x100, A, 6);
	{ struct ax_iovec v = { (void *)(uintptr_t)(UBASE + 0x100), 6 }; memcpy(um + USIZE - 16, &v, 16); }
	T_CHECK("writev_iovec_copy_fault_after_bytes_returns_count", sc(W, 1, UBASE + USIZE - 16, 2) == 6 && con_n == 6);
	reset();
	T_CHECK("writev_iovec_copy_fault_on_first_entry_efault", sc(W, 1, UBASE + USIZE, 1) == -AX_EFAULT && con_n == 0);

	/* ---- write/getpid sanity on the same harness ---- */
	reset(); memcpy(um + 0x100, A, 6);
	T_CHECK("write_basic", sc(1, 1, UBASE + 0x100, 6) == 6 && con_n == 6);
	T_CHECK("write_wrap_efault", sc(1, 1, AX_USER_TOP - 1, 2) == -AX_EFAULT);
	T_CHECK("write_kernel_ptr_efault", sc(1, 1, 0xFFFF800000000000ULL, 1) == -AX_EFAULT);
	T_CHECK("getpid_via_dispatch", sc(39, 0, 0, 0) == 1);
	return t_end();
}

#ifndef AX_QEMU
int main(void) { return dispatch_adv_main(); }
#endif
