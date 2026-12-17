// ajrun: runs a command inside juicebox's macOS through ajd (runtime/launcher/ajd.c), as if it ran here: the same
// stdin, stdout and stderr, this directory (as macOS sees it: under /Volumes/SystemRoot), and its exit status. One of
// rules_applejuice's actions is one ajrun (about 20 ms a call). The socket: -s, or $APPLEJUICE_SOCKET (the boot's state
// directory's aj.sock, which only its owner may reach). The protocol is ajd.c's (launcher/ajd_request.h).
//
// Two ways to call it:
//   ajrun [-s <socket>] [-e NAME=value]... [--] <command> [args...]
//       the command as macOS names it; the environment only PATH, DEVELOPER_DIR and what -e gives
//   <...>/Contents/Developer/<path>   (a link to ajrun in an Xcode-shaped directory of forwarders: rules_applejuice's)
//       Xcode's own <path> in macOS (/Applications/Xcode.app/Contents/Developer/<path>), with this process's whole
//       environment and arguments, in which this directory's Contents/Developer becomes macOS Xcode's, and this
//       working directory's absolute path the same directory as macOS sees it (below /Volumes/SystemRoot).
#define _GNU_SOURCE
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define MACOS_DEVELOPER "/Applications/Xcode.app/Contents/Developer"
#define SYSTEM_ROOT "/Volumes/SystemRoot"
#define DEVELOPER_SEGMENT "/Contents/Developer/"

static char* buffer;
static size_t used, size;
static void put(const char* s)
{
	size_t n = strlen(s) + 1;
	if (used + n > size) { size = (used + n) * 2; buffer = realloc(buffer, size); if (!buffer) { perror("ajrun"); exit(2); } }
	memcpy(buffer + used, s, n);
	used += n;
}

// `s` with every occurrence of `from` replaced by `to` (a new string; `s` itself when `from` is absent or empty)
static char* replace_all(const char* s, const char* from, const char* to)
{
	size_t lf = strlen(from), lt = strlen(to);
	if (lf == 0 || !strstr(s, from))
		return (char*) s;
	size_t count = 0;
	for (const char* p = s; (p = strstr(p, from)); p += lf)
		count++;
	char* out = malloc(strlen(s) + count * (lt > lf ? lt - lf : 0) + 1);
	if (!out) { perror("ajrun"); exit(2); }
	char* o = out;
	for (const char* p = s;;)
	{
		const char* q = strstr(p, from);
		if (!q) { strcpy(o, p); break; }
		memcpy(o, p, (size_t) (q - p)); o += q - p;
		memcpy(o, to, lt); o += lt;
		p = q + lf;
	}
	return out;
}

// `s` with `from` replaced by `to` where it starts a value: at the start, or right after '=', ':' or ',' (a relative
// path, as Bazel gives DEVELOPER_DIR and friends, is replaced only where a path can begin, never inside a word)
static char* replace_at_starts(const char* s, const char* from, const char* to)
{
	size_t lf = strlen(from), lt = strlen(to);
	if (lf == 0 || !strstr(s, from))
		return (char*) s;
	char* out = malloc(strlen(s) * (lt / lf + 2) + lt + 1);
	if (!out) { perror("ajrun"); exit(2); }
	char* o = out;
	for (const char* p = s; *p;)
	{
		int start = p == s || p[-1] == '=' || p[-1] == ':' || p[-1] == ',';
		if (start && strncmp(p, from, lf) == 0) { memcpy(o, to, lt); o += lt; p += lf; }
		else *o++ = *p++;
	}
	*o = 0;
	return out;
}

// A value as macOS should see it: this directory's Contents/Developer, absolute or relative to the working directory,
// becomes macOS Xcode's; the working directory's absolute path (unless it is "/") the same directory below
// /Volumes/SystemRoot.
static char* to_macos(const char* s, const char* linuxDeveloper, const char* relativeDeveloper, const char* cwd, const char* macCwd)
{
	char* t = replace_all(s, linuxDeveloper, MACOS_DEVELOPER);
	if (relativeDeveloper[0])
		t = replace_at_starts(t, relativeDeveloper, MACOS_DEVELOPER);
	if (strlen(cwd) > 1)
		t = replace_all(t, cwd, macCwd);
	return t;
}

// The path this was called by, absolute: argv[0] as given (made absolute against the working directory), or found on
// PATH when it is a bare name. NULL if it can't be told.
static char* called_as(const char* argv0, const char* cwd)
{
	static char path[PATH_MAX];
	if (strchr(argv0, '/'))
	{
		if (argv0[0] == '/')
			snprintf(path, sizeof(path), "%s", argv0);
		else
			snprintf(path, sizeof(path), "%s/%s", cwd, argv0);
		return path;
	}
	const char* p = getenv("PATH");
	while (p && *p)
	{
		const char* colon = strchr(p, ':');
		size_t n = colon ? (size_t) (colon - p) : strlen(p);
		if (n > 0)
		{
			snprintf(path, sizeof(path), "%.*s/%s", (int) n, p, argv0);
			if (path[0] != '/')
			{
				char relative[PATH_MAX];
				snprintf(relative, sizeof(relative), "%s", path);
				snprintf(path, sizeof(path), "%s/%s", cwd, relative);
			}
			if (access(path, X_OK) == 0)
				return path;
		}
		p = colon ? colon + 1 : NULL;
	}
	return NULL;
}

