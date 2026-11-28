// SPDX-License-Identifier: MIT
// tests/translation/aarch64/int01.c: tiny freestanding AArch64 integer test for the
// translator test plan (docs/research/translation-test-plan.md). Runs on qemu-system-aarch64
// -M virt (no kernel needed). Prints "TR int01 PASS" or "TR int01 FAIL <n>" on the PL011.
typedef unsigned long u64; typedef unsigned int u32; typedef long s64;
#define UART ((volatile unsigned char *)0x09000000UL)
static void puts_(const char *s){ while(*s) *UART=*s++; }
static void putn(u64 v){ char b[21]; int i=20; b[i]=0; do{ b[--i]='0'+v%10; v/=10; }while(v); puts_(b+i); }
static volatile u64 sink;                      // volatile so the compiler cannot fold the checks
static u64 mulhi(u64 a,u64 b){ return (u64)(((unsigned __int128)a*b)>>64); }
int main(void){
  int fail=0;
  volatile u64 a=0xFFFFFFFFFFFFFFFFUL, b=2, z=0;
  if (a+b != 1) fail=1;                                  // wraparound add
  if ((u32)(a>>3) != 0xFFFFFFFFu) fail=2;                // logical shift
  if (((s64)a>>7) != -1) fail=3;                         // arithmetic shift
  if (mulhi(a,a) != 0xFFFFFFFFFFFFFFFEUL) fail=4;        // 128-bit product high half
  volatile s64 n=-7, d=2;
  if (n/d != -3 || n%d != -1) fail=5;                    // signed div truncates toward zero
  if (z+0x8000000000000000UL != (1UL<<63)) fail=6;
  if (__builtin_clzl(1UL<<20) != 43 || __builtin_popcountl(0xF0F0UL) != 8) fail=7;
  sink=fail;
  puts_("TR int01 "); if(!fail) puts_("PASS\n"); else { puts_("FAIL "); putn(fail); puts_("\n"); }
  register u64 x0 __asm__("x0")=0x84000008UL;            // PSCI SYSTEM_OFF
  __asm__ volatile("hvc #0"::"r"(x0));
  for(;;);
}
