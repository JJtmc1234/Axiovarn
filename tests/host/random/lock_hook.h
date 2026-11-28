/* SPDX-License-Identifier: MIT */
/* Force-included into random.c by run.sh: counting RNG_LOCK/RNG_UNLOCK hooks. */
#ifndef AX_TEST_LOCK_HOOK_H
#define AX_TEST_LOCK_HOOK_H
extern int t_locks, t_unlocks, t_depth, t_maxdepth, t_badflags;
#define T_FLAGS_MAGIC 0xA5A5UL
#define RNG_LOCK(flags)   do { (flags) = T_FLAGS_MAGIC; t_locks++; \
	if (++t_depth > t_maxdepth) t_maxdepth = t_depth; } while (0)
#define RNG_UNLOCK(flags) do { if ((flags) != T_FLAGS_MAGIC) t_badflags++; \
	t_unlocks++; t_depth--; } while (0)
#endif
