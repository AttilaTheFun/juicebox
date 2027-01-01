// What the system says of a running program once its file has been written to, or has moved: program-kept.sh runs it.
//   program-kept <what to do with its own file> <another program>     says it before and after, for itself and as a second program asks
//   program-kept ask <process>                                        says it for that process
//   program-kept wait                                                 says what it is asked about itself, then waits for its input to end
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

int csops(pid_t, unsigned, void*, size_t);
extern char** environ;
static const char marker[] = "a line that nobody reads: 0";
static unsigned char first_hash[20];
static char me[1024];

// what kind of list it is: the names of this test's three entitlements that stand in it
static const char* kind_of(pid_t pid, unsigned operation)
{
	static char text[200], blob[1 << 16];
	memset(blob, 0x55, sizeof(blob));
	if (csops(pid, operation, blob, sizeof(blob)) != 0)
		return strerror(errno);
	const unsigned char* head = (const unsigned char*) blob;
	unsigned length = (unsigned) head[4] << 24 | head[5] << 16 | head[6] << 8 | head[7];
	text[0] = 0; // (a header without a length says the same as a list without entitlements)
	static const char* const names[] = { "security.first", "security.second", "security.section" };
	for (int i = 0; i < 3; i++)
		if (length <= sizeof(blob) && memmem(blob, length, names[i], strlen(names[i])))
			snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s%s", text[0] ? " and " : "", names[i] + 9);
	return text[0] ? text : "one with nothing in it";
}

static void say(const char* when, pid_t pid, const unsigned char* hash_before)
{
	unsigned status = 0;
	unsigned long long offset = 1;
	unsigned char hash[20] = { 0 };
	char identifier[200] = { 0 };
	printf("  %s: ", when);
	if (csops(pid, 0, &status, sizeof(status)) != 0) printf("status %s", strerror(errno)); else printf("status %08x", status);
	if (csops(pid, 5, hash, sizeof(hash)) != 0) printf(", hash %s", strerror(errno)); else printf(", hash %s", memcmp(hash, hash_before, 20) == 0 ? "the same" : "another");
	printf(", entitlements %s", kind_of(pid, 7));
	printf(", their second form %s", kind_of(pid, 16));
	if (csops(pid, 11, identifier, sizeof(identifier)) != 0) printf(", identifier %s", strerror(errno)); else printf(", identifier %s", identifier + 8);
	printf(", the signature's list %s", kind_of(pid, 10));
	if (csops(pid, 6, &offset, sizeof(offset)) != 0) printf(", offset %s\n", strerror(errno)); else printf(", offset %llu\n", offset);
	fflush(stdout);
}

static void both(const char* when, const char* other)
{
	say(when, getpid(), first_hash);
	char pid[20], hash[41];
	snprintf(pid, sizeof(pid), "%d", getpid());
	for (int i = 0; i < 20; i++)
		snprintf(hash + 2 * i, 3, "%02x", first_hash[i]);
	char* arguments[] = { (char*) other, "ask", pid, hash, NULL };
	pid_t child;
	int error = posix_spawn(&child, other, NULL, NULL, arguments, environ), status;
	if (error) printf("  another program doesn't start: %s\n", strerror(error)); else waitpid(child, &status, 0);
}

static char* whole(const char* path, size_t* size)
{
	int fd = open(path, O_RDONLY);
	struct stat is;
	if (fd < 0 || fstat(fd, &is) != 0) { printf("  %s: %s\n", path, strerror(errno)); exit(2); }
	char* all = malloc(*size = is.st_size);
	if (read(fd, all, is.st_size) != is.st_size) exit(2);
	close(fd);
	return all;
}

static void put(const char* from, size_t size, off_t at)
{
	int fd = open(me, O_WRONLY);
	if (fd < 0) { printf("  opening it to write: %s\n", strerror(errno)); return; }
	ssize_t put = pwrite(fd, from, size, at);
	printf("  written: %s\n", put == (ssize_t) size ? "yes" : strerror(errno));
	close(fd);
}

int main(int count, char** given)
{
	uint32_t room = sizeof(me);
	_NSGetExecutablePath(me, &room);
	const char* what = count > 1 ? given[1] : "";
	if (strcmp(what, "ask") == 0)
	{
		unsigned char hash[20] = { 0 };
		for (int i = 0; count > 3 && i < 20; i++)
			sscanf(given[3] + 2 * i, "%2hhx", &hash[i]);
		if (count <= 3) csops(atoi(given[2]), 5, hash, sizeof(hash));
		say("as another program asks", atoi(given[2]), hash);
		return 0;
	}
	csops(getpid(), 5, first_hash, sizeof(first_hash));
	if (strcmp(what, "wait") == 0)
	{
		say("as it asks itself", getpid(), first_hash);
		printf("process %d\n", getpid());
		fflush(stdout);
		char byte;
		while (read(0, &byte, 1) > 0) {}
		return 0;
	}
	const char* other = given[2];
	char elsewhere[1100];
	snprintf(elsewhere, sizeof(elsewhere), "%s.moved", me);
	size_t size, others;
	char* mine = whole(me, &size);
	char* second = whole(other, &others);
	both("before", other);
	if (strcmp(what, "the other program's contents") == 0) put(second, others, 0);
	else if (strcmp(what, "its own contents again") == 0) put(mine, size, 0);
	else if (strcmp(what, "one byte of its text") == 0)
	{
		char* at = memmem(mine, size, marker, sizeof(marker) - 1);
		if (at) put("1", 1, at - mine + sizeof(marker) - 2); else printf("  no such line\n");
	}
	else if (strcmp(what, "a name in its entitlements") == 0)
	{
		// (the last one: this program has such a line itself)
		char* at = NULL;
		for (char* next = mine; (next = memmem(next, size - (next - mine), "security.first</key>", 20)); next++)
			at = next;
		if (at) put("frist", 5, at - mine + 9); else printf("  no such name\n");
	}
	else if (strcmp(what, "a byte after its end") == 0) put("x", 1, size);
	else if (strcmp(what, "nothing, opened to write") == 0) close(open(me, O_WRONLY));
	else if (strcmp(what, "its times") == 0) { struct timeval times[2] = { { 1000000000, 0 }, { 1000000000, 0 } }; printf("  set: %s\n", utimes(me, times) ? strerror(errno) : "yes"); }
	else if (strcmp(what, "its rights") == 0) printf("  set: %s\n", chmod(me, 0700) ? strerror(errno) : "yes");
	else if (strcmp(what, "its name") == 0) printf("  renamed: %s\n", rename(me, elsewhere) ? strerror(errno) : "yes");
	else if (strcmp(what, "the other program put in its place") == 0)
	{
		char copy[1100];
		snprintf(copy, sizeof(copy), "%s.copy", me);
		int fd = open(copy, O_WRONLY | O_CREAT | O_EXCL, 0755);
		write(fd, second, others);
		close(fd);
		printf("  put there: %s\n", rename(copy, me) ? strerror(errno) : "yes");
	}
	else if (strcmp(what, "removed") == 0) printf("  removed: %s\n", unlink(me) ? strerror(errno) : "yes");
	both("after", other);
	return marker[0] == 'b';
}
