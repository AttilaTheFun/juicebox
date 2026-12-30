// A program that writes another process into the record of who used a socket last (juicebox's own: darlingserver's
// socket-users.h) must not be taken for that process: LOCAL_PEERTOKEN, by which programs decide whom they trust, answers
// only where Linux names the same one. In juicebox only, as root (unix-peer-pid.sh runs it); a Mac has no such file.
#include <fcntl.h>
#include <mach/message.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#define FILE_ "/Volumes/SystemRoot/dev/shm/darling-socket-users"
struct record { uint64_t number, last[2], shut; };
static int wrong;

static pid_t token_of(int fd) // -1: refused
{
	audit_token_t t; socklen_t n = sizeof t;
	return getsockopt(fd, SOL_LOCAL, LOCAL_PEERTOKEN, &t, &n) ? -1 : (pid_t)t.val[5];
}
static void is(const char *what, pid_t got, pid_t wanted)
{
	printf("%s %s: %s\n", got == wanted ? "ok   " : "WRONG", what, got == -1 ? "refused" : got == wanted ? "named" : "another process is named");
	wrong |= got != wanted;
}
// In every record that has process `from` at one end: `to`, as some record has it. How many were changed
static int forge(pid_t from, pid_t to)
{
	struct stat st; int fd = open(FILE_, O_RDWR), changed = 0; uint64_t as = 0;
	if (fd < 0 || fstat(fd, &st)) { perror(FILE_); exit(2); }
	uint64_t *all = mmap(NULL, st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct record *r = (struct record *)(all + 4); size_t n = (st.st_size - 32) / sizeof *r;
	for (size_t i = 0; i < n && !as; i++) for (int k = 0; k < 2; k++) if ((pid_t)r[i].last[k] == to && r[i].number) as = r[i].last[k];
	for (size_t i = 0; i < n && as; i++) for (int k = 0; k < 2; k++) if ((pid_t)r[i].last[k] == from && r[i].number) r[i].last[k] = as, changed++;
	munmap(all, st.st_size); close(fd); return changed;
}

int main(void)
{
	struct sockaddr_un at = { .sun_family = AF_UNIX }; int go[2], done[2]; char b;
	setvbuf(stdout, NULL, _IOLBF, 0); alarm(60); snprintf(at.sun_path, sizeof at.sun_path, "/tmp/unix-peer-forged.%d", getpid()); unlink(at.sun_path);
	int l = socket(AF_UNIX, SOCK_STREAM, 0); if (bind(l, (void *)&at, sizeof at) || listen(l, 4) || pipe(go) || pipe(done)) { perror("listen"); return 2; }
	pid_t me = getpid(), child = fork();
	if (!child) {
		int c = socket(AF_UNIX, SOCK_STREAM, 0); if (connect(c, (void *)&at, sizeof at)) _exit(2);
		write(c, "x", 1); is("the program looks at the app, which listens by itself", token_of(c), me); write(done[1], "", 1); read(go[0], &b, 1);
		write(c, "x", 1); write(done[1], "", 1); read(go[0], &b, 1); _exit(wrong);
	}
	int s = accept(l, NULL, NULL); read(done[0], &b, 1); is("the app looks at the program, which connected by itself", token_of(s), child);
	// (what the program could do to itself: it is root here too, and the file is root's)
	for (int to = 1; ; to = me) { if (!forge(child, to)) { printf("WRONG nothing to forge\n"); wrong = 1; } is(to == 1 ? "the record names process 1 instead" : "the record names the app itself instead", token_of(s), -1); if (to == me) break; 
		write(go[1], "", 1); read(done[0], &b, 1); is("the program uses its end again", token_of(s), child); }
	int st; write(go[1], "", 1); waitpid(child, &st, 0); is("the program has ended", token_of(s), -1); unlink(at.sun_path);
	return wrong || st;
}
