// ajd: the launcher inside juicebox's macOS (rules_applejuice's actions run through it). Listens on the socket its
// argument names (as macOS sees it, below /Volumes/SystemRoot); for each connection takes the client's three
// descriptors and its command, runs the command on them (fork, chdir, exec with the given environment and PATH lookup)
// and answers its exit status. `applejuice up` puts this file in the prefix; the boot compiles it with Xcode's clang
// (xcrun clang -O2 -o ajd ajd.c) and starts it with launchctl submit. It runs commands as the user it runs as.
//
// The request, one per connection: the client's stdin, stdout and stderr as SCM_RIGHTS, and a byte stream: u32 total
// length, then NUL-terminated strings: the directory, argc (decimal), the arguments, envc (decimal), the environment's
// NAME=value pairs. The answer: an i32, the exit status (128 + signal for a signal), or -1 when the command could not
// be started (its error on the client's stderr).
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#define AJ_MAX_REQUEST (4 << 20)

static int receive(int s, int fds[3], char** data, uint32_t* length)
{
	char control[CMSG_SPACE(3 * sizeof(int))];
	uint32_t total = 0;
	struct iovec io = { &total, sizeof(total) };
	struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof(control) };
	if (recvmsg(s, &m, MSG_WAITALL) != sizeof(total))
		return -1;
	struct cmsghdr* c = CMSG_FIRSTHDR(&m);
	if (!c || c->cmsg_type != SCM_RIGHTS || c->cmsg_len != CMSG_LEN(3 * sizeof(int)))
		return -1;
	memcpy(fds, CMSG_DATA(c), 3 * sizeof(int));
	if (total == 0 || total > AJ_MAX_REQUEST)
		return -1;
	*data = malloc(total);
	for (uint32_t got = 0; got < total;)
	{
		ssize_t n = read(s, *data + got, total - got);
		if (n <= 0)
			return -1;
		got += (uint32_t) n;
	}
	*length = total;
	return 0;
}

static void serve(int s)
{
	int fds[3];
	char* data = NULL;
	uint32_t length = 0;
	int32_t status = -1;
	if (receive(s, fds, &data, &length) != 0 || data[length - 1] != 0)
		_exit(1);
	char* p = data;
	char* end = data + length;
	const char* directory = p; p += strlen(p) + 1;
	int argc = atoi(p); p += strlen(p) + 1;
	char** argv = calloc((size_t) argc + 1, sizeof(char*));
	for (int i = 0; i < argc && p < end; i++) { argv[i] = p; p += strlen(p) + 1; }
	int envc = p < end ? atoi(p) : 0; p += strlen(p) + 1;
	char** envp = calloc((size_t) envc + 1, sizeof(char*));
	for (int i = 0; i < envc && p < end; i++) { envp[i] = p; p += strlen(p) + 1; }
	pid_t child = fork();
	if (child == 0)
	{
		for (int i = 0; i < 3; i++)
			if (fds[i] != i) { dup2(fds[i], i); close(fds[i]); }
		close(s);
		signal(SIGPIPE, SIG_DFL);
		if (chdir(directory) != 0) { dprintf(2, "ajd: cd %s: %s\n", directory, strerror(errno)); _exit(127); }
		extern char** environ;
		environ = envp;
		execvp(argv[0], argv);
		dprintf(2, "ajd: %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	for (int i = 0; i < 3; i++)
		close(fds[i]);
	int raw;
	if (child > 0 && waitpid(child, &raw, 0) == child)
		status = WIFEXITED(raw) ? WEXITSTATUS(raw) : 128 + WTERMSIG(raw);
	write(s, &status, sizeof(status));
	_exit(0);
}

int main(int argc, char** argv)
{
	if (argc != 2)
	{
		fprintf(stderr, "usage: ajd <socket>\n");
		return 2;
	}
	signal(SIGCHLD, SIG_IGN); // (the per-connection processes are reaped by the kernel)
	signal(SIGPIPE, SIG_IGN);
	int l = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	strncpy(a.sun_path, argv[1], sizeof(a.sun_path) - 1);
	unlink(a.sun_path);
	if (l < 0 || bind(l, (struct sockaddr*) &a, sizeof(a)) != 0 || listen(l, 256) != 0)
	{
		fprintf(stderr, "ajd: %s: %s\n", a.sun_path, strerror(errno));
		return 1;
	}
	chmod(a.sun_path, 0666);
	fprintf(stderr, "ajd: listening on %s\n", a.sun_path);
	for (;;)
	{
		int s = accept(l, NULL, NULL);
		if (s < 0)
			continue;
		pid_t p = fork();
		if (p == 0)
		{
			signal(SIGCHLD, SIG_DFL);
			close(l);
			serve(s);
		}
		close(s);
	}
}
