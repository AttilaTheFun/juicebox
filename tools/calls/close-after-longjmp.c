// A read left by a siglongjmp() out of a signal's handler is over: closing its descriptor, from this thread or another,
// must take no time, and the thread must be able to read again.
//   xcrun clang -o close-after-longjmp close-after-longjmp.c && ./close-after-longjmp
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static sigjmp_buf out;
static int ends[2];

static void leaves(int signal)
{
	siglongjmp(out, 1);
}

static void *closes(void *unused)
{
	close(ends[0]);
	return 0;
}

int main(void)
{
	double worst = 0;
	int wrong = 0;
	signal(SIGALRM, leaves);
	for (int i = 0; i < 10; i++) {
		char byte = 0;
		pipe(ends);
		if (sigsetjmp(out, 1) == 0) {
			ualarm(20000, 0);
			read(ends[0], &byte, 1);
			wrong++; // (nothing was written)
		}
		unsigned long long begun = clock_gettime_nsec_np(CLOCK_MONOTONIC);
		pthread_t thread;
		pthread_create(&thread, 0, closes, 0);
		pthread_join(thread, 0);
		double took = (clock_gettime_nsec_np(CLOCK_MONOTONIC) - begun) / 1e6;
		worst = took > worst ? took : worst;
		close(ends[1]);
		pipe(ends);
		write(ends[1], "x", 1);
		wrong += read(ends[0], &byte, 1) != 1 || byte != 'x';
		close(ends[0]);
		close(ends[1]);
	}
	printf("the slowest close: %.1f ms; %d wrong\n", worst, wrong);
	return wrong != 0 || worst > 200;
}
