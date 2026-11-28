/* SPDX-License-Identifier: MIT */
/* getdents64 record: no kernel uapi header exists, so compare with glibc's struct dirent64,
 * which is documented to match the kernel's linux_dirent64 record layout. Separate TU: libc headers. */
#define _GNU_SOURCE
#include <stddef.h>
#include <dirent.h>
#include <ax/abi_types.h>
#define OFF(f) _Static_assert(offsetof(struct ax_dirent64, f) == offsetof(struct dirent64, f), "offsetof dirent64." #f); \
    _Static_assert(sizeof(((struct ax_dirent64 *)0)->f) == sizeof(((struct dirent64 *)0)->f), "sizeof member dirent64." #f)
OFF(d_ino); OFF(d_off); OFF(d_reclen); OFF(d_type);
/* d_name is a flexible array: offset only. */
_Static_assert(offsetof(struct ax_dirent64, d_name) == offsetof(struct dirent64, d_name), "offsetof dirent64.d_name");
/* The record layout is fixed by the Linux ABI (offsets 0, 8, 16, 18, 19; sizes 8, 8, 2, 1): assert the literals too,
 * independent of glibc. d_name is a flexible array. */
_Static_assert(offsetof(struct ax_dirent64, d_ino) == 0 && offsetof(struct ax_dirent64, d_off) == 8 &&
               offsetof(struct ax_dirent64, d_reclen) == 16 && offsetof(struct ax_dirent64, d_type) == 18 &&
               offsetof(struct ax_dirent64, d_name) == 19, "ax_dirent64 literal offsets 0/8/16/18/19");
_Static_assert(sizeof(((struct ax_dirent64 *)0)->d_ino) == 8 && sizeof(((struct ax_dirent64 *)0)->d_off) == 8 &&
               sizeof(((struct ax_dirent64 *)0)->d_reclen) == 2 && sizeof(((struct ax_dirent64 *)0)->d_type) == 1, "ax_dirent64 field sizes");
int main(void) { return 0; }
