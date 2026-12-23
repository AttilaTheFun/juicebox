// XNU gives a process 512 workqueue threads, 64 of them "constrained" (the concurrent global queues').
//   xcrun clang -o workqueue-limit workqueue-limit.c && ./workqueue-limit
// 100 serial queues whose blocks all wait must all have started (juicebox gave 64 threads in all until 2026-12-23: a
// process with 64 waiting stood still for good); of 100 such blocks on a global queue, 64 run at once. As on a Mac VM.
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <stdio.h>
#include <unistd.h>
static atomic_int in, most;
int main(void) {
	dispatch_semaphore_t go = dispatch_semaphore_create(0);
	for (int i = 0; i < 100; i++) {
		char name[32]; snprintf(name, 32, "queue.%d", i);
		dispatch_async(dispatch_queue_create(name, 0), ^{ atomic_fetch_add(&in, 1); dispatch_semaphore_wait(go, DISPATCH_TIME_FOREVER); });
	}
	for (int i = 0; i < 100 && in < 100; i++) usleep(50000);
	int serial = in; for (int i = 0; i < 100; i++) dispatch_semaphore_signal(go);
	usleep(300000); in = 0;
	dispatch_semaphore_t again = dispatch_semaphore_create(0);
	for (int i = 0; i < 100; i++) dispatch_async(dispatch_get_global_queue(0, 0), ^{ atomic_fetch_add(&in, 1); dispatch_semaphore_wait(again, DISPATCH_TIME_FOREVER); });
	sleep(4); int global = in; for (int i = 0; i < 100; i++) dispatch_semaphore_signal(again);
	for (int i = 0; i < 100 && in < 100; i++) usleep(50000);
	printf("serial queues at once: %d of 100; global queue at once: %d; all %d ran\n", serial, global, (int) in);
	return !(serial == 100 && global == 64 && in == 100);
}
