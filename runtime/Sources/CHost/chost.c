// juicebox: see include/chost.h.
#define _GNU_SOURCE
#include "chost.h"
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <spawn.h>
#include <unistd.h>

int chost_pin_first_cpus(int count) {
	cpu_set_t allowed, wanted;
	if (count <= 0 || sched_getaffinity(0, sizeof(allowed), &allowed) != 0)
		return -1;
	if (CPU_COUNT(&allowed) <= count)
		return 0;
	CPU_ZERO(&wanted);
	int taken = 0;
	for (int cpu = 0; cpu < CPU_SETSIZE && taken < count; cpu++)
		if (CPU_ISSET(cpu, &allowed)) {
			CPU_SET(cpu, &wanted);
			taken++;
		}
	return sched_setaffinity(0, sizeof(wanted), &wanted) == 0 ? taken : -1;
}

pid_t chost_spawn_session(const char* path, char* const argv[], char* const envp[], const char* output) {
	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attributes;
	pid_t pid = -1;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 1, output, O_WRONLY | O_CREAT | O_APPEND, 0644);
	posix_spawn_file_actions_adddup2(&actions, 1, 2);
	posix_spawnattr_init(&attributes);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
	int error = posix_spawn(&pid, path, &actions, &attributes, argv, envp);
	posix_spawn_file_actions_destroy(&actions);
	posix_spawnattr_destroy(&attributes);
	if (error != 0) {
		errno = error;
		return -1;
	}
	return pid;
}
