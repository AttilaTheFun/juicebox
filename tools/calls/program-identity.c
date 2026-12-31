// Which program does the system take a process for? Two programs of this file's own, "one" and "two", each signed with a name and
// an entitlement of its own, are started under names and in ways of every kind, and moved, replaced and removed while they run.
// Asked each time, of one that runs: its path, its signing name, its entitlement, its code's hash, its UUID, and Security's
// answers about it. Compared with a Mac's lines by program-identity.sh, which builds and signs the two.
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/clonefile.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
extern int csops(pid_t, unsigned int, void*, size_t);
typedef struct __SecTask* SecTaskRef;
extern SecTaskRef SecTaskCreateFromSelf(CFAllocatorRef);
extern CFTypeRef SecTaskCopyValueForEntitlement(SecTaskRef, CFStringRef, CFErrorRef*);

// (a Mac doesn't start a program with an entitlement that it doesn't know, unless a certificate stands behind it; these two are
// anybody's)
#define ONE "com.apple.security.cs.allow-jit"
#define TWO "com.apple.security.cs.allow-unsigned-executable-memory"

#ifdef PROGRAM
__attribute__((used)) static const char program[] = "program " PROGRAM; // (so that the two have UUIDs of their own)

// "one" or "two": says what it takes itself for, then waits for its input to end. With "become" and a path, it becomes that
// program; with "fork", its child is asked about.
int main(int argc, char** argv)
{
	const char* what = getenv("WHAT");
	if (what && strncmp(what, "become ", 7) == 0)
	{
		char* arguments[] = { "/bin/ls", NULL };
		char path[1024];
		snprintf(path, sizeof(path), "%s", what + 7);
		unsetenv("WHAT");
		execv(path, arguments);
		return 9;
	}
	if (what && strcmp(what, "fork") == 0)
	{
		pid_t child = fork();
		if (child)
			return waitpid(child, NULL, 0) == child ? 0 : 9;
	}
	SecTaskRef task = SecTaskCreateFromSelf(NULL);
	CFTypeRef first = task ? SecTaskCopyValueForEntitlement(task, CFSTR(ONE), NULL) : NULL;
	CFTypeRef second = task ? SecTaskCopyValueForEntitlement(task, CFSTR(TWO), NULL) : NULL;
	const char* name = first && second ? "both" : first ? "one" : second ? "two" : "none";
	dprintf(1, "%d %s\n", getpid(), name);
	char byte;
	while (read(0, &byte, 1) > 0)
		;
	return 0;
}
#else

static char folder[1024];     // where the programs are, whole
static uint8_t hashes[2][20]; // one's and two's
static uint8_t uuids[2][16];

static const char* tidy(const char* path)
{
	static char room[1200];
	if (strncmp(path, folder, strlen(folder)) == 0)
		snprintf(room, sizeof(room), "…%s", path + strlen(folder));
	else if (strncmp(folder, "/private", 8) == 0 && strncmp(path, folder + 8, strlen(folder) - 8) == 0)
		snprintf(room, sizeof(room), "(without /private) …%s", path + strlen(folder) - 8);
	else
		return path;
	return room;
}

static const char* whose(const void* is, const void* those, size_t size)
{
	return memcmp(is, those, size) == 0 ? "one's" : memcmp(is, (const char*) those + size, size) == 0 ? "two's" : "another's";
}

static void text(CFTypeRef value, char* room, size_t size)
{
	snprintf(room, size, "none");
	if (value && CFGetTypeID(value) == CFStringGetTypeID())
		CFStringGetCString(value, room, size, kCFStringEncodingUTF8);
}

