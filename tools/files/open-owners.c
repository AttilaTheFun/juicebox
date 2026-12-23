// Which calls make a file as the Mac's user, and not as Linux's root: every way to open, make and change one that
// Apple's libraries use. Run as a user (501 on) in a directory of its own; prints the same on a Mac,
// where the two setattrlist calls are refused with EACCES (Permission denied) and not EPERM.
//
//     clang -o open-owners open-owners.c && ./open-owners
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

static void made(const char* call, const char* path, long result)
{
	const int error = errno;
	struct stat s;
	if (result < 0)
		printf("%-28s failed: %s\n", call, strerror(error));
	else if (lstat(path, &s) != 0)
		printf("%-28s made nothing: %s\n", call, strerror(errno));
	else
	{
		const int again = chown(path, geteuid(), -1);
		printf("%-28s %s, its owner may chown it to itself: %s\n", call,
			s.st_uid == geteuid() ? "the user's" : "SOMEONE ELSE'S", again == 0 ? "yes" : strerror(errno));
	}
	if (result > 2)
		close((int) result);
	unlink(path);
}

static void refused(const char* call, long result)
{
	printf("%-28s of root's file: %s\n", call, result < 0 ? strerror(errno) : "ALLOWED");
}

int main(void)
{
	char directory[] = "/tmp/open-owners.XXXXXX";
	if (!mkdtemp(directory) || chdir(directory) != 0)
		return perror("mkdtemp"), 1;
	const int flags = O_CREAT | O_RDWR | O_EXCL | O_CLOEXEC;
	uint64_t guard = 0x1234567890;
	const unsigned guards = 1 | 2 | 4 | 8; // close, dup, socket IPC, file port

	made("open", "a", open("a", flags, 0644));
	made("openat", "a", openat(AT_FDCWD, "a", flags, 0644));
	made("open_dprotected_np", "a", syscall(216, "a", flags, 3, 0, 0644));
	{
		const long fd = syscall(441, "a", &guard, guards, flags, 0644);
		made("guarded_open_np", "a", fd < 0 ? fd : 0);
	}
	{
		const long fd = syscall(484, "a", &guard, guards, flags, 3, 0, 0644);
		made("guarded_open_dprotected_np", "a", fd < 0 ? fd : 0);
	}
	made("mkfifo", "a", mkfifo("a", 0644));
	made("mkfifoat", "a", mkfifoat(AT_FDCWD, "a", 0644));

	const char* roots = "/private/etc/hosts";
	struct attrlist list = {.bitmapcount = ATTR_BIT_MAP_COUNT, .commonattr = ATTR_CMN_MODTIME};
	struct timespec times = {1700000000, 0};
	const int fd = open(roots, O_RDONLY);
	refused("open for writing", open(roots, O_WRONLY));
	refused("open_dprotected_np", syscall(216, roots, O_WRONLY, 3, 0, 0));
	refused("guarded_open_np", syscall(441, roots, &guard, guards, O_WRONLY | O_CLOEXEC, 0));
	refused("chmod", chmod(roots, 0644));
	refused("chflags", chflags(roots, UF_HIDDEN));
	refused("fchflags", fchflags(fd, UF_HIDDEN));
	refused("setattrlist", setattrlist(roots, &list, &times, sizeof times, 0));
	refused("fsetattrlist", fsetattrlist(fd, &list, &times, sizeof times, 0));

	// What the user may do to a file of their own.
	const int own = open("b", flags, 0644);
	printf("own file: chflags %d, fchflags %d, setattrlist %d, fsetattrlist %d\n", chflags("b", 0), fchflags(own, 0),
		setattrlist("b", &list, &times, sizeof times, 0), fsetattrlist(own, &list, &times, sizeof times, 0));
	unlink("b");
	chdir("/");
	rmdir(directory);
	return 0;
}
