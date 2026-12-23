// A descriptor closed at any moment around another thread's read on it must end that read, however close the two come.
//   xcrun clang -O1 -o close-race close-race.c && ./close-race [seconds, default 20]
// 8 pairs of threads, each with a descriptor number of its own; exits 1 if a call still waits 2 s after its close, or ends in a way a Mac's doesn't.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct pair {
	int fd, kind;
	atomic_int round, done; // the round begun; the round whose call has ended
	long result;
	int error;
};
static atomic_long rounds, stuck, odd;
static int seconds = 20;

static void *reads(void *argument)
{
	struct pair *p = argument;
	for (int round = 1;; round++) {
		while (atomic_load(&p->round) < round)
			sched_yield();
		if (p->fd < 0)
			return 0;
		char byte;
		errno = 0;
		p->result = read(p->fd, &byte, 1);
		p->error = errno;
		atomic_store(&p->done, round);
	}
}

static double now(void)
{
	return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1e9;
}

static void *closes(void *argument)
{
	struct pair *mine = calloc(1, sizeof *mine); // (outlives this thread, should its reader stay stuck)
#define p (*mine)
	p.kind = (int)(long)argument % 2;
	unsigned seed = (unsigned)(long)argument + 1;
	pthread_t reader;
	pthread_create(&reader, 0, reads, &p);
	double end = now() + seconds;
	for (int round = 1; now() < end; round++) {
		int ends[2];
		if (p.kind ? socketpair(AF_UNIX, SOCK_STREAM, 0, ends) : pipe(ends)) {
			perror("pair");
			exit(2);
		}
		// (a number no other thread's pipe can take: a read that comes late finds nothing there)
		p.fd = 200 + (int)(long)argument;
		dup2(ends[0], p.fd);
		close(ends[0]);
		atomic_store(&p.round, round);
		int spins = rand_r(&seed) % 4000;
		for (volatile int i = 0; i < spins; i++)
			;
		if (rand_r(&seed) % 4 == 0)
			usleep(rand_r(&seed) % 200);
		close(p.fd);
		double closed = now();
		while (atomic_load(&p.done) < round) {
			if (now() - closed > 2) {
				printf("%s: still waiting 2 s after its close (round %d)\n", p.kind ? "socket" : "pipe", round);
				atomic_fetch_add(&stuck, 1);
				write(ends[1], "x", 1);
				close(ends[1]);
				return 0;
			}
			sched_yield();
		}
		// (a read that began after the close: EBADF for a pipe too)
		if (!(p.result == -1 && p.error == EBADF) && !(p.result == 0 && !p.kind)) {
			if (atomic_fetch_add(&odd, 1) < 5)
				printf("%s: read returned %ld (%s)\n", p.kind ? "socket" : "pipe", p.result, strerror(p.error));
		}
		close(ends[1]);
		atomic_fetch_add(&rounds, 1);
	}
	p.fd = -1;
	atomic_fetch_add(&p.round, 1);
	pthread_join(reader, 0);
	return 0;
#undef p
}

int main(int count, char **arguments)
{
	setvbuf(stdout, 0, _IOLBF, 0);
	if (count > 1)
		seconds = atoi(arguments[1]);
	pthread_t threads[8];
	for (long i = 0; i < 8; i++)
		pthread_create(&threads[i], 0, closes, (void *)i);
	for (int i = 0; i < 8; i++)
		pthread_join(threads[i], 0);
	int zero = open("/dev/zero", O_RDONLY);
	char byte;
	double begun = now();
	for (int i = 0; i < 200000; i++)
		read(zero, &byte, 1);
	printf("%ld closes, %ld still waiting, %ld odd results (a read of a byte: %.0f ns)\n", rounds, stuck, odd, (now() - begun) / 200000 * 1e9);
	return stuck != 0 || odd != 0;
}
