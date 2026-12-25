// signalled-while-suspending: a signal with a handler, arriving in a thread that waits for another one to be suspended,
// must not hurt anything.
//
// darlingserver kept one queue link per thread for all of its waits on locks and conditions. thread_suspend() waits for
// its target to stop; a signal handled meanwhile took a lock of its own, which wiped the link's mark of being queued.
// The wait, gone on with, then queued the link a second time, and the next wakeup ended the server ("Bad tailq elm")
// and with it every process.
//
//   xcrun clang -O1 -o /tmp/signalled-while-suspending signalled-while-suspending.c && /tmp/signalled-while-suspending [seconds, default 10]
//
// Pairs of threads: one suspends and resumes the other again and again, a third sends the first SIGURG as fast as it
// can. Every call must succeed (as on a Mac).
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { pairs = 4 };
static atomic_bool stop, targets_stop;
static atomic_long suspensions, signals, handled, failures, spun;

static void handler(int signal) {
	(void)signal;
	atomic_fetch_add(&handled, 1);
}

// The suspended one: some work and some calls.
static void* target(void* unused) {
	(void)unused;
	while (!atomic_load(&targets_stop)) {
		for (int i = 0; i < 2000; i++) atomic_fetch_add_explicit(&spun, 1, memory_order_relaxed);
		mach_port_t port = MACH_PORT_NULL;
		if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS)
			mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1);
	}
	return NULL;
}

static void* suspender(void* argument) {
	thread_act_t thread = pthread_mach_thread_np(*(pthread_t*)argument);
	while (!atomic_load(&stop)) {
		kern_return_t a = thread_suspend(thread), b = a == KERN_SUCCESS ? thread_resume(thread) : KERN_SUCCESS;
		if (a != KERN_SUCCESS || b != KERN_SUCCESS) {
			if (atomic_fetch_add(&failures, 1) < 5) printf("suspend %d, resume %d\n", a, b);
		}
		atomic_fetch_add(&suspensions, 1);
	}
	return NULL;
}

static void* sender(void* argument) {
	while (!atomic_load(&stop)) {
		pthread_kill(*(pthread_t*)argument, SIGURG);
		atomic_fetch_add(&signals, 1);
		usleep(50);
	}
	return NULL;
}

static pthread_t targets[pairs], suspenders[pairs], senders[pairs];
static atomic_int stage[pairs]; // what a pair is at the end waited for in: 1 the sender, 2 the suspender, 3 the target

// Ends a run that doesn't end, and says what of it is left.
static void* watchdog(void* unused) {
	(void)unused;
	while (!atomic_load(&stop)) usleep(100000);
	sleep(20);
	for (int i = 0; i < pairs; i++) {
		struct thread_basic_info info;
		mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
		memset(&info, 0, sizeof info);
		kern_return_t result = atomic_load(&stage[i]) == 4 ? -1 : thread_info(pthread_mach_thread_np(targets[i]), THREAD_BASIC_INFO, (thread_info_t)&info, &count);
		printf("pair %d: at %d, its target suspended %d times (%d)\n", i, atomic_load(&stage[i]), info.suspend_count, result);
	}
	printf("not ended 20 s after its end: hung\n");
	fflush(stdout);
	_exit(2);
}

int main(int argc, char** argv) {
	int seconds = argc > 1 ? atoi(argv[1]) : 10;
	struct sigaction action;
	memset(&action, 0, sizeof action);
	action.sa_handler = handler;
	action.sa_flags = SA_RESTART;
	sigaction(SIGURG, &action, NULL);
	for (int i = 0; i < pairs; i++) {
		pthread_create(&targets[i], NULL, target, NULL);
		pthread_create(&suspenders[i], NULL, suspender, &targets[i]);
		pthread_create(&senders[i], NULL, sender, &suspenders[i]);
	}
	pthread_t watcher;
	pthread_create(&watcher, NULL, watchdog, NULL);
	sleep(seconds);
	atomic_store(&stop, true);
	for (int i = 0; i < pairs; i++) {
		atomic_store(&stage[i], 1);
		pthread_join(senders[i], NULL);
		atomic_store(&stage[i], 2);
		pthread_join(suspenders[i], NULL);
	}
	atomic_store(&targets_stop, true); // (only now: a thread that has ended can't be suspended)
	for (int i = 0; i < pairs; i++) {
		atomic_store(&stage[i], 3);
		pthread_join(targets[i], NULL);
		atomic_store(&stage[i], 4);
	}
	printf("%ld suspensions, %ld signals sent, %ld handled, %ld calls failed\n", atomic_load(&suspensions), atomic_load(&signals),
		atomic_load(&handled), atomic_load(&failures));
	return atomic_load(&failures) != 0 || atomic_load(&suspensions) == 0;
}
