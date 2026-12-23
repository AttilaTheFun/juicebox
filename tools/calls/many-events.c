// Events that pile up while a serial queue is busy are all delivered once it is free, however many (macOS has no
// limit; ours dropped all but 64, and a dropped one's source never fired again: launchd stopped answering a user's
// session after 90 processes were killed at once). And any number of threads can wait in dispatch_sync at once.
// 300 Mach port sources, then 300 children's exits, on a queue blocked meanwhile, each twice; then 300 dispatch_syncs.
// Exits 0 if every event came.
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define N 300
static int seen, bad;
static dispatch_queue_t queue;

static void wait_for(const char* what, int want)
{
	for (int i = 0; i < 100 && __atomic_load_n(&seen, __ATOMIC_ACQUIRE) < want; i++)
		usleep(100000);
	int got = __atomic_exchange_n(&seen, 0, __ATOMIC_ACQ_REL);
	printf("%s: %d of %d\n", what, got, want);
	fflush(stdout);
	bad |= got != want;
}

static void* sync_one(void* unused)
{
	dispatch_sync(queue, ^{ __atomic_fetch_add(&seen, 1, __ATOMIC_ACQ_REL); });
	return NULL;
}

// the queue is busy until the semaphore is signalled
static dispatch_semaphore_t block(void)
{
	dispatch_semaphore_t held = dispatch_semaphore_create(0), started = dispatch_semaphore_create(0);
	dispatch_async(queue, ^{ dispatch_semaphore_signal(started); dispatch_semaphore_wait(held, DISPATCH_TIME_FOREVER); });
	dispatch_semaphore_wait(started, DISPATCH_TIME_FOREVER);
	return held;
}

int main(void)
{
	static mach_port_t ports[N];
	queue = dispatch_queue_create("many-events", DISPATCH_QUEUE_SERIAL);
	for (int i = 0; i < N; i++)
	{
		mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &ports[i]);
		mach_port_insert_right(mach_task_self(), ports[i], ports[i], MACH_MSG_TYPE_MAKE_SEND);
		dispatch_source_t s = dispatch_source_create(DISPATCH_SOURCE_TYPE_MACH_RECV, ports[i], 0, queue);
		mach_port_t port = ports[i];
		dispatch_source_set_event_handler(s, ^{
			struct { mach_msg_header_t h; char rest[256]; } m;
			if (mach_msg(&m.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(m), port, 0, 0) == 0)
				__atomic_fetch_add(&seen, 1, __ATOMIC_ACQ_REL);
		});
		dispatch_resume(s);
	}
	for (int round = 0; round < 2; round++)
	{
		dispatch_semaphore_t held = block();
		for (int i = 0; i < N; i++)
		{
			mach_msg_header_t h = { .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0), .msgh_size = sizeof(h), .msgh_remote_port = ports[i] };
			mach_msg(&h, MACH_SEND_MSG, sizeof(h), 0, 0, 0, 0);
		}
		usleep(500000);
		dispatch_semaphore_signal(held);
		wait_for("messages", N);
	}
	for (int round = 0; round < 2; round++)
	{
		static pid_t children[N];
		for (int i = 0; i < N; i++)
		{
			if ((children[i] = fork()) == 0)
			{
				pause();
				_exit(0);
			}
			dispatch_source_t s = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, children[i], DISPATCH_PROC_EXIT, queue);
			dispatch_source_set_event_handler(s, ^{
				__atomic_fetch_add(&seen, 1, __ATOMIC_ACQ_REL);
				dispatch_source_cancel(s);
			});
			dispatch_resume(s);
		}
		dispatch_semaphore_t held = block();
		for (int i = 0; i < N; i++)
			kill(children[i], SIGKILL);
		usleep(500000);
		dispatch_semaphore_signal(held);
		wait_for("exits", N);
		while (wait(NULL) > 0)
			;
	}
	dispatch_semaphore_t held = block();
	for (int i = 0; i < N; i++)
	{
		pthread_t t;
		pthread_create(&t, NULL, sync_one, NULL);
	}
	sleep(1);
	dispatch_semaphore_signal(held);
	wait_for("dispatch_syncs", N);
	return bad;
}
