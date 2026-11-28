// SPDX-License-Identifier: MIT
// tests/translation/aarch64/fp01.c: scalar double and float corner cases (add, mul, div, sqrt,
// convert, compare, rounding, fused multiply-add, NaN and infinity) for the translator test plan
// (docs/research/translation-test-plan.md section 7, item 1). Operands come from volatile
// variables holding raw IEEE bit patterns so clang cannot constant-fold; the operation is
// inline asm or plain C on those values. Values are printed as raw bits.
// Expected values are in fp01.expect (see its header for sources). This tests QEMU's TCG and our
// harness, not any Axiovarn translator. Built WITHOUT -mgeneral-regs-only; start.S enables FP.
#include "tr.h"

#define P(n,v) emit(n,(u64)(v))
typedef union { double d; u64 u; } D;
typedef union { float f; u32 u; } F;

#define DOP(fn, ins) static inline u64 fn(u64 a,u64 b){ D x,y,r; x.u=a; y.u=b; \
  __asm__ volatile(ins:"=w"(r.d):"w"(x.d),"w"(y.d)); return r.u; }
DOP(dadd,  "fadd %d0,%d1,%d2")
DOP(dsub,  "fsub %d0,%d1,%d2")
DOP(dmul,  "fmul %d0,%d1,%d2")
DOP(ddiv,  "fdiv %d0,%d1,%d2")
DOP(dmax,  "fmax %d0,%d1,%d2")
DOP(dmaxnm,"fmaxnm %d0,%d1,%d2")
DOP(dmin,  "fmin %d0,%d1,%d2")
#define FOP(fn, ins) static inline u64 fn(u32 a,u32 b){ F x,y,r; x.u=a; y.u=b; \
  __asm__ volatile(ins:"=w"(r.f):"w"(x.f),"w"(y.f)); return r.u; }
FOP(fadds_, "fadd %s0,%s1,%s2")
FOP(fmuls_, "fmul %s0,%s1,%s2")
FOP(fdivs_, "fdiv %s0,%s1,%s2")
FOP(fsubs_, "fsub %s0,%s1,%s2")
#define DUN(fn, ins) static inline u64 fn(u64 a){ D x,r; x.u=a; __asm__ volatile(ins:"=w"(r.d):"w"(x.d)); return r.u; }
DUN(dsqrt,  "fsqrt %d0,%d1")
DUN(dintz,  "frintz %d0,%d1")
DUN(dintn,  "frintn %d0,%d1")
DUN(dinta,  "frinta %d0,%d1")
DUN(dintm,  "frintm %d0,%d1")
DUN(dintp,  "frintp %d0,%d1")
static inline u64 ssqrt(u32 a){ F x,r; x.u=a; __asm__ volatile("fsqrt %s0,%s1":"=w"(r.f):"w"(x.f)); return r.u; }
static inline u64 dfma(u64 a,u64 b,u64 c){ D x,y,z,r; x.u=a; y.u=b; z.u=c;
  __asm__ volatile("fmadd %d0,%d1,%d2,%d3":"=w"(r.d):"w"(x.d),"w"(y.d),"w"(z.d)); return r.u; }
static inline u64 dmuladd(u64 a,u64 b,u64 c){ D x,y,z,r; x.u=a; y.u=b; z.u=c;   // separate rounding
  __asm__ volatile("fmul %d0,%d1,%d2\n fadd %d0,%d0,%d3":"=&w"(r.d):"w"(x.d),"w"(y.d),"w"(z.d)); return r.u; }
