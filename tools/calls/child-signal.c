// What a kqueue hears of SIGCHLD. XNU tells it of every signal when it is sent, whatever the program does with it: also when it does
// nothing, which is a dispatch source's usual case. (diskarbitrationd waits like that for the programs that look at a disk: one was
// told of to a thread that dropped it, and the disk was never mounted.)
//
//   xcrun clang -O child-signal.c -o child-signal && ./child-signal
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/event.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { ROUNDS = 25 };
static volatile sig_atomic_t handled;
static int wrong;
static void handler(int signal) { handled++; }
static void* rest(void* nothing) { for (;;) pause(); }

static void block(int how)
{
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGCHLD);
	pthread_sigmask(how, &set, NULL);
}

// ROUNDS children end one after the other: how many of them the kqueue told of within two seconds each, and how many were waited for
static void watch(const char* what)
{
	int queue = kqueue(), told = 0, reaped = 0;
	struct kevent change, event;
	EV_SET(&change, SIGCHLD, EVFILT_SIGNAL, EV_ADD, 0, 0, NULL);
	if (kevent(queue, &change, 1, NULL, 0, NULL) != 0)
		printf("%s: %d\n", what, errno);
	handled = 0;
	for (int i = 0; i < ROUNDS; i++)
	{
		pid_t child = fork();
		if (child == 0)
			_exit(0);
		struct timespec most = { 2, 0 };
		int count;
		while ((count = kevent(queue, NULL, 0, &event, 1, &most)) < 0 && errno == EINTR)
			;
		if (count == 1 && event.ident == SIGCHLD && event.data == 1)
			told++;
		if (waitpid(child, NULL, 0) == child)
			reaped++;
		else if (count == 0)
			break;
	}
	close(queue);
	wrong += told != ROUNDS;
	printf("%s: told of %d of %d, waited for %d, handled %d%s\n", what, told, ROUNDS, reaped, handled, told != ROUNDS ? " WRONG" : "");
}

// Two kqueues that watch it, looked at one after the other: a Mac tells both, also when it is blocked (10 of 10, macOS 27.0.1).
static void watch_twice(const char* what)
{
	int queues[2] = { kqueue(), kqueue() }, told[2] = { 0, 0 };
	struct kevent change, event;
	EV_SET(&change, SIGCHLD, EVFILT_SIGNAL, EV_ADD, 0, 0, NULL);
	for (int q = 0; q < 2; q++)
		kevent(queues[q], &change, 1, NULL, 0, NULL);
	for (int i = 0; i < ROUNDS; i++)
	{
		pid_t child = fork();
		if (child == 0)
			_exit(0);
		for (int q = 0; q < 2; q++)
		{
			struct timespec most = { 1, 0 };
			int count;
			while ((count = kevent(queues[q], NULL, 0, &event, 1, &most)) < 0 && errno == EINTR)
				;
			told[q] += count == 1 && event.ident == SIGCHLD;
		}
		waitpid(child, NULL, 0);
	}
	close(queues[0]);
	close(queues[1]);
	const int bad = told[0] != ROUNDS || told[1] != ROUNDS;
	wrong += bad;
	printf("%s, two kqueues: told of %d and %d of %d%s\n", what, told[0], told[1], ROUNDS, bad ? " WRONG" : "");
}

int main(void)
{
	pthread_t thread;
	setvbuf(stdout, NULL, _IONBF, 0);
	watch("nothing set, one thread");
	watch_twice("nothing set, one thread");
	block(SIG_BLOCK);
	watch("blocked, one thread");
	watch_twice("blocked, one thread");
	block(SIG_UNBLOCK);
	for (int i = 0; i < 3; i++)
		pthread_create(&thread, NULL, rest, NULL);
	watch("nothing set, four threads");
	block(SIG_BLOCK);
	watch("blocked on one of four threads");
	block(SIG_UNBLOCK);
	signal(SIGCHLD, handler);
	watch("a handler, four threads");
	signal(SIGCHLD, SIG_IGN);
	watch("ignored, four threads");
	struct sigaction action;
	sigaction(SIGCHLD, NULL, &action);
	printf("what is set is still %s\n", action.sa_handler == SIG_IGN ? "ignored" : action.sa_handler == SIG_DFL ? "nothing" : "a handler");
	signal(SIGCHLD, SIG_DFL);
	watch("nothing set again");
	return wrong != 0;
}
