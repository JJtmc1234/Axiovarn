/* SPDX-License-Identifier: MIT */
/* Host test of the syscall number table and dispatcher (kernel/syscall/dispatch.c, real code)
 * against <ax/syscall.h>. HOST-TESTED only. Number checks cross-reference the host's Linux
 * <asm/unistd_64.h>, so a wrong number fails the build or a case. */
#include <ax/syscall_dispatch.h>
#include <asm/unistd.h>
#include <string.h>
#include "t.h"

/* Every X(name,num) in AX_LINUX_SYSCALLS must equal the host's __NR_name. Compile time. */
#define X(n, num) _Static_assert((num) == __NR_##n, "AX number differs from Linux: " #n);
AX_LINUX_SYSCALLS(X)
#undef X

static int unk_calls; static uint32_t unk_last;
static void unk_hook(uint64_t nr) { unk_calls++; unk_last = (uint32_t)nr; }
static const ax_syscall_ops_t ops = { .unknown_syscall = unk_hook };
extern const ax_syscall_ops_t *ax_ops;

static uint64_t seen_a0, seen_a5, seen_nr; static int handler_calls;
static ax_sysret_t h_echo(const ax_syscall_frame_t *f) { handler_calls++; seen_nr = f->nr; seen_a0 = f->arg[0]; seen_a5 = f->arg[5]; return (ax_sysret_t)(f->arg[0] + f->arg[1]); }
static ax_sysret_t h_err(const ax_syscall_frame_t *f) { (void)f; return AX_ERR(AX_EBADF); }

