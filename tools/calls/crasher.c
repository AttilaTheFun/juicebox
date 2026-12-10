// A program that crashes the way CI's programs do: a trap (Swift's and libdispatch's crashes, __builtin_trap), a bad
// pointer, or abort(). Its report (DiagnosticReports) should name the crash, the crashing thread and its frames.
//   xcrun clang -g -O0 -o crasher crasher.c && ./crasher trap|segv|abort
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

__attribute__((noinline)) static void crash_here(const char* how)
{
	if (!strcmp(how, "trap"))
		__builtin_trap();
	if (!strcmp(how, "segv"))
		*(volatile int*) 16 = 1;
	abort();
}

__attribute__((noinline)) static void work(const char* how)
{
	printf("crashing: %s\n", how);
	fflush(stdout);
	crash_here(how);
}

int main(int argc, char** argv)
{
	work(argc > 1 ? argv[1] : "abort");
	return 0;
}
