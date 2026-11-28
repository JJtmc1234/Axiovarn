/* INERT lint fixture, never built. */
#include <stdlib.h>
#include <stdio.h>
int main(void)
{
	/* axv-lint: allow sacrificial child, run under a dumpable-off launcher */
	abort();
}
