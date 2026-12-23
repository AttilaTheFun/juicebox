// lost-events: timers and children's exits must all be told, while many of each go on (juicebox#179).
//   xcrun clang -O1 -o /tmp/lost-events lost-events.c && /tmp/lost-events [seconds, default 30]
// 64 chains of dispatch_after (1-20 ms) and 8 threads that spawn /usr/bin/true, each child's exit awaited through a
// dispatch process source. A watchdog that uses neither says which has not moved for 10 s: a lost event.
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#define CHAINS 64
#define SPAWNERS 8
extern char** environ;
static _Atomic long timer_at[CHAINS], spawn_at[SPAWNERS], timers, spawns;
static _Atomic int stage[SPAWNERS], child[SPAWNERS];
static long now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static dispatch_queue_t queue;
static void chain(long i) {
	timer_at[i] = now();
	timers++;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (1 + arc4random_uniform(20)) * NSEC_PER_MSEC), queue, ^{ chain(i); });
}
static void* spawner(void* a) {
	long i = (long)a;
	for (;;) {
		spawn_at[i] = now(); stage[i] = 1;
		char* argv[] = { "true", NULL }; pid_t pid;
		if (posix_spawn(&pid, "/usr/bin/true", NULL, NULL, argv, environ) != 0) { perror("posix_spawn"); exit(2); }
		child[i] = pid; stage[i] = 2;
		dispatch_semaphore_t done = dispatch_semaphore_create(0);
		dispatch_source_t s = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, pid, DISPATCH_PROC_EXIT, queue);
		dispatch_source_set_event_handler(s, ^{ dispatch_semaphore_signal(done); });
		dispatch_activate(s);
		dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
		stage[i] = 3;
		int status; waitpid(pid, &status, 0);
		if (status) printf("child %d: status 0x%x\n", pid, status);
		dispatch_source_cancel(s); dispatch_release(s); dispatch_release(done);
		spawns++;
	}
}
int main(int c, char** v) {
	int seconds = c > 1 ? atoi(v[1]) : 30, lost = 0;
	setvbuf(stdout, NULL, _IOLBF, 0);
	queue = dispatch_queue_create("events", DISPATCH_QUEUE_CONCURRENT);
	for (long i = 0; i < CHAINS; i++) chain(i);
	for (long i = 0; i < SPAWNERS; i++) { spawn_at[i] = now(); pthread_t t; pthread_create(&t, NULL, spawner, (void*)i); }
	for (int s = 0; s < seconds && !lost; s++) {
		sleep(1);
		long t = now();
		for (int i = 0; i < CHAINS; i++) if (t - timer_at[i] > 10000) { printf("LOST timer: chain %d, %ld ms\n", i, t - timer_at[i]); lost++; }
		for (int i = 0; i < SPAWNERS; i++) if (t - spawn_at[i] > 10000) {
			printf("LOST child: spawner %d, %ld ms, stage %d (1 spawning, 2 awaiting the exit, 3 waitpid), pid %d, kill 0 = %d\n", i, t - spawn_at[i], stage[i], child[i], kill(child[i], 0)); lost++; }
	}
	printf("%ld timers, %ld children, %d lost\n", (long)timers, (long)spawns, lost);
	return lost ? 1 : 0;
}