// conversions
static inline u64 f2d(u32 a){ F x; D r; x.u=a; __asm__ volatile("fcvt %d0,%s1":"=w"(r.d):"w"(x.f)); return r.u; }
static inline u64 d2f(u64 a){ D x; F r; x.u=a; __asm__ volatile("fcvt %s0,%d1":"=w"(r.f):"w"(x.d)); return r.u; }
static inline u64 d2s(u64 a){ D x; u64 r; x.u=a; __asm__ volatile("fcvtzs %0,%d1":"=r"(r):"w"(x.d)); return r; }
static inline u64 d2u(u64 a){ D x; u64 r; x.u=a; __asm__ volatile("fcvtzu %0,%d1":"=r"(r):"w"(x.d)); return r; }
static inline u64 d2sw(u64 a){ D x; u64 r; x.u=a; __asm__ volatile("fcvtzs %w0,%d1":"=r"(r):"w"(x.d)); return r; }
static inline u64 s2d(u64 a){ D r; __asm__ volatile("scvtf %d0,%1":"=w"(r.d):"r"(a)); return r.u; }
static inline u64 u2d(u64 a){ D r; __asm__ volatile("ucvtf %d0,%1":"=w"(r.d):"r"(a)); return r.u; }
// compare: NZCV bits 31:28 after fcmp (LT=8, EQ=6, GT=2, unordered=3)
static inline u64 dcmp(u64 a,u64 b){ D x,y; u64 f; x.u=a; y.u=b;
  __asm__ volatile("fcmp %d1,%d2\n mrs %0,nzcv":"=r"(f):"w"(x.d),"w"(y.d):"cc"); return f>>28; }
static inline u64 scmp(u32 a,u32 b){ F x,y; u64 f; x.u=a; y.u=b;
  __asm__ volatile("fcmp %s1,%s2\n mrs %0,nzcv":"=r"(f):"w"(x.f),"w"(y.f):"cc"); return f>>28; }

