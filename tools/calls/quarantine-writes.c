// Which files get a quarantine flag, and which: those that a program with a flag of its own writes, or a sandboxed one.
// It touches only files in a folder it is given. quarantine-writes.sh compares the lines with a Mac's.
//   quarantine-writes set <folder>              the calls that set a file's flag
//   quarantine-writes as <hex flags> <folder>   writes as a program with this flag (0: without)
//   quarantine-writes write <folder>            writes as it is (for a sandboxed copy)
//   quarantine-writes own                       this process's own flag
#include <copyfile.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/clonefile.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>
#define NAME "com.apple.quarantine"
#define CALL(result, name, ...) ({ static result (*call_)(); if (!call_) call_ = dlsym(RTLD_DEFAULT, "_" #name); if (!call_) { printf("no %s\n", #name); exit(100); } call_(__VA_ARGS__); })
static const char *said(long r) { return r >= 0 ? "ok" : strerror(errno); }
static void flag(const char *what, const char *path, int options)
{
	char b[512]; errno = 0; ssize_t n = getxattr(path, NAME, b, sizeof b - 1, 0, options);
	if (n < 0) { printf("  %s: %s\n", what, errno == ENOATTR ? "no flag" : strerror(errno)); return; }
	b[n] = 0; char *f[5] = { 0 }, *at = b; int k = 0; while (k < 5 && (f[k] = strsep(&at, ";"))) k++;
	// (the time and the event's number differ from run to run)
	printf("  %s: %s;%s;%s;%s (%d fields)\n", what, f[0], f[1] && *f[1] ? (strtoul(f[1], NULL, 16) > 0x60000000 ? "<now>" : f[1]) : "", f[2] ? f[2] : "-", f[3] ? (*f[3] ? "<event>" : "") : "-", k);
}
static void made(const char *what, const char *path) { flag(what, path, XATTR_NOFOLLOW); }
static void put(const char *path, int options) { int fd = open(path, O_WRONLY | options, 0644); if (fd < 0) { printf("  (%s: %s)\n", path, strerror(errno)); return; } if (write(fd, "text\n", 5) != 5) printf("  (%s: %s)\n", path, strerror(errno)); close(fd); }
static int own(void)
{
	void *p = CALL(void *, qtn_proc_alloc); int r = CALL(int, qtn_proc_init_with_self, p);
	if (r) { printf("  this process: none (%d)\n", r); return 0; }
	const char *who = CALL(const char *, qtn_proc_get_identifier, p); printf("  this process: flags %x by %s\n", CALL(unsigned, qtn_proc_get_flags, p), who && *who ? who : "-"); return 0;
}
static void writes(char **argv, const char *self)
{
	own();
	put("new", O_CREAT); made("a new file", "new");
	put("old", O_TRUNC); made("an old file emptied and written", "old");
	put("old2", O_APPEND); made("an old file written on", "old2");
	int fd = open("old3", O_RDWR); void *m = fd < 0 ? MAP_FAILED : mmap(NULL, 4, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); if (m != MAP_FAILED) { memcpy(m, "abc", 3); munmap(m, 4); } close(fd); made("an old file changed in memory", "old3");
	fd = open("old4", O_WRONLY); close(fd); made("an old file opened to write, not written", "old4");
	close(open("empty", O_CREAT | O_WRONLY, 0644)); made("a new empty file", "empty");
	printf("  mkdir: %s\n", said(mkdir("folder", 0755))); made("a new folder", "folder"); symlink("new", "link"); made("a new link", "link");
	link("old5", "hard"); made("a hard link to an old file", "hard"); rename("old6", "moved"); made("an old file renamed", "moved"); mkfifo("pipe", 0644); made("a new pipe", "pipe");
	printf("  clonefile: %s\n", said(clonefile("old5", "clone", 0))); made("a clone", "clone");
	printf("  copyfile, all: %s\n", said(copyfile("flagged", "copy", NULL, COPYFILE_ALL))); made("a copy of a flagged file, all of it", "copy");
	printf("  copyfile, data: %s\n", said(copyfile("flagged", "copy2", NULL, COPYFILE_DATA))); made("... its data alone", "copy2");
	chmod("old5", 0755); made("an old file made a program", "old5");
	char exe[] = "newexe"; int e = open(exe, O_CREAT | O_WRONLY, 0755); write(e, "#!/bin/sh\n", 10); close(e); made("a new program", exe);
	printf("  the flag taken off: %s\n", said(removexattr("new", NAME, 0))); made("the new file then", "new");
	printf("  the flag changed: %s\n", said(setxattr("empty", NAME, "0000;65000000;me;", 17, 0, 0))); made("the empty file then", "empty");
	fflush(stdout); pid_t p = fork(); if (!p) { printf("  a child\n"); own(); put("child", O_CREAT); made("a child's new file", "child"); fflush(stdout); execl(self, self, "own", NULL); _exit(9); } waitpid(p, NULL, 0);
}
static void prepare(void)
{
	for (int i = 1; i <= 6; i++) { char n[8]; snprintf(n, sizeof n, i == 1 ? "old" : "old%d", i); close(open(n, O_CREAT | O_WRONLY, 0644)); int fd = open(n, O_WRONLY); write(fd, "before\n", 7); close(fd); }
	put("flagged", O_CREAT); setxattr("flagged", NAME, "0083;65000000;Safari;", 21, 0, 0);
}
int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0); char self[4096]; if (!realpath(argv[0], self)) snprintf(self, sizeof self, "%s", argv[0]); // (a sandboxed one may not look at its own folder)
	if (argc == 2 && !strcmp(argv[1], "own")) return own();
	if (argc < 3) return 2;
	const char *folder = argv[argc - 1]; if ((mkdir(folder, 0755) && errno != EEXIST) || chdir(folder)) { perror(folder); return 100; }
	if (!strcmp(argv[1], "set")) {
		put("a", O_CREAT); put("b", O_CREAT); mkdir("d", 0755); int fd = open("b", O_RDONLY), w = open("b", O_RDWR);
		void *f = CALL(void *, qtn_file_alloc); printf("  set flags: %d\n", CALL(int, qtn_file_set_flags, f, 0x83)); printf("  set identifier: %d\n", CALL(int, qtn_file_set_identifier, f, "tester"));
		printf("  apply to a path: %d\n", CALL(int, qtn_file_apply_to_path, f, "a")); made("the file", "a");
		printf("  apply to a missing path: %d\n", CALL(int, qtn_file_apply_to_path, f, "missing"));
		printf("  apply to a folder: %d\n", CALL(int, qtn_file_apply_to_path, f, "d")); made("the folder", "d");
		printf("  apply to a descriptor that reads: %d\n", CALL(int, qtn_file_apply_to_fd, f, fd)); made("the file", "b"); printf("  apply to one that writes: %d\n", CALL(int, qtn_file_apply_to_fd, f, w)); made("the file", "b");
		chmod("a", 0444); CALL(int, qtn_file_set_flags, f, 0xc3); printf("  apply again, read-only: %d\n", CALL(int, qtn_file_apply_to_path, f, "a")); made("the file", "a");
		void *g = CALL(void *, qtn_file_alloc); printf("  read back: %d\n", CALL(int, qtn_file_init_with_path, g, "b")); printf("  its flags: %x\n", CALL(unsigned, qtn_file_get_flags, g)); return 0;
	}
	prepare();
	if (!strcmp(argv[1], "as") && argc == 4) {
		unsigned long flags = strtoul(argv[2], NULL, 16);
		if (flags) { void *p = CALL(void *, qtn_proc_alloc); CALL(int, qtn_proc_set_flags, p, (unsigned) flags); CALL(int, qtn_proc_set_identifier, p, "tester"); printf("  apply to self: %d\n", CALL(int, qtn_proc_apply_to_self, p)); }
	} else if (strcmp(argv[1], "write")) return 2;
	writes(argv, self);
	return 0;
}
