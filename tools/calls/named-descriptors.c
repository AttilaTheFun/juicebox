// named-descriptors: opening /dev/fd/<number> and /dev/stdin is a copy of the descriptor, for any user.
//
// Every user but root was refused a pipe's (juicebox): Linux opens the file behind the name anew and asks for its
// permissions, where XNU copies the descriptor. bash's `cat <(echo x)` and `while read ...; done < <(...)` ended with
// "/dev/fd/62: Permission denied", and a script without `set -e` went on without them.
//
//   xcrun clang -o /tmp/named-descriptors named-descriptors.c && /tmp/named-descriptors     (as a user, and as root)
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int bad;
static void check(const char *what, int right) { printf("%s  %s\n", right ? "ok   " : "WRONG", what); bad += !right; }
static int by_name(int fd, int flags) { char name[32]; snprintf(name, sizeof name, "/dev/fd/%d", fd); errno = 0; return open(name, flags); }
static int shell(const char *script, const char *want) {
	char said[256] = ""; FILE *f = popen(script, "r"); size_t n = f ? fread(said, 1, sizeof said - 1, f) : 0; said[n] = 0;
	int status = f ? pclose(f) : -1;
	if (status || strcmp(said, want)) printf("       it said \"%s\", status %d\n", said, status);
	return !status && !strcmp(said, want);
}
int main(void) {
	int p[2], fd; char c[8] = "";
	printf("user %d\n", (int)geteuid());
	pipe(p); fd = by_name(p[0], O_RDONLY); check("a pipe's reading end, opened by its name", fd >= 0);
	write(p[1], "abc", 3); check("  reads what the pipe holds", fd >= 0 && read(fd, c, 3) == 3 && !memcmp(c, "abc", 3));
	int out = by_name(p[1], O_WRONLY | O_CREAT | O_TRUNC); check("a pipe's writing end, as a shell's > opens it", out >= 0);
	check("  what is written there arrives", out >= 0 && write(out, "de", 2) == 2 && read(p[0], c, 2) == 2 && !memcmp(c, "de", 2));
	check("the reading end for writing: EACCES", by_name(p[0], O_WRONLY) < 0 && errno == EACCES);
	int kept = by_name(p[0], O_RDONLY | O_CLOEXEC); check("O_CLOEXEC is kept", kept >= 0 && (fcntl(kept, F_GETFD) & FD_CLOEXEC));
	check("  and not set without it", fd >= 0 && !(fcntl(fd, F_GETFD) & FD_CLOEXEC));
	char name[] = "/tmp/named-XXXXXX"; int file = mkstemp(name); unlink(name); write(file, "0123456789", 10); lseek(file, 4, SEEK_SET);
	int same = by_name(file, O_RDONLY); check("a file's place is shared", same >= 0 && read(same, c, 2) == 2 && !memcmp(c, "45", 2) && lseek(file, 0, SEEK_CUR) == 6);
	int none = by_name(200, O_RDONLY); check("a descriptor that isn't open: EBADF", none < 0 && errno == EBADF); if (none < 0) printf("       (%s)\n", strerror(errno));
	check("cat <(echo x)", shell("/bin/bash -c 'cat <(echo x)' 2>&1", "x\n"));
	check("while read ... done < <(...)", shell("/bin/bash -c 'while read -r l; do echo \"got $l\"; done < <(echo a; echo b)' 2>&1", "got a\ngot b\n"));
	check("tee >(cat)", shell("/bin/bash -c 'echo y | tee >(cat >&2) > /dev/null; sleep 0.3' 2>&1", "y\n"));
	check("echo z | cat /dev/stdin", shell("echo z | cat /dev/stdin 2>&1", "z\n"));
	printf(bad ? "%d WRONG\n" : "all right\n", bad);
	return bad != 0;
}
