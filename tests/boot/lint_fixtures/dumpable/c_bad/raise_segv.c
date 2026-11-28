/* INERT lint fixture, never built. */
#include <signal.h>
#include <stdio.h>
int main(void)
{
	raise(SIGSEGV);
	return 0;
}
