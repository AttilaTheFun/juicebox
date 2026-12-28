// A file's quarantine flag, read as Gatekeeper's service reads it (libquarantine).
// On a Mac (27.0.1): a missing file is ENOENT; a file or folder without the flag and this process are "not quarantined" (-1);
// one with the flag answers it; a broken flag is EINVAL. Before 2026-12-28 every one of them was EINVAL here.
//   cc -w -o quarantine quarantine.c && ./quarantine     Exit status: the number of wrong answers.
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

static int wrong;
static void *call(const char *name) {
	void *found = dlsym(RTLD_DEFAULT, name);
	if (!found) { printf("no %s\n", name); exit(100); }
	return found;
}
static void check(const char *what, int got, int expected) {
	printf("%s %s: %d\n", got == expected ? "ok   " : "WRONG", what, got);
	wrong += got != expected;
}

int main(void) {
	void *(*file)(void) = call("_qtn_file_alloc"), *(*process)(void) = call("_qtn_proc_alloc");
	int (*by_path)(void *, const char *) = call("_qtn_file_init_with_path"), (*by_descriptor)(void *, int) = call("_qtn_file_init_with_fd");
	int (*own)(void *) = call("_qtn_proc_init_with_self");
	unsigned (*flags)(void *) = call("_qtn_file_get_flags");
	const char flag[] = "0083;65000000;Safari;";

	char folder[] = "/tmp/quarantine-XXXXXX";
	if (!mkdtemp(folder) || chdir(folder)) return 100;
	int plain = open("plain", O_CREAT | O_RDWR, 0644), flagged = open("flagged", O_CREAT | O_RDWR, 0644);
	close(open("broken", O_CREAT | O_RDWR, 0644));
	if (fsetxattr(flagged, "com.apple.quarantine", flag, strlen(flag), 0, 0) || setxattr("broken", "com.apple.quarantine", "zz", 2, 0, 0)) return 100;

	check("a missing file", by_path(file(), "missing"), 2);
	check("a file without the flag", by_path(file(), "plain"), -1);
	check("... by its descriptor", by_descriptor(file(), plain), -1);
	check("a folder without it", by_path(file(), folder), -1);
	void *answer = file();
	check("a file with the flag", by_path(answer, "flagged"), 0);
	check("... its value", flags(answer), 0x83);
	answer = file();
	check("... by its descriptor", by_descriptor(answer, flagged), 0);
	check("... its value", flags(answer), 0x83);
	check("a broken flag", by_path(file(), "broken"), 22);
	check("this process", own(process()), -1);
	unlink("plain"); unlink("flagged"); unlink("broken"); chdir("/"); rmdir(folder);
	return wrong;
}
