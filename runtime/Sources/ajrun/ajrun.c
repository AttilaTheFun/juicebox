// ajrun: runs a command inside juicebox's macOS through ajd (runtime/launcher/ajd.c), as if it ran here: the same
// stdin, stdout and stderr, this directory (as macOS sees it: under /Volumes/SystemRoot), and its exit status. One of
// rules_applejuice's actions is one ajrun (about 20 ms a call). The socket: -s, or $APPLEJUICE_SOCKET (the boot's state
// directory's aj.sock, which only its owner may reach). The protocol is ajd.c's (launcher/ajd_request.h).
//
// Two ways to call it:
//   ajrun [-s <socket>] [-e NAME=value]... [--] <command> [args...]
//       the command as macOS names it; the environment only PATH, DEVELOPER_DIR and what -e gives
//   a forwarder (a link to ajrun; rules_applejuice's toolchains are made of them), one of:
//     <...>/Contents/Developer/<path>     Xcode's own <path> in macOS (/Applications/Xcode.app/Contents/Developer/<path>)
//     <...>/applejuice-root/<path>        macOS's own /<path> (/usr/bin/xcrun, /usr/bin/codesign, ...)
//     <...>/<name>, with <name>.macho/<name> beside it   that Mach-O program, by its own name (built by the build:
//                                         apple_support's wrapped_clang, say)
//   with this process's whole environment and arguments, as a Mac's Bazel would give them: the forwarders' Contents/Developer
//   (absolute, or relative to the working directory) becomes macOS Xcode's; the working directory's absolute path the
//   same directory as macOS sees it (below /Volumes/SystemRoot); and what Bazel's spawn runner does on a Mac is done
//   here: DEVELOPER_DIR and SDKROOT from XCODE_VERSION_OVERRIDE and APPLE_SDK_PLATFORM/APPLE_SDK_VERSION_OVERRIDE, and
//   its placeholders (__BAZEL_XCODE_DEVELOPER_DIR__, __BAZEL_XCODE_SDKROOT__, and __APPLEJUICE_SDKROOT__, the SDKROOT
//   a Linux action is given for rules_swift's worker to substitute) made those paths.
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
#define ROOT_SEGMENT "/applejuice-root/"
#define SDKROOT_TOKEN "__APPLEJUICE_SDKROOT__"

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

// Whether a value starts at `p` in `s`: at the start, or right after '=', ':' or ',' (NAME=value, PATH lists, -Ifoo,
// a,b), or a response file's line, quote or '@' (a path is replaced only where one can begin, never inside a word)
static int value_start(const char* s, const char* p)
{
	return p == s || (p[-1] != 0 && strchr("=:,\n\"'@", p[-1]) != NULL);
}

// The characters that end a path's component in a value
#define COMPONENT_END "/:,\n\"' "

// `s` with `from` replaced by `to` where it starts a value (value_start: a relative path, as Bazel gives DEVELOPER_DIR
// and friends, never inside a word)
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
		if (value_start(s, p) && strncmp(p, from, lf) == 0) { memcpy(o, to, lt); o += lt; p += lf; }
		else *o++ = *p++;
	}
	*o = 0;
	return out;
}

// A value as macOS should see it: this directory's Contents/Developer, absolute or relative to the working directory,
// becomes macOS Xcode's; the working directory's absolute path (unless it is "/") the same directory below
// /Volumes/SystemRoot.
static const char* sdkroot; // (the SDK Bazel's environment names, as macOS's xcrun names it; NULL if none)

