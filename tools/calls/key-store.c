// key-store.c: the key store that macOS' keychain has its keys wrapped by (iokitd) goes by a program's file. A program without the
// entitlement for the keychain's keys gets none, whatever it is started as and whatever becomes of its file; one for itself it gets,
// and what was changed isn't opened. Exits with 0 when all is so. (tools/calls/keychain.sh starts it, in a folder of its own)
#include <IOKit/IOKitLib.h>
#include <copyfile.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define SYSTEMS "/usr/libexec/secd" // a program that may
enum { WRAP = 10, UNWRAP = 11, KEYCHAINS = 6, ANYBODYS = 13 };
extern char** environ;

static io_connect_t store(uint32_t type)
{
	io_connect_t connection = 0;
	io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleKeyStore"));
	return service && IOServiceOpen(service, mach_task_self(), type, &connection) == 0 ? connection : 0;
}

static kern_return_t wrap(io_connect_t c, uint32_t method, uint64_t class, const void* in, size_t size, void* out, size_t* room)
{
	uint64_t which[2] = { (uint64_t) -3, class }, said = 0;
	uint32_t one = 1;
	return IOConnectCallMethod(c, method, which, 2, in, size, method == WRAP ? &said : NULL, method == WRAP ? &one : NULL, out, room);
}

// 0: it got a key of the keychain's wrapped, 1: it was refused, 2: there is no key store
static int ask(void)
{
	unsigned char key[32] = { 1, 2, 3 }, wrapped[128];
	size_t size = sizeof(wrapped);
	io_connect_t c = store(0);
	if (!c)
		return 2;
	return wrap(c, WRAP, KEYCHAINS, key, sizeof(key), wrapped, &size) == 0 ? 0 : 1;
}

static int bad;
static void is(const char* what, int right)
{
	printf("%s    %s\n", right ? "ok" : "BAD", what);
	bad += !right;
}

static pid_t start(const char* file, const char* name, const char* what)
{
	char* arguments[] = { (char*) name, (char*) what, NULL };
	pid_t pid = -1;
	return posix_spawn(&pid, file, NULL, NULL, arguments, environ) == 0 ? pid : -1;
}

static int answer(pid_t pid)
{
	int status = 0;
	return pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int main(int argc, char** argv)
{
	char me[1024];
	uint32_t room = sizeof(me);
	if (argc > 1 && !strcmp(argv[1], "ask"))
		return ask();
	if (argc > 1 && !strcmp(argv[1], "later")) // (when it is told that its file is another)
	{
		sigset_t told;
		int which;
		sigemptyset(&told);
		sigaddset(&told, SIGUSR1);
		sigprocmask(SIG_BLOCK, &told, NULL);
		close(open("ready", O_CREAT | O_WRONLY, 0600));
		sigwait(&told, &which);
		return ask();
	}
	if (_NSGetExecutablePath(me, &room) != 0)
		return 2;
	io_connect_t c = store(0);
	is("there is a key store", c != 0);
	is("a connection of another kind is refused", store(1) == 0);

	unsigned char key[32], wrapped[128], back[128];
	size_t size = sizeof(wrapped), whole = sizeof(back);
	memset(key, 0x5a, sizeof(key));
	kern_return_t result = wrap(c, WRAP, ANYBODYS, key, sizeof(key), wrapped, &size);
	is("a key for itself is wrapped, and isn't the key", result == 0 && size > sizeof(key) && !memmem(wrapped, size, key, 8));
	is("and unwrapped again", wrap(c, UNWRAP, ANYBODYS, wrapped, size, back, &whole) == 0 && whole == sizeof(key) && !memcmp(back, key, sizeof(key)));
	wrapped[size / 2] ^= 1;
	whole = sizeof(back);
	is("not when a bit was changed", wrap(c, UNWRAP, ANYBODYS, wrapped, size, back, &whole) != 0);
	whole = 4;
	wrapped[size / 2] ^= 1;
	is("nor into too little room", wrap(c, UNWRAP, ANYBODYS, wrapped, size, back, &whole) != 0);
	whole = sizeof(back);
	is("nor what is too short", wrap(c, UNWRAP, ANYBODYS, wrapped, 9, back, &whole) != 0);
	is("a call that nobody knows is refused", IOConnectCallMethod(c, 4000, NULL, 0, NULL, 0, NULL, NULL, NULL, NULL) != 0);

	is("the keychain's keys: none for this program", answer(start(me, me, "ask")) == 1);
	is("none when it is started as " SYSTEMS, answer(start(me, SYSTEMS, "ask")) == 1);
	mkdir("usr", 0755), mkdir("usr/libexec", 0755);
	is("none in a file of that name", copyfile(me, "usr/libexec/secd", NULL, COPYFILE_ALL) == 0 && answer(start("usr/libexec/secd", SYSTEMS, "ask")) == 1);
	is("none through a link of that name", symlink(me, "secd") == 0 && answer(start("./secd", SYSTEMS, "ask")) == 1);
	// (one that runs, and then has the system's program where its file was)
	pid_t pid = copyfile(me, "own", NULL, COPYFILE_ALL) == 0 && copyfile(SYSTEMS, "other", NULL, COPYFILE_ALL) == 0 ? start("./own", "./own", "later") : -1;
	for (int i = 0; i < 1000 && access("ready", F_OK) != 0; i++)
		usleep(10000);
	int replaced = rename("other", "own");
	if (pid > 0)
		kill(pid, SIGUSR1);
	is("none after its file was replaced by that program", answer(pid) == 1 && replaced == 0);
	return bad != 0;
}
