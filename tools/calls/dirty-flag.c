// A process's "dirty" flag, as another process sees it: launchd lets a clean daemon exit, and a daemon that serves XPC
// sets and clears its own flag at each transaction. juicebox keeps the flag in a file that the process changes in
// memory (memorystatus.c), so: what a process sets for itself is what its parent reads at once, over and over, with
// several threads at it, and a fork's child has a flag of its own.
//
//   xcrun clang -o /tmp/dirty-flag tools/calls/dirty-flag.c && /tmp/dirty-flag
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

// libproc_internal.h
extern int proc_track_dirty(pid_t pid, uint32_t flags);
extern int proc_set_dirty(pid_t pid, int dirty);
extern int proc_get_dirty(pid_t pid, uint32_t* flags);
#define TRACK 0x1
#define ALLOW_IDLE_EXIT 0x2
#define TRACKED 0x1
#define ALLOWS_IDLE_EXIT 0x2
#define IS_DIRTY 0x4

static int failures;

static void expect(const char* what, pid_t pid, uint32_t wanted)
{
	uint32_t flags = 0;
	int result = proc_get_dirty(pid, &flags);
	if (result != 0 || (flags & 0x7) != wanted)
	{
		printf("%s: %d, flags %#x, wanted %#x\n", what, result, flags, wanted);
		failures++;
	}
}

static void* set_and_clear(void* unused)
{
	for (int i = 0; i < 2000; i++)
	{
		proc_set_dirty(getpid(), 1);
		proc_set_dirty(getpid(), 0);
	}
	return NULL;
}

int main(void)
{
	int go[2], done[2];
	char c;
	pipe(go);
	pipe(done);

	pid_t child = fork();
	if (child == 0)
	{
		int result = proc_track_dirty(getpid(), TRACK | ALLOW_IDLE_EXIT);
		if (result != 0)
			printf("proc_track_dirty: %d (%s)\n", result, strerror(result));
		write(done[1], "t", 1);
		for (int i = 0; read(go[0], &c, 1) == 1 && c != 'q'; i++)
		{
			if (c == 'm')
			{
				pthread_t threads[4];
				for (int t = 0; t < 4; t++)
					pthread_create(&threads[t], NULL, set_and_clear, NULL);
				for (int t = 0; t < 4; t++)
					pthread_join(threads[t], NULL);
			}
			else if (c == 'f')
			{
				// (dirty itself; the grandchild is a process of its own, never tracked)
				proc_set_dirty(getpid(), 1);
				pid_t grandchild = fork();
				if (grandchild == 0)
				{
					uint32_t flags = 0;
					proc_get_dirty(getpid(), &flags);
					_exit((flags & 0x7) == 0 ? 0 : 1);
				}
				int status = 0;
				waitpid(grandchild, &status, 0);
				write(done[1], WIFEXITED(status) && WEXITSTATUS(status) == 0 ? "y" : "n", 1);
				continue;
			}
			else
				proc_set_dirty(getpid(), c == 'd');
			write(done[1], "k", 1);
		}
		_exit(0);
	}

	read(done[0], &c, 1);
	expect("tracked", child, TRACKED | ALLOWS_IDLE_EXIT);
	for (int i = 0; i < 200 && failures == 0; i++)
	{
		write(go[1], "d", 1);
		read(done[0], &c, 1);
		expect("dirty", child, TRACKED | ALLOWS_IDLE_EXIT | IS_DIRTY);
		write(go[1], "c", 1);
		read(done[0], &c, 1);
		expect("clean", child, TRACKED | ALLOWS_IDLE_EXIT);
	}
	write(go[1], "m", 1);
	read(done[0], &c, 1);
	expect("after four threads", child, TRACKED | ALLOWS_IDLE_EXIT);
	write(go[1], "f", 1);
	read(done[0], &c, 1);
	if (c != 'y')
	{
		printf("a fork's child has its parent's flags\n");
		failures++;
	}
	expect("a parent that forked", child, TRACKED | ALLOWS_IDLE_EXIT | IS_DIRTY);
	write(go[1], "q", 1);
	waitpid(child, NULL, 0);
	printf(failures ? "dirty-flag: WRONG\n" : "dirty-flag: right\n");
	return failures != 0;
}
