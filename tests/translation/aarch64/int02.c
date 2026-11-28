// SPDX-License-Identifier: MIT
// tests/translation/aarch64/int02.c: AArch64 integer corner cases for the translator test plan
// (docs/research/translation-test-plan.md section 7, item 1). Operands are loaded from volatile
// variables so clang cannot constant-fold the cases; the interesting operations are written as
// inline asm so the exact instruction is exercised (C would be undefined for several of them).
// Expected values are in int02.expect, from hand computation and the Arm ARM semantics (recalled,
// not re-read this session, see int02.expect header). This tests QEMU's TCG and our harness,
// not any Axiovarn translator.
#include "tr.h"

#define P(n,v) emit(n,(u64)(v))
// two-operand register instructions, x and w forms
#define BIN(fn, ins) static inline u64 fn(u64 a,u64 b){ u64 r; __asm__ volatile(ins:"=r"(r):"r"(a),"r"(b)); return r; }
BIN(lslv,  "lsl %0,%1,%2")
BIN(lsrv,  "lsr %0,%1,%2")
BIN(asrv,  "asr %0,%1,%2")
BIN(rorv,  "ror %0,%1,%2")
BIN(lslw,  "lsl %w0,%w1,%w2")
BIN(lsrw,  "lsr %w0,%w1,%w2")
BIN(asrw,  "asr %w0,%w1,%w2")
BIN(rorw,  "ror %w0,%w1,%w2")
BIN(udivx, "udiv %0,%1,%2")
BIN(sdivx, "sdiv %0,%1,%2")
BIN(udivw, "udiv %w0,%w1,%w2")
BIN(sdivw, "sdiv %w0,%w1,%w2")
BIN(mulx,  "mul %0,%1,%2")
BIN(umulh, "umulh %0,%1,%2")
BIN(smulh, "smulh %0,%1,%2")
BIN(umull, "umull %0,%w1,%w2")
BIN(smull, "smull %0,%w1,%w2")
BIN(addw,  "add %w0,%w1,%w2")
static inline u64 madd_(u64 a,u64 b,u64 c){ u64 r; __asm__ volatile("madd %0,%1,%2,%3":"=r"(r):"r"(a),"r"(b),"r"(c)); return r; }
static inline u64 msub_(u64 a,u64 b,u64 c){ u64 r; __asm__ volatile("msub %0,%1,%2,%3":"=r"(r):"r"(a),"r"(b),"r"(c)); return r; }
// flags: run the instruction, read NZCV, return bits 31:28 as a 4 bit number (N=8 Z=4 C=2 V=1)
#define FL(fn, ins) static inline u64 fn(u64 a,u64 b){ u64 f; __asm__ volatile(ins "\n mrs %0,nzcv":"=r"(f):"r"(a),"r"(b):"cc"); return f>>28; }
FL(fl_adds,  "adds xzr,%1,%2")
FL(fl_subs,  "subs xzr,%1,%2")
FL(fl_addsw, "adds wzr,%w1,%w2")
FL(fl_ands,  "ands xzr,%1,%2")
static inline u64 rotl64(u64 x,unsigned n){ return (x<<n)|(x>>(64-n)); }   // 0 < n < 64

