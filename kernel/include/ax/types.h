/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_TYPES_H
#define AX_TYPES_H

#ifndef __ASSEMBLY__

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;
typedef signed char        s8;
typedef signed short       s16;
typedef signed int         s32;
typedef signed long long   s64;

#include <stddef.h>
#include <stdbool.h>

/* usize/ssize/uintptr are the compiler's own size_t/ptrdiff_t/uintptr_t types, so they
 * match size_t in declarations (ax_alloc) and %zu/%zx. u64 is unsigned long long, which
 * is a different type from uint64_t (unsigned long) on x86_64: print u64 with %llu/%llx,
 * and uint64_t or size_t with %lu/%lx or %zu/%zx. */
typedef __SIZE_TYPE__    usize;
typedef __PTRDIFF_TYPE__ ssize;
typedef __UINTPTR_TYPE__ uintptr;

#define AX_NORETURN __attribute__((noreturn))
#define AX_PRINTF(f, a) __attribute__((format(printf, f, a)))

#endif /* !__ASSEMBLY__ */

#endif
