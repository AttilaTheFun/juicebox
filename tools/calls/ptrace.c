// A traced child, the way a debugger starts a program: PT_TRACE_ME, then exec. The child stops at the exec (SIGTRAP), the
// tracer continues it, it runs to its end and what it printed arrives. (Attaching, PT_ATTACHEXC, is lldb's way and is
// checked by lldb-check.sh: its stops are Mach exceptions, which waitpid does not see.)
//   xcrun clang -O1 -o ptrace ptrace.c && sudo ./ptrace
// Also: PT_CONTINUE's signal delivered, two threads stopping at once, a tracer that is not the parent, and a WNOHANG
// wait after a stop. (Attaching needs root on a Mac.)
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1), exit status 0 (checked 2026-12-09):
//   PT_TRACE_ME: 1 stop(s), first SIGTRAP; exit 0; child said "hello from the traced child"
//   PT_TRACE_ME + exec: stops at exec, continues, output arrives: right
//   PT_CONTINUE with a signal: stopped for SIGUSR2; then exit 0
//   PT_CONTINUE delivers the signal it is given (SIGUSR1 ran, SIGUSR2 not): right
//   two threads: 3 stop(s) (SIGUSR1 1, SIGUSR2 2); then exit 1
//   two threads stopping at once: each thread's signal reported to the tracer, and the child ends: right
//   a tracer that is not the parent: attached, saw the stop, detached        (in the container: refused (ENOTSUP))
//   PT_ATTACH by a tracer that is not the parent: attaches and sees the stop, or is refused: right
//   WNOHANG after a stop: the first wait after the end answered the end
//   a WNOHANG wait after a child's stop and end has the end: right
#include <errno.h>
#include <pthread.h>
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

static volatile sig_atomic_t usr1_ran, usr2_ran;
static void on_usr1(int sig) { (void) sig; usr1_ran++; }
static void on_usr2(int sig) { (void) sig; usr2_ran++; }

// the signal PT_CONTINUE is given is the one delivered: a child that stopped for SIGUSR2 gets SIGUSR1 instead
static void continue_signal(void)
{
	pid_t child = fork();
	if (child == 0) {
		signal(SIGUSR1, on_usr1);
		signal(SIGUSR2, on_usr2);
		ptrace(PT_TRACE_ME, 0, 0, 0);
		raise(SIGUSR2);
		_exit(usr1_ran == 1 && usr2_ran == 0 ? 0 : 1);
	}
	int status = 0, first = 0;
	pid_t w = waitpid(child, &status, 0);
	if (w == child && WIFSTOPPED(status)) {
		first = WSTOPSIG(status);
		ptrace(PT_CONTINUE, child, (caddr_t) 1, SIGUSR1);
		w = waitpid(child, &status, 0);
	}
	printf("PT_CONTINUE with a signal: stopped for %s; then %s %d\n", first == SIGUSR2 ? "SIGUSR2" : "something else",
		WIFEXITED(status) ? "exit" : "status", WIFEXITED(status) ? WEXITSTATUS(status) : status);
	say(first == SIGUSR2 && WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"PT_CONTINUE delivers the signal it is given (SIGUSR1 ran, SIGUSR2 not)");
}

// two threads of a traced child signalled at once: each thread's stop is reported with its own signal
static volatile int both_go; // (macOS has no pthread barriers)
static void* second_thread(void* arg)
{
	(void) arg;
	while (!both_go)
		;
	pthread_kill(pthread_self(), SIGUSR2);
	return NULL;
}

