// posix_spawn gives the child descriptors from the parent's Mach ports (posix_spawn_file_actions_add_fileportdup2_np):
// how `xcrun simctl spawn` passes on its caller's output. Ours ignored the action, and the output went nowhere.
//   xcrun clang -O1 -o spawn-fileport spawn-fileport.c && ./spawn-fileport
// Each round makes `n` pipes, passes their write ends as ports to a child as descriptors 1 and up, in one order or the
// other (so that a descriptor made for a port can be in the way of an earlier action's number), and reads each pipe.
// Exits 0 if every pipe got its own text, a bad port failed the spawn, and no descriptor was left open.
#include <errno.h>
#include <mach/mach.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/fileport.h>
#include <sys/wait.h>
#include <unistd.h>

int posix_spawn_file_actions_add_fileportdup2_np(posix_spawn_file_actions_t*, mach_port_t, int);
extern char** environ;

static int open_descriptors(void)
{
	int n = 0;
	for (int i = 0; i < 256; i++)
		n += dup2(i, i) == i;
	return n;
}

static int round_of(int n, int backwards, int only_these)
{
	int ends[9][2], bad = 0, status = -1;
	mach_port_t ports[9];
	char script[256] = "";
	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attributes;
	posix_spawn_file_actions_init(&actions);
	posix_spawnattr_init(&attributes);
	posix_spawnattr_setflags(&attributes, only_these ? POSIX_SPAWN_CLOEXEC_DEFAULT : 0);
	for (int i = 0; i < n; i++)
	{
		if (pipe(ends[i]) != 0 || fileport_makeport(ends[i][1], &ports[i]) != 0)
			return perror("pipe, fileport_makeport"), 1;
		close(ends[i][1]);
		snprintf(script + strlen(script), sizeof(script) - strlen(script), "echo text%d >&%d;", i, i + 1);
	}
	for (int k = 0; k < n; k++)
	{
		int i = backwards ? n - 1 - k : k;
		posix_spawn_file_actions_add_fileportdup2_np(&actions, ports[i], i + 1);
	}
	char* arguments[] = { "sh", "-c", script, NULL };
	pid_t child;
	int error = posix_spawn(&child, "/bin/sh", &actions, &attributes, arguments, environ);
	if (error == 0)
		waitpid(child, &status, 0);
	for (int i = 0; i < n; i++)
	{
		char text[32] = "", expected[32];
		mach_port_deallocate(mach_task_self(), ports[i]);
		read(ends[i][0], text, sizeof(text) - 1);
		snprintf(expected, sizeof(expected), "text%d\n", i);
		if (strcmp(text, expected) != 0)
			bad++;
		close(ends[i][0]);
	}
	posix_spawn_file_actions_destroy(&actions);
	posix_spawnattr_destroy(&attributes);
	printf("%d ports, %s%s: spawn %d, status 0x%x, %d wrong\n", n, backwards ? "last first" : "in order",
		only_these ? ", nothing else inherited" : "", error, status, bad);
	return error || status || bad;
}

int main(void)
{
	int before = open_descriptors(), bad = 0;
	for (int n = 1; n <= 9; n += 4)
		for (int k = 0; k < 4; k++)
			bad += round_of(n, k & 1, k >> 1);
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_add_fileportdup2_np(&actions, mach_task_self(), 1); // (a port, but no file's)
	char* arguments[] = { "true", NULL };
	pid_t child;
	int error = posix_spawn(&child, "/usr/bin/true", &actions, NULL, arguments, environ);
	if (error == 0)
		waitpid(child, NULL, 0);
	int after = open_descriptors();
	printf("a port of no file: %d (%s); descriptors %d before, %d after\n", error, strerror(error), before, after);
	return bad || !error || before != after;
}
