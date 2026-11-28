/* SPDX-License-Identifier: MIT */
/* Host test: initial user stack builder and SYSRET constants (HOST, not QEMU). */
#include <stdio.h>
#include <sys/prctl.h>
#include <string.h>
#include <ax/usermode.h>
#include <ax/gdt.h>

static int fails;
#define CHECK(name, cond) do { int ok = !!(cond); printf("AXV-TEST %s host-usermode.%s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; } while (0)

/* host tests never leave core dumps: set in an early constructor (before main, after the sanitizer runtime init), because a crash between
 * sanitizer init and main would otherwise still dump. Verified with `coredumpctl list --since -1min`. */
static void __attribute__((constructor(101))) no_core_dump(void) { prctl(PR_SET_DUMPABLE, 0); }

int main(void)
{
	printf("AXV-TEST BEGIN host-usermode\n");
	CHECK("star", AX_STAR_VALUE == 0x0013000800000000ULL);
	CHECK("sysret_ss", ((AX_STAR_VALUE >> 48) + 8) == AX_SEL_UDATA);   /* exact: STAR must carry RPL 3 itself (SS was 0x18 after SYSRET with base 0x10, measured on AMD) */
	CHECK("sysret_cs", ((AX_STAR_VALUE >> 48) + 16) == AX_SEL_UCODE);
	CHECK("syscall_cs", ((AX_STAR_VALUE >> 32) & 0xFFFF) == AX_SEL_KCODE);
	CHECK("syscall_ss", (((AX_STAR_VALUE >> 32) & 0xFFFF) + 8) == AX_SEL_KDATA);
	CHECK("sfmask_clears_if_df_tf", (AX_SFMASK & 0x200) && (AX_SFMASK & 0x400) && (AX_SFMASK & 0x100));
	CHECK("user_rflags_if", (AX_USER_RFLAGS & 0x200) && !(AX_USER_RFLAGS & 0x400));

	static uint8_t win[4096] __attribute__((aligned(16)));
	const uint64_t top = 0x7ffffffff000ULL;
	const char *argv[] = { "/bin/sh", "-c", "echo hi", NULL };
	const char *envp[] = { "PATH=/bin", "HOME=/root", NULL };
	struct ax_auxv aux[] = { { 6, 4096 }, { 23, 0 } };
	uint8_t rnd[16]; for (int i = 0; i < 16; i++) rnd[i] = (uint8_t)(0xA0 + i);
	uint64_t sp = 0;
	int r = ax_user_stack_build(win, sizeof win, top, argv, envp, aux, 2, rnd, &sp);
	CHECK("build_ok", r == 0);
	CHECK("sp_aligned", (sp & 15) == 0 && sp < top && sp >= top - sizeof win);
	const uint64_t *w = (const uint64_t *)(void *)(win + (sp - (top - sizeof win)));
	#define STR(a) ((const char *)(win + ((a) - (top - sizeof win))))
	CHECK("argc", w[0] == 3);
	CHECK("argv0", !strcmp(STR(w[1]), "/bin/sh"));
	CHECK("argv1", !strcmp(STR(w[2]), "-c"));
	CHECK("argv2", !strcmp(STR(w[3]), "echo hi"));
	CHECK("argv_null", w[4] == 0);
	CHECK("env0", !strcmp(STR(w[5]), "PATH=/bin"));
	CHECK("env1", !strcmp(STR(w[6]), "HOME=/root"));
	CHECK("env_null", w[7] == 0);
	CHECK("aux_pagesz", w[8] == 6 && w[9] == 4096);
	CHECK("aux_secure", w[10] == 23 && w[11] == 0);
	CHECK("aux_random_type", w[12] == AX_AT_RANDOM);
	CHECK("aux_random_bytes", !memcmp(STR(w[13]), rnd, 16));
	CHECK("aux_null", w[14] == 0 && w[15] == 0);
	CHECK("random_in_range", w[13] >= sp && w[13] + 16 <= top);
	uint64_t sp2;
	static uint8_t tiny[64] __attribute__((aligned(16)));
	CHECK("too_small_rejected", ax_user_stack_build(tiny, sizeof tiny, top, argv, envp, aux, 2, rnd, &sp2) == -1);
	CHECK("unaligned_top_rejected", ax_user_stack_build(win, sizeof win, top + 8, argv, envp, aux, 2, rnd, &sp2) == -1);
	const char *noargv[] = { NULL };
	CHECK("empty_ok", ax_user_stack_build(win, sizeof win, top, noargv, NULL, NULL, 0, rnd, &sp2) == 0);
	printf("AXV-TEST END host-usermode fail=%d\n", fails);
	return fails != 0;
}
