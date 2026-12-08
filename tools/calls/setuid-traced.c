// A traced process doesn't take a set-user-ID program's IDs at exec: a debugger attached to it can't gain them. Runs
// ./setuid (setuid.c, made set-user-ID root) traced (PT_TRACE_ME, then exec), continues it at each stop, and reads the
// effective user ID it ran with from its first line.
//   xcrun clang -O1 -o setuid-traced setuid-traced.c && ./setuid-traced      (as uid 501, ./setuid set-user-ID root)
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1), as uid 501, exit status 0:
//   untraced: euid 0; traced: euid 501: right
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <unistd.h>

static int run(int traced)
{
	int out[2];
	pipe(out);
	pid_t child = fork();
	if (child == 0) {
		dup2(out[1], 1);
		close(out[0]);
		if (traced)
			ptrace(PT_TRACE_ME, 0, 0, 0);
		execl("./setuid", "./setuid", (char*) NULL);
		_exit(127);
	}
	close(out[1]);
	int status;
	while (waitpid(child, &status, 0) == child && WIFSTOPPED(status))
		ptrace(PT_CONTINUE, child, (caddr_t) 1, WSTOPSIG(status) == SIGTRAP ? 0 : WSTOPSIG(status));
	char line[256] = { 0 };
	read(out[0], line, sizeof(line) - 1);
	close(out[0]);
	unsigned uid = 0, euid = 0;
	if (sscanf(line, "uid %u euid %u", &uid, &euid) != 2)
		return -1;
	return (int) euid;
}

int main(void)
{
	int untraced = run(0), traced = run(1);
	int ok = untraced == 0 && traced == (int) getuid() && getuid() != 0;
	printf("untraced: euid %d; traced: euid %d: %s\n", untraced, traced, ok ? "right" : "WRONG");
	return !ok;
}
