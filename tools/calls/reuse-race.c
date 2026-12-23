// Threads that open, read and close files of their own, all at once: a descriptor's number goes from one to another
// the moment it is closed. Every read is of an open file, so none may fail. (juicebox: darling-xnu#11 took a number
// still being closed by one thread for closed, when another already had it for a new file: EBADF.)
//   cc reuse-race.c -o reuse-race && ./reuse-race [seconds, default 5] [threads, default 8]
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
static atomic_long reads, wrong;
static atomic_bool stop;
static double now(void) { struct timeval t; gettimeofday(&t, 0); return t.tv_sec + t.tv_usec / 1e6; }
static void said(const char* what, long n)
{
	int e = errno;
	if (atomic_fetch_add(&wrong, 1) < 5)
		printf("%s: %ld (%s)\n", what, n, n < 0 ? strerror(e) : "no error");
}
static void* work(void* arg)
{
	char b[8];
	for (long i = 0; !stop; i++)
	{
		if (i % 4 == (long) arg % 4)
		{
			int s[2];
			if (socketpair(AF_UNIX, SOCK_STREAM, 0, s) != 0) { said("socketpair", -1); continue; }
			write(s[0], "0123456789", 8);
			long n = read(s[1], b, 8);
			if (n != 8) said("read of a socket", n);
			close(s[0]), close(s[1]);
		}
		else
		{
			int fd = open("/usr/bin/true", O_RDONLY);
			if (fd < 0) { said("open", fd); continue; }
			long n = read(fd, b, 8);
			if (n != 8) said("read of a file", n);
			close(fd);
		}
		atomic_fetch_add(&reads, 1);
	}
	return 0;
}
int main(int argc, char** argv)
{
	double seconds = argc > 1 ? atof(argv[1]) : 5, begun = now();
	int threads = argc > 2 ? atoi(argv[2]) : 8;
	pthread_t t[64];
	for (long i = 0; i < threads && i < 64; i++) pthread_create(&t[i], 0, work, (void*) i);
	while (now() - begun < seconds) usleep(20000);
	stop = true;
	for (long i = 0; i < threads && i < 64; i++) pthread_join(t[i], 0);
	printf("%ld reads, %ld failed\n", (long) reads, (long) wrong);
	return wrong != 0;
}
