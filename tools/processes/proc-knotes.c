// Process knotes (EVFILT_PROC) as launchd's libdispatch uses them: each source has its own knote, told apart by its
// udata (EV_UDATA_SPECIFIC), and a knote is gone once NOTE_EXIT is delivered. launchd ended by a trap in
// _dispatch_kevent_merge (a kevent for a source that was gone) once Linux's PIDs had wrapped (docs/ui-flake.md); a
// knote matched by its PID alone would do that. Each check right or WRONG; exit status the number of WRONG ones.
//   xcrun clang -O1 -o proc-knotes proc-knotes.c && ./proc-knotes [reuse]
// With `reuse`, the same again for a process that has the PID of one that ended: children are made until the PID comes
// back (up to pid_max of them: on a Mac 99999; in the container lower the pid_max of Darling's PID namespace for the run).
// With `stress [children] [alive]`, as launchd watches its jobs: children in their thousands, some alive at a time, each
// watched by a process source that is cancelled when its exit comes, made again as they end; under a low pid_max their
// PIDs come back at once. Every exit must reach its own source once, and the process must live.
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1; checked 2026-12-09, `reuse 120000`), exit status 0:
//   one knote: add 0, 1 event(s) (first udata 0x11), delete after the exit: No such file or directory
//   two knotes: add 0 0, delete 0xa 0, 1 event(s): 0xb
//   dispatch: the cancelled source's handler ran 0 time(s), the other's 1
//   knotes on a PID used again: the new process's exit, to the new knote only: right
//   reuse (dispatch): PID 1523 again; the first source's handler ran 1 time(s), the second's 1
//   (every check right; `stress` was not run there)
#include <dispatch/dispatch.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/event.h>
#include <sys/wait.h>
#include <unistd.h>

static int wrong;

static void say(int ok, const char* what)
{
	printf("%s: %s\n", what, ok ? "right" : "WRONG");
	wrong += !ok;
}

// a child that waits until it is told to end (a byte on its pipe)
static pid_t child(int* go)
{
	int p[2];
	pipe(p);
	pid_t pid = fork();
	if (pid < 0) {
		int e = errno;
		close(p[0]);
		close(p[1]);
		errno = e;
		return pid;
	}
	if (pid == 0) {
		close(p[1]);
		char c;
		read(p[0], &c, 1);
		_exit(7);
	}
	close(p[0]);
	*go = p[1];
	return pid;
}

static int add(int kq, pid_t pid, unsigned short flags, void* udata)
{
	struct kevent64_s ev;
	EV_SET64(&ev, pid, EVFILT_PROC, flags, NOTE_EXIT, 0, (uint64_t) udata, 0, 0);
	struct kevent64_s out;
	int n = kevent64(kq, &ev, 1, &out, 1, KEVENT_FLAG_ERROR_EVENTS | KEVENT_FLAG_IMMEDIATE, NULL);
	if (n < 0)
		return errno;
	if (n == 1 && (out.flags & EV_ERROR))
		return (int) out.data;
	return 0;
}

// the events for the kqueue within a second: their udatas, in order
static int events(int kq, uint64_t* udatas, int room)
{
	int got = 0;
	struct timespec second = { 1, 0 };
	while (got < room) {
		struct kevent64_s ev;
		int n = kevent64(kq, NULL, 0, &ev, 1, 0, &second);
		if (n <= 0)
			break;
		udatas[got++] = ev.udata;
	}
	return got;
}

// 1. NOTE_EXIT is delivered once, and the knote goes with it: deleting it afterwards finds nothing
static void exit_drops_knote(void)
{
	int go, kq = kqueue();
	pid_t pid = child(&go);
	int r = add(kq, pid, EV_ADD | EV_UDATA_SPECIFIC, (void*) 0x11);
	write(go, "x", 1);
	uint64_t u[4];
	int n = events(kq, u, 4);
	waitpid(pid, NULL, 0);
	int d = add(kq, pid, EV_DELETE | EV_UDATA_SPECIFIC, (void*) 0x11);
	printf("one knote: add %d, %d event(s) (first udata 0x%llx), delete after the exit: %s\n", r, n,
		n ? (unsigned long long) u[0] : 0ull, d ? strerror(d) : "found it");
	say(r == 0 && n == 1 && u[0] == 0x11 && d == ENOENT, "NOTE_EXIT once, and the knote is gone after it");
	close(kq);
}