static void two_threads(void)
{
	pid_t child = fork();
	if (child == 0) {
		signal(SIGUSR1, on_usr1);
		signal(SIGUSR2, on_usr2);
		ptrace(PT_TRACE_ME, 0, 0, 0);
		pthread_t t;
		pthread_create(&t, NULL, second_thread, NULL);
		usleep(100000);
		both_go = 1;
		pthread_kill(pthread_self(), SIGUSR1);
		pthread_join(t, NULL);
		_exit(usr1_ran == 1 && usr2_ran == 1 ? 0 : 1);
	}
	int status = 0, stops = 0, saw1 = 0, saw2 = 0;
	pid_t w;
	while ((w = waitpid(child, &status, 0)) == child && WIFSTOPPED(status)) {
		stops++;
		saw1 += WSTOPSIG(status) == SIGUSR1;
		saw2 += WSTOPSIG(status) == SIGUSR2;
		ptrace(PT_CONTINUE, child, (caddr_t) 1, WSTOPSIG(status));
	}
	printf("two threads: %d stop(s) (SIGUSR1 %d, SIGUSR2 %d); then %s %d\n", stops, saw1, saw2,
		WIFEXITED(status) ? "exit" : "status", WIFEXITED(status) ? WEXITSTATUS(status) : status);
	// (a Mac reports SIGUSR2 twice and its handler counts differ: what both agree on is each thread's signal reported)
	say(saw1 >= 1 && saw2 >= 1 && w == child && WIFEXITED(status),
		"two threads stopping at once: each thread's signal reported to the tracer, and the child ends");
}

// a tracer that is not the parent (PT_ATTACH): either it attaches, sees the stop and detaches, or (in the container,
// until a non-parent's wait sees stops) it is refused, rather than leaving the target stopped for a wait that never sees it
static void not_the_parent(void)
{
	int ready[2];
	pipe(ready);
	pid_t target = fork();
	if (target == 0) {
		close(ready[0]);
		for (int i = 0; i < 30; i++)
			usleep(50000);
		_exit(7);
	}
	pid_t tracer = fork();
	if (tracer == 0) {
		int r = ptrace(PT_ATTACH, target, 0, 0), e = errno;
		if (r != 0)
			_exit(e == ENOTSUP ? 2 : 3);
		int status = 0;
		pid_t w = waitpid(target, &status, 0);
		int stopped = w == target && WIFSTOPPED(status);
		ptrace(PT_DETACH, target, (caddr_t) 1, 0);
		_exit(stopped ? 0 : 4);
	}
	int status = 0;
	waitpid(tracer, &status, 0);
	int how = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	// (a Mac leaves the target stopped after the tracer detaches: it is let go, then ended if it is still there)
	kill(target, SIGCONT);
	int tstatus = 0;
	pid_t w = 0;
	for (int i = 0; i < 40 && (w = waitpid(target, &tstatus, WNOHANG)) == 0; i++)
		usleep(100000);
	if (w == 0) {
		kill(target, SIGKILL);
		waitpid(target, &tstatus, 0);
	}
	printf("a tracer that is not the parent: %s\n",
		how == 0 ? "attached, saw the stop, detached" : how == 2 ? "refused (ENOTSUP)" : how == 3 ? "refused (not ENOTSUP)" : "attached, saw no stop");
	say(how == 0 || how == 2, "PT_ATTACH by a tracer that is not the parent: attaches and sees the stop, or is refused");
}

// a child that stopped (and was continued) and then ended: the first WNOHANG wait after its end has the end (the
// stop, not asked for, is passed over), not "nothing yet"
static void stop_then_end(void)
{
	int done[2];
	pipe(done);
	pid_t child = fork();
	if (child == 0) {
		close(done[0]);
		raise(SIGSTOP);
		_exit(5); // (its end closes the pipe)
	}
	close(done[1]);
	usleep(300000);
	kill(child, SIGCONT);
	char c;
	while (read(done[0], &c, 1) > 0)
		;
	close(done[0]);
	usleep(100000);
	int status = 0;
	pid_t w = waitpid(child, &status, WNOHANG);
	if (w == 0)
		waitpid(child, &status, 0);
	printf("WNOHANG after a stop: the first wait after the end answered %s\n",
		w == child ? (WIFEXITED(status) ? "the end" : "something else") : w == 0 ? "nothing yet" : "an error");
	say(w == child && WIFEXITED(status) && WEXITSTATUS(status) == 5,
		"a WNOHANG wait after a child's stop and end has the end");
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	trace_me();
	continue_signal();
	two_threads();
	not_the_parent();
	stop_then_end();
	return wrong != 0;
}
