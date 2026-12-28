// Orphans whose process IDs launchd once gave to jobs of its own. Told such IDs (of jobs that are over, ascending), it
// makes processes until it has passed them all, leaves those that got one of the IDs orphans, and has them end: XNU takes
// an orphan away at once, whatever ID it has. Kept as a zombie, it holds up whoever waits for its process group (Bazel's
// process-wrapper). Run by orphan-numbers.sh, which has the IDs come round again. Exits 0 if every such orphan went, 1
// if one stayed, 3 if there were fewer than five.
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

int main(int count, char** ids)
{
	int answer[2], hold[2];
	pipe(answer);
	pipe(hold); // the children wait until nobody has its other end: until their parent has gone
	pid_t parent = fork();
	if (parent == 0)
	{
		pid_t last = 0;
		for (int made = 0; made < 20000 && last < atoi(ids[count - 1]); made++)
		{
			pid_t child = fork();
			if (child == 0)
			{
				char none;
				close(hold[1]);
				read(hold[0], &none, 1);
				usleep(300000);
				_exit(0);
			}
			if (child < last)
				break; // the IDs went round
			last = child;
			int wanted = 0;
			for (int i = 1; i < count; i++)
				wanted |= atoi(ids[i]) == child;
			if (wanted)
				write(answer[1], &child, sizeof(child));
			else
			{
				kill(child, SIGKILL);
				waitpid(child, NULL, 0);
			}
		}
		_exit(0);
	}
	close(answer[1]);
	close(hold[0]);
	close(hold[1]);
	waitpid(parent, NULL, 0);
	int orphans = 0, stayed = 0;
	pid_t orphan;
	double start = now();
	// (the read ends when the last orphan has: they have the pipe's other end)
	while (read(answer[0], &orphan, sizeof(orphan)) == sizeof(orphan))
	{
		while (kill(orphan, 0) == 0 && now() - start < 10)
			usleep(5000);
		int gone = kill(orphan, 0) != 0;
		printf("orphan %d %s after %.2f s\n", orphan, gone ? "went" : "is still there", now() - start);
		orphans++;
		stayed += !gone;
	}
	printf("%d orphans with an ID launchd had started a job with, %d stayed\n", orphans, stayed);
	return stayed ? 1 : orphans < 5 ? 3 : 0;
}
