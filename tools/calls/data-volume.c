// A file outside the system volume isn't said to be on it (statfs's MNT_ROOTFS): the Security framework doesn't look at the
// files of a bundle that is, so `codesign --verify` passed any app here whose files had been changed (until 2026-12-28).
// A Mac (27.0.1) gives the same answers.    cc -w -o data-volume data-volume.c && ./data-volume     Exit status: wrong answers.
// As root too, which makes a folder of nobody's at the root.
#include <fcntl.h>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void) {
	const struct { const char *path; int root; } files[] = {
		{ "/", 1 }, { "/usr/bin", 1 }, { "/System/Library/CoreServices", 1 }, { "/bin/ls", 1 }, { "/System/Applications", 1 },
		{ "/tmp", 0 }, { "/private/var/db", 0 }, { "/Users", 0 }, { "/Applications", 0 }, { "/Library/Developer", 0 }, { "/usr/local", 0 },
		{ "/System/Library/AssetsV2", 0 }, { "/usr/../tmp", 0 }, { ".", 0 }, { "//Users", 0 }, { "//usr//bin", 1 }, { "/usr/bin/../lib", 1 },
		{ "/Volumes", 0 }, { "/opt", 0 },
		{ "to-tmp", 0 }, { "to-usr", 1 }, // (links, made below)
		{ "/juicebox-elsewhere", 0 }, { "/Volumes/SystemRoot/tmp", 0 }, // (a Mac has neither: passed over where they can't be made or found)
	};
	const unsigned count = sizeof(files) / sizeof(files[0]);
	int wrong = 0;
	mkdir("/Users/Shared/data-volume", 0777);
	chdir("/Users/Shared/data-volume");
	symlink("/private/tmp", "to-tmp");
	symlink("/usr/bin", "to-usr");
	mkdir("/juicebox-elsewhere", 0777); // (as root alone)
	for (unsigned i = 0; i < count; i++) {
		if (i >= count - 2 && access(files[i].path, F_OK)) { printf("-     %s: none here\n", files[i].path); continue; }
		struct statfs by_path = {0}, by_descriptor = {0};
		int fd = open(files[i].path, O_RDONLY);
		if (statfs(files[i].path, &by_path) || fd < 0 || fstatfs(fd, &by_descriptor)) { perror(files[i].path); wrong++; continue; }
		int a = !!(by_path.f_flags & MNT_ROOTFS), b = !!(by_descriptor.f_flags & MNT_ROOTFS), good = a == files[i].root && b == files[i].root;
		printf("%s %s: %d, by its descriptor %d\n", good ? "ok   " : "WRONG", files[i].path, a, b);
		wrong += !good;
		close(fd);
	}
	unlink("to-tmp"), unlink("to-usr"), rmdir("/Users/Shared/data-volume"), rmdir("/juicebox-elsewhere");
	return wrong;
}