// Whether the absolute path at `p` (up to its end, or a ':' or ',') is a Linux one that macOS would not see as such:
// its first component one macOS's root lacks (/root, /home, /srv, a build's own directory), or below /tmp a directory
// that exists here (made by the action: mktemp). macOS's own (/Applications, /usr, /System, /private, ...) stay.
static int linux_only(const char* p)
{
	static const char* const macos[] = { "Applications", "Library", "System", "Users", "Volumes", "bin", "cores", "dev",
		"etc", "private", "sbin", "tmp", "usr", "var", "opt", NULL };
	if (p[0] != '/' || p[1] == '/' || p[1] == 0)
		return 0;
	const char* first = p + 1;
	size_t n = strcspn(first, COMPONENT_END);
	if (n == 0)
		return 0;
	char path[PATH_MAX];
	if (n == 3 && strncmp(first, "tmp", 3) == 0)
	{
		if (first[3] != '/')
			return 0;
		size_t m = strcspn(first + 4, COMPONENT_END);
		if (m == 0 || 5 + m >= sizeof(path))
			return 0;
		snprintf(path, sizeof(path), "/tmp/%.*s", (int) m, first + 4);
		return access(path, F_OK) == 0;
	}
	for (int k = 0; macos[k]; k++)
		if (strlen(macos[k]) == n && strncmp(first, macos[k], n) == 0)
			return 0;
	if (n + 2 >= sizeof(path))
		return 0;
	snprintf(path, sizeof(path), "/%.*s", (int) n, first);
	return access(path, F_OK) == 0;
}

// Where this process's /tmp really is, as a path from the machine's root: /tmp, unless /tmp is a bind mount of a
// directory (Bazel's sandbox gives each action its own, <sandbox>/_hermetic_tmp), which macOS sees at that path. From
// /proc/self/mountinfo: /tmp's entry (the last) names its directory within its filesystem, mounted whole at another
// entry's mount point.
static const char* real_tmp(void)
{
	static char real[PATH_MAX];
	if (real[0])
		return real;
	strcpy(real, "/tmp");
	FILE* f = fopen("/proc/self/mountinfo", "r");
	if (!f)
		return real;
	char line[4 * PATH_MAX], device[64] = "", root[PATH_MAX] = "", wholeAt[PATH_MAX] = "";
	char d[64], r[PATH_MAX], m[PATH_MAX];
	while (fgets(line, sizeof(line), f))
		if (sscanf(line, "%*s %*s %63s %4095s %4095s", d, r, m) == 3 && strcmp(m, "/tmp") == 0)
		{
			strcpy(device, d);
			strcpy(root, r);
		}
	if (device[0] && strcmp(root, "/") != 0)
	{
		rewind(f);
		while (fgets(line, sizeof(line), f))
			if (sscanf(line, "%*s %*s %63s %4095s %4095s", d, r, m) == 3 && strcmp(d, device) == 0 && strcmp(r, "/") == 0)
				strcpy(wholeAt, m);
		if (wholeAt[0])
			snprintf(real, sizeof(real), "%s%s", strcmp(wholeAt, "/") == 0 ? "" : wholeAt, root);
	}
	fclose(f);
	return real;
}

// `s` with each Linux-only absolute path (see linux_only) where a value starts given as macOS sees it: below
// /Volumes/SystemRoot (and /tmp's where it really is: real_tmp)
static char* system_root_paths(const char* s)
{
	size_t extra = 0;
	for (const char* p = s; *p; p++)
		if (value_start(s, p) && linux_only(p))
			extra += strlen(SYSTEM_ROOT) + strlen(real_tmp());
	if (!extra)
		return (char*) s;
	char* out = malloc(strlen(s) + extra + 1);
	if (!out) { perror("ajrun"); exit(2); }
	char* o = out;
	for (const char* p = s; *p;)
	{
		if (value_start(s, p) && linux_only(p))
		{
			memcpy(o, SYSTEM_ROOT, strlen(SYSTEM_ROOT));
			o += strlen(SYSTEM_ROOT);
			if (strncmp(p, "/tmp/", 5) == 0)
			{
				const char* t = real_tmp();
				memcpy(o, t, strlen(t));
				o += strlen(t);
				p += 4;
			}
		}
		*o++ = *p++;
	}
	*o = 0;
	return out;
}

