// SPDX-License-Identifier: MIT
// tests/translation/aarch64/tr.h: shared output helpers for int02 and fp01.
// Two flavours of the same source:
//   system (default): bare AArch64 on qemu-system-aarch64 -M virt, PL011 at 0x09000000, PSCI off.
//   user (-DTR_USER): static Linux AArch64 binary for qemu-aarch64, write(64) and exit_group(94).
// Each test prints "V <case> <16 hex digits>" lines and then "END <name>". run.sh diffs those
// lines against <name>.expect. This tests QEMU's TCG and our harness, not any Axiovarn translator.
typedef unsigned long u64; typedef unsigned int u32; typedef long s64; typedef int s32;
typedef unsigned char u8; typedef signed char s8;

#ifdef TR_USER
static void putc_(char c){
  register long x0 __asm__("x0")=1; register const char *x1 __asm__("x1")=&c;
  register long x2 __asm__("x2")=1; register long x8 __asm__("x8")=64;
  __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x8):"memory");
}
__attribute__((noreturn)) static void tr_exit(void){
  register long x0 __asm__("x0")=0; register long x8 __asm__("x8")=94;
  __asm__ volatile("svc #0"::"r"(x0),"r"(x8):"memory");
  for(;;);
}
#else
#define UART ((volatile unsigned char *)0x09000000UL)
static void putc_(char c){ *UART=(unsigned char)c; }
__attribute__((noreturn)) static void tr_exit(void){
  register u64 x0 __asm__("x0")=0x84000008UL;            // PSCI SYSTEM_OFF
  __asm__ volatile("hvc #0"::"r"(x0));
  for(;;);
}
#endif

static void puts_(const char *s){ while(*s) putc_(*s++); }
static void emit(const char *name, u64 v){
  puts_("V "); puts_(name); puts_(" ");
  for(int i=60;i>=0;i-=4) putc_("0123456789abcdef"[(v>>i)&15]);
  putc_('\n');
}
