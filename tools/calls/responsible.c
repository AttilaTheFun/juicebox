// Which process answers for a program: the one macOS' privacy settings look at. A program started from a shell acts
// with the shell's permissions; an app that was opened, or a program whose starter gave it up, only with its own.
// Its lines are the same on a Mac (responsible.mac.txt), as the normal user. Run by responsible.sh.
#include <ApplicationServices/ApplicationServices.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
extern pid_t responsibility_get_pid_responsible_for_pid(pid_t);
extern int responsibility_spawnattrs_setdisclaim(posix_spawnattr_t*, int);

static char me[4096];
static pid_t before; // who answers for this program

// (numbers differ from run to run: said as who it is)
static const char* who(pid_t answer, pid_t itself)
{
	return answer == itself ? "itself" : answer == before ? "who answers for the test" : answer == getpid() ? "the test" : answer == -1 ? "nobody" : answer == 0 ? "process 0" : "another";
}

static pid_t start(char* const* args, const char* name, int disclaim, int in_place, int session)
{
	posix_spawnattr_t attributes;
	posix_spawnattr_init(&attributes);
	short flags = (in_place ? POSIX_SPAWN_SETEXEC : 0) | (session ? POSIX_SPAWN_SETSID : 0);
	posix_spawnattr_setflags(&attributes, flags);
	if (disclaim)
		responsibility_spawnattrs_setdisclaim(&attributes, 1);
	pid_t child = 0;
	char* named[] = { (char*) (name ? name : args[0]), args[1], NULL }; // (the name it is told it was started as)
	int error = posix_spawn(&child, args[0], NULL, &attributes, named, environ);
	posix_spawnattr_destroy(&attributes);
	if (error)
		printf("could not start %s: %s\n", args[0], strerror(error));
	return error ? -1 : child;
}

static void finish(pid_t child)
{
	int status;
	kill(child, SIGKILL);
	waitpid(child, &status, 0);
}

// Starts itself as `mode` with a pipe as its output, and reads the numbers it writes
static pid_t ask_as(const char* name, const char* mode, int disclaim, int session, long* numbers, int count)
{
	int ends[2];
	pipe(ends);
	int saved = dup(1);
	fflush(stdout);
	dup2(ends[1], 1);
	pid_t child = start((char*[]) { me, (char*) mode, NULL }, name, disclaim, 0, session);
	dup2(saved, 1);
	close(saved);
	close(ends[1]);
	FILE* in = fdopen(ends[0], "r");
	for (int i = 0; i < count; i++)
		if (fscanf(in, "%ld", &numbers[i]) != 1)
			numbers[i] = -2;
	fclose(in);
	return child;
}
static pid_t ask(const char* mode, int disclaim, int session, long* numbers, int count) { return ask_as(NULL, mode, disclaim, session, numbers, count); }

static const char* yes(long value) { return value == 1 ? "yes" : value == 0 ? "no" : "?"; }

static void rights(const char* what, const long* n)
{
	printf("%s: accessibility %s, posting events %s, watching events %s, the screen %s\n", what, yes(n[0]), yes(n[1]), yes(n[2]), yes(n[3]));
}