static char* to_macos(const char* s, const char* linuxDeveloper, const char* relativeDeveloper, const char* cwd, const char* macCwd)
{
	char* t = (char*) s;
	if (linuxDeveloper[0])
		t = replace_all(t, linuxDeveloper, MACOS_DEVELOPER);
	char joined[2 * PATH_MAX + 64];
	// (made absolute against the working directory, as rules_swift's worker makes -resource-dir: before the working
	// directory's own rewrite below)
	if (relativeDeveloper[0])
	{
		snprintf(joined, sizeof(joined), "%s/%s", cwd, relativeDeveloper);
		t = replace_all(t, joined, MACOS_DEVELOPER);
		t = replace_at_starts(t, relativeDeveloper, MACOS_DEVELOPER);
	}
	snprintf(joined, sizeof(joined), "%s/__BAZEL_XCODE_DEVELOPER_DIR__", cwd);
	t = replace_all(t, joined, MACOS_DEVELOPER);
	t = replace_all(t, "__BAZEL_XCODE_DEVELOPER_DIR__", MACOS_DEVELOPER);
	if (sdkroot)
	{
		snprintf(joined, sizeof(joined), "%s/__BAZEL_XCODE_SDKROOT__", cwd);
		t = replace_all(t, joined, sdkroot);
		t = replace_all(t, "__BAZEL_XCODE_SDKROOT__", sdkroot);
		snprintf(joined, sizeof(joined), "%s/" SDKROOT_TOKEN, cwd);
		t = replace_all(t, joined, sdkroot);
		t = replace_all(t, SDKROOT_TOKEN, sdkroot);
	}
	if (strlen(cwd) > 1)
		t = replace_all(t, cwd, macCwd);
	return system_root_paths(t);
}

// The SDK a Mac's Bazel would set SDKROOT to for this environment (APPLE_SDK_PLATFORM, APPLE_SDK_VERSION_OVERRIDE: as
// `xcrun --sdk <platform><version> --show-sdk-path` names it), or NULL.
static const char* sdk_for(char** env)
{
	const char* platform = NULL;
	const char* version = NULL;
	for (int k = 0; env[k]; k++)
	{
		if (strncmp(env[k], "APPLE_SDK_PLATFORM=", 19) == 0) platform = env[k] + 19;
		if (strncmp(env[k], "APPLE_SDK_VERSION_OVERRIDE=", 27) == 0) version = env[k] + 27;
	}
	if (!platform || !version || !platform[0] || strchr(platform, '/') || strchr(version, '/'))
		return NULL;
	char* path = malloc(strlen(MACOS_DEVELOPER) + 2 * strlen(platform) + strlen(version) + 64);
	sprintf(path, MACOS_DEVELOPER "/Platforms/%s.platform/Developer/SDKs/%s%s.sdk", platform, platform, version);
	return path;
}

