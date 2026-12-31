// link-attributes.c: an attribute that isn't there is removed: from a symbolic link itself, from what it points to, from a pipe's and a
// socket's file, by path and by descriptor. A Mac answers ENOATTR to each, and `xattr -d -r` goes past a link without a word.
// (An installer that takes the quarantine flag off an app with a link in it needs that.) Exits with 0 when all do; passes on a Mac.
//   xcrun clang -O1 -o /tmp/link-attributes link-attributes.c && /tmp/link-attributes
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/xattr.h>
#include <unistd.h>

static int wrong;
static const char* const names[] = { "com.apple.quarantine", "dev.juicebox.none" };

static void is(const char* what, int error, int expected)
{
	int right = error == expected;
	printf("%s %s: %s\n", right ? "ok   " : "WRONG", what, error ? strerror(error) : "done");
	wrong += !right;
}

static void path(const char* what, const char* file, int options, int expected)
{
	for (int i = 0; i < 2; i++)
	{
		char line[200];
		snprintf(line, sizeof(line), "%s, %s", what, names[i]);
		is(line, removexattr(file, names[i], options) ? errno : 0, expected);
	}
}

static void descriptor(const char* what, int fd)
{
	is(what, fd < 0 ? errno : fremovexattr(fd, names[1], 0) ? errno : 0, ENOATTR);
	close(fd);
}

int main(void)
{
	char folder[] = "/tmp/link-attributes.XXXXXX";
	if (!mkdtemp(folder) || chdir(folder) || mkdir("d", 0755) || mkdir("other", 0755) || close(open("d/file", O_CREAT | O_RDWR, 0644)) || symlink("file", "d/link") || symlink("nowhere", "other/lost")
		|| symlink("d", "folder") || mkfifo("other/pipe", 0644))
		return 2;
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un at = { .sun_family = AF_UNIX, .sun_path = "other/socket" };
	if (bind(s, (struct sockaddr*) &at, sizeof(at)))
		return 2;
	path("a file", "d/file", 0, ENOATTR);
	path("a folder", "d", 0, ENOATTR);
	path("a link itself", "d/link", XATTR_NOFOLLOW, ENOATTR);
	path("what a link points to", "d/link", 0, ENOATTR);
	path("a link to nowhere itself", "other/lost", XATTR_NOFOLLOW, ENOATTR);
	path("what a link to nowhere points to", "other/lost", 0, ENOENT);
	path("a link to a folder itself", "folder", XATTR_NOFOLLOW, ENOATTR);
	path("a pipe", "other/pipe", 0, ENOATTR);
	path("a socket", "other/socket", 0, ENOATTR);
	const char* roots = "/private/var/select/sh"; // (somebody else's: refused, whatever is or isn't on it)
	int error = geteuid() == 0 ? EACCES : removexattr(roots, names[1], XATTR_NOFOLLOW) ? errno : 0;
	is("a link of root's itself", error == EPERM ? EACCES : error, EACCES);
	descriptor("a pipe, by descriptor", open("other/pipe", O_RDWR));
	descriptor("a link itself, by descriptor", open("d/link", O_SYMLINK));
	is("the size of one on a link", getxattr("d/link", names[1], NULL, 0, 0, XATTR_NOFOLLOW) < 0 ? errno : 0, ENOATTR);
	is("how many there are on a link", (int) listxattr("d/link", NULL, 0, XATTR_NOFOLLOW), 0);
	setxattr("d/file", names[0], "0083;65000000;Safari;", 21, 0, 0);
	is("xattr -d -r of the folder, its status", system("/usr/bin/xattr -d -r com.apple.quarantine d"), 0);
	is("the file's flag after it", getxattr("d/file", names[0], NULL, 0, 0, 0) < 0 ? errno : 0, ENOATTR);
	is("xattr -d of the link itself, its status", system("/usr/bin/xattr -d -s com.apple.quarantine d/link") >> 8, 1);
	system("rm -rf \"$PWD\"");
	return wrong != 0;
}