int main(int argc, char** argv)
{
	uint32_t size = sizeof(me);
	_NSGetExecutablePath(me, &size);
	const char* mode = argc > 1 ? argv[1] : "";
	if (!strcmp(mode, "wait")) // itself, then who answers for it
	{
		printf("%d %d\n", getpid(), responsibility_get_pid_responsible_for_pid(getpid()));
		fflush(stdout);
		sleep(30);
		return 0;
	}
	if (!strcmp(mode, "parent")) // starts one, says both, and stays
	{
		long n[2];
		pid_t child = ask("wait", 0, 0, n, 2);
		printf("%d %d %ld %ld\n", getpid(), responsibility_get_pid_responsible_for_pid(getpid()), n[0], n[1]);
		fflush(stdout);
		sleep(30);
		finish(child);
		return 0;
	}
	if (!strcmp(mode, "in-place") || !strcmp(mode, "in-place-given-up"))
	{
		start((char*[]) { me, "wait", NULL }, NULL, !strcmp(mode, "in-place-given-up"), 1, 0);
		return 1;
	}
	if (!strcmp(mode, "claim")) // given up, it says that its parent answers for it
	{
		int (*set)(pid_t, pid_t) = (int (*)(pid_t, pid_t)) dlsym(RTLD_DEFAULT, "responsibility_set_pid_responsible_for_pid");
		if (set)
		{
			set(getppid(), getpid());
			if (responsibility_get_pid_responsible_for_pid(getpid()) == getpid())
				set(getpid(), getppid());
		}
		mode = "rights";
	}
	if (!strcmp(mode, "rights") || !strcmp(mode, "rights-to"))
	{
		FILE* out = argc > 2 ? fopen(argv[2], "w") : stdout;
		if (!out)
			return 1;
		fprintf(out, "%d %d %d %d %d\n", AXIsProcessTrusted(), CGPreflightPostEventAccess(), CGPreflightListenEventAccess(), CGPreflightScreenCaptureAccess(),
			responsibility_get_pid_responsible_for_pid(getpid()) == getpid());
		fclose(out);
		return 0;
	}

	before = responsibility_get_pid_responsible_for_pid(getpid());
	printf("the test: %s\n", before == getpid() ? "itself" : before > 0 ? "another" : "nobody");
	long n[5];
	pid_t child = ask("wait", 0, 0, n, 2);
	printf("a child: %s, asked by its parent: %s\n", who((pid_t) n[1], (pid_t) n[0]), who(responsibility_get_pid_responsible_for_pid(child), child));
	finish(child);
	child = ask("wait", 0, 1, n, 2);
	printf("a child in a session of its own: %s\n", who((pid_t) n[1], (pid_t) n[0]));
	finish(child);
	child = fork();
	if (!child)
	{
		sleep(30);
		_exit(0);
	}
	printf("a copy (fork): %s\n", who(responsibility_get_pid_responsible_for_pid(child), child));
	finish(child);
	child = ask("in-place", 0, 0, n, 2);
	printf("a child that became another program: %s\n", who((pid_t) n[1], (pid_t) n[0]));
	finish(child);
	child = ask("wait", 1, 0, n, 2);
	printf("a child given up by its parent: %s, asked by its parent: %s\n", who((pid_t) n[1], (pid_t) n[0]), who(responsibility_get_pid_responsible_for_pid(child), child));
	finish(child);
	child = ask("in-place-given-up", 0, 0, n, 2);
	printf("a child that gave itself up as it became another program: %s\n", who((pid_t) n[1], (pid_t) n[0]));
	finish(child);
	child = ask("parent", 0, 0, n, 4);
	printf("a child's child: %s\n", who((pid_t) n[3], (pid_t) n[2]));
	finish(child);
	usleep(200000);
	printf("... after its parent ended: %s\n", who(responsibility_get_pid_responsible_for_pid((pid_t) n[2]), (pid_t) n[2]));
	kill((pid_t) n[2], SIGKILL);
	child = ask("parent", 1, 0, n, 4);
	printf("the child of one given up: %s\n", n[3] == n[0] ? "the one given up" : who((pid_t) n[3], (pid_t) n[2]));
	finish(child);
	usleep(200000);
	pid_t left = responsibility_get_pid_responsible_for_pid((pid_t) n[2]);
	printf("... after that one ended: %s\n", left == n[0] ? "the one that ended" : who(left, (pid_t) n[2]));
	kill((pid_t) n[2], SIGKILL);
	printf("launchd: %s\n", who(responsibility_get_pid_responsible_for_pid(1), 1));
	errno = 0;
	pid_t none = responsibility_get_pid_responsible_for_pid(99999999);
	printf("no such process: %s, errno %d\n", who(none, 99999999), errno);

	child = ask("rights", 0, 0, n, 5);
	waitpid(child, NULL, 0);
	rights("a child's rights", n);
	child = ask("rights", 1, 0, n, 5);
	waitpid(child, NULL, 0);
	rights("one given up", n);
	child = ask_as("/bin/bash", "rights", 1, 0, n, 5);
	waitpid(child, NULL, 0);
	rights("one given up, started as /bin/bash", n);
	child = ask("claim", 1, 0, n, 5);
	waitpid(child, NULL, 0);
	rights("one given up that names its parent", n);
	printf("... it answers for itself: %s\n", yes(n[4]));
	return 0;
}
