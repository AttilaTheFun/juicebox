// Many threads over a process's life, each finding its own thread-specific data. In the container the emulation finds
// a thread's TSD through a table keyed by the Linux thread (its glibc thread pointer), and gave no entry back when a
// thread ended: once a process had seen as many thread pointers as the table has entries, its new threads shared one
// zero page as their TSD (pthread_self 0) and a condition variable they waited on crashed its signaller (SIGSEGV at
// 0x738 in the emulation's shim_uthread_is_cancelled; Bazel's server, some 18 minutes into its life).
// Rounds of 200 threads alive at once (more than glibc keeps stacks for, so the next round's are mapped anew), memory
// mapped between rounds so that those stacks land elsewhere; every thread waits on a shared condition variable until
// the main thread signals it, one signal at a time, and checks that pthread_self and its own key are its own.
//   xcrun clang -O1 -o tsd-table tsd-table.c && ./tsd-table [rounds, 30] [threads at once, 200]
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1), exit status 0 (checked 2026-12-09):
//   30 rounds, 6000 threads, 0 with another's thread data: right
//   (and ./tsd-table 3 1100: 3 rounds, 3300 threads, 0 with another's thread data: right)
// In the container before the entries were given back, both died of SIGSEGV at 0x738 within seconds; now both right.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

static int kThreads = 200;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER, ready = PTHREAD_COND_INITIALIZER;
static int waiting, tickets;
static pthread_key_t key;

static void* body(void* arg)
{
	pthread_t self = pthread_self();
	pthread_setspecific(key, arg);
	pthread_mutex_lock(&lock);
	waiting++;
	pthread_cond_signal(&ready);
	while (tickets == 0)
		pthread_cond_wait(&cv, &lock);
	tickets--;
	pthread_mutex_unlock(&lock);
	int ok = pthread_equal(self, pthread_self()) && pthread_getspecific(key) == arg && self != NULL;
	return (void*) (long) ok;
}

int main(int argc, char** argv)
{
	int rounds = argc > 1 ? atoi(argv[1]) : 30;
	if (argc > 2)
		kThreads = atoi(argv[2]);
	long wrong = 0, made = 0;
	pthread_key_create(&key, NULL);
	for (int r = 0; r < rounds; r++) {
		pthread_t* t = calloc(kThreads, sizeof(*t));
		for (int i = 0; i < kThreads; i++)
			pthread_create(&t[i], NULL, body, (void*) (long) (r * kThreads + i + 1));
		pthread_mutex_lock(&lock);
		while (waiting < kThreads)
			pthread_cond_wait(&ready, &lock);
		waiting = 0;
		pthread_mutex_unlock(&lock);
		for (int i = 0; i < kThreads; i++) {
			pthread_mutex_lock(&lock);
			tickets++;
			pthread_cond_signal(&cv);
			pthread_mutex_unlock(&lock);
		}
		for (int i = 0; i < kThreads; i++) {
			void* ok = NULL;
			pthread_join(t[i], &ok);
			wrong += !ok;
		}
		free(t);
		made += kThreads;
		// (kept: the next round's thread stacks go elsewhere)
		mmap(NULL, (size_t) (1 + r % 7) << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	}
	int right = wrong == 0;
	printf("%d rounds, %ld threads, %ld with another's thread data: %s\n", rounds, made, wrong, right ? "right" : "WRONG");
	return !right;
}
