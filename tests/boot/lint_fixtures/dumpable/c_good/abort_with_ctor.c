/* INERT lint fixture, never built. */
#include <stdlib.h>
#include <stdio.h>
#include <sys/prctl.h>
static void __attribute__((constructor)) no_core(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }
int main(void)
{
	abort();
}
