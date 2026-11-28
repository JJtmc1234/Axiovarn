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
int main(void) { return 0; }
