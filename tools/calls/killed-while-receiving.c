// killed-while-receiving: programs that are killed while they take Mach messages from a kqueue, again and again. macOS'
// calls have to go on working after each one.
//
// The server that answers the calls has a socket for each port that a program watches in a kqueue. When the program was
// killed between the server's look at the socket and its read of it, the server read the end of that socket for ever:
// no call was answered any more, and it grew by 120 MB a second until Linux ended it (docs/burndown.md, S26).
//
//   clang -o killed-while-receiving killed-while-receiving.c && ./killed-while-receiving [seconds (20)] [at once (8)]
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/event.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { PORTS = 8 };
static mach_port_t ports[PORTS];

static void *sends(void *unused) {
	(void)unused;
	for (unsigned i = 0;; i++) {
		mach_msg_header_t m = {
			.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0),
			.msgh_size = sizeof m,
			.msgh_remote_port = ports[i % PORTS],
		};
		mach_msg(&m, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof m, 0, MACH_PORT_NULL, 1, MACH_PORT_NULL);
	}
	return NULL;
}

static void receives(volatile long *taken) {
	int kq = kqueue();
	for (int i = 0; i < PORTS; i++) {
		if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &ports[i])) _exit(3);
		struct kevent64_s add;
		EV_SET64(&add, ports[i], EVFILT_MACHPORT, EV_ADD, 0, 0, 0, 0, 0);
		if (kevent64(kq, &add, 1, NULL, 0, 0, NULL) != 0) _exit(4);
	}
	pthread_t t;
	pthread_create(&t, NULL, sends, NULL);
	for (;;) {
		struct kevent64_s e[PORTS];
		int n = kevent64(kq, NULL, 0, e, PORTS, 0, NULL);
		for (int i = 0; i < n; i++) {
			struct { mach_msg_header_t h; char room[256]; } m;
			if (mach_msg(&m.h, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof m, (mach_port_t)e[i].ident, 0, MACH_PORT_NULL) == 0)
				__atomic_add_fetch(taken, 1, __ATOMIC_RELAXED);
		}
	}
}

int main(int argc, char **argv) {
	int seconds = argc > 1 ? atoi(argv[1]) : 20, atOnce = argc > 2 ? atoi(argv[2]) : 8;
	volatile long *taken = mmap(NULL, 16384, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
	long kills = 0, failed = 0;
	time_t start = time(NULL);
	for (int i = 0; i < atOnce; i++) {
		pid_t killer = fork();
		if (killer < 0) failed++;
		if (killer != 0) continue;
		long mine = 0;
		srandom((unsigned)getpid());
		volatile long *count = taken + 8 * (i + 1), *result = taken + 8 * (i + 1) + 1;
		while (time(NULL) - start < seconds) {
			long before = *count;
			pid_t child = fork();
			if (child == 0) receives(count);
			if (child < 0) { // (and never kill(-1): that is every process there is)
				result[1]++;
				usleep(10000);
				continue;
			}
			int status = 0;
			pid_t ended = 0;
			// (busy: a hundred messages in, and then a little longer)
			while (*count - before < 100 && (ended = waitpid(child, &status, WNOHANG)) == 0) usleep(200);
			usleep((useconds_t)(random() % 2000));
			if (ended == 0 && kill(child, SIGKILL) == 0) waitpid(child, &status, 0);
			if (!WIFSIGNALED(status)) result[1]++;
			else mine++;
			*result = mine;
		}
		_exit(0);
	}
	while (wait(NULL) > 0);
	for (int i = 0; i < atOnce; i++) {
		kills += taken[8 * (i + 1) + 1];
		failed += taken[8 * (i + 1) + 2];
	}
	int wrong = failed || !kills;
	printf("%ld programs killed while they received, %ld ended otherwise: %s\n", kills, failed, wrong ? "WRONG" : "right");
	return wrong;
}
