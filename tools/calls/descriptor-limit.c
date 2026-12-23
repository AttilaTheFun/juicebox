// descriptor-limit: Mach ports watched by a kqueue take none of a process's descriptors.
//
// On a Mac a kqueue is one descriptor however many ports it watches. In juicebox each watched port had a socket and an
// eventfd among the process's own, and they counted against its limit: a server with a few hundred connections could
// open nothing ("Too many open files"). cfprefsd was one, limited to 512: every program's preferences went unread.
//
//   xcrun clang -O1 -o /tmp/descriptor-limit descriptor-limit.c && /tmp/descriptor-limit
//
// With a limit of 256 it watches 400 ports, then opens files until it may not: as many as without the ports, and no
// more than the limit. A number at the limit or above is still refused where the program names it (dup2, F_DUPFD).
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <stdio.h>
#include <string.h>
#include <sys/event.h>
#include <sys/resource.h>
#include <unistd.h>

static int open_all(int* files) {
	int count = 0;
	while (count < 1000 && (files[count] = open("/dev/null", O_RDONLY)) >= 0)
		count++;
	int failed = errno;
	for (int i = 0; i < count; i++)
		close(files[i]);
	return failed == EMFILE ? count : -count;
}

int main(void) {
	static int files[1000];
	struct rlimit limit = { 256, 256 };
	setrlimit(RLIMIT_NOFILE, &limit);
	int queue = kqueue();
	int before = open_all(files);
	int watched = 0;
	for (int i = 0; i < 400; i++) {
		mach_port_t port;
		if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port))
			break;
		struct kevent64_s change;
		EV_SET64(&change, port, EVFILT_MACHPORT, EV_ADD, 0, 0, 0, 0, 0);
		watched += kevent64(queue, &change, 1, NULL, 0, 0, NULL) == 0;
	}
	int after = open_all(files);
	int again = open_all(files);
	int refused = dup2(0, 256) == -1 && errno == EBADF;
	refused += fcntl(0, F_DUPFD, 256) == -1 && errno == EINVAL;
	int good = watched == 400 && before > 200 && before < 256 && after == before && again == before && refused == 2;
	printf("%d files; with %d ports watched %d, then %d; numbers beyond the limit refused: %d of 2: %s\n", before, watched, after,
		again, refused, good ? "right" : "WRONG");
	return good ? 0 : 1;
}
