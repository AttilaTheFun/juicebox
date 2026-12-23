// Absolute links in a directory of Linux's (under /Volumes/SystemRoot) lead where whoever wrote them meant.
//
//   xcrun clang -O1 -o /tmp/host-side-links host-side-links.c && /tmp/host-side-links
//
// A macOS program working in a checkout there writes links with macOS's paths: Bazel's bazel-out and bazel-bin lead to
// /Users/<name>/Library/Caches/bazel/... Linux has no such path, and they led nowhere. A link whose target Linux has is
// Linux's (/etc/resolv.conf). On a Mac, which has no /Volumes/SystemRoot, there is nothing to test. Exits 0 if all are right.
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int bad;
static void check(const char* what, int right)
{
	printf("%s: %s\n", what, right ? "right" : "WRONG");
	bad += !right;
}

static int holds(const char* path, const char* text)
{
	char got[64] = "";
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return 0;
	ssize_t n = read(fd, got, sizeof(got) - 1);
	close(fd);
	return n == (ssize_t) strlen(text) && strcmp(got, text) == 0;
}

static void put(const char* path, const char* text)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || write(fd, text, strlen(text)) < 0)
		perror(path), exit(2);
	close(fd);
}

int main(void)
{
	char mac[] = "/tmp/mac-side.XXXXXX", host[] = "/Volumes/SystemRoot/tmp/host-side.XXXXXX", path[PATH_MAX], target[PATH_MAX];
	struct stat a, b;
	if (access("/Volumes/SystemRoot/etc/os-release", F_OK) != 0)
		return printf("no Linux here: nothing to test\n"), 0;
	if (!mkdtemp(mac) || !mkdtemp(host))
		return perror("mkdtemp"), 2;

	snprintf(path, sizeof(path), "%s/inner", mac);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/inner/file", mac);
	put(path, "macOS's");
	snprintf(path, sizeof(path), "%s/file", host);
	put(path, "Linux's");

	if (chdir(host) != 0)
		return perror(host), 2;
	symlink(mac, "directory");
	check("a file through a link to a directory of macOS's", holds("directory/inner/file", "macOS's"));
	snprintf(path, sizeof(path), "%s/directory/inner/file", host);
	check("the same, by its whole path", holds(path, "macOS's"));
	check("the directory itself", stat("directory/", &a) == 0 && stat(mac, &b) == 0 && a.st_ino == b.st_ino);
	check("a new file there", (put("directory/inner/new", "new"), snprintf(path, sizeof(path), "%s/inner/new", mac), holds(path, "new")));
	snprintf(target, sizeof(target), "%s/inner/file", mac);
	symlink(target, "one-file");
	check("a link to a file of macOS's", holds("one-file", "macOS's"));
	check("the link itself is as written", readlink("one-file", path, sizeof(path)) == (ssize_t) strlen(target) && lstat("one-file", &a) == 0 && S_ISLNK(a.st_mode));

	snprintf(target, sizeof(target), "%s/file", host + strlen("/Volumes/SystemRoot"));
	symlink(target, "linux-file");
	check("a link to a file of Linux's, by Linux's path", holds("linux-file", "Linux's"));
	snprintf(target, sizeof(target), "%s/file", host);
	symlink(target, "linux-file-2");
	check("a link to a file of Linux's, by macOS's path", holds("linux-file-2", "Linux's"));
	symlink("/nowhere/at/all", "nowhere");
	check("a link to nowhere", open("nowhere", O_RDONLY) < 0 && errno == ENOENT);
	symlink("loop", "loop");
	check("a link to itself", open("loop", O_RDONLY) < 0 && errno == ELOOP);

	for (const char* const* name = (const char* const[]) { "directory", "one-file", "linux-file", "linux-file-2", "nowhere", "loop", "file", NULL }; *name; name++)
		unlink(*name);
	chdir("/");
	rmdir(host);
	snprintf(path, sizeof(path), "%s/inner/file", mac), unlink(path);
	snprintf(path, sizeof(path), "%s/inner/new", mac), unlink(path);
	snprintf(path, sizeof(path), "%s/inner", mac), rmdir(path);
	rmdir(mac);
	printf("host-side-links: %s\n", bad ? "WRONG" : "right");
	return bad != 0;
}
