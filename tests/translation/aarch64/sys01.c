// SPDX-License-Identifier: MIT
// sys01.c: Linux AArch64 syscall ABI check, user-mode flavour only (static binary, qemu-aarch64).
// Uses raw "svc #0" with the real Linux AArch64 numbers: write=64, close=57, exit_group=94.
// ABI used: number in x8, args x0..x5, result in x0; an error comes back as -errno in x0
// (values -4095..-1), so -EBADF (9) prints as fffffffffffffff7 and -ENOSYS (38) as ffffffffffffffda.
// Output: "S <text>" for the greeting written by write(1,...), then "V <case> <hex>" lines, "END sys01".
// This tests QEMU's Linux user-mode syscall layer and our harness, not any Axiovarn kernel.
#ifndef TR_USER
#error "sys01 is a Linux user-mode test: build with -DTR_USER"
#endif
#include "tr.h"

static long sys3(long nr, long a, long b, long c){
  register long x0 __asm__("x0")=a; register long x1 __asm__("x1")=b;
  register long x2 __asm__("x2")=c; register long x8 __asm__("x8")=nr;
  __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x8):"memory");
  return x0;
}

int main(void){
  static const char msg[] = "S hello from sys01\n";          // 19 bytes
  emit("write_stdout_ret", (u64)sys3(64, 1, (long)msg, sizeof msg - 1));
  emit("write_badfd_ret",  (u64)sys3(64, 99, (long)msg, sizeof msg - 1));  // fd 99 is not open
  emit("close_badfd_ret",  (u64)sys3(57, 99, 0, 0));
  emit("nosys_ret",        (u64)sys3(9999, 0, 0, 0));        // no such syscall number
  puts_("END sys01\n");
  return 0;
}
