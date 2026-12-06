// A signal while a system call waits: what the call answers and whether the handler ran, with and without
// SA_RESTART, for SIGALRM and SIGCHLD and a read of an empty pipe. The same answers on a Mac and in the container,
// with the call trapped or direct (/private/var/db/applehost-no-direct): xcrun clang -O1 -o interrupt interrupt.c
//   - without SA_RESTART: read fails with EINTR after the handler ran;
//   - with SA_RESTART: read goes on waiting and returns the byte the handler wrote into the pipe;
//   - the handler itself makes system calls (write, getpid, stat), inside the interrupted one.
// Exit status 0 when all is as on a Mac.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

static int fds[2];
static volatile sig_atomic_t ran, feed;

static void handler(int sig)
{
	struct stat st;
	ran++;
	getpid();
	stat("/usr/lib/not-there", &st); // (a missing name: the walk's listing and its lock, inside the interrupted call)
	stat("/usr/bin/true", &st);
	if (feed)
		write(fds[1], "x", 1);
}

static int failures;

static void expect(const char* what, int ok)
{
	printf("%-58s %s\n", what, ok ? "ok" : "WRONG");
	failures += !ok;
}

static void one(int sig, int restart)
{
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handler;
	sa.sa_flags = restart ? SA_RESTART : 0;
	sigaction(sig, &sa, NULL);
	ran = 0;
	feed = restart;
	if (sig == SIGALRM)
	{
		struct itimerval timer = { { 0, 0 }, { 0, 200000 } };
		setitimer(ITIMER_REAL, &timer, NULL);
	}
	else if (fork() == 0)
	{
		usleep(200000);
		_exit(0);
	}
	char c = 0;
	errno = 0;
	ssize_t n = read(fds[0], &c, 1);
	int error = errno;
	char what[96];
	snprintf(what, sizeof(what), "%s, %s: the handler ran once", sig == SIGALRM ? "SIGALRM" : "SIGCHLD", restart ? "SA_RESTART" : "no SA_RESTART");
	expect(what, ran == 1);
	snprintf(what, sizeof(what), "%s, %s: read %s", sig == SIGALRM ? "SIGALRM" : "SIGCHLD", restart ? "SA_RESTART" : "no SA_RESTART",
		restart ? "returned the handler's byte" : "failed with EINTR");
	expect(what, restart ? (n == 1 && c == 'x') : (n == -1 && error == EINTR));
	if (sig == SIGCHLD)
		while (wait(NULL) > 0)
			;
	signal(sig, SIG_DFL);
}

int main(void)
{
	pipe(fds);
	for (int round = 0; round < 3; round++)
	{
		one(SIGALRM, 0);
		one(SIGALRM, 1);
		one(SIGCHLD, 0);
		one(SIGCHLD, 1);
	}
	// many short timers against many short calls: the signal lands anywhere in a call
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handler;
	sa.sa_flags = SA_RESTART;
	sigaction(SIGALRM, &sa, NULL);
	feed = 0;
	ran = 0;
	struct itimerval timer = { { 0, 500 }, { 0, 500 } };
	setitimer(ITIMER_REAL, &timer, NULL);
	struct stat st;
	long calls = 0;
	while (ran < 2000 && calls < 50000000)
	{
		stat("/usr/bin/true", &st);
		stat("/usr/lib/libSystem.B.dylib", &st);
		close(open("/usr/bin/true", 0));
		calls += 3;
	}
	memset(&timer, 0, sizeof(timer));
	setitimer(ITIMER_REAL, &timer, NULL);
	printf("%d timer signals during %ld calls\n", (int) ran, calls);
	expect("2,000 signals landed in a loop of calls", ran >= 2000);
	return failures != 0;
}
