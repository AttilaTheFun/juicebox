// ajd: the launcher inside juicebox's macOS (rules_applejuice's actions run through it). Listens on the socket its
// argument names (as macOS sees it, below /Volumes/SystemRoot); for each connection takes the client's three
// descriptors and its command, runs the command on them (fork, chdir, exec with the given environment and PATH lookup)
// and answers its exit status. `applejuice up` puts this file and ajd_request.h in the prefix; the boot compiles it with
// Xcode's clang and starts it with launchctl submit. It runs commands as the user it runs as.
//
// It runs anything it is asked to, so it answers only its owner: the socket is made 0600 (in the boot's state
// directory, which `applejuice up` makes 0700), and each connection's peer must have ajd's own uid (getpeereid, which
// Darling answers from Linux's SO_PEERCRED), or the connection is closed unanswered; if the peer's credentials can't be
// read, it is refused too. In Darling's root mode both are root; in the rootless mode, the user who booted. What this
// protects is the Linux side: other Linux users reaching the socket. It does not set macOS processes apart from each
// other: in root mode every Apple process is Linux uid 0, so any of them would pass.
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
#include "ajd_request.h"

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
	// (only ajd's own user: anyone else's connection is closed unanswered, before anything is read)
	uid_t peer;
	gid_t peerGroup;
	if (getpeereid(s, &peer, &peerGroup) != 0 || peer != geteuid())
	{
		fprintf(stderr, "ajd: refused a connection from uid %d\n", (int) peer);
		_exit(1);
	}
	if (receive(s, fds, &data, &length) != 0)
		_exit(1);
	uint32_t argc, envc;
	if (aj_counts(data, length, &argc, &envc) != 0)
	{
		fprintf(stderr, "ajd: refused a malformed request (%u bytes)\n", length);
		for (int i = 0; i < 3; i++)
			close(fds[i]);
		write(s, &status, sizeof(status));
		_exit(1);
	}
	struct aj_request r = { .argc = argc, .argv = calloc((size_t) argc + 1, sizeof(char*)), .envc = envc, .envp = calloc((size_t) envc + 1, sizeof(char*)) };
	if (!r.argv || !r.envp || aj_parse(data, length, &r) != 0)
		_exit(1);
	pid_t child = fork();
	if (child == 0)
	{
		for (int i = 0; i < 3; i++)
			if (fds[i] != i) { dup2(fds[i], i); close(fds[i]); }
		close(s);
		signal(SIGPIPE, SIG_DFL);
		if (chdir(r.directory) != 0) { dprintf(2, "ajd: cd %s: %s\n", r.directory, strerror(errno)); _exit(127); }
		extern char** environ;
		environ = (char**) r.envp;
		execvp(r.argv[0], (char* const*) r.argv);
		dprintf(2, "ajd: %s: %s\n", r.argv[0], strerror(errno));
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
	umask(077); // (the socket is never, even for a moment, anyone else's to connect to)
	int l = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	strncpy(a.sun_path, argv[1], sizeof(a.sun_path) - 1);
	unlink(a.sun_path);
	if (l < 0 || bind(l, (struct sockaddr*) &a, sizeof(a)) != 0 || listen(l, 256) != 0)
	{
		fprintf(stderr, "ajd: %s: %s\n", a.sun_path, strerror(errno));
		return 1;
	}
	chmod(a.sun_path, 0600); // (its owner only: ajd's user, the boot's)
	// the commands' umask: a Mac's (022), never the 077 above, which would leave every file a build writes its owner's
	// alone (and an app's files' modes go into its .ipa)
	umask(022);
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
