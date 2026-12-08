// Condition variables under the load a JVM puts on them, to make the psynch crash Bazel's JVM met (once in about
// five builds: SIGSEGV in the emulation's ksyn_cvsignal, a queued waiter's element with no thread) happen often:
// waiters with short timeouts on a few shared condition variables, signallers (one of them targeted at a thread,
// pthread_cond_signal_thread_np), SIGUSR2 sent to waiters whose handler waits on a condition variable itself (a
// wait inside a wait), and threads made and ended all the time. It prints its counts and exits 0 after the seconds
// asked for; a crash is the failure.
//   xcrun clang -O1 -o psynch-stress psynch-stress.c && ./psynch-stress 60
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define WAITERS 8
#define CVS 3

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv[CVS] = { PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER };
static pthread_t waiter[WAITERS];
static atomic_int stop;
static atomic_long waits, signals, kills, made, handled;

static void wait_briefly(int which, long ns)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	t.tv_nsec += ns;
	if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
	pthread_mutex_lock(&lock);
	pthread_cond_timedwait(&cv[which], &lock, &t);
	pthread_mutex_unlock(&lock);
	waits++;
}

static void on_usr2(int sig)
{
	(void) sig;
	// (a wait inside the interrupted one, as a JVM's handlers can)
	static pthread_mutex_t hl = PTHREAD_MUTEX_INITIALIZER;
	static pthread_cond_t hc = PTHREAD_COND_INITIALIZER;
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	t.tv_nsec += 200000;
	if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
	pthread_mutex_lock(&hl);
	pthread_cond_timedwait(&hc, &hl, &t);
	pthread_mutex_unlock(&hl);
	handled++;
}

static void* waiting(void* arg)
{
	long i = (long) arg;
	while (!stop)
		wait_briefly((int) (i % CVS), 1000000);
	return NULL;
}

static void* signalling(void* arg)
{
	long n = 0;
	(void) arg;
	while (!stop) {
		pthread_mutex_lock(&lock);
		if (n % 7 == 0)
			pthread_cond_signal_thread_np(&cv[n % CVS], waiter[n % WAITERS]);
		else if (n % 5 == 0)
			pthread_cond_broadcast(&cv[n % CVS]);
		else
			pthread_cond_signal(&cv[n % CVS]);
		pthread_mutex_unlock(&lock);
		signals++;
		n++;
		if (n % 64 == 0)
			usleep(100);
	}
	return NULL;
}

static void* interrupting(void* arg)
{
	long n = 0;
	(void) arg;
	while (!stop) {
		pthread_kill(waiter[n++ % WAITERS], SIGUSR2);
		kills++;
		usleep(500);
	}
	return NULL;
}

static void* short_lived(void* arg)
{
	(void) arg;
	wait_briefly(rand() % CVS, 100000);
	return NULL;
}

static void* making(void* arg)
{
	(void) arg;
	while (!stop) {
		pthread_t t[4];
		for (int i = 0; i < 4; i++)
			pthread_create(&t[i], NULL, short_lived, NULL);
		for (int i = 0; i < 4; i++)
			pthread_join(t[i], NULL);
		made += 4;
	}
	return NULL;
}

int main(int argc, char** argv)
{
	int seconds = argc > 1 ? atoi(argv[1]) : 60;
	struct sigaction sa = { 0 };
	sa.sa_handler = on_usr2;
	sigaction(SIGUSR2, &sa, NULL);

	pthread_t others[5];
	for (long i = 0; i < WAITERS; i++)
		pthread_create(&waiter[i], NULL, waiting, (void*) i);
	pthread_create(&others[0], NULL, signalling, NULL);
	pthread_create(&others[1], NULL, signalling, NULL);
	pthread_create(&others[2], NULL, interrupting, NULL);
	pthread_create(&others[3], NULL, making, NULL);
	pthread_create(&others[4], NULL, making, NULL);
	sleep(seconds);
	stop = 1;
	for (int i = 0; i < 5; i++)
		pthread_join(others[i], NULL);
	pthread_mutex_lock(&lock);
	for (int i = 0; i < CVS; i++)
		pthread_cond_broadcast(&cv[i]);
	pthread_mutex_unlock(&lock);
	for (int i = 0; i < WAITERS; i++)
		pthread_join(waiter[i], NULL);
	printf("%d s: %ld waits, %ld signals, %ld SIGUSR2 (%ld handled), %ld threads made: no crash\n", seconds,
		(long) waits, (long) signals, (long) kills, (long) handled, (long) made);
	return 0;
}
