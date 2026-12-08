// A set-user-ID program runs with its owner as the effective user and the caller as the real one, and its children
// inherit both. Built, then made set-user-ID root (as root: chown 0:0 setuid && chmod 4755 setuid) and run as an
// ordinary user (tester, 501):
//   xcrun clang -O1 -o setuid setuid.c && sudo chown 0:0 setuid && sudo chmod 4755 setuid && ./setuid
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1), as uid 501, exit status 0 (checked 2026-12-08):
//   uid 501 euid 0 (setuid bit honoured, real user kept): right
//   child after fork: uid 501 euid 0: right
//   after seteuid(getuid()): uid 501 euid 501: right
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void)
{
	int wrong = 0;
	uid_t uid = getuid(), euid = geteuid();
	int ok = euid == 0 && uid != 0;
	printf("uid %u euid %u (setuid bit honoured, real user kept): %s\n", uid, euid, ok ? "right" : "WRONG");
	wrong += !ok;

	pid_t child = fork();
	if (child == 0)
		_exit(getuid() == uid && geteuid() == 0 ? 0 : 1);
	int status = 0;
	waitpid(child, &status, 0);
	ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
	printf("child after fork: uid %u euid 0: %s\n", uid, ok ? "right" : "WRONG");
	wrong += !ok;

	ok = seteuid(uid) == 0 && getuid() == uid && geteuid() == uid;
	printf("after seteuid(getuid()): uid %u euid %u: %s\n", getuid(), geteuid(), ok ? "right" : "WRONG");
	wrong += !ok;
	return wrong != 0;
}