// 2. two knotes for one process, told apart by udata: deleting one leaves the other, which alone has the exit
static void udata_specific(void)
{
	int go, kq = kqueue();
	pid_t pid = child(&go);
	int a = add(kq, pid, EV_ADD | EV_UDATA_SPECIFIC, (void*) 0xa);
	int b = add(kq, pid, EV_ADD | EV_UDATA_SPECIFIC, (void*) 0xb);
	int d = add(kq, pid, EV_DELETE | EV_UDATA_SPECIFIC, (void*) 0xa);
	write(go, "x", 1);
	uint64_t u[4];
	int n = events(kq, u, 4);
	waitpid(pid, NULL, 0);
	printf("two knotes: add %d %d, delete 0xa %d, %d event(s):", a, b, d, n);
	for (int i = 0; i < n; i++)
		printf(" 0x%llx", (unsigned long long) u[i]);
	printf("\n");
	say(a == 0 && b == 0 && d == 0 && n == 1 && u[0] == 0xb, "two knotes by udata: the one left has the exit, the deleted one nothing");
	close(kq);
}

// 3. libdispatch: a process source cancelled, another for the same process; the exit reaches the second only
static void dispatch_sources(void)
{
	int go;
	pid_t pid = child(&go);
	dispatch_queue_t q = dispatch_queue_create("proc", NULL);
	__block int first = 0, second = 0;
	dispatch_source_t s1 = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, pid, DISPATCH_PROC_EXIT, q);
	dispatch_source_set_event_handler(s1, ^{ first++; });
	dispatch_activate(s1);
	usleep(100000);
	dispatch_source_cancel(s1);
	dispatch_release(s1);
	dispatch_source_t s2 = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, pid, DISPATCH_PROC_EXIT, q);
	dispatch_source_set_event_handler(s2, ^{ second++; });
	dispatch_activate(s2);
	usleep(100000);
	write(go, "x", 1);
	usleep(500000);
	waitpid(pid, NULL, 0);
	dispatch_sync(q, ^{});
	printf("dispatch: the cancelled source's handler ran %d time(s), the other's %d\n", first, second);
	say(first == 0 && second == 1, "a cancelled process source gets nothing, the next one the exit");
	dispatch_source_cancel(s2);
}


// children made and reaped until one has `pid` again; the one that has it waits on its pipe (0: not within `tries`)
static pid_t child_with_pid(pid_t pid, int* go, long tries)
{
	for (long i = 0; i < tries; i++) {
		int p[2];
		pipe(p);
		pid_t c = fork();
		if (c == 0) {
			close(p[1]);
			if (getpid() == pid) {
				char x;
				read(p[0], &x, 1);
			}
			_exit(7);
		}
		close(p[0]);
		if (c == pid) {
			*go = p[1];
			return c;
		}
		close(p[1]);
		waitpid(c, NULL, 0);
	}
	return 0;
}

// 4. a knote for a process whose exit was delivered, then one for the next process with that PID: the new one alone
//    has the new process's exit, with its own udata
static void reuse_knotes(long tries)
{
	int go, kq = kqueue();
	pid_t pid = child(&go);
	add(kq, pid, EV_ADD | EV_UDATA_SPECIFIC, (void*) 0x1);
	write(go, "x", 1);
	uint64_t u[4];
	int n1 = events(kq, u, 4);
	waitpid(pid, NULL, 0);
	pid_t again = child_with_pid(pid, &go, tries);
	if (!again) {
		printf("reuse: PID %d did not come back in %ld children\n", (int) pid, tries);
		say(0, "knotes on a PID used again: the new process's exit, to the new knote only");
		return;
	}
	int a = add(kq, again, EV_ADD | EV_UDATA_SPECIFIC, (void*) 0x2);
	write(go, "x", 1);
	int n2 = events(kq, u, 4);
	waitpid(again, NULL, 0);
	printf("reuse: PID %d again; first exit %d event(s); new knote add %d, %d event(s):", (int) pid, n1, a, n2);
	for (int i = 0; i < n2; i++)
		printf(" 0x%llx", (unsigned long long) u[i]);
	printf("\n");
	say(n1 == 1 && a == 0 && n2 == 1 && u[0] == 0x2, "knotes on a PID used again: the new process's exit, to the new knote only");
	close(kq);
}

