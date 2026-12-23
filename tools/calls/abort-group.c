// abort_with_payload ends the process that calls it and no other of its process group.
//
//     clang -o abort-group abort-group.c && ./abort-group
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

void abort_with_payload(uint32_t space, uint64_t code, void* payload, uint32_t size, const char* reason, uint64_t flags);

int main(void)
{
	setpgid(0, 0); // (a group of our own, so that a failure stays here)
	pid_t beside = fork();
	if (!beside)
	{
		sleep(1);
		_exit(7);
	}
	pid_t aborts = fork();
	if (!aborts)
		abort_with_payload(1, 2, NULL, 0, "abort-group's own test", 0);
	int status = 0;
	waitpid(aborts, &status, 0);
	const int by = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
	waitpid(beside, &status, 0);
	const int lived = WIFEXITED(status) && WEXITSTATUS(status) == 7;
	printf("the process that aborted ended by signal %d; its sibling %s\n", by, lived ? "lived" : "DIED TOO");
	return by && lived ? 0 : 1;
}