static void security(pid_t pid)
{
	CFNumberRef number = CFNumberCreate(NULL, kCFNumberIntType, &pid);
	CFDictionaryRef asked = CFDictionaryCreate(NULL, (const void**) &kSecGuestAttributePid, (const void**) &number, 1,
		&kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	SecCodeRef code = NULL;
	OSStatus status = SecCodeCopyGuestWithAttributes(NULL, asked, 0, &code);
	if (status)
	{
		printf("   Security: finds no such code, %d\n", status);
		return;
	}
	printf("   Security: valid %d", SecCodeCheckValidity(code, 0, NULL));
	for (int i = 0; i < 2; i++)
	{
		SecRequirementRef requirement = NULL;
		SecRequirementCreateWithString(i ? CFSTR("identifier \"dev.juicebox.two\"") : CFSTR("identifier \"dev.juicebox.one\""), 0, &requirement);
		printf(", as %s %d", i ? "two" : "one", SecCodeCheckValidity(code, 0, requirement));
	}
	CFURLRef url = NULL;
	SecStaticCodeRef file = NULL;
	char path[1024] = "";
	status = SecCodeCopyStaticCode(code, 0, &file);
	if (status == 0 && (status = SecCodeCopyPath(file, 0, &url)) == 0)
		CFURLGetFileSystemRepresentation(url, true, (UInt8*) path, sizeof(path));
	if (status)
		printf(", its file: %d\n", status);
	else
	{
		CFDictionaryRef information = NULL;
		char name[256];
		status = SecCodeCopySigningInformation((SecStaticCodeRef) code, kSecCSDynamicInformation | kSecCSSigningInformation, &information);
		text(information ? CFDictionaryGetValue(information, kSecCodeInfoIdentifier) : NULL, name, sizeof(name));
		printf(", its file %s, its name %s\n", tidy(path), name);
	}
}

// the string after a csops answer's header
static void said(pid_t pid, unsigned operation, char* room, size_t size)
{
	char answer[4096] = "";
	if (csops(pid, operation, answer, sizeof(answer) - 1) != 0)
	{
		snprintf(room, size, "(errno %d)", errno);
		return;
	}
	const char* at = answer + 8;
	if (operation == 7)
		snprintf(room, size, "%s", strstr(at, "<key>" ONE "</key>") ? "one" : strstr(at, "<key>" TWO "</key>") ? "two" : "none");
	else
		snprintf(room, size, "%s", at);
}

static void look(pid_t pid)
{
	char path[PROC_PIDPATHINFO_MAXSIZE] = "", name[256], right[256], short_name[256] = "";
	errno = 0;
	if (proc_pidpath(pid, path, sizeof(path)) <= 0)
		snprintf(path, sizeof(path), "none, errno %d", errno);
	said(pid, 11, name, sizeof(name));
	said(pid, 7, right, sizeof(right));
	proc_name(pid, short_name, sizeof(short_name));
	printf("   its path %s\n   signed as %s, entitled as %s, ps' name %s\n", tidy(path), name, right, short_name);
	uint8_t hash[20], uuid[56] = { 0 };
	if (csops(pid, 5, hash, sizeof(hash)) != 0)
		printf("   its hash: errno %d", errno);
	else
		printf("   its hash %s", whose(hash, hashes, 20));
	int got = proc_pidinfo(pid, 17 /* PROC_PIDUNIQIDENTIFIERINFO */, 0, uuid, sizeof(uuid));
	printf(", its UUID %s\n", got >= 16 ? whose(uuid, uuids, 16) : "not said");
	// what it was started as, as the system keeps it
	static char arguments[65536];
	size_t length = sizeof(arguments);
	int asked[3] = { CTL_KERN, KERN_PROCARGS2, pid };
	if (sysctl(asked, 3, arguments, &length, NULL, 0) != 0)
		printf("   its arguments: errno %d\n", errno);
	else
	{
		const char* first = arguments + 4;
		const char* next = first + strlen(first);
		while (next < arguments + length && !*next)
			next++;
		printf("   its arguments: of %s", tidy(first));
		printf(", first \"%s\"\n", *(int*) arguments ? tidy(next) : "");
	}
	security(pid);
}

struct running { pid_t starter, pid; int in, out; };

// started by posix_spawn or fork and execv, with that first argument
static struct running start(const char* path, const char* first, int by_exec, const char* what)
{
	struct running it = { 0 };
	int in[2], out[2];
	pipe(in);
	pipe(out);
	fcntl(in[1], F_SETFD, FD_CLOEXEC);
	fcntl(out[0], F_SETFD, FD_CLOEXEC);
	if (what)
		setenv("WHAT", what, 1);
	char* arguments[] = { (char*) first, first ? "an argument" : NULL, NULL };
	int error = 0;
	if (by_exec)
	{
		int told[2];
		pipe(told);
		fcntl(told[1], F_SETFD, FD_CLOEXEC);
		it.pid = fork();
		if (it.pid == 0)
		{
			dup2(in[0], 0);
			dup2(out[1], 1);
			close(in[0]);
			close(out[1]);
			execv(path, arguments);
			error = errno;
			write(told[1], &error, sizeof(error));
			_exit(9);
		}
		close(told[1]);
		if (read(told[0], &error, sizeof(error)) <= 0)
			error = 0;
		close(told[0]);
	}
	else
	{
		posix_spawn_file_actions_t actions;
		posix_spawn_file_actions_init(&actions);
		posix_spawn_file_actions_adddup2(&actions, in[0], 0);
		posix_spawn_file_actions_adddup2(&actions, out[1], 1);
		posix_spawn_file_actions_addclose(&actions, in[0]);
		posix_spawn_file_actions_addclose(&actions, out[1]);
		error = posix_spawn(&it.pid, path, &actions, NULL, arguments, environ);
		posix_spawn_file_actions_destroy(&actions);
	}
	unsetenv("WHAT");
	close(in[0]);
	close(out[1]);
	it.starter = it.pid;
	it.in = in[1];
	it.out = out[0];
	char line[128] = "";
	for (size_t at = 0; !error && at < sizeof(line) - 1 && read(it.out, line + at, 1) == 1 && line[at] != '\n'; at++)
		;
	char name[64] = "";
	int pid = 0;
	if (error)
		printf("   not started: errno %d\n", error);
	else if (sscanf(line, "%d %63s", &pid, name) == 2)
		printf("   it says: entitled as %s\n", name);
	else
		printf("   it says nothing\n");
	it.pid = error ? 0 : pid;
	return it;
}

static void end(struct running* it)
{
	int status = 0;
	close(it->in);
	if (it->starter > 0)
		waitpid(it->starter, &status, 0);
	close(it->out);
	if (it->pid && status)
		printf("   ended with %#x\n", status);
}

static void once(const char* title, const char* path, const char* first, int by_exec, const char* what)
{
	printf("%s\n", title);
	struct running it = start(path, first, by_exec, what);
	if (it.pid)
		look(it.pid);
	end(&it);
	fflush(stdout);
}

static void copy(const char* from, const char* to)
{
	unlink(to);
	if (clonefile(from, to, 0) != 0)
		printf("   (no copy: errno %d)\n", errno);
}

static void script(const char* path, const char* interpreter)
{
	unlink(path);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0755);
	dprintf(fd, "#!%s\nexec cat\n", interpreter);
	close(fd);
}

