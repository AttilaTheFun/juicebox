// A traced child, the way a debugger starts a program: PT_TRACE_ME, then exec. The child stops at the exec (SIGTRAP), the
// tracer continues it, it runs to its end and what it printed arrives. (Attaching, PT_ATTACHEXC, is lldb's way and is
// checked by lldb-check.sh: its stops are Mach exceptions, which waitpid does not see.)
//   xcrun clang -O1 -o ptrace ptrace.c && ./ptrace
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1), exit status 0 (checked 2026-12-09):
//   PT_TRACE_ME: 1 stop(s), first SIGTRAP; exit 0; child said "hello from the traced child"
//   PT_TRACE_ME + exec: stops at exec, continues, output arrives: right
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static int wrong;

static void say(int ok, const char* what)
{
	printf("%s: %s\n", what, ok ? "right" : "WRONG");
	wrong += !ok;
}

static void trace_me(void)
{
	int out[2];
	pipe(out);
	pid_t child = fork();
	if (child == 0) {
		dup2(out[1], 1);
		close(out[0]);
		ptrace(PT_TRACE_ME, 0, 0, 0);
		execl("/bin/echo", "echo", "hello from the traced child", (char*) NULL);
		_exit(127);
	}
	close(out[1]);
	int status = 0, stops = 0, trap_at_exec = 0;
	pid_t w;
	while ((w = waitpid(child, &status, 0)) == child && WIFSTOPPED(status)) {
		stops++;
		if (stops == 1 && WSTOPSIG(status) == SIGTRAP)
			trap_at_exec = 1;
		ptrace(PT_CONTINUE, child, (caddr_t) 1, WSTOPSIG(status) == SIGTRAP ? 0 : WSTOPSIG(status));
	}
	if (w != child || !WIFEXITED(status))
		printf("PT_TRACE_ME: waitpid %d (%s), status 0x%x: %s\n", (int) w, w < 0 ? strerror(errno) : "ok", status,
			WIFSIGNALED(status) ? "ended by a signal" : WIFSTOPPED(status) ? "stopped" : "?");
	char line[128] = { 0 };
	read(out[0], line, sizeof(line) - 1);
	close(out[0]);
	printf("PT_TRACE_ME: %d stop(s), first %s; exit %d; child said \"%.*s\"\n", stops, trap_at_exec ? "SIGTRAP" : "not SIGTRAP",
		WIFEXITED(status) ? WEXITSTATUS(status) : -1, (int) strcspn(line, "\n"), line);
	say(trap_at_exec && WIFEXITED(status) && WEXITSTATUS(status) == 0 && strstr(line, "hello") != NULL,
		"PT_TRACE_ME + exec: stops at exec, continues, output arrives");
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	trace_me();
	return wrong != 0;
}
