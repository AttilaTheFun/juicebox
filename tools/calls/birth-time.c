// A file's birth time, line by line as on a Mac: it stays what it was whatever is done to the file, and is told alike by path, by
// descriptor and by getattrlist. Run in macOS, in a folder of the disk that is asked about (birth-time <folder>).
#include <copyfile.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/clonefile.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;

typedef struct timespec T;
static bool same(T a, T b) { return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec; }
static T attribute(const char *path, int fd, attrgroup_t which) {
	struct attrlist ask = { .bitmapcount = ATTR_BIT_MAP_COUNT, .commonattr = which };
	struct { uint32_t length; T time; } __attribute__((packed, aligned(4))) got = {};
	if ((path ? getattrlist(path, &ask, &got, sizeof(got), FSOPT_NOFOLLOW) : fgetattrlist(fd, &ask, &got, sizeof(got), 0)) != 0) got.time.tv_sec = -errno;
	return got.time;
}
// The birth time by every way there is; a line where they don't agree
static T birth(const char *path) {
	struct stat by_path = {}, by_link = {}, by_fd = {}, by_at = {};
	lstat(path, &by_link); stat(path, &by_path); fstatat(AT_FDCWD, path, &by_at, AT_SYMLINK_NOFOLLOW);
	T list = attribute(path, -1, ATTR_CMN_CRTIME), list_fd = by_link.st_birthtimespec;
	by_fd = by_link;
	int fd = S_ISLNK(by_link.st_mode) ? -1 : open(path, O_RDONLY | O_NONBLOCK);
	if (fd >= 0) { fstat(fd, &by_fd); list_fd = attribute(NULL, fd, ATTR_CMN_CRTIME); close(fd); }
	T it = by_link.st_birthtimespec;
	if (!S_ISLNK(by_link.st_mode) && !same(it, by_path.st_birthtimespec)) puts("  stat says another one");
	if (!same(it, by_at.st_birthtimespec)) puts("  fstatat says another one");
	if (!same(it, by_fd.st_birthtimespec)) puts("  fstat says another one");
	if (!same(it, list)) puts("  getattrlist says another one");
	if (!same(it, list_fd)) puts("  fgetattrlist says another one");
	return it;
}
static T modified(const char *path) { struct stat about = {}; lstat(path, &about); return about.st_mtimespec; }
static void put(const char *path, const char *text, int flags) { int fd = open(path, O_WRONLY | flags, 0644); write(fd, text, strlen(text)); close(fd); }
static int run(const char *program, const char *a, const char *b, const char *c) {
	pid_t child; int status = -1; char *with[] = { (char *)program, (char *)a, (char *)b, (char *)c, NULL };
	if (posix_spawn(&child, program, NULL, NULL, with, environ) == 0) waitpid(child, &status, 0);
	return status;
}
static T was;
static void after(const char *what, const char *path) {
	T now = birth(path);
	printf("%-44s %s\n", what, same(now, was) ? "stays" : now.tv_sec < was.tv_sec || (now.tv_sec == was.tv_sec && now.tv_nsec < was.tv_nsec) ? "earlier" : "later");
	was = now;
	usleep(12000);
}
// ... of a copy: whose it has
static void copy(const char *what, const char *from, const char *to) {
	T a = birth(from), b = birth(to), changed = modified(from);
	printf("%-44s %s\n", what, same(a, b) ? "the original's" : a.tv_sec == b.tv_sec && a.tv_nsec / 1000 == b.tv_nsec / 1000 ? "the original's, to the microsecond" : same(b, changed) ? "the original's last change" : "its own");
	unlink(to);
}
static int set(const char *path, attrgroup_t which, long seconds, long seconds2) {
	struct attrlist ask = { .bitmapcount = ATTR_BIT_MAP_COUNT, .commonattr = which };
	T times[2] = { { seconds, 123456789 }, { seconds2, 5 } };
	return setattrlist(path, &ask, times, which == (ATTR_CMN_CRTIME | ATTR_CMN_MODTIME) ? 32 : 16, 0);
}
static void date(const char *what, const char *path, int result) {
	T now = birth(path), changed = modified(path);
	if (now.tv_sec > 1700000000) printf("%-44s %d, born now", what, result); else printf("%-44s %d, born %ld.%09ld", what, result, now.tv_sec, now.tv_nsec);
	if (changed.tv_sec > 1700000000) puts(", changed now"); else printf(", changed %ld.%09ld\n", changed.tv_sec, changed.tv_nsec);
}

