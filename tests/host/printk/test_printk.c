/* SPDX-License-Identifier: MIT */
/* Host test for kernel/core/printk.c (W06). Fake serial captures output.
 * Build and run via tests/host/run-all.sh (builds under ~/.cache/axiovarn). */
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <stddef.h>
void serial_init(void){}
static char out[512]; static int on;
void serial_putc(char c){ if(c!='\r') out[on++]=c; }
void printk(const char*,...);
static int fails;
#define T(exp, ...) do{ on=0; printk(__VA_ARGS__); out[on]=0; if(strcmp(out,exp)){printf("FAIL want [%s] got [%s]\n",exp,out);fails++;} else printf("ok   [%s]\n",out);}while(0)
int main(void){
 T("00ab", "%04x", 0xab);
 T("0000beef", "%08lx", 0xbeefUL);
 T("00000000000000ff", "%016llx", 0xffULL);
 T("   42", "%5d", 42);
 T("  -42", "%5d", -42);
 T("-0042", "%05d", -42);
 T("-2147483648", "%d", INT_MIN);
 T("-2147483648", "%5d", INT_MIN);
 T("-2147483648", "%11d", INT_MIN);
 T("-02147483648", "%012d", INT_MIN);
 T("    -2147483648", "%15d", INT_MIN);
 T("123", "%zu", (size_t)123);
 T("ffffffffffffffff", "%zx", (size_t)-1);
 T("-5", "%zd", (ptrdiff_t)-5);
 T("18446744073709551615", "%zu", (size_t)-1);
 T("42   |", "%-5d|", 42);
 T("   hi", "%5s", "hi");
 T("hi   |", "%-5s|", "hi");
 T("(null)", "%s", (char*)0);
 T("007", "%03u", 7u);
 T("12345", "%2d", 12345);
 /* unknown conversion prints literally and must not consume an argument */
 T("%q 7 9", "%q %d %d", 7, 9);
 T("%5q 1", "%5q %d", 1);
 T("%lly 3", "%lly %d", 3);
 /* '#' flag: 0x prefix for nonzero %x, no argument shifted (a literal %#x used to feed the next %s an integer) */
 T("0xff", "%#x", 255u);
 T("0", "%#x", 0u);
 T("[0xff hi]", "[%#x %s]", 255u, "hi");
 T("0xdeadbeef", "%#lx", 0xdeadbeefUL);
 T("0x00ff", "%#06x", 255u);
 T("  0xff", "%#6x", 255u);
 T("0xff  |", "%-#6x|", 255u);
 T("5", "%#u", 5u);
 T("100%", "100%%");
 T("end%", "end%");
 T("end%05", "end%05");
 T("%p=0x0000000000001234", "%%p=%p", (void*)0x1234);
 T("a=1 b=2", "a=%d b=%d", 1, 2);
 printf(fails? "FAILED %d\n":"ALL PASS\n", fails);
 return fails!=0;
}
