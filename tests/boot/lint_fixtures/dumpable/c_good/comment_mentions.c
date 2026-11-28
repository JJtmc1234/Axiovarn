/* INERT lint fixture, never built. */
#include <stdio.h>
/* never abort() or raise(SIGSEGV) */
// __builtin_trap() is not used
int main(void)
{
	puts("no abort() here, no raise(SIGSEGV)");
	return 0;
}