int main(int count, char **given) {
	if (count > 1 && chdir(given[1]) != 0) { perror(given[1]); return 2; }
	setvbuf(stdout, NULL, _IONBF, 0);
	char folder[] = "birth-time.XXXXXX";
	if (!mkdtemp(folder) || chdir(folder) != 0) return 2;
	puts("== a folder");
	mkdir("d", 0755); was = birth("d"); usleep(12000);
	put("d/file", "a", O_CREAT); after("a file is made in it", "d");
	mkdir("d/folder", 0755); after("a folder is made in it", "d");
	rename("d/file", "d/other"); after("a file in it is renamed", "d");
	unlink("d/other"); after("a file in it is removed", "d");
	chmod("d", 0700); after("chmod", "d");
	utimes("d", NULL); after("its times are set to now", "d");
	rename("d", "e"); after("renamed", "e");
	setxattr("e", "dev.juicebox.x", "1", 1, 0, 0); after("an attribute is set", "e");
	chflags("e", UF_HIDDEN); after("chflags", "e"); chflags("e", 0); after("chflags, back", "e");
	puts("== a file");
	put("f", "a", O_CREAT); was = birth("f"); usleep(12000);
	put("f", "b", O_APPEND); after("written to", "f");
	put("f", "c", O_TRUNC); after("emptied and written", "f");
	truncate("f", 5000); after("truncate", "f");
	chmod("f", 0600); after("chmod", "f"); chown("f", -1, getgid()); after("chown", "f");
	link("f", "g"); after("a second name", "g"); unlink("f"); after("its first name removed", "g"); rename("g", "f"); after("renamed", "f");
	int fd = open("f", O_RDWR); char *map = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); map[0] = 'x'; msync(map, 4096, MS_SYNC); munmap(map, 4096); close(fd); after("written to by memory", "f");
	put("n", "new", O_CREAT); T new = birth("n"); rename("n", "f"); printf("%-44s %s\n", "another one renamed over it", same(new, birth("f")) ? "the new one's" : "not the new one's");
	symlink("f", "l"); was = birth("l"); usleep(12000); lchmod("l", 0700); after("a link, lchmod", "l"); rename("l", "m"); after("a link, renamed", "m");
	mkfifo("p", 0644); was = birth("p"); usleep(12000); chmod("p", 0600); after("a pipe, chmod", "p");
	puts("== copies");
	usleep(12000); put("f", "again", O_APPEND);
	run("/bin/cp", "f", "c", NULL); copy("cp", "f", "c"); run("/bin/cp", "-p", "f", "c"); copy("cp -p", "f", "c"); run("/bin/cp", "-c", "f", "c"); copy("cp -c", "f", "c"); run("/usr/bin/ditto", "f", "c", NULL); copy("ditto", "f", "c");
	clonefile("f", "c", 0); copy("clonefile", "f", "c"); copyfile("f", "c", NULL, COPYFILE_ALL); copy("copyfile, everything", "f", "c"); copyfile("f", "c", NULL, COPYFILE_DATA); copy("copyfile, its bytes", "f", "c");
	puts("== set");
	put("s", "a", O_CREAT);
	struct timeval old[2] = { { 1600000000, 7 }, { 1600000000, 7 } }, older[2] = { { 1500000000, 0 }, { 1500000000, 0 } }, between[2] = { { 1550000000, 0 }, { 1550000000, 0 } };
	date("utimes, before its birth", "s", utimes("s", old)); put("s", "b", O_APPEND); date("... then written to", "s", 0);
	date("utimes, earlier still", "s", utimes("s", older)); date("utimes, later than that", "s", utimes("s", between)); date("utimes, now", "s", utimes("s", NULL));
	date("setattrlist, its birth", "s", set("s", ATTR_CMN_CRTIME, 1400000000, 0)); put("s", "b", O_APPEND); date("... then written to", "s", 0); chflags("s", UF_HIDDEN); date("... then chflags", "s", 0); chflags("s", 0); date("... and back", "s", 0); chmod("s", 0444); date("... then chmod", "s", 0);
	date("setattrlist, a file that is only to read", "s", set("s", ATTR_CMN_CRTIME, 1420000000, 0)); chmod("s", 0644); rename("s", "t"); date("... then renamed", "t", 0);
	run("/bin/cp", "-p", "t", "c"); date("... cp -p", "c", 0); unlink("c"); run("/bin/cp", "t", "c", NULL); date("... cp", "c", 0); unlink("c"); run("/usr/bin/ditto", "t", "c", NULL); date("... ditto", "c", 0); unlink("c"); clonefile("t", "c", 0); date("... clonefile", "c", 0); unlink("c");
	date("setattrlist, its birth after its last change", "t", (utimes("t", between), set("t", ATTR_CMN_CRTIME, 1590000000, 0)));
	date("setattrlist, birth and change", "t", set("t", ATTR_CMN_CRTIME | ATTR_CMN_MODTIME, 1450000000, 1460000000)); date("setattrlist, birth later than the change", "t", set("t", ATTR_CMN_CRTIME | ATTR_CMN_MODTIME, 1470000000, 1460000000));
	date("setattrlist, its last change, earlier", "t", set("t", ATTR_CMN_MODTIME, 1430000000, 0));
	fd = open("t", O_RDWR); futimes(fd, older); date("futimes, later", "t", 0); futimes(fd, (struct timeval[2]){ { 1300000000, 0 }, { 1300000000, 0 } }); date("futimes, earlier", "t", 0); close(fd);
	mkdir("u", 0755); date("a folder, utimes", "u", utimes("u", old)); put("u/file", "a", O_CREAT); date("... then a file is made in it", "u", 0);
	date("a folder, its birth", "u", set("u", ATTR_CMN_CRTIME, 1400000000, 0)); mkdir("u/v", 0755); date("... then a folder is made in it", "u", 0);
	chdir(".."); run("/bin/rm", "-rf", folder, NULL);
	return 0;
}
