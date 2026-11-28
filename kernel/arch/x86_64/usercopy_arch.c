/* SPDX-License-Identifier: GPL-3.0-only */
/* Fault-safe user copies and FS base (T008, L05-W12). See <ax/arch_user.h>. */
#include <ax/arch_user.h>
#include <ax/fixup.h>

#define MSR_FS_BASE 0xC0000100u

static inline int smap_enabled(void)
{
	uint64_t cr4;
	__asm__ volatile("movq %%cr4, %0" : "=r"(cr4));
	return (cr4 >> 21) & 1;
}

int ax_arch_copy_from_user(void *kdst, uint64_t usrc, size_t n)
{
	if (!ax_arch_user_range_ok(usrc, n))
		return -14;
	const void *s = (const void *)(uintptr_t)usrc;
	int smap = smap_enabled();
	if (smap) __asm__ volatile("stac" ::: "memory", "cc");
	__asm__ volatile("cld\n\t"
	                 "1: rep movsb\n\t"
	                 "2:\n\t"
	                 AX_FIXUP_ENTRY("1b", "2b")
	                 : "+D"(kdst), "+S"(s), "+c"(n) : : "memory", "cc");
	if (smap) __asm__ volatile("clac" ::: "memory", "cc");
	return n ? -14 : 0;    /* rcx != 0: the fixup resumed us after a fault */
}

int ax_arch_copy_to_user(uint64_t udst, const void *ksrc, size_t n)
{
	if (!ax_arch_user_range_ok(udst, n))
		return -14;
	void *d = (void *)(uintptr_t)udst;
	int smap = smap_enabled();
	if (smap) __asm__ volatile("stac" ::: "memory", "cc");
	__asm__ volatile("cld\n\t"
	                 "1: rep movsb\n\t"
	                 "2:\n\t"
	                 AX_FIXUP_ENTRY("1b", "2b")
	                 : "+D"(d), "+S"(ksrc), "+c"(n) : : "memory", "cc");
	if (smap) __asm__ volatile("clac" ::: "memory", "cc");
	return n ? -14 : 0;
}

int ax_arch_set_fs_base(uint64_t base)
{
	if (base >= 0x0000800000000000ULL)
		return -22;
	__asm__ volatile("wrmsr" : : "c"(MSR_FS_BASE), "a"((uint32_t)base), "d"((uint32_t)(base >> 32)) : "memory");
	return 0;
}

uint64_t ax_arch_get_fs_base(void)
{
	uint32_t lo, hi;
	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MSR_FS_BASE));
	return ((uint64_t)hi << 32) | lo;
}
