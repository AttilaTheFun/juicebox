// dispatch_sync and dispatch_async on serial queues that share a workloop (logd's own arrangement: a queue that targets
// a dispatch workloop), from many threads: never two blocks at once, every one runs, and none waits for ever. The kernel
// hands the workloop from thread to thread here (kevent_id's NOTE_WL_SYNC_WAIT and NOTE_WL_SYNC_WAKE): a wait that
// returns with nothing handed over lets two threads in, each of which then unlocks (juicebox S36: logd stood still, and
// with it everything that logs).
//   clang -O2 -o workloop-sync workloop-sync.c && ./workloop-sync [seconds] [threads] [calls]
// The calls: any of a (async), b (barrier async), w (async and wait), s (sync); a letter given twice is made twice as
// often. By default all but w, which together with a stands still on a Mac too (macOS 27.0.1, 4 of 4 runs of 6 s).
// Prints "ok" and exits 0; says what went wrong, and exits 1, otherwise.
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { GROUPS = 4, QUEUES = 3 };
static struct group { dispatch_workloop_t loop; dispatch_queue_t queue[QUEUES]; atomic_int inside; } groups[GROUPS];
static atomic_long asked, ran;
static atomic_bool stop;
static const char* calls = "aabssss";
static int kinds;

static void spin(unsigned n) { for (volatile unsigned i = 0; i < n; i++) ; }

static void body(void* context)
{
	struct group* g = context;
	if (atomic_fetch_add(&g->inside, 1) != 0)
	{
		printf("two blocks at once on workloop %ld, after %ld blocks\n", (long) (g - groups), atomic_load(&ran));
		fflush(stdout);
		_exit(1);
	}
	long n = atomic_fetch_add(&ran, 1);
	spin((n * 2654435761u >> 20) % 400);
	if (n % 256 == 0)
		usleep(50); // (long enough for others to come and wait)
	atomic_fetch_sub(&g->inside, 1);
}

static void* work(void* seed_)
{
	unsigned short seed[3] = { (unsigned short) (long) seed_, 7, 9 };
	while (!atomic_load(&stop))
	{
		struct group* g = &groups[nrand48(seed) % GROUPS];
		dispatch_queue_t q = g->queue[nrand48(seed) % QUEUES];
		atomic_fetch_add(&asked, 1);
		switch (calls[nrand48(seed) % kinds])
		{
		case 'a': dispatch_async_f(q, g, body); break;
		case 'b': dispatch_barrier_async_f(q, g, body); break;
		case 'w': dispatch_async_and_wait_f(q, g, body); break;
		default: dispatch_sync_f(q, g, body); break;
		}
		if (nrand48(seed) % 64 == 0)
			usleep(100);
		else
			spin(nrand48(seed) % 300);
	}
	return NULL;
}

int main(int argc, char** argv)
{
	int seconds = argc > 1 ? atoi(argv[1]) : 10, count = argc > 2 ? atoi(argv[2]) : 16;
	if (argc > 3 && argv[3][0])
		calls = argv[3];
	kinds = (int) strlen(calls);
	for (int i = 0; i < GROUPS; i++)
	{
		groups[i].loop = dispatch_workloop_create("workloop-sync.loop");
		for (int k = 0; k < QUEUES; k++)
			groups[i].queue[k] = dispatch_queue_create_with_target("workloop-sync.queue", DISPATCH_QUEUE_SERIAL, groups[i].loop);
	}
	pthread_t thread;
	for (long i = 0; i < count; i++)
		pthread_create(&thread, NULL, work, (void*) (i + 1));

	// (no progress for 10 s is a hang)
	long before = -1;
	for (int s = 0, still = 0;; s++)
	{
		sleep(1);
		if (s == seconds)
			atomic_store(&stop, true);
		long now = atomic_load(&ran);
		if (s >= seconds + 1 && now == atomic_load(&asked))
			break;
		still = now == before ? still + 1 : 0;
		before = now;
		if (still == 10)
		{
			printf("stands still: %ld of %ld blocks ran\n", now, atomic_load(&asked));
			return 1;
		}
	}
	printf("ok: %ld blocks\n", atomic_load(&ran));
	return 0;
}
