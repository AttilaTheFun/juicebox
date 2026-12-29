// A descriptor closed (or shut down) while another thread waits in accept, read or recv on it: the Mac's kernel wakes
// the thread; Linux's lets it wait on. Exits 1 if a thread still waits ten seconds after a close (it would for ever).
//   xcrun clang -o close-wakes close-wakes.c && ./close-wakes
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

enum { ACCEPT_UNIX, ACCEPT_TCP, READ_PAIR, READ_PIPE, RECV_PAIR, READ_TCP, KINDS };
static const char *const names[KINDS] = { "accept unix", "accept tcp", "read socketpair", "read pipe", "recv socketpair", "read tcp" };
static int kind, fd, other = -1, failure;
static volatile int done;
static long result;

static void *waits(void *unused)
{
	char buffer[8];
	errno = 0;
	result = kind <= ACCEPT_TCP ? accept(fd, 0, 0) : kind == RECV_PAIR ? recv(fd, buffer, 8, 0) : read(fd, buffer, 8);
	failure = errno;
	done = 1;
	return 0;
}

static int listener(struct sockaddr_in *address)
{
	socklen_t size = sizeof *address;
	int made = socket(AF_INET, SOCK_STREAM, 0);
	*address = (struct sockaddr_in){ .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	if (bind(made, (void *)address, size) || listen(made, 5) || getsockname(made, (void *)address, &size))
		perror("listen");
	return made;
}

int main(void)
{
	int waiting = 0;
	for (kind = 0; kind < KINDS; kind++)
		for (int shut = 0; shut < 2; shut++) {
			struct sockaddr_in address;
			int pair[2];
			if (shut && kind == READ_PIPE)
				continue;
			if (kind == ACCEPT_UNIX) {
				struct sockaddr_un name = { .sun_family = AF_UNIX };
				snprintf(name.sun_path, sizeof name.sun_path, "/tmp/close-wakes.%d.%d", getpid(), shut);
				fd = socket(AF_UNIX, SOCK_STREAM, 0);
				if (bind(fd, (void *)&name, sizeof name) || listen(fd, 5))
					perror("listen");
				unlink(name.sun_path);
			} else if (kind == ACCEPT_TCP)
				fd = listener(&address);
			else if (kind == READ_TCP) {
				int l = listener(&address);
				other = socket(AF_INET, SOCK_STREAM, 0);
				connect(other, (void *)&address, sizeof address);
				fd = accept(l, 0, 0);
				close(l);
			} else {
				if (kind == READ_PIPE ? pipe(pair) : socketpair(AF_UNIX, SOCK_STREAM, 0, pair))
					perror("pair");
				fd = pair[0];
			}
			pthread_t thread;
			done = 0;
			pthread_create(&thread, 0, waits, 0);
			usleep(200000);
			errno = 0;
			int ended = shut ? shutdown(fd, SHUT_RDWR) : close(fd), why = errno;
			for (int i = 0; i < (shut ? 20 : 200) && !done; i++) // (a Mac leaves accept waiting after a shutdown)
				usleep(50000);
			printf("%s, %s (%s): ", names[kind], shut ? "shutdown" : "close", ended ? strerror(why) : "ok");
			if (done)
				printf("returned %ld (%s)\n", result, result < 0 ? strerror(failure) : "ok");
			else
				printf("still waiting\n");
			waiting += !done && !shut;
			fflush(stdout);
		}
	return waiting != 0;
}
