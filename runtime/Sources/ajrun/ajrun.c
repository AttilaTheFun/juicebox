// ajrun: runs a command inside juicebox's macOS through ajd (runtime/launcher/ajd.c), as if it ran here: the same
// stdin, stdout and stderr, this directory (as macOS sees it: under /Volumes/SystemRoot), the given environment, and
// its exit status. One of rules_applejuice's actions is one ajrun: 17 ms a call (measured 2026-12-16).
//   ajrun [-s <socket>] [-e NAME=value]... [--] <command> [args...]
// The socket: -s, or $APPLEJUICE_SOCKET (the boot's state directory's aj.sock). The environment is only what -e gives,
// PATH and DEVELOPER_DIR. The protocol is ajd.c's.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static char* buffer;
static size_t used, size;
static void put(const char* s)
{
	size_t n = strlen(s) + 1;
	if (used + n > size) { size = (used + n) * 2; buffer = realloc(buffer, size); }
	memcpy(buffer + used, s, n);
	used += n;
}

int main(int argc, char** argv)
{
	const char* env[256];
	int envc = 0;
	int i = 1;
	env[envc++] = "PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin";
	env[envc++] = "DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer";
	// (no default: the boot's own state directory's socket, which only its owner may reach)
	const char* socketPath = getenv("APPLEJUICE_SOCKET");
	for (; i < argc; i++)
	{
		if (strcmp(argv[i], "--") == 0) { i++; break; }
		if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) { socketPath = argv[++i]; continue; }
		if (strcmp(argv[i], "-e") == 0 && i + 1 < argc && envc < 255) { env[envc++] = argv[++i]; continue; }
		break;
	}
	if (i >= argc || !socketPath) { fprintf(stderr, "usage: ajrun [-s <socket>] [-e NAME=value]... [--] <command> [args...] (or APPLEJUICE_SOCKET)\n"); return 2; }
	char cwd[4096], directory[4200], number[32];
	if (!getcwd(cwd, sizeof(cwd))) { perror("ajrun: getcwd"); return 2; }
	snprintf(directory, sizeof(directory), "/Volumes/SystemRoot%s", cwd);
	put(directory);
	snprintf(number, sizeof(number), "%d", argc - i); put(number);
	for (int k = i; k < argc; k++) put(argv[k]);
	snprintf(number, sizeof(number), "%d", envc); put(number);
	for (int k = 0; k < envc; k++) put(env[k]);
	int s = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	strncpy(a.sun_path, socketPath, sizeof(a.sun_path) - 1);
	if (s < 0 || connect(s, (struct sockaddr*) &a, sizeof(a)) != 0) { fprintf(stderr, "ajrun: connect %s: ", socketPath); perror(NULL); return 2; }
	uint32_t total = (uint32_t) used;
	int fds[3] = { 0, 1, 2 };
	char control[CMSG_SPACE(sizeof(fds))];
	memset(control, 0, sizeof(control));
	struct iovec io = { &total, sizeof(total) };
	struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof(control) };
	struct cmsghdr* c = CMSG_FIRSTHDR(&m);
	c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(fds));
	memcpy(CMSG_DATA(c), fds, sizeof(fds));
	if (sendmsg(s, &m, 0) != sizeof(total) || write(s, buffer, used) != (ssize_t) used) { perror("ajrun: send"); return 2; }
	int32_t status;
	if (read(s, &status, sizeof(status)) != sizeof(status)) { fprintf(stderr, "ajrun: no answer from ajd\n"); return 2; }
	return status < 0 ? 127 : status;
}
