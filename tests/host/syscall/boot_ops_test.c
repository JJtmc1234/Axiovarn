/* SPDX-License-Identifier: MIT */
/* Host test of the boot ops table (kernel/syscall/boot_ops.c, L05-W10): exactly the expected slots are non-NULL, they
 * are the real symbols, and a getrandom through the dispatcher with THIS table reaches the real ax_rng_getrandom.
 * The arch copy/fs-base functions are host stand-ins with the real names (the real ones are privileged asm). */
#include <sys/prctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdint.h>
#include <ax/syscall_boot.h>
#include <ax/random.h>
#include <ax/arch_user.h>
#include <ax/serial.h>

static int pass, fail, skip;
static void check(const char *name, int ok) { printf("AXV-TEST %s syscall_boot.%s\n", ok ? "PASS" : "FAIL", name); ok ? pass++ : fail++; }

static uint8_t um[0x2000]; static int copy_calls;
#define UBASE 0x10000ULL
static int mapped(uint64_t a, size_t n) { return a >= UBASE && a + n <= UBASE + sizeof um; }
int ax_arch_copy_from_user(void *d, uint64_t s, size_t n) { copy_calls++; if (!mapped(s, n)) return -14; memcpy(d, um + (s - UBASE), n); return 0; }
int ax_arch_copy_to_user(uint64_t d, const void *s, size_t n) { copy_calls++; if (!mapped(d, n)) return -14; memcpy(um + (d - UBASE), s, n); return 0; }
static char serial_out[256]; static size_t serial_len;
void serial_putc(char c) { if (serial_len < sizeof serial_out) serial_out[serial_len++] = c; }
#ifdef AX_TEST_BUILD   /* the mutation build (-DAX_TEST_BUILD -DAX_NEG_BOOT_NO_RANDOM) also compiles the test-only shutdown slot */
static int sd_calls, sd_how = -1, sd_status = -1;
int64_t ax_test_shutdown(int how, int status) { sd_calls++; sd_how = how; sd_status = status; return 0; }
#endif
static uint64_t fsb;
int ax_arch_set_fs_base(uint64_t b) { fsb = b; return 0; }
uint64_t ax_arch_get_fs_base(void) { return fsb; }

static ax_sysret_t call(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2)
{
	ax_syscall_frame_t f; memset(&f, 0, sizeof f);
	f.nr = nr; f.arg[0] = a0; f.arg[1] = a1; f.arg[2] = a2;
	return ax_syscall_dispatch(&f);
}

