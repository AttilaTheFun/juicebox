// A file's ID (st_ino, ATTR_CMN_FILEID) must not go to another file after it: APFS never gives one out twice, ext4 gives a
// removed file's number to the next one made. Clang tells its module files apart by them, and said that a module "is
// defined in both" the same path twice when they repeated (safari_migrator's tests, rules_swift's SDK scan).
//   xcrun clang -O1 -o file-ids file-ids.c && ./file-ids        in a directory of its own
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern ssize_t fsgetpath(char*, size_t, fsid_t*, uint64_t);

static int wrong;
static void check(const char* what, int ok)
{
	printf("%s: %s\n", what, ok ? "right" : "WRONG");
	wrong |= !ok;
}

int main(void)
{
	enum { FILES = 64 };
	unsigned long long ids[FILES];
	int again = 0;
	for (int i = 0; i < FILES; i++)
	{
		struct stat st;
		int fd = open("one", O_CREAT | O_EXCL | O_RDWR, 0644);
		if (fd < 0 || fstat(fd, &st) != 0)
			return perror("one"), 2;
		close(fd);
		unlink("one");
		ids[i] = st.st_ino;
		for (int j = 0; j < i; j++)
			again += ids[j] == ids[i];
	}
	check("64 files made and removed in turn: 64 IDs", again == 0);

	int fd = open("one", O_CREAT | O_RDWR, 0644);
	symlink("one", "link");
	link("one", "hard");
	struct stat f, s, l, h, through, at, r, d;
	fstat(fd, &f), stat("one", &s), lstat("one", &l), stat("hard", &h), stat("link", &through), fstatat(AT_FDCWD, "one", &at, 0);
	check("fstat, stat, lstat, fstatat, a hard link and a symbolic link agree",
		f.st_ino == s.st_ino && s.st_ino == l.st_ino && s.st_ino == h.st_ino && s.st_ino == through.st_ino && s.st_ino == at.st_ino);
	struct attrlist list = { ATTR_BIT_MAP_COUNT, 0, ATTR_CMN_FILEID };
	struct { unsigned int length; unsigned long long id; } __attribute__((packed)) byPath, byFile;
	check("getattrlist and fgetattrlist agree", getattrlist("one", &list, &byPath, sizeof(byPath), 0) == 0 && byPath.id == s.st_ino
		&& fgetattrlist(fd, &list, &byFile, sizeof(byFile), 0) == 0 && byFile.id == s.st_ino);
	rename("one", "two"), stat("two", &r);
	check("a rename keeps it", r.st_ino == s.st_ino);
	char path[1024];
	struct { unsigned int length; fsid_t fs; } __attribute__((packed)) volume;
	struct attrlist fs = { ATTR_BIT_MAP_COUNT, 0, ATTR_CMN_FSID };

	getattrlist("two", &list, &byPath, sizeof(byPath), 0);
	fsid_t fsid;
	ssize_t length = getattrlist("two", &fs, &volume, sizeof(volume), 0) == 0 ? (fsid = volume.fs, fsgetpath(path, sizeof(path), &fsid, r.st_ino)) : -1;
	check("fsgetpath finds it", length > 0 && strlen(path) > 4 && strcmp(path + strlen(path) - 4, "/two") == 0);
	stat(".", &d);
	check("within a double's 53 bits", s.st_ino < 1ull << 53 && d.st_ino < 1ull << 53);

	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	for (int i = 0; i < 100000; i++)
		stat("two", &s);
	clock_gettime(CLOCK_MONOTONIC, &b);
	printf("(a stat: %.0f ns)\n", ((b.tv_sec - a.tv_sec) * 1e9 + b.tv_nsec - a.tv_nsec) / 1e5);
	unlink("two"), unlink("hard"), unlink("link");
	return wrong;
}