int main(void){
  volatile u64 one=1, max=~0UL, smin=0x8000000000000000UL, smax=0x7FFFFFFFFFFFFFFFUL, pat=0x1234567890ABCDEFUL;
  volatile u64 zero=0, sevn=7, m7=(u64)-7L, two=2, m2=(u64)-2L, m1=(u64)-1L;

  // shifts and rotates, register amounts are taken modulo the operand width
  P("lsl_1_63",   lslv(one,63));
  P("lsl_1_64",   lslv(one,64));
  P("lsl_1_65",   lslv(one,65));
  P("lsr_msb_63", lsrv(smin,63));
  P("asr_msb_63", asrv(smin,63));
  P("asr_max_62", asrv(smax,62));
  P("ror_1_1",    rorv(one,1));
  P("ror_pat_16", rorv(pat,16));
  P("ror_pat_64", rorv(pat,64));
  { volatile u32 w=0x80000001u, nine=9, thirty2=32, one32=1, thirty1=31; (void)nine;
    P("lslw_80000001_1",  lslw(w,one32));
    P("lslw_80000001_32", lslw(w,thirty2));
    P("rorw_80000001_1",  rorw(w,one32));
    P("asrw_80000000_31", asrw(0x80000000u,thirty1));
    P("lsrw_ffffffff_4",  lsrw(0xFFFFFFFFu,4)); }
  { volatile unsigned n=8; P("crot_l_8", rotl64(0x0123456789ABCDEFUL,n)); }

  // multiply
  { volatile u64 ffff=0xFFFFFFFFUL; P("mul_lo_ffffffff_sq", mulx(ffff,ffff)); }
  P("umulh_max_max",   umulh(max,max));
  P("smulh_min_min",   smulh(smin,smin));
  P("smulh_min_2",     smulh(smin,two));
  P("smulh_m1_m1",     smulh(m1,m1));
  { volatile u32 a=0xFFFFFFFFu, b=0x80000000u;
    P("umull_max32_sq", umull(a,a));
    P("smull_min32_sq", smull(b,b)); }
  P("mul_wrap_smax_2", mulx(smax,two));
  { volatile u64 three=3,four=4,five=5,twenty=20;
    P("madd_3_4_5",  madd_(three,four,five));
    P("msub_20_3_4", msub_(three,four,twenty)); }

  // divide: AArch64 never traps; divide by zero gives 0, INT_MIN/-1 gives INT_MIN
  { volatile u64 h=100;
    P("udiv_100_7",       udivx(h,sevn));
    P("sdiv_m7_2",        sdivx(m7,two));
    P("sdiv_m7_m2",       sdivx(m7,m2));
    P("sdiv_7_m2",        sdivx(sevn,m2));
    P("udiv_by_zero",     udivx(h,zero));
    P("sdiv_7_by_zero",   sdivx(sevn,zero));
    P("sdiv_m7_by_zero",  sdivx(m7,zero));
    P("sdiv_min_m1",      sdivx(smin,m1));
    P("sdivw_min_m1",     sdivw(0x80000000u,0xFFFFFFFFu));
    P("udivw_by_zero",    udivw(h,zero));
    P("udiv_max_1",       udivx(max,one));
    P("udiv_1_max",       udivx(one,max));
    { volatile u64 seventeen=17; u64 q=udivx(seventeen,zero);
      P("rem_17_by_zero", msub_(q,zero,seventeen)); }       // n - (n/0)*0 = n
    { volatile s64 n=-7, d=2; P("crem_m7_2", (u64)(n%d)); } // C: truncation toward zero, rem -1
  }

  // sign and zero extension
  { volatile u64 v=0x80;     P("sxtb_80",    ({u64 r; __asm__("sxtb %0,%w1":"=r"(r):"r"(v)); r;})); }
  { volatile u64 v=0x8000;   P("sxth_8000",  ({u64 r; __asm__("sxth %0,%w1":"=r"(r):"r"(v)); r;})); }
  { volatile u64 v=0x80000000UL; P("sxtw_80000000", ({u64 r; __asm__("sxtw %0,%w1":"=r"(r):"r"(v)); r;})); }
  { volatile u64 v=0x1FF;    P("uxtb_1ff",   ({u64 r; __asm__("uxtb %w0,%w1":"=r"(r):"r"(v)); r;})); }
  { volatile u64 v=0x1FFFF;  P("uxth_1ffff", ({u64 r; __asm__("uxth %w0,%w1":"=r"(r):"r"(v)); r;})); }
  P("movw_zext_max", ({u64 r; __asm__("mov %w0,%w1":"=r"(r):"r"(max)); r;}));
  P("addw_wrap_max32_1", addw(0xFFFFFFFFu,1));
  { volatile s8 sc=-1; volatile u8 uc=0xFF;
    P("ldrsb_m1", (s64)sc);
    P("ldrb_ff",  (u64)uc); }

  // carry, overflow, zero, negative via adds/subs/ands (NZCV: N=8 Z=4 C=2 V=1)
  P("adds_max_1",      fl_adds(max,1));
  P("adds_smax_1",     fl_adds(smax,1));
  P("adds_smin_smin",  fl_adds(smin,smin));
  P("subs_0_1",        fl_subs(0,1));
  P("subs_5_5",        fl_subs(5,5));
  P("subs_smin_1",     fl_subs(smin,1));
  P("subs_1_2",        fl_subs(1,2));
  P("subs_2_1",        fl_subs(2,1));
  P("addsw_umax32_1",  fl_addsw(0xFFFFFFFFu,1));
  P("addsw_smax32_1",  fl_addsw(0x7FFFFFFFu,1));
  P("ands_f0_0f",      fl_ands(0xF0,0x0F));
  P("ands_msb_msb",    fl_ands(smin,smin));
  { u64 lo,hi; volatile u64 alo=~0UL, ahi=0, blo=1, bhi=0;
    __asm__ volatile("adds %0,%2,%3\n adc %1,%4,%5":"=&r"(lo),"=r"(hi):"r"(alo),"r"(blo),"r"(ahi),"r"(bhi):"cc");
    P("adc128_lo", lo); P("adc128_hi", hi); }

  // bit-field and bit manipulation
  { volatile u64 s=0x123456789ABCDEF0UL, f=~0UL, z=0, b=0xFF, c=0x80;
    P("ubfx_8_12",   ({u64 r; __asm__("ubfx %0,%1,#8,#12":"=r"(r):"r"(s)); r;}));
    P("sbfx_4_8",    ({u64 r; __asm__("sbfx %0,%1,#4,#8":"=r"(r):"r"(s)); r;}));
    P("bfi_16_16",   ({u64 r=f; __asm__("bfi %0,%1,#16,#16":"+r"(r):"r"(z)); r;}));
    P("bfxil_4_8",   ({u64 r=f; __asm__("bfxil %0,%1,#4,#8":"+r"(r):"r"(s)); r;}));
    P("ubfiz_4_8",   ({u64 r; __asm__("ubfiz %0,%1,#4,#8":"=r"(r):"r"(b)); r;}));
    P("sbfiz_4_8",   ({u64 r; __asm__("sbfiz %0,%1,#4,#8":"=r"(r):"r"(c)); r;}));
    { volatile u64 hi=0x1122334455667788UL, lo=0x99AABBCCDDEEFF00UL;
      P("extr_8", ({u64 r; __asm__("extr %0,%1,%2,#8":"=r"(r):"r"(hi),"r"(lo)); r;})); }
    P("rbit_1",      ({u64 r; __asm__("rbit %0,%1":"=r"(r):"r"(one)); r;}));
    { volatile u64 v=0x0102030405060708UL; P("rev_64", ({u64 r; __asm__("rev %0,%1":"=r"(r):"r"(v)); r;})); }
    P("clz_0",       ({u64 r; __asm__("clz %0,%1":"=r"(r):"r"(zero)); r;}));
    P("clzw_0",      ({u64 r; __asm__("clz %w0,%w1":"=r"(r):"r"(zero)); r;}));
    { volatile u64 v=1UL<<20; P("clz_1_shl_20", ({u64 r; __asm__("clz %0,%1":"=r"(r):"r"(v)); r;})); }
    { volatile u64 v=0xF0F0; P("popcount_f0f0", (u64)__builtin_popcountl(v)); }
  }
  puts_("END int02\n");
  tr_exit();
}
