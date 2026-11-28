#ifndef AX_TYPES_H
#define AX_TYPES_H

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned long long u64;
typedef signed char        s8;
typedef signed short       s16;
typedef signed int         s32;
typedef signed long long   s64;

typedef u64 usize;
typedef s64 ssize;
typedef u64 uintptr;

#define NULL ((void *)0)

typedef _Bool bool;
#define true  1
#define false 0

#define AX_NORETURN __attribute__((noreturn))
#define AX_PRINTF(f, a) __attribute__((format(printf, f, a)))

#endif
