// A program for lldb to launch (a breakpoint at work) and to attach to (it sleeps in work for a while): lldb-check.sh.
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

__attribute__((noinline)) int work(int n)
{
	int sum = 0;
	for (int i = 0; i < n; i++) {
		sum += i;
		usleep(100000);
	}
	return sum;
}

int main(int argc, char** argv)
{
	int n = argc > 1 ? atoi(argv[1]) : 3;
	printf("pid %d\n", getpid());
	fflush(stdout);
	printf("sum %d\n", work(n));
	return 0;
}
