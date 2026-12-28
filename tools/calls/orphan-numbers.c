// An orphan whose process ID launchd once gave to a job of its own. Told such IDs (of jobs that are over), it makes
// processes until one has the ID, leaves that one an orphan in its own process group, and has it end: XNU takes it away at
// once, whatever ID it has. Kept as a zombie, it holds up whoever waits for its group (Bazel's process-wrapper).
// Run by orphan-numbers.sh, which has the IDs come round again. Exits 0 if every orphan it could make went, 1 if one
// stayed, 3 if it got none of the IDs.
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

// The parent: makes children until one has an ID of the list, then ends, and leaves it. Its answer: the ID.
static void make(int answer, char** ids, int count)
{
	int last = 0;
	for (int made = 0; made < 20000; made++)
	{
		int hold[2];
		pipe(hold);
		pid_t child = fork();
		if (child == 0)
		{
			char go;
			close(hold[1]);
			read(hold[0], &go, 1); // until the parent has gone or lets go
			usleep(300000);
			_exit(0);
		}
		close(hold[0]);
		for (int i = 0; i < count; i++)
			if (atoi(ids[i]) == child)
			{
				write(answer, &child, sizeof(child));
				_exit(0);
			}
		// (not one of them: ended by a signal, without its 0.3 s)
		kill(child, SIGKILL);
		waitpid(child, NULL, 0);
		close(hold[1]);
		if (child < last)
			break; // the IDs went round: past all of the list
		last = child;
	}
	_exit(1);
}

int main(int count, char** ids)
{
	int orphans = 0, stayed = 0;
	for (;;)
	{
		int answer[2];
		pipe(answer);
		pid_t parent = fork();
		if (parent == 0)
		{
			setpgid(0, 0);
			close(answer[0]);
			make(answer[1], ids + 1, count - 1);
		}
		close(answer[1]);
		pid_t orphan = 0;
		long got = read(answer[0], &orphan, sizeof(orphan));
		close(answer[0]);
		waitpid(parent, NULL, 0);
		if (got != sizeof(orphan))
			break;
		orphans++;
		double start = now();
		while (kill(orphan, 0) == 0 && now() - start < 10)
			usleep(5000);
		int gone = kill(orphan, 0) != 0 && errno == ESRCH;
		printf("orphan %d %s after %.2f s\n", orphan, gone ? "went" : "is still there", now() - start);
		stayed += !gone;
	}
	printf("%d orphans with an ID launchd had started a job with, %d stayed\n", orphans, stayed);
	return stayed ? 1 : orphans ? 0 : 3;
}
