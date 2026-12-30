// Which user and group IDs a process may take. Run as root (sudo): each case is a child of its own that
// first becomes what it is to be. Prints a line per call; user-ids.sh compares them with a Mac's.
#include <errno.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>
static void ids(const char* what, int r) { printf("  %s = %d%s, uid %d euid %d gid %d egid %d\n", what, r, r ? errno == EPERM ? " EPERM" : " other error" : "", getuid(), geteuid(), getgid(), getegid()); }
#define TRY(call) do { errno = 0; int r = call; ids(#call, r); } while (0)
#define CASE(name, ...) do { printf("%s\n", name); fflush(stdout); if (fork() == 0) { __VA_ARGS__; fflush(stdout); _exit(0); } wait(0); } while (0)
int main(void)
{
	setvbuf(stdout, 0, _IOLBF, 0);
	if (geteuid() != 0) { printf("run as root\n"); return 2; }
	CASE("a user", TRY(setgid(20)); TRY(setuid(501)); TRY(setuid(0)); TRY(seteuid(0)); TRY(setreuid(0, 0)); TRY(setreuid(-1, 0)); TRY(setuid(502)); TRY(setgid(0)); TRY(setegid(80)); TRY(setregid(0, 0)); TRY(setuid(501)); TRY(seteuid(501)); TRY(setgid(20)));
	CASE("root for a while as a user", TRY(seteuid(501)); TRY(seteuid(502)); TRY(setgid(20)); TRY(seteuid(0)); TRY(seteuid(502)); TRY(setuid(0)); TRY(seteuid(501)); TRY(setuid(501)); TRY(seteuid(0)));
	CASE("setreuid", TRY(setreuid(0, 501)); TRY(seteuid(0)); TRY(setreuid(-1, 501)); TRY(seteuid(0)); TRY(setreuid(501, 501)); TRY(setreuid(0, 0)));
	CASE("setreuid both", TRY(setregid(20, 20)); TRY(setreuid(501, 501)); TRY(setreuid(501, 0)); TRY(seteuid(0)); TRY(setregid(0, 20)));
	CASE("a child keeps the way back", TRY(seteuid(501)); if (fork() == 0) { TRY(seteuid(0)); fflush(stdout); _exit(0); } wait(0));
	CASE("the user it already is, as loginwindow asks", TRY(seteuid(501)); TRY(seteuid(501)); TRY(setuid(501)); TRY(seteuid(0)));
	CASE("a program started as a user has none", TRY(setegid(20)); TRY(seteuid(501)); execl("/usr/bin/python3", "python3", "-c", "import os\nfor f, i in ((os.seteuid, 0), (os.setuid, 0)):\n  try: f(i); r = 'allowed'\n  except OSError as e: r = str(e)\n  print('  after exec:', f.__name__, i, r, os.getresuid() if hasattr(os, 'getresuid') else (os.getuid(), os.geteuid()))", NULL); perror("exec"));
	return 0;
}
