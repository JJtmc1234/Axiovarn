/* SPDX-License-Identifier: GPL-3.0-only */
/* Pure initial-user-stack builder: no asm, no globals, host testable (T008, L05-W12). */
#include <ax/usermode.h>

static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n + 1; }

int ax_user_stack_build(uint8_t *win, size_t win_size, uint64_t user_top,
                        const char *const *argv, const char *const *envp,
                        const struct ax_auxv *auxv, size_t nauxv,
                        const uint8_t random16[16], uint64_t *user_sp_out)
{
	if (!win || !argv || !random16 || !user_sp_out || (user_top & 15) || (nauxv && !auxv))
		return -1;
	size_t argc = 0, envc = 0, strbytes = 0;
	while (argv[argc]) strbytes += slen(argv[argc++]);
	while (envp && envp[envc]) strbytes += slen(envp[envc++]);

	/* Layout from the top: strings, pad to 16, random16, then pointer block. */
	size_t off = strbytes;                         /* bytes used from the top so far */
	size_t str_off = off;
	off = (off + 15) & ~(size_t)15;
	off += 16;                                     /* random bytes, 16 aligned from top */
	size_t rnd_off = off;
	size_t words = 1 + (argc + 1) + (envc + 1) + 2 * (nauxv + 2);
	size_t total = off + words * 8;
	total = (total + 15) & ~(size_t)15;            /* sp lands 16 byte aligned */
	if (total > win_size)
		return -1;

	uint8_t *top = win + win_size;                 /* corresponds to user_top */
	#define UADDR(p) (user_top - (uint64_t)(top - (p)))
	uint8_t *s = top - str_off;                    /* string area start */
	uint8_t *rnd = top - rnd_off;
	uint64_t *w = (uint64_t *)(void *)(top - total);
	uint64_t sp = user_top - total;
	size_t i = 0;

	for (size_t k = 0; k < 16; k++) rnd[k] = random16[k];
	*w++ = argc;
	for (size_t a = 0; a < argc; a++) {
		*w++ = UADDR(s);
		for (size_t n = slen(argv[a]), k = 0; k < n; k++) *s++ = (uint8_t)argv[a][k];
	}
	*w++ = 0;
	for (size_t e = 0; e < envc; e++) {
		*w++ = UADDR(s);
		for (size_t n = slen(envp[e]), k = 0; k < n; k++) *s++ = (uint8_t)envp[e][k];
	}
	*w++ = 0;
	for (i = 0; i < nauxv; i++) { *w++ = auxv[i].type; *w++ = auxv[i].val; }
	*w++ = AX_AT_RANDOM; *w++ = UADDR(rnd);
	*w++ = AX_AT_NULL;   *w++ = 0;
	#undef UADDR
	*user_sp_out = sp;
	return 0;
}