int main(int argc, char** argv)
{
	char cwd[PATH_MAX], directory[PATH_MAX + 64], number[32];
	if (!getcwd(cwd, sizeof(cwd))) { perror("ajrun: getcwd"); return 2; }
	snprintf(directory, sizeof(directory), SYSTEM_ROOT "%s", cwd);
	const char* socketPath = getenv("APPLEJUICE_SOCKET");

	// a forwarder? (called by a path with .../Contents/Developer/ in it)
	char* self = called_as(argv[0], cwd);
	char* segment = self ? strstr(self, DEVELOPER_SEGMENT) : NULL;
	char** cargv;
	int cargc;
	char** cenv;
	int cenvc = 0;
	if (segment)
	{
		// this directory's Contents/Developer (on Linux), and the tool's path in macOS's Xcode
		size_t prefix = (size_t) (segment - self) + strlen(DEVELOPER_SEGMENT) - 1;
		char linuxDeveloper[PATH_MAX];
		snprintf(linuxDeveloper, sizeof(linuxDeveloper), "%.*s", (int) prefix, self);
		char* tool = malloc(strlen(MACOS_DEVELOPER) + strlen(self + prefix) + 1);
		strcpy(tool, MACOS_DEVELOPER);
		strcat(tool, self + prefix);
		char macCwd[PATH_MAX + 64];
		snprintf(macCwd, sizeof(macCwd), "%s", directory);
		// (the same directory relative to the working directory, when it is below it: Bazel's external/... paths)
		size_t lc = strlen(cwd);
		const char* relativeDeveloper = (strncmp(linuxDeveloper, cwd, lc) == 0 && linuxDeveloper[lc] == '/') ? linuxDeveloper + lc + 1 : "";
		cargc = argc;
		cargv = calloc((size_t) argc + 1, sizeof(char*));
		cargv[0] = tool;
		for (int k = 1; k < argc; k++)
			cargv[k] = to_macos(argv[k], linuxDeveloper, relativeDeveloper, cwd, macCwd);
		extern char** environ;
		int n = 0;
		while (environ[n])
			n++;
		cenv = calloc((size_t) n + 3, sizeof(char*));
		for (int k = 0; k < n; k++)
		{
			if (strncmp(environ[k], "PATH=", 5) == 0 || strncmp(environ[k], "APPLEJUICE_SOCKET=", 18) == 0)
				continue;
			cenv[cenvc++] = to_macos(environ[k], linuxDeveloper, relativeDeveloper, cwd, macCwd);
		}
		cenv[cenvc++] = "PATH=" MACOS_DEVELOPER "/Toolchains/XcodeDefault.xctoolchain/usr/bin:" MACOS_DEVELOPER "/usr/bin:/usr/bin:/bin:/usr/sbin:/sbin";
		// (DEVELOPER_DIR at least: if the action set one, its rewrite came first and stands)
		int hasDeveloperDir = 0;
		for (int k = 0; k < cenvc; k++)
			if (strncmp(cenv[k], "DEVELOPER_DIR=", 14) == 0)
				hasDeveloperDir = 1;
		if (!hasDeveloperDir)
			cenv[cenvc++] = "DEVELOPER_DIR=" MACOS_DEVELOPER;
	}
	else
	{
		cenv = calloc((size_t) argc + 3, sizeof(char*));
		cenv[cenvc++] = "PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin";
		cenv[cenvc++] = "DEVELOPER_DIR=" MACOS_DEVELOPER;
		int i = 1;
		for (; i < argc; i++)
		{
			if (strcmp(argv[i], "--") == 0) { i++; break; }
			if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) { socketPath = argv[++i]; continue; }
			if (strcmp(argv[i], "-e") == 0 && i + 1 < argc) { cenv[cenvc++] = argv[++i]; continue; }
			break;
		}
		if (i >= argc)
		{
			fprintf(stderr, "usage: ajrun [-s <socket>] [-e NAME=value]... [--] <command> [args...] (or APPLEJUICE_SOCKET)\n");
			return 2;
		}
		cargv = argv + i;
		cargc = argc - i;
	}
	if (!socketPath) { fprintf(stderr, "ajrun: no socket: -s or APPLEJUICE_SOCKET (the boot's state directory's aj.sock)\n"); return 2; }

	put(directory);
	snprintf(number, sizeof(number), "%d", cargc); put(number);
	for (int k = 0; k < cargc; k++) put(cargv[k]);
	snprintf(number, sizeof(number), "%d", cenvc); put(number);
	for (int k = 0; k < cenvc; k++) put(cenv[k]);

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