int main(void)
{
	char one[1100], two[1100], at[1100], other[1100], within[1100];
	getcwd(folder, sizeof(folder));
	snprintf(one, sizeof(one), "%s/one", folder);
	snprintf(two, sizeof(two), "%s/two", folder);
	snprintf(at, sizeof(at), "%s/moving", folder);
	snprintf(other, sizeof(other), "%s/moved", folder);
	for (int i = 0; i < 2; i++)
	{
		printf("%s, to know its hash and UUID\n", i ? "two" : "one");
		struct running it = start(i ? two : one, i ? two : one, 0, NULL);
		csops(it.pid, 5, hashes[i], 20);
		uint8_t whole[56] = { 0 };
		proc_pidinfo(it.pid, 17, 0, whole, sizeof(whole));
		memcpy(uuids[i], whole, 16);
		end(&it);
	}
	printf("the two are told apart: hash %s, UUID %s\n", memcmp(hashes[0], hashes[1], 20) ? "yes" : "no", memcmp(uuids[0], uuids[1], 16) ? "yes" : "no");

	once("one", one, one, 0, NULL);
	for (int by_exec = 0; by_exec < 2; by_exec++)
	{
		printf("-- by %s\n", by_exec ? "execv" : "posix_spawn");
		once("one, called two (its whole path)", one, two, by_exec, NULL);
		once("one, called /bin/ls", one, "/bin/ls", by_exec, NULL);
		once("one, called by a word", one, "word", by_exec, NULL);
		once("one, called nothing", one, "", by_exec, NULL);
		once("one, by a short path", "one", two, by_exec, NULL);
		once("one, by a path with ..", "deep/../one", two, by_exec, NULL);
	}
	printf("-- links\n");
	symlink("one", "link");
	once("a link to one, called two", "link", two, 0, NULL);
	snprintf(within, sizeof(within), "%s/link", folder);
	once("a link to one, by its whole path", within, within, 0, NULL);
	link("one", "hard");
	once("another name of one's file", "hard", two, 0, NULL);
	unlink("hard");
	symlink("deep", "folder");
	copy(one, "deep/one");
	once("one in a folder that a link leads to", "folder/one", "folder/one", 0, NULL);

	printf("-- scripts\n");
	script("script", one);
	once("a script whose interpreter is one, called two", "script", two, 0, NULL);
	once("... by execv", "script", two, 1, NULL);
	script("script", "link");
	once("a script whose interpreter is a link to one", "script", two, 0, NULL);

	printf("-- becoming another\n");
	char become[1200];
	snprintf(become, sizeof(become), "become %s", two);
	once("one that becomes two, called /bin/ls", one, one, 0, become);
	once("one's copy (fork)", one, two, 0, "fork");

	printf("-- while it runs\n");
	struct running it;
#define MOVING(title, does) \
	printf("%s\n", title); \
	copy(one, at); \
	unlink(other); \
	it = start(at, two, 0, NULL); \
	does; \
	if (it.pid) \
		look(it.pid); \
	end(&it); \
	fflush(stdout);
	MOVING("its file is renamed", rename(at, other));
	MOVING("its file is replaced by two's (rename)", { copy(two, other); rename(other, at); });
	MOVING("its file is removed", unlink(at));
	MOVING("its file is removed, and two's is put there", { unlink(at); copy(two, at); });
	MOVING("its file is renamed, and two's is put there", { rename(at, other); copy(two, at); });
	printf("its folder is renamed\n");
	mkdir("place", 0755);
	copy(one, "place/one");
	it = start("place/one", two, 0, NULL);
	rename("place", "elsewhere");
	look(it.pid);
	end(&it);
	printf("its folder is renamed, and another with two under that name is put there\n");
	rename("elsewhere", "place");
	it = start("place/one", two, 0, NULL);
	rename("place", "elsewhere");
	mkdir("place", 0755);
	copy(two, "place/one");
	look(it.pid);
	end(&it);
	printf("a link to it leads to two now\n");
	it = start("link", "link", 0, NULL);
	unlink("link");
	symlink("two", "link");
	look(it.pid);
	end(&it);

	printf("-- a file without a name\n");
	copy(one, at);
	int fd = open(at, O_RDONLY);
	unlink(at);
	char number[64];
	snprintf(number, sizeof(number), "/dev/fd/%d", fd);
	printf("an open file that was removed\n");
	it = start(number, two, 0, NULL);
	if (it.pid)
		look(it.pid);
	end(&it);
	close(fd);
	return 0;
}
#endif
