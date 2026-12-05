// What a process that is not the parent is told of another's end when it asks for the exit status too
// (EVFILT_PROC with NOTE_EXIT | NOTE_EXITSTATUS), as CoreSimulator does for a process it launched in a simulator.
//   cc -o exit-status exit-status.c && ./exit-status
// A Mac (macOS 27):      added 0 (errno 0), events 1, fflags 0x84000000, data 0xf, flags 0x8031
// The container, 12-05:  added 0 (errno 0), events 1, fflags 0x84000000, data 0x0, flags 0x8031
// (the status is still 0 here when the parent collects the process before darlingserver has looked: install.sh)
#include <sys/event.h>
#include <sys/wait.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
int main(void)
{
	pid_t target = fork();
	if (target == 0) { sleep(30); _exit(7); }
	pid_t watcher = fork();
	if (watcher == 0)
	{
		int kq = kqueue();
		struct kevent change, event = { 0 };
		EV_SET(&change, target, EVFILT_PROC, EV_ADD, NOTE_EXIT | NOTE_EXITSTATUS, 0, NULL);
		int added = kevent(kq, &change, 1, NULL, 0, NULL);
		int error = added < 0 ? errno : 0;
		sleep(1);
		kill(target, SIGTERM);
		struct timespec wait = { 4, 0 };
		int n = kevent(kq, NULL, 0, &event, 1, &wait);
		printf("added %d (errno %d), events %d, fflags 0x%x, data 0x%lx, flags 0x%x\n", added, error, n, event.fflags, (long) event.data, event.flags);
		fflush(stdout);
		_exit(0);
	}
	int status;
	waitpid(target, &status, 0);
	waitpid(watcher, &status, 0);
	return 0;
}