int main(void)
{
	prctl(PR_SET_DUMPABLE, 0);
	printf("AXV-TEST BEGIN syscall_boot\n");
	const ax_syscall_ops_t *t = &ax_syscall_ops_boot;
	/* 1. the expected slots are non-NULL and are the real functions */
	check("slot_arch_copy_from_user", t->arch_copy_from_user == ax_arch_copy_from_user);
	check("slot_arch_copy_to_user", t->arch_copy_to_user == ax_arch_copy_to_user);
	check("slot_set_fs_base", t->set_fs_base == ax_arch_set_fs_base);
	check("slot_get_fs_base", t->get_fs_base == ax_arch_get_fs_base);
#ifndef AX_NEG_BOOT_NO_RANDOM
	check("slot_random_fill_is_ax_rng_getrandom", t->random_fill == ax_rng_getrandom);
#else
	check("slot_random_fill_is_ax_rng_getrandom", t->random_fill == ax_rng_getrandom);   /* must FAIL under the mutation */
#endif
	/* 2. NO other slot is non-NULL: scan the struct as words, skipping the word that holds the int fds_bound */
	size_t words = sizeof *t / sizeof(uintptr_t), fb = offsetof(ax_syscall_ops_t, fds_bound) / sizeof(uintptr_t), nz = 0, bad = 0;
	const uintptr_t *w = (const uintptr_t *)t;
	for (size_t i = 0; i < words; i++) if (i != fb && w[i]) nz++;
#ifdef AX_TEST_BUILD
	nz -= t->shutdown != 0;   /* test builds add the test-only shutdown slot; it is not one of the listed boot slots */
#endif
	unsigned listed = 0;
#define X(f) listed += t->f != 0;
	AX_BOOT_OPS_SLOTS(X)
#undef X
	(void)bad;
	check("no_unlisted_slot_is_non_null", nz == listed);
#ifndef AX_BOOT_NO_CONSOLE
	check("listed_slot_count_is_7", listed == 7 && nz == 7 && t->console_write != 0);
#else
	check("listed_slot_count_is_6_without_console", listed == 6 && nz == 6 && t->console_write == 0);
#endif
	check("slot_exit_is_present_boot_only_init_exit", t->exit != 0);
	check("fds_bound_stays_0", t->fds_bound == 0);
	/* absent backends stay NULL (named explicitly so an accidental wiring shows up by name) */
	check("absent_proc_fs_mm_tty_slots_null", !t->getpid && !t->fork && !t->execve && !t->wait4 && !t->open && !t->fd_read && !t->fd_write
	      && !t->brk && !t->mmap && !t->ioctl && !t->console_read && !t->console_winsize && !t->fstatat && !t->chdir && !t->getcwd);
#ifndef AX_TEST_BUILD
	check("shutdown_slot_null_in_normal_build", t->shutdown == 0);
#else
	check("shutdown_slot_is_test_only_in_test_build", t->shutdown != 0);
#endif
	/* 3. installing it: returns the count and routes getrandom to the real RNG; absent ops are ENOSYS/EBADF */
	unsigned expect_n = listed;
#ifdef AX_TEST_BUILD
	expect_n += 1;   /* the test-only shutdown slot is counted by ax_syscall_boot_init in test builds */
#endif
	check("boot_init_returns_slot_count", ax_syscall_boot_init() == expect_n);
	rng_init();
	memset(um, 0, 64);
	check("getrandom_unseeded_eagain_through_boot_table", call(AX_SYS_getrandom, UBASE, 16, 0) == -AX_EAGAIN && copy_calls == 0);
#ifndef AX_NEG_BOOT_NO_RANDOM
	check("getrandom_insecure_16_nonzero_through_boot_table", call(AX_SYS_getrandom, UBASE, 16, AX_GRND_INSECURE) == 16 && (um[0] | um[5] | um[15]));
	{ uint8_t seed[64]; for (int i = 0; i < 64; i++) seed[i] = (uint8_t)(i * 3 + 1); rng_add_entropy(seed, 64, 256); }
	check("getrandom_seeded_16_through_boot_table", call(AX_SYS_getrandom, UBASE + 64, 16, 0) == 16);
#else
	check("getrandom_insecure_16_nonzero_through_boot_table", call(AX_SYS_getrandom, UBASE, 16, AX_GRND_INSECURE) == 16);
#endif
	check("getpid_enosys_no_proc_backend", call(AX_SYS_getpid, 0, 0, 0) == -AX_ENOSYS);
	check("open_enosys_no_vfs_backend", call(AX_SYS_open, UBASE, 0, 0) == -AX_ENOSYS);
	check("brk_enosys_no_mm_backend", call(AX_SYS_brk, 0, 0, 0) == -AX_ENOSYS);
	memcpy(um + 200, "boot ok\n", 8);
#ifndef AX_BOOT_NO_CONSOLE
	check("write_fd1_goes_to_serial_putc", call(AX_SYS_write, 1, UBASE + 200, 8) == 8 && serial_len == 8 && memcmp(serial_out, "boot ok\n", 8) == 0);
	check("write_fd2_goes_to_serial_putc", call(AX_SYS_write, 2, UBASE + 200, 2) == 2 && serial_len == 10);
	check("write_fd7_ebadf_still", call(AX_SYS_write, 7, UBASE + 200, 8) == -AX_EBADF);
	check("read_fd0_enosys_no_console_read", call(AX_SYS_read, 0, UBASE + 300, 4) == -AX_ENOSYS);
#else
	check("write_fd1_enosys_without_console", call(AX_SYS_write, 1, UBASE + 200, 8) == -AX_ENOSYS && serial_len == 0);
#endif
	/* T043 boot-only exit: the slot prints "init: exit N" on serial, then (test build) ends the run through the shutdown slot */
	{
		size_t l0 = serial_len; (void)l0;
		serial_len = 0; memset(serial_out, 0, sizeof serial_out);
		(void)call(AX_SYS_exit, 0, 0, 0);
		check("exit0_prints_init_exit_0", strstr(serial_out, "init: exit 0\n") != 0);
		serial_len = 0; memset(serial_out, 0, sizeof serial_out);
		(void)call(AX_SYS_exit_group, 7, 0, 0);
		check("exit_group7_prints_init_exit_7", strstr(serial_out, "init: exit 7\n") != 0);
		serial_len = 0; memset(serial_out, 0, sizeof serial_out);
		(void)call(AX_SYS_exit_group, 0x1FF, 0, 0);
		check("exit_status_keeps_low_8_bits_255", strstr(serial_out, "init: exit 255\n") != 0);
		serial_len = 0; memset(serial_out, 0, sizeof serial_out);
		(void)call(AX_SYS_exit, 42, 0, 0);
		check("exit42_prints_two_digits", strstr(serial_out, "init: exit 42\n") != 0);
#ifdef AX_TEST_BUILD
		check("test_build_exit_calls_shutdown_poweroff_with_code", sd_calls == 4 && sd_how == 0 && sd_status == 42);
		sd_calls = 0; (void)call(AX_SYS_exit_group, 0, 0, 0);
		check("test_build_exit_group0_shutdown_status_0_rc33", sd_calls == 1 && sd_status == 0 && ax_test_debug_exit_value(sd_status) == 0x10);
		sd_calls = 0; (void)call(AX_SYS_exit_group, 7, 0, 0);
		check("test_build_exit_group7_shutdown_status_7_rc35", sd_calls == 1 && sd_status == 7 && ax_test_debug_exit_value(sd_status) == 0x11);
#else
		check("normal_build_prints_panic_style_line_and_never_calls_shutdown", strstr(serial_out, "PANIC: init exited 42, halting\n") != 0);
#endif
		serial_len = 0;
	}
	check("close_ebadf_no_fd_table", call(AX_SYS_close, 5, 0, 0) == -AX_EBADF);
	check("fs_base_roundtrip_through_arch_prctl", call(AX_SYS_arch_prctl, 0x1002 /* ARCH_SET_FS */, 0x123000, 0) == 0 && fsb == 0x123000);
	/* boot_ops.c must need neither heap nor pmm: its undefined symbols (nm -u of the freestanding object, collected by run.sh) are EXACTLY these;
	 * counted here so the END line shows a failure. A missing nm is a FAILURE unless AX_ALLOW_SKIP_NM=1 (then a counted, labelled SKIP).
	 * LIMIT: exactness of this list is proven only by the weak-undefined-reference mutation (an extra WEAK reference links and the list differs);
	 * an extra STRONG undefined symbol never gets here, it already fails at the link of this test. */
	{
		const char *u = getenv("AX_BOOT_NM_UNDEF");
		#ifdef AX_TEST_BUILD
		static const char want[] = "ax_arch_copy_from_user ax_arch_copy_to_user ax_arch_get_fs_base ax_arch_set_fs_base ax_rng_getrandom ax_syscall_init ax_test_shutdown serial_putc ";
#else
		static const char want[] = "ax_arch_copy_from_user ax_arch_copy_to_user ax_arch_get_fs_base ax_arch_set_fs_base ax_rng_getrandom ax_syscall_init serial_putc ";
#endif
		const char *allow = getenv("AX_ALLOW_SKIP_NM");
		if (!u && allow && strcmp(allow, "1") == 0) { printf("AXV-TEST SKIP syscall_boot.no_heap_no_pmm_undefined_symbols_exact (no nm; skip ALLOWED by AX_ALLOW_SKIP_NM=1)\n"); skip++; }
		else if (!u) { printf("# no nm in PATH: the no-heap/no-pmm check could not run; install binutils or set AX_ALLOW_SKIP_NM=1 to accept the skip\n"); check("no_heap_no_pmm_undefined_symbols_exact", 0); }
		else { if (strcmp(u, want) != 0) printf("# nm -u got: %s\n", u); check("no_heap_no_pmm_undefined_symbols_exact", strcmp(u, want) == 0); }
	}
	printf("AXV-TEST END syscall_boot pass=%d fail=%d skip=%d\n", pass, fail, skip);
	return fail != 0;
}
