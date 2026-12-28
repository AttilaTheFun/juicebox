// A file outside the system volume isn't said to be on it (statfs's MNT_ROOTFS): the Security framework doesn't look at the
// files of a bundle that is, so `codesign --verify` passed any app here whose files had been changed (until 2026-12-28).
// A Mac (27.0.1) gives the same answers.    cc -w -o data-volume data-volume.c && ./data-volume     Exit status: wrong answers.
#include <fcntl.h>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <unistd.h>

int main(void) {
	const struct { const char *path; int root; } files[] = {
		{ "/", 1 }, { "/usr/bin", 1 }, { "/System/Library/CoreServices", 1 }, { "/bin/ls", 1 }, { "/System/Applications", 1 },
		{ "/tmp", 0 }, { "/private/var/db", 0 }, { "/Users", 0 }, { "/Applications", 0 }, { "/Library/Developer", 0 }, { "/usr/local", 0 },
		{ "/System/Library/AssetsV2", 0 }, { "/usr/../tmp", 0 }, { ".", 0 },
	};
	int wrong = 0;
	chdir("/Users");
	for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		struct statfs by_path = {0}, by_descriptor = {0};
		int fd = open(files[i].path, O_RDONLY);
		if (statfs(files[i].path, &by_path) || fd < 0 || fstatfs(fd, &by_descriptor)) { perror(files[i].path); wrong++; continue; }
		int a = !!(by_path.f_flags & MNT_ROOTFS), b = !!(by_descriptor.f_flags & MNT_ROOTFS), good = a == files[i].root && b == files[i].root;
		printf("%s %s: %d, by its descriptor %d\n", good ? "ok   " : "WRONG", files[i].path, a, b);
		wrong += !good;
		close(fd);
	}
	return wrong;
}
