// A process that ends as it starts to be watched (EVFILT_PROC, NOTE_EXIT) is either reported by an event or refused
// with ESRCH: libdispatch makes an exit event of that error, and of no other. Never silence (juicebox#179).
// Forks children that end after 0 to 400 us, 4 threads at once, for 20 s; first, one that has ended already.
// Exits 0 if none was lost and every refusal was ESRCH.
#include <errno.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static long events, gone, lost, wrong;
static time_t end;

static void watch(int kq, pid_t pid)
{
	struct timespec wait = {3, 0};
	struct kevent64_s ev, out;
	EV_SET64(&ev, pid, EVFILT_PROC, EV_ADD | EV_ENABLE | EV_ONESHOT, NOTE_EXIT, 0, pid, 0, 0);
	if (kevent64(kq, &ev, 1, NULL, 0, 0, NULL) < 0)
	{
		if (errno == ESRCH)
			__sync_fetch_and_add(&gone, 1);
		else if (__sync_fetch_and_add(&wrong, 1) < 5)
			printf("watching %d: %s\n", pid, strerror(errno));
	}
	else if (kevent64(kq, NULL, 0, &out, 1, 0, &wait) == 1 && out.ident == (uint64_t) pid)
		__sync_fetch_and_add(&events, 1);
	else
	{
		__sync_fetch_and_add(&lost, 1);
		printf("child %d ended and was never reported\n", pid);
		ev.flags = EV_DELETE;
		kevent64(kq, &ev, 1, NULL, 0, 0, NULL);
	}
	waitpid(pid, NULL, 0);
}

static void* run(void* arg)
{
	unsigned seed = (unsigned) (long) arg;
	int kq = kqueue();
	while (time(NULL) < end && lost < 5)
	{
		uint64_t until = mach_absolute_time() + rand_r(&seed) % 9600;
		pid_t pid = fork();
		if (pid == 0)
		{
			while (mach_absolute_time() < until);
			_exit(0);
		}
		usleep(rand_r(&seed) % 2000);
		watch(kq, pid);
	}
	return NULL;
}

int main(void)
{
	pthread_t threads[4];
	pid_t pid = fork();
	if (pid == 0)
		_exit(0);
	usleep(300000);
	watch(kqueue(), pid);
	printf("one that had ended: %s\n", gone ? "ESRCH" : "not ESRCH");
	end = time(NULL) + 20;
	for (long i = 0; i < 4; i++)
		pthread_create(&threads[i], NULL, run, (void*) (i + 1));
	for (int i = 0; i < 4; i++)
		pthread_join(threads[i], NULL);
	printf("%ld events, %ld gone already, %ld lost, %ld other errors\n", events, gone, lost, wrong);
	return lost || wrong ? 1 : 0;
}
