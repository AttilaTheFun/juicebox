// Many threads ending while many start: each of 8 threads makes short-lived threads four at a time, 40,000 in all,
// while a timer's signal lands every millisecond in whichever thread is running (its handler makes a call too).
// Each short thread makes a few calls and returns a number that is checked. What this is for: applehost keeps an
// entry for each thread, gives it back as the thread ends, and hands it to the next thread that starts; a thread
// that used its entry after giving it back would be using another's (the wrong thread register: a crash, or a
// wrong answer). Run direct and trapped (/private/var/db/applehost-no-direct):
// xcrun clang -O1 -o churn churn.c && ./churn     (exit status 0, "... all answers right")
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

enum { kMakers = 8, kRounds = 1250, kAtOnce = 4 };
static volatile sig_atomic_t signals;
static int wrong[kMakers];

static void on_timer(int sig)
{
	signals++;
	getppid();
}

static void* brief(void* argument)
{
	struct stat st;
	long n = (long) argument;
	int bad = stat("/usr/bin/true", &st) != 0;
	bad += stat("/usr/lib/not-there-at-all", &st) != -1 || errno != ENOENT;
	char* block = malloc(4096 + (n & 1023));
	bad += block == NULL || getpid() <= 0;
	free(block);
	return (void*) (bad ? -1 : n * 3 + 1);
}

static void* maker(void* argument)
{
	int index = (int) (long) argument, bad = 0;
	for (long round = 0; round < kRounds; round++)
	{
		pthread_t threads[kAtOnce];
		for (long i = 0; i < kAtOnce; i++)
			if (pthread_create(&threads[i], NULL, brief, (void*) (round * kAtOnce + i)) != 0)
				return (void*) 1;
		for (long i = 0; i < kAtOnce; i++)
		{
			void* out = NULL;
			bad += pthread_join(threads[i], &out) != 0 || (long) out != (round * kAtOnce + i) * 3 + 1;
		}
	}
	wrong[index] = bad;
	return NULL;
}

int main(int argc, char** argv)
{
	// (`churn quiet`: no timer, to tell what the signals have to do with a failure)
	const int quiet = argc > 1;
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_timer;
	sa.sa_flags = SA_RESTART;
	sigaction(SIGALRM, &sa, NULL);
	struct itimerval timer = { { 0, 1000 }, { 0, 1000 } };
	if (!quiet)
		setitimer(ITIMER_REAL, &timer, NULL);
	pthread_t makers[kMakers];
	for (long i = 0; i < kMakers; i++)
		if (pthread_create(&makers[i], NULL, maker, (void*) i) != 0)
			return 2;
	int bad = 0;
	for (int i = 0; i < kMakers; i++)
	{
		void* out = NULL;
		bad += pthread_join(makers[i], &out) != 0 || out != NULL;
		bad += wrong[i];
	}
	memset(&timer, 0, sizeof(timer));
	setitimer(ITIMER_REAL, &timer, NULL);
	printf("%d threads made and ended by %d threads, %d timer signals: %s\n", kMakers * kRounds * kAtOnce, kMakers, (int) signals,
		bad ? "WRONG answers" : "all answers right");
	return bad != 0;
}
