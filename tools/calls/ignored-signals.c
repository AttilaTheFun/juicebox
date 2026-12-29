// ignored-signals.c: a signal a program ignores is still ignored in the program it execs or spawns, one with a handler
// is back at its default, posix_spawn's POSIX_SPAWN_SETSIGDEF sets defaults, and an exec that fails changes nothing.
// Then what that is for: a shell with `trap '' TERM` whose child outlives a SIGTERM, and a signal sent to one process
// that reaches no other. Prints the same on a Mac.
//   cc -o ignored-signals ignored-signals.c && ./ignored-signals
#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;
static const char *self;
static int wrong;

static void handler(int s) { (void) s; }

// i ignored, d default, h handler, - for the signals nobody can set
static void dispositions(char out[33]) {
	for (int s = 1; s < 32; s++) {
		struct sigaction a;
		if (s == SIGKILL || s == SIGSTOP || sigaction(s, 0, &a) != 0) out[s - 1] = '-';
		else out[s - 1] = a.sa_handler == SIG_IGN ? 'i' : a.sa_handler == SIG_DFL ? 'd' : 'h';
	}
	out[31] = 0;
}

static const int ignored[] = {SIGHUP, SIGINT, SIGQUIT, SIGPIPE, SIGALRM, SIGTERM, SIGTSTP, SIGCHLD, SIGTTIN, SIGTTOU, SIGWINCH, SIGUSR1};
#define COUNT (sizeof ignored / sizeof *ignored)

static void expected(char out[33], int with_ignored, int with_handler) {
	memset(out, 'd', 31); out[31] = 0; out[SIGKILL - 1] = out[SIGSTOP - 1] = '-';
	for (size_t i = 0; with_ignored && i < COUNT; i++) out[ignored[i] - 1] = 'i';
	if (with_handler) out[SIGUSR2 - 1] = 'h';
}

static void check(const char *what, const char *got, const char *want) {
	int ok = strcmp(got, want) == 0;
	printf("%-34s %s%s%s\n", what, got, ok ? "" : "  WRONG, expected ", ok ? "" : want);
	wrong += !ok;
}

// `self show` started in one of the ways, and what it says
static void started(const char *what, int way, int with_ignored) {
	int p[2]; pipe(p); fflush(stdout);
	char *args[] = {(char *) self, "show", 0}; pid_t child = 0;
	posix_spawnattr_t attr; posix_spawnattr_init(&attr);
	sigset_t all; sigfillset(&all); posix_spawnattr_setsigdefault(&attr, &all);
	short flags = way == 2 || way == 4 ? POSIX_SPAWN_SETSIGDEF : 0;
	if (way >= 3) flags |= POSIX_SPAWN_SETEXEC;
	posix_spawnattr_setflags(&attr, flags);
	if (way == 1 || way == 2) {
		posix_spawn_file_actions_t f; posix_spawn_file_actions_init(&f); posix_spawn_file_actions_adddup2(&f, p[1], 1);
		if (posix_spawn(&child, self, &f, &attr, args, environ)) { printf("%s: no spawn\n", what); wrong++; return; }
	} else if (!(child = fork())) {
		dup2(p[1], 1);
		if (way == 0) execv(self, args); else posix_spawn(0, self, 0, &attr, args, environ);
		_exit(3);
	}
	close(p[1]); char got[33] = {0}, want[33]; size_t n = 0; ssize_t r;
	while (n < 32 && (r = read(p[0], got + n, 32 - n)) > 0) n += r;
	close(p[0]); waitpid(child, 0, 0); expected(want, with_ignored, 0); check(what, got, want);
}

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

// /bin/sh -c script, SIGTERM to the shell alone once the script says on descriptor 3 that its traps are set (and a moment
// later, for the command after that to begin): whether it ran its 3 seconds, and how it ended
static void shell(const char *script, const char *want) {
	int ready[2]; char c; fflush(stdout); pipe(ready); double start = now(); pid_t child = fork();
	if (!child) { setpgid(0, 0); dup2(ready[1], 3); execl("/bin/sh", "sh", "-c", script, (char *) 0); _exit(3); }
	close(ready[1]); read(ready[0], &c, 1); close(ready[0]);
	usleep(300000); kill(child, SIGTERM); int status = 0; waitpid(child, &status, 0);
	char got[80];
	snprintf(got, sizeof got, "%s, %s %d", now() - start >= 3 ? "3 s" : "at once", WIFSIGNALED(status) ? "signal" : "exit", WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
	check(script, got, want);
}

int main(int argc, char **argv) {
	char got[33], want[33]; self = argv[0];
	if (argc > 1) { dispositions(got); write(1, got, 31); return 0; }
	for (int s = 1; s < 32; s++) signal(s, SIG_DFL);
	started("nothing ignored, exec", 0, 0);
	shell("echo >&3; sleep 3; exit 7", "at once, signal 15");
	shell("trap '' TERM; echo >&3; sleep 3; exit 7", "3 s, exit 7");
	shell("trap '' TERM; echo >&3; exec sleep 3", "3 s, exit 0");
	shell("trap 'exit 5' TERM; echo >&3; sleep 3; exit 7", "3 s, exit 5"); // the shell alone gets it, and waits for its child
	for (size_t i = 0; i < COUNT; i++) if (ignored[i] != SIGCHLD) signal(ignored[i], SIG_IGN);
	signal(SIGCHLD, SIG_IGN); signal(SIGUSR2, handler);
	started("fork and exec", 0, 1);
	started("posix_spawn", 1, 1);
	started("posix_spawn, defaults", 2, 0);
	started("posix_spawn as an exec", 3, 1);
	started("posix_spawn as an exec, defaults", 4, 0);
	char *args[] = {"none", 0}; posix_spawnattr_t attr; posix_spawnattr_init(&attr);
	sigset_t all; sigfillset(&all); posix_spawnattr_setsigdefault(&attr, &all);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETEXEC);
	execv("/dev/null/none", args); posix_spawn(0, "/dev/null/none", 0, &attr, args, environ);
	// (a file the exec itself refuses, after everything before it is done)
	char junk[] = "/tmp/ignored-signals.XXXXXX"; int fd = mkstemp(junk); write(fd, "\177ELF\0\0\0\0junk", 12); fchmod(fd, 0755); close(fd);
	execv(junk, args); posix_spawn(0, junk, 0, &attr, args, environ); unlink(junk);
	for (size_t i = 0; i < COUNT; i++) kill(getpid(), ignored[i]);
	dispositions(got); expected(want, 1, 1); check("after an exec that failed", got, want);
	puts(wrong ? "WRONG" : "right");
	return wrong != 0;
}