static const char* env_value(char** env, const char* name)
{
	size_t n = strlen(name);
	for (int k = 0; env[k]; k++)
		if (strncmp(env[k], name, n) == 0 && env[k][n] == '=')
			return env[k] + n + 1;
	return NULL;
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

	// a forwarder? (see the top)
	extern char** environ;
	char* self = called_as(argv[0], cwd);
	// (a link to a forwarder, as rules_applejuice's PATH directory holds: the forwarder it names, followed link by link
	// until one names a forwarder's path, never past the link to ajrun itself)
	if (self && !strstr(self, DEVELOPER_SEGMENT) && !strstr(self, ROOT_SEGMENT))
	{
		char probe[PATH_MAX];
		snprintf(probe, sizeof(probe), "%s", self);
		for (int hop = 0; hop < 8; hop++)
		{
			char target[PATH_MAX];
			ssize_t n = readlink(probe, target, sizeof(target) - 1);
			if (n <= 0)
				break;
			target[n] = 0;
			char next[2 * PATH_MAX];
			if (target[0] == '/')
				snprintf(next, sizeof(next), "%s", target);
			else
			{
				const char* slash = strrchr(probe, '/');
				snprintf(next, sizeof(next), "%.*s/%s", (int) (slash ? slash - probe : 0), probe, target);
			}
			if (strstr(next, DEVELOPER_SEGMENT) || strstr(next, ROOT_SEGMENT))
			{
				self = strdup(next);
				break;
			}
			snprintf(probe, sizeof(probe), "%s", next);
		}
	}
	char* segment = self ? strstr(self, DEVELOPER_SEGMENT) : NULL;
	char* rootSegment = self ? strstr(self, ROOT_SEGMENT) : NULL;
	char macho[2 * PATH_MAX + 16];
	int isMacho = 0;
	if (self && !segment && !rootSegment)
	{
		// (<name>.macho/<name>: the program keeps its own name, which some read: wrapped_clang_pp is clang++)
		const char* name = strrchr(self, '/');
		snprintf(macho, sizeof(macho), "%s.macho/%s", self, name ? name + 1 : self);
		isMacho = access(macho, F_OK) == 0;
	}
	char** cargv;
	int cargc;
	char* responseCopies[64];
	int responseCount = 0;
	char** cenv;
	int cenvc = 0;
	if (segment || rootSegment || isMacho)
	{
		// the forwarders' Contents/Developer on Linux (from this path, or DEVELOPER_DIR when Linux's), and the tool
		char linuxDeveloper[PATH_MAX] = "";
		char* tool;
		if (segment)
		{
			size_t prefix = (size_t) (segment - self) + strlen(DEVELOPER_SEGMENT) - 1;
			snprintf(linuxDeveloper, sizeof(linuxDeveloper), "%.*s", (int) prefix, self);
			tool = malloc(strlen(MACOS_DEVELOPER) + strlen(self + prefix) + 1);
			strcpy(tool, MACOS_DEVELOPER);
			strcat(tool, self + prefix);
		}
		else
		{
			const char* d = getenv("DEVELOPER_DIR");
			if (d && strcmp(d, MACOS_DEVELOPER) != 0 && strstr(d, "/Contents/Developer"))
			{
				if (d[0] == '/')
					snprintf(linuxDeveloper, sizeof(linuxDeveloper), "%s", d);
				else
					snprintf(linuxDeveloper, sizeof(linuxDeveloper), "%s/%s", cwd, d);
			}
			else if (rootSegment)
				snprintf(linuxDeveloper, sizeof(linuxDeveloper), "%.*s/Xcode.app/Contents/Developer", (int) (rootSegment - self), self);
			if (rootSegment)
				tool = strdup(rootSegment + strlen(ROOT_SEGMENT) - 1);
			else
			{
				tool = malloc(strlen(SYSTEM_ROOT) + strlen(macho) + 1);
				strcpy(tool, SYSTEM_ROOT);
				strcat(tool, macho);
			}
		}
		// (no trailing slash: a value naming the directory itself is rewritten too)
		size_t ld = strlen(linuxDeveloper);
		while (ld > 1 && linuxDeveloper[ld - 1] == '/')
			linuxDeveloper[--ld] = 0;
		char macCwd[PATH_MAX + 64];
		snprintf(macCwd, sizeof(macCwd), "%s", directory);
		// (the same directory relative to the working directory, when it is below it: Bazel's external/... paths)
		size_t lc = strlen(cwd);
		const char* relativeDeveloper = (ld && strncmp(linuxDeveloper, cwd, lc) == 0 && linuxDeveloper[lc] == '/') ? linuxDeveloper + lc + 1 : "";
		sdkroot = sdk_for(environ);
		cargc = argc;
		cargv = calloc((size_t) argc + 1, sizeof(char*));
		cargv[0] = tool;
		for (int k = 1; k < argc; k++)
		{
			cargv[k] = to_macos(argv[k], linuxDeveloper, relativeDeveloper, cwd, macCwd);
			// (a response file, @<path>: its contents too, in a copy beside it, removed when the tool is done. rules_swift's
			// worker gives swiftc one in /tmp, with its placeholders substituted from this side's environment)
			if (argv[k][0] == '@' && argv[k][1] && responseCount < 64)
			{
				FILE* f = fopen(argv[k] + 1, "rb");
				if (!f)
					continue;
				size_t cap = 1 << 16, len = 0;
				char* content = malloc(cap + 1);
				for (size_t got; content && (got = fread(content + len, 1, cap - len, f)) > 0;)
				{
					len += got;
					if (len == cap)
						content = realloc(content, (cap *= 2) + 1);
				}
				fclose(f);
				if (!content)
					continue;
				content[len] = 0;
				char* rewritten = strlen(content) == len ? to_macos(content, linuxDeveloper, relativeDeveloper, cwd, macCwd) : content;
				if (rewritten == content)
					continue;
				char* copy = malloc(strlen(argv[k]) + 32);
				sprintf(copy, "%s.applejuice-%d", argv[k] + 1, (int) getpid());
				FILE* w = fopen(copy, "wb");
				if (!w || fwrite(rewritten, 1, strlen(rewritten), w) != strlen(rewritten) || fclose(w) != 0)
				{
					fprintf(stderr, "ajrun: cannot write %s\n", copy);
					return 2;
				}
				responseCopies[responseCount++] = copy;
				char* at = malloc(strlen(copy) + 2);
				sprintf(at, "@%s", copy);
				cargv[k] = to_macos(at, linuxDeveloper, relativeDeveloper, cwd, macCwd);
			}
		}
		int n = 0;
		while (environ[n])
			n++;
		cenv = calloc((size_t) n + 5, sizeof(char*));
		const char* tempdir = env_value(environ, "TEMPDIR");
		int hasTmpdir = env_value(environ, "TMPDIR") != NULL;
		for (int k = 0; k < n; k++)
		{
			// (PATH is macOS's, below; TOOLCHAIN_PATH only rules_swift's Linux-built worker reads, where a Mac's asks
			// xcrun: a Mac's actions have neither ours)
			if (strncmp(environ[k], "PATH=", 5) == 0 || strncmp(environ[k], "APPLEJUICE_SOCKET=", 18) == 0 ||
				strncmp(environ[k], "TOOLCHAIN_PATH=", 15) == 0)
				continue;
			// (rules_swift's worker, built for Linux, gives a macro expansion directory as TEMPDIR, where on a Mac it
			// gives it as TMPDIR: the Mac's)
			if (tempdir && !hasTmpdir && strncmp(environ[k], "TEMPDIR=", 8) == 0)
				continue;
			// (SDKROOT as Bazel sets it on a Mac, below, when this one is the Linux action's placeholder)
			if (sdkroot && strncmp(environ[k], "SDKROOT=", 8) == 0 && strcmp(environ[k] + 8, SDKROOT_TOKEN) == 0)
				continue;
			cenv[cenvc++] = to_macos(environ[k], linuxDeveloper, relativeDeveloper, cwd, macCwd);
		}
		if (tempdir && !hasTmpdir)
		{
			char* t = malloc(strlen(tempdir) + 8);
			sprintf(t, "TMPDIR=%s", tempdir);
			cenv[cenvc++] = to_macos(t, linuxDeveloper, relativeDeveloper, cwd, macCwd);
		}
		cenv[cenvc++] = "PATH=" MACOS_DEVELOPER "/Toolchains/XcodeDefault.xctoolchain/usr/bin:" MACOS_DEVELOPER "/usr/bin:/usr/bin:/bin:/usr/sbin:/sbin";
		// (as Bazel's spawn runner on a Mac: SDKROOT for an action that names its SDK; DEVELOPER_DIR for every one, where
		// a Mac's sets it for the Apple actions (those saying XCODE_VERSION_OVERRIDE) and xcrun finds the same Xcode for
		// the others. A value the action set itself was rewritten above and stands.)
		cenv[cenvc] = NULL;
		if (!env_value(cenv, "DEVELOPER_DIR"))
			cenv[cenvc++] = "DEVELOPER_DIR=" MACOS_DEVELOPER;
		if (sdkroot && !env_value(cenv, "SDKROOT"))
		{
			char* t = malloc(strlen(sdkroot) + 9);
			sprintf(t, "SDKROOT=%s", sdkroot);
			cenv[cenvc++] = t;
		}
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
	ssize_t answered = read(s, &status, sizeof(status));
	for (int k = 0; k < responseCount; k++)
		unlink(responseCopies[k]);
	if (answered != sizeof(status)) { fprintf(stderr, "ajrun: no answer from ajd\n"); return 2; }
	return status < 0 ? 127 : status;
}