// 5. libdispatch, as launchd watches its jobs: a source for a process, cancelled when its exit comes; then a source for
//    the next process with that PID: its exit reaches the new source once (and nothing reaches the old one)
static void reuse_dispatch(long tries)
{
	int go;
	dispatch_queue_t q = dispatch_queue_create("proc-reuse", NULL);
	pid_t pid = child(&go);
	__block int first = 0, second = 0;
	dispatch_source_t s1 = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, pid, DISPATCH_PROC_EXIT, q);
	dispatch_source_set_event_handler(s1, ^{ first++; dispatch_source_cancel(s1); });
	dispatch_activate(s1);
	usleep(100000);
	write(go, "x", 1);
	usleep(500000);
	waitpid(pid, NULL, 0);
	dispatch_sync(q, ^{});
	dispatch_release(s1);
	pid_t again = child_with_pid(pid, &go, tries);
	if (!again) {
		printf("reuse (dispatch): PID %d did not come back in %ld children\n", (int) pid, tries);
		say(0, "dispatch sources on a PID used again: the new process's exit, to the new source once");
		return;
	}
	dispatch_source_t s2 = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, again, DISPATCH_PROC_EXIT, q);
	dispatch_source_set_event_handler(s2, ^{ second++; dispatch_source_cancel(s2); });
	dispatch_activate(s2);
	usleep(100000);
	write(go, "x", 1);
	usleep(500000);
	waitpid(again, NULL, 0);
	dispatch_sync(q, ^{});
	printf("reuse (dispatch): PID %d again; the first source's handler ran %d time(s), the second's %d\n", (int) pid, first, second);
	say(first == 1 && second == 1, "dispatch sources on a PID used again: the new process's exit, to the new source once");
}

// 6. launchd's load: `total` children, `alive` at a time, each with a process source cancelled at its exit
static void stress(int total, int alive)
{
	dispatch_queue_t q = dispatch_queue_create("proc-stress", NULL);
	dispatch_semaphore_t room = dispatch_semaphore_create(alive);
	__block int exits = 0, extra = 0, reused = 0;
	static char seen[1 << 16];
	for (int i = 0; i < total; i++) {
		dispatch_semaphore_wait(room, DISPATCH_TIME_FOREVER);
		int go, tries = 0;
		pid_t pid;
		while ((pid = child(&go)) < 0 && errno == EAGAIN && tries++ < 200)
			usleep(10000); // (a namespace with a low pid_max can be out of PIDs for a moment)
		if (pid < 0) {
			printf("stress: fork failed after %d children: %s\n", i, strerror(errno));
			break;
		}
		if (seen[pid & 0xffff])
			reused++;
		seen[pid & 0xffff] = 1;
		__block int fired = 0;
		dispatch_source_t s = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, pid, DISPATCH_PROC_EXIT, q);
		dispatch_source_set_event_handler(s, ^{
			if (fired++) {
				extra++;
				return;
			}
			exits++;
			waitpid(pid, NULL, 0);
			dispatch_source_cancel(s);
		});
		dispatch_source_set_cancel_handler(s, ^{
			dispatch_release(s);
			dispatch_semaphore_signal(room);
		});
		dispatch_activate(s);
		write(go, "x", 1);
		close(go);
	}
	for (int i = 0; i < alive; i++)
		dispatch_semaphore_wait(room, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC));
	dispatch_sync(q, ^{});
	printf("stress: %d children, %d alive at a time; %d exits seen, %d more than once; %d PIDs came back\n", total, alive,
		exits, extra, reused);
	say(exits == total && extra == 0, "every exit reaches its own process source once, through PIDs used again");
}

int main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	exit_drops_knote();
	udata_specific();
	dispatch_sources();
	if (argc > 1 && !strcmp(argv[1], "reuse")) {
		long tries = argc > 2 ? atol(argv[2]) : 200000;
		reuse_knotes(tries);
		reuse_dispatch(tries);
	}
	if (argc > 1 && !strcmp(argv[1], "stress"))
		stress(argc > 2 ? atoi(argv[2]) : 3000, argc > 3 ? atoi(argv[3]) : 20);
	return wrong;
}
