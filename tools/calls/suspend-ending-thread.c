// suspend-ending-thread: thread_suspend() of a thread that is about to end must return.
//
// The kernel's side asked the thread to stop and waited until it had. When the thread ended first, nobody told the one
// that waited, which then waited for ever.
//
//   xcrun clang -O1 -o /tmp/suspend-ending-thread suspend-ending-thread.c && /tmp/suspend-ending-thread [threads, default 3000]
//
// Threads that end at once are each suspended meanwhile, a little later each time. Every call must come back, with
// success or with the thread's end as its answer, as on a Mac (macOS 27.0.1: about one in five had ended, a few of 3,000
// with MIG_SERVER_DIED, the thread's port going away during the call).
#include <mach/mach.h>
#include <mach/mig_errors.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static atomic_int done;

static void* brief(void* argument) {
	atomic_store((atomic_bool*)argument, true);
	return NULL;
}

static void* watchdog(void* unused) {
	(void)unused;
	for (int last = -1;;) {
		sleep(15);
		int now = atomic_load(&done);
		if (now == last) {
			printf("no progress for 15 s after %d threads: hung\n", now);
			fflush(stdout);
			_exit(2);
		}
		last = now;
	}
	return NULL;
}

int main(int argc, char** argv) {
	int threads = argc > 1 ? atoi(argv[1]) : 3000, suspended = 0, ended = 0, other = 0;
	pthread_t watcher;
	pthread_create(&watcher, NULL, watchdog, NULL);
	for (int i = 0; i < threads; i++) {
		static atomic_bool running;
		atomic_store(&running, false);
		pthread_t thread;
		if (pthread_create(&thread, NULL, brief, &running) != 0) {
			perror("pthread_create");
			return 1;
		}
		thread_act_t port = pthread_mach_thread_np(thread);
		mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, 1);
		while (!atomic_load(&running)) {}
		for (volatile int j = 0; j < (i % 100) * 100; j++) {}
		kern_return_t result = thread_suspend(port);
		if (result == KERN_SUCCESS) {
			suspended++;
			thread_resume(port);
		} else if (result == KERN_TERMINATED || result == MACH_SEND_INVALID_DEST || result == KERN_INVALID_ARGUMENT || result == MIG_SERVER_DIED) {
			ended++;
		} else if (other++ < 5) {
			printf("thread_suspend: %d\n", result);
		}
		pthread_join(thread, NULL);
		mach_port_deallocate(mach_task_self(), port);
		atomic_fetch_add(&done, 1);
	}
	printf("%d threads: %d suspended, %d had ended, %d other answers\n", threads, suspended, ended, other);
	return other != 0;
}
