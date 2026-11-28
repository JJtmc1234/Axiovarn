/* SPDX-License-Identifier: MIT */
/* Host test only: rename our functions so they don't clash with libc. */
#define memcpy ax_memcpy
#define memmove ax_memmove
#define memset ax_memset
#define memcmp ax_memcmp
#define strlen ax_strlen
#define strnlen ax_strnlen
#define strcmp ax_strcmp
#define strncmp ax_strncmp
#define strchr ax_strchr