int main(void)
{
	t_begin("syscall");
	ax_ops = &ops;       /* dispatch.c reads this; ax_syscall_init needs handlers.c, not linked here */

	/* --- number table sanity --- */
	int n = 0, dup = 0, range = 0; static uint8_t used[AX_SYS_LINUX_LAST + 1];
#define X(nm, num) do { n++; if ((num) < 0 || (num) > AX_SYS_LINUX_LAST) range++; else if (used[num]++) dup++; } while (0);
	AX_LINUX_SYSCALLS(X)
#undef X
	T_CHECK("table_nonempty", n > 30);
	T_CHECK("table_no_duplicate_numbers", dup == 0);
	T_CHECK("table_numbers_in_linux_range", range == 0);
	T_CHECK("space_native_after_reserved", AX_SYS_NATIVE_FIRST > AX_SYS_LINUX_LAST + 1 && AX_SYS_MAX == AX_SYS_NATIVE_LAST);
	T_CHECK("is_err_boundaries", AX_IS_ERR(AX_ERR(1)) && AX_IS_ERR(AX_ERR(AX_MAX_ERRNO)) && !AX_IS_ERR(0) && !AX_IS_ERR(4096) && !AX_IS_ERR(-4096));

	/* --- registration --- */
	T_CHECK("lookup_empty_null", ax_syscall_lookup(AX_SYS_LINUX_FIRST) == NULL && ax_syscall_lookup(39) == NULL);
	ax_syscall_entry_t e = { .fn = h_echo, .name = "echo", .nargs = 2 };
	T_CHECK("register_linux_ok", ax_syscall_register(39, &e) == 0);
	T_CHECK("register_twice_eexist", ax_syscall_register(39, &e) == -AX_EEXIST);
	T_CHECK("register_reserved_einval", ax_syscall_register(512, &e) == -AX_EINVAL && ax_syscall_register(4095, &e) == -AX_EINVAL);
	T_CHECK("register_above_max_einval", ax_syscall_register(AX_SYS_MAX + 1, &e) == -AX_EINVAL && ax_syscall_register(0xFFFFFFFFu, &e) == -AX_EINVAL);
	ax_syscall_entry_t nofn = { 0 };
	T_CHECK("register_null_fn_einval", ax_syscall_register(40, &nofn) == -AX_EINVAL && ax_syscall_register(40, NULL) == -AX_EINVAL);
	T_CHECK("register_native_first_ok", ax_syscall_register(AX_SYS_NATIVE_FIRST, &e) == 0);
	T_CHECK("register_native_last_ok", ax_syscall_register(AX_SYS_NATIVE_LAST, &e) == 0);
	T_CHECK("lookup_returns_entry", ax_syscall_lookup(39) && strcmp(ax_syscall_lookup(39)->name, "echo") == 0);

	/* --- dispatch --- */
	ax_syscall_frame_t f; memset(&f, 0, sizeof f);
	f.nr = 39; f.arg[0] = 40; f.arg[1] = 2; f.arg[5] = 0xdeadbeefcafeULL;
	T_CHECK("dispatch_calls_handler_result", ax_syscall_dispatch(&f) == 42 && handler_calls == 1);
	T_CHECK("dispatch_passes_args", seen_nr == 39 && seen_a0 == 40 && seen_a5 == 0xdeadbeefcafeULL);
	f.nr = AX_SYS_NATIVE_FIRST; f.arg[0] = 1; f.arg[1] = 1;
	T_CHECK("dispatch_native_range", ax_syscall_dispatch(&f) == 2);
	ax_syscall_entry_t er = { .fn = h_err, .name = "err" };
	ax_syscall_register(41, &er);
	f.nr = 41;
	T_CHECK("dispatch_error_passthrough", ax_syscall_dispatch(&f) == -AX_EBADF);

	/* ENOSYS policy: unregistered Linux slot, reserved gap, past the max, huge 64-bit nr. */
	uint64_t bad[] = { 1, 511, 512, 2000, 4095, AX_SYS_NATIVE_FIRST + 1, AX_SYS_MAX + 1, 0x100000000ULL, 0xFFFFFFFFFFFFFFFFULL, 0x100000027ULL };
	int all_enosys = 1;
	for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) { f.nr = bad[i]; if (ax_syscall_dispatch(&f) != -AX_ENOSYS) all_enosys = 0; }
	T_CHECK("dispatch_unknown_enosys", all_enosys);
	T_CHECK("dispatch_nr_wrap_not_aliased", handler_calls == 2); /* 0x100000027 must not reach handler 39 */

	/* Unknown numbers are reported once per number. */
	unk_calls = 0;
	f.nr = 3000; ax_syscall_dispatch(&f); ax_syscall_dispatch(&f);
	T_CHECK("unknown_not_logged_for_reserved_gap", unk_calls == 0); /* gap has no seen slot: spec says ENOSYS; logging is for table slots */
	unk_calls = 0; f.nr = 77; ax_syscall_dispatch(&f); ax_syscall_dispatch(&f); ax_syscall_dispatch(&f);
	T_CHECK("unknown_logged_once", unk_calls == 1 && unk_last == 77);
	f.nr = 78; ax_syscall_dispatch(&f);
	T_CHECK("unknown_logged_per_number", unk_calls == 2 && unk_last == 78);

	/* --- user pointer range check (pure logic) --- */
	T_CHECK("range_ok_basic", ax_user_range_ok(0x10000, 4096) && ax_user_range_ok(0, 0));
	/* usercheck: the last mappable user byte is below AX_USER_MAX = 0x7FFFFFFFF000 (shared predicate, kernel/include/ax/user_range.h); AX_USER_TOP (0x800000000000) is only the len == 0 limit */
	T_CHECK("range_ends_at_top", ax_user_range_ok(0x00007FFFFFFFF000ULL - 1, 1) && !ax_user_range_ok(0x00007FFFFFFFF000ULL - 1, 2) && !ax_user_range_ok(AX_USER_TOP - 1, 1));
	T_CHECK("range_top_len0", ax_user_range_ok(AX_USER_TOP, 0) && !ax_user_range_ok(AX_USER_TOP + 1, 0));
	T_CHECK("range_kernel_addr_rejected", !ax_user_range_ok(0xFFFF800000000000ULL, 1) && !ax_user_range_ok(0xFFFFFFFFFFFFFFFFULL, 1));
	T_CHECK("range_wrap_rejected", !ax_user_range_ok(0x1000, 0xFFFFFFFFFFFFFFFFULL) && !ax_user_range_ok(0xFFFFFFFFFFFFF000ULL, 0x2000));
	T_CHECK("range_huge_len_rejected", !ax_user_range_ok(0x1000, AX_USER_TOP));

	return t_end();
}
