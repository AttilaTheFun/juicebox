// What kevent_id's NOTE_WL_SYNC_WAKE | NOTE_WL_DISCOVER_OWNER does to a workloop's sync waiter, with and without the bit
// 0x200 that libdispatch sets since macOS 27, seen from outside: libdispatch makes that call for the thread that owns an
// inner queue of the workloop's, which may not own the workloop, nor wait for it yet.
//   clang -o workloop-discover workloop-discover.c && ./workloop-discover
// Prints a line for each case: the same on a Mac (macOS 27.0.1) and in juicebox. With the bit, nobody is woken and no
// record is left: a thread that waits goes on waiting, and one that waits next does wait.
#include <dispatch/dispatch.h>
#include <errno.h>
#include <mach/mach.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct kevent_qos_s
{
	uint64_t ident; int16_t filter; uint16_t flags; int32_t qos; uint64_t udata;
	uint32_t fflags, xflags; int64_t data; uint64_t ext[4];
};
extern int kevent_id(uint64_t id, const struct kevent_qos_s* changes, int nchanges, struct kevent_qos_s* events, int nevents,
	void* data_out, size_t* data_available, unsigned flags);

enum { ADD = 0x1, DELETE = 0x2, ENABLE = 0x4, DISABLE = 0x8, ERROR = 0x4000 };
enum { WAIT = 0x4, WAKE = 0x8, END = 0x20, DISCOVER = 0x80, IGNORE_STALE = 0x100, INNER = 0x200 };

static uint64_t loop; // the workloop's id: a new one for each case
static uint64_t state; // what the calls find the owner in

// 0 or the error
static int change(uint32_t name, uint16_t flags, uint32_t fflags, uint64_t mask, uint64_t value)
{
	struct kevent_qos_s e = { .ident = name, .filter = -17, .flags = flags, .fflags = fflags, .udata = loop,
		.qos = fflags & WAIT ? 0x8ff : 0, .ext = { 0, fflags & DISCOVER ? (uint64_t) &state : 0, mask, value } };
	int n = kevent_id(loop, &e, 1, &e, 1, NULL, NULL, 0x403 /* immediate, error events, workloop */);
	return n < 0 ? 1000 + errno : n > 0 && e.flags & ERROR ? (int) e.data : 0;
}
static int discover(uint32_t name, uint32_t more, uint64_t mask, uint64_t value)
{
	return change(name, ADD | DISABLE, WAKE | DISCOVER | more, mask, value);
}
static int wake(uint32_t name) { return change(name, ADD | DISABLE, WAKE, 0, 0); }
static int end(uint32_t name) { return change(name, DELETE | ENABLE, WAKE | END, 0, 0); }

// who owns the workloop, as libdispatch's debug build asks (EBUSY, with the owner's thread ID)
static const char* owner(uint64_t thread_id)
{
	struct kevent_qos_s e = { .filter = -17, .flags = ADD | ENABLE };
	int n = kevent_id(loop, &e, 1, &e, 1, NULL, NULL, 0x403 | 0x1000000 /* must exist */);
	if (n < 0)
		return errno == ENOENT ? "no workloop" : strerror(errno);
	if (n == 0 || e.data != EBUSY)
		return "not told";
	return e.ext[0] == 0 ? "nobody" : e.ext[0] == thread_id ? "the thread" : "another";
}

static struct waiter { pthread_t thread; _Atomic uint32_t name; _Atomic uint64_t id; _Atomic int step, went, waited, ended; } w;
static void* waiter(void* unused)
{
	uint64_t id;
	pthread_threadid_np(NULL, &id);
	w.id = id;
	w.name = pthread_mach_thread_np(pthread_self());
	while (w.step < 1) usleep(1000);
	w.waited = change(w.name, ADD | DISABLE, WAIT, 0, 0);
	w.went = 1;
	while (w.step < 2) usleep(1000);
	w.ended = end(w.name);
	w.went = 2;
	return NULL;
}
static void start(void)
{
	loop += 0x1000;
	memset(&w, 0, sizeof(w));
	pthread_create(&w.thread, NULL, waiter, NULL);
	while (!w.name) usleep(1000);
	state = w.name;
}
static const char* waits(void)
{
	w.step = 1;
	usleep(200000);
	return w.went ? "goes on" : "waits";
}
static void finish(void)
{
	if (!w.went)
		printf(", woken %d", wake(w.name));
	while (!w.went) usleep(1000);
	w.step = 2;
	pthread_join(w.thread, NULL);
	printf(", wait %d, end %d, a second end %d\n", w.waited, w.ended, end(w.name));
}

int main(void)
{
	dispatch_semaphore_t up = dispatch_semaphore_create(0); // (libdispatch sets up the process' workqueue)
	int ends[2];
	pipe(ends);
	dispatch_source_t source = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, ends[0], 0, dispatch_get_global_queue(0, 0));
	dispatch_source_set_event_handler(source, ^{ dispatch_source_cancel(source); dispatch_semaphore_signal(up); });
	dispatch_resume(source);
	write(ends[1], "", 1);
	dispatch_semaphore_wait(up, DISPATCH_TIME_FOREVER);
	loop = (uint64_t) malloc(1 << 20);
	uint32_t self = pthread_mach_thread_np(pthread_self());
	setvbuf(stdout, NULL, _IONBF, 0);
	for (int with = 0; with < 2; with++)
	{
		uint32_t more = IGNORE_STALE | (with ? INNER : 0);
		printf("-- %s 0x200\n", with ? "with" : "without");

		start();
		printf("found, then waits: found %d", discover(w.name, more, 0, state));
		printf(", owner %s", owner(w.id));
		printf(", the thread %s", waits());
		finish();

		start();
		printf("found, then deleted: found %d, deleted %d, again %d\n", discover(w.name, more, 0, state), end(w.name), end(w.name));
		w.step = 1; usleep(50000); finish();

		start();
		printf("waits, then found: %s", waits());
		printf(", found %d", discover(w.name, more, 0, state)); usleep(200000);
		printf(", the thread %s, owner %s", w.went ? "goes on" : "waits", owner(w.id));
		finish();

		start();
		printf("found, woken, then waits: found %d, woken %d", discover(w.name, more, 0, state), wake(w.name));
		printf(", the thread %s", waits());
		finish();

		start();
		printf("woken, found, then waits: woken %d, found %d", wake(w.name), discover(w.name, more, 0, state));
		printf(", the thread %s", waits());
		finish();

		start();
		printf("stale: found %d", discover(w.name, more, ~0ull, state + 8));
		printf(", deleted %d", end(w.name));
		printf(", the thread %s", waits());
		finish();

		start();
		state = self;
		printf("the workloop is this thread's: %d", discover(self, 0, 0, state));
		state = w.name;
		printf(", found %d, owner %s", discover(w.name, more, 0, state), owner(w.id));
		printf(", the thread %s, this one ends %d", waits(), end(self));
		finish();
	}
	return 0;
}
