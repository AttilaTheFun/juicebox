// A descriptor's number is given out again as soon as it is closed, and what the new owner watches with kevent stays
// watched. Ours closed the file first and took the number's watches away after, also one that another thread had just
// added for a new file: its event never came (juicebox#179: Swift's Subprocess waited for ever for its own "stop").
//   xcrun clang -O1 -o close-reuse close-reuse.c && ./close-reuse [seconds, default 10]
// 4 threads open and close pipes; 4 more make a pipe, watch it, write to it and wait for the event, up to 2 s.
// Exits 0 if every event came.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/event.h>
#include <time.h>
#include <unistd.h>

static time_t end;
static long watched, lost;

static void* churn(void* unused)
{
	int p[2];
	while (time(NULL) < end)
		if (pipe(p) == 0)
		{
			close(p[0]);
			close(p[1]);
		}
	return NULL;
}

static void* watch(void* unused)
{
	int kq = kqueue(), p[2];
	while (time(NULL) < end)
	{
		if (pipe(p) != 0)
			continue;
		struct kevent add, event;
		struct timespec wait = { 2, 0 };
		EV_SET(&add, p[0], EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, NULL);
		kevent(kq, &add, 1, NULL, 0, NULL);
		usleep(200);
		write(p[1], "x", 1);
		if (kevent(kq, NULL, 0, &event, 1, &wait) == 1 && event.ident == (uintptr_t) p[0])
			__sync_fetch_and_add(&watched, 1);
		else
			__sync_fetch_and_add(&lost, 1);
		close(p[0]);
		close(p[1]);
	}
	return NULL;
}

int main(int argc, char** argv)
{
	pthread_t t[8];
	end = time(NULL) + (argc > 1 ? atoi(argv[1]) : 10);
	for (int i = 0; i < 8; i++)
		pthread_create(&t[i], NULL, i < 4 ? churn : watch, NULL);
	for (int i = 0; i < 8; i++)
		pthread_join(t[i], NULL);
	printf("%ld events came, %ld lost\n", watched, lost);
	return lost != 0;
}