int main(void){
  volatile u64 d1=0x3FF0000000000000UL, d2=0x4000000000000000UL, d3=0x4008000000000000UL, d1p5=0x3FF8000000000000UL,
    d0p1=0x3FB999999999999AUL, d0p2=0x3FC999999999999AUL, d2p5=0x4004000000000000UL, d3p5=0x400C000000000000UL,
    dm1p5=0xBFF8000000000000UL, dm1=0xBFF0000000000000UL, d0=0, dm0=0x8000000000000000UL, d4=0x4010000000000000UL,
    dinf=0x7FF0000000000000UL, dminf=0xFFF0000000000000UL, dqnan=0x7FF8000000000000UL,
    dqnan1=0x7FF8000000000001UL, dsnan1=0x7FF0000000000001UL, dqnan5=0x7FF8000000000005UL, dsnan5=0x7FF0000000000005UL, dmax_=0x7FEFFFFFFFFFFFFFUL, dminnorm=0x0010000000000000UL;
  volatile u32 s1=0x3F800000u, s0p1=0x3DCCCCCDu, s0p2=0x3E4CCCCDu, s2=0x40000000u, s3=0x40400000u, s0=0,
    sinf=0x7F800000u, sqnan=0x7FC00000u;

  // double arithmetic
  P("d_add_1_2",          dadd(d1,d2));
  P("d_add_0p1_0p2",      dadd(d0p1,d0p2));
  P("d_sub_1_2",          dsub(d1,d2));
  P("d_mul_1p5_2",        dmul(d1p5,d2));
  P("d_mul_0p1_3",        dmul(d0p1,d3));
  P("d_div_1_3",          ddiv(d1,d3));
  P("d_div_1_0",          ddiv(d1,d0));
  P("d_div_m1_0",         ddiv(dm1,d0));
  P("d_div_0_0",          ddiv(d0,d0));
  P("d_sub_inf_inf",      dsub(dinf,dinf));
  P("d_add_inf_minf",     dadd(dinf,dminf));
  P("d_mul_0_inf",        dmul(d0,dinf));
  P("d_add_qnan1_1",      dadd(dqnan1,d1));
  P("d_add_snan1_1",      dadd(dsnan1,d1));
  P("d_add_m0_p0",        dadd(dm0,d0));
  P("d_add_m0_m0",        dadd(dm0,dm0));
  P("d_mul_max_2",        dmul(dmax_,d2));
  P("d_div_minnorm_2",    ddiv(dminnorm,d2));
  P("d_sqrt_2",           dsqrt(d2));
  P("d_sqrt_4",           dsqrt(d4));
  P("d_sqrt_m0",          dsqrt(dm0));
  P("d_sqrt_m1",          dsqrt(dm1));
  P("d_sqrt_inf",         dsqrt(dinf));
  P("d_fma_exact",        dfma(0x3FF0000000000001UL,0x3FEFFFFFFFFFFFFFUL,dm1));
  P("d_mul_add_rounded",  dmuladd(0x3FF0000000000001UL,0x3FEFFFFFFFFFFFFFUL,dm1));
  P("d_fmax_qnan_1",      dmax(dqnan,d1));
  P("d_fmax_qnan5_1",     dmax(dqnan5,d1));
  P("d_fmax_snan5_1",     dmax(dsnan5,d1));
  P("d_fmaxnm_qnan_1",    dmaxnm(dqnan,d1));
  P("d_fmax_m0_p0",       dmax(dm0,d0));
  P("d_fmin_m0_p0",       dmin(dm0,d0));
  // float arithmetic
  P("s_add_0p1_0p2",      fadds_(s0p1,s0p2));
  P("s_mul_2_3",          fmuls_(s2,s3));
  P("s_div_1_3",          fdivs_(s1,s3));
  P("s_div_1_0",          fdivs_(s1,s0));
  P("s_sub_inf_inf",      fsubs_(sinf,sinf));
  P("s_sqrt_2",           ssqrt(s2));
  // rounding to integral
  P("d_frintz_2p5",       dintz(d2p5));
  P("d_frintn_2p5",       dintn(d2p5));
  P("d_frintn_3p5",       dintn(d3p5));
  P("d_frinta_2p5",       dinta(d2p5));
  P("d_frintm_m1p5",      dintm(dm1p5));
  P("d_frintp_m1p5",      dintp(dm1p5));
  // conversions
  P("cvt_s2d_0p1",        f2d(s0p1));
  P("cvt_d2s_0p1",        d2f(d0p1));
  P("cvt_d2s_1e300",      d2f(0x7E37E43C8800759CUL));
  P("cvt_d2s_qnan1",      d2f(dqnan1));
  P("cvt_i2d_m1",         s2d((u64)-1L));
  P("cvt_i2d_min",        s2d(0x8000000000000000UL));
  P("cvt_u2d_max",        u2d(~0UL));
  { volatile u64 d3p99=0x400FEB851EB851ECUL, dm3p99=0xC00FEB851EB851ECUL, d1e30=0x46293E5939A08CEAUL, dm1e30=0xC6293E5939A08CEAUL,
      d3e9=0x41E65A0BC0000000UL;
    P("fcvtzs_3p99",      d2s(d3p99));
    P("fcvtzs_m3p99",     d2s(dm3p99));
    P("fcvtzs_nan",       d2s(dqnan));
    P("fcvtzs_inf",       d2s(dinf));
    P("fcvtzs_minf",      d2s(dminf));
    P("fcvtzs_1e30",      d2s(d1e30));
    P("fcvtzs_m1e30",     d2s(dm1e30));
    P("fcvtzu_m1p5",      d2u(dm1p5));
    P("fcvtzu_inf",       d2u(dinf));
    P("fcvtzs_w_3e9",     d2sw(d3e9)); }
  // compare: NZCV nibble
  P("cmp_1_2",            dcmp(d1,d2));
  P("cmp_2_2",            dcmp(d2,d2));
  P("cmp_3_2",            dcmp(d3,d2));
  P("cmp_nan_1",          dcmp(dqnan,d1));
  P("cmp_inf_inf",        dcmp(dinf,dinf));
  P("cmp_m0_p0",          dcmp(dm0,d0));
  P("cmp_inf_1",          dcmp(dinf,d1));
  P("cmp_minf_1",         dcmp(dminf,d1));
  P("scmp_1_2",           scmp(s1,s2));
  P("scmp_nan_1",         scmp(sqnan,s1));
  P("scmp_inf_inf",       scmp(sinf,sinf));
  { D n,o; n.u=dqnan; o.u=d1;                  // C semantics on NaN: all ordered compares false
    volatile double a=n.d, b=o.d;
    P("c_nan_eq_nan",     a==a);
    P("c_nan_ne_nan",     a!=a);
    P("c_nan_lt_1",       a<b);
    P("c_nan_ge_1",       a>=b);
    P("c_1_lt_nan",       b<a); }
  puts_("END fp01\n");
  tr_exit();
}
