// Condition variables under the load a JVM puts on them, to make the psynch crash Bazel's JVM met (once in about
// seventeen builds: SIGSEGV in the emulation's ksyn_cvsignal, at 0x738: the cancellation slot of a waiter whose TSD was
// the shared zero page, tsd-table.c) happen often (it did not, and found thread-ports.c's bug instead):
// waiters with short timeouts on a few shared condition variables, signallers (one of them targeted at a thread,
// pthread_cond_signal_thread_np), SIGUSR2 sent to waiters whose handler waits on a condition variable itself (a
// wait inside a wait), threads made and ended all the time, and HotSpot's thread start: a condition variable of the
// new thread's own, malloc'd, the parent and the child waiting on it in turn, then destroyed and freed (its address
// reused by the next). It prints its counts and exits 0 after the seconds
// asked for; a crash is the failure.
// In the container (2026-12-09) a run of 120 s (which makes well over a million threads) trapped in two of two: new threads
// started without a port (libpthread's check at a thread's start), as every thread that had ended still had its port
// name (thread-ports.c). With the names given back: three of three runs of 120 s, no crash.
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
static atomic_long waits, signals, kills, made, handled, started;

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

// HotSpot's os::create_thread / os::start_thread: the parent waits until the child is initialized, the child waits
// until the parent lets it run; the condition variable is the thread's own and goes with it
struct start { pthread_mutex_t m; pthread_cond_t c; int state; };

static void* started_child(void* arg)
{
	struct start* s = arg;
	pthread_mutex_lock(&s->m);
	s->state = 1;
	pthread_cond_broadcast(&s->c);
	while (s->state == 1)
		pthread_cond_wait(&s->c, &s->m);
	pthread_mutex_unlock(&s->m);
	wait_briefly(rand() % CVS, 50000);
	return NULL;
}

static void* starting(void* arg)
{
	(void) arg;
	while (!stop) {
		struct start* s = malloc(sizeof(*s));
		pthread_mutex_init(&s->m, NULL);
		pthread_cond_init(&s->c, NULL);
		s->state = 0;
		pthread_t t;
		pthread_create(&t, NULL, started_child, s);
		pthread_mutex_lock(&s->m);
		while (s->state == 0)
			pthread_cond_wait(&s->c, &s->m);
		s->state = 2;
		pthread_cond_signal(&s->c);
		pthread_mutex_unlock(&s->m);
		pthread_join(t, NULL);
		pthread_cond_destroy(&s->c);
		pthread_mutex_destroy(&s->m);
		free(s);
		started++;
	}
	return NULL;
}

int main(int argc, char** argv)
{
	int seconds = argc > 1 ? atoi(argv[1]) : 60;
	struct sigaction sa = { 0 };
	sa.sa_handler = on_usr2;
	sigaction(SIGUSR2, &sa, NULL);

	pthread_t others[9];
	for (long i = 0; i < WAITERS; i++)
		pthread_create(&waiter[i], NULL, waiting, (void*) i);
	pthread_create(&others[0], NULL, signalling, NULL);
	pthread_create(&others[1], NULL, signalling, NULL);
	pthread_create(&others[2], NULL, interrupting, NULL);
	pthread_create(&others[3], NULL, making, NULL);
	pthread_create(&others[4], NULL, making, NULL);
	for (int i = 5; i < 9; i++)
		pthread_create(&others[i], NULL, starting, NULL);
	sleep(seconds);
	stop = 1;
	for (int i = 0; i < 9; i++)
		pthread_join(others[i], NULL);
	pthread_mutex_lock(&lock);
	for (int i = 0; i < CVS; i++)
		pthread_cond_broadcast(&cv[i]);
	pthread_mutex_unlock(&lock);
	for (int i = 0; i < WAITERS; i++)
		pthread_join(waiter[i], NULL);
	printf("%d s: %ld waits, %ld signals, %ld SIGUSR2 (%ld handled), %ld threads made, %ld started as HotSpot does: no crash\n",
		seconds, (long) waits, (long) signals, (long) kills, (long) handled, (long) made, (long) started);
	return 0;
}
