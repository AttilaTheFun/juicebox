// A sandboxed process's container, as others and it itself are told of it (sandbox_container_path_for_pid), and where
// its settings are then kept. Built as a program with the App Sandbox's entitlement and a bundle identifier, by
// container-path.sh; without a sandbox it has no container.
#include <CoreFoundation/CoreFoundation.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern int sandbox_container_path_for_pid(pid_t pid, char* buffer, size_t size);

static int same(const char* who, pid_t pid, const char* expected)
{
	char path[1024] = "";
	errno = 0;
	int result = sandbox_container_path_for_pid(pid, path, sizeof(path));
	int good = expected ? result == 0 && strcmp(path, expected) == 0 : result != 0;
	printf("%s: %d, errno %d, \"%s\": %s\n", who, result, errno, path, good ? "ok" : "WRONG");
	return good;
}

int main(int argc, char** argv)
{
	const char* expected = getenv("APP_SANDBOX_CONTAINER_ID") ? getenv("HOME") : NULL;
	int good = same("itself", getpid(), expected);
	fflush(stdout);
	pid_t child = fork();
	if (child == 0)
	{
		int fine = same("a child", getpid(), expected);
		fflush(stdout);
		_exit(!fine);
	}
	int status = 1;
	waitpid(child, &status, 0);
	CFStringRef kept = CFStringCreateWithCString(NULL, argc > 2 ? argv[2] : "here", kCFStringEncodingUTF8); // (new each time)
	CFPreferencesSetAppValue(CFSTR("kept"), kept, kCFPreferencesCurrentApplication);
	CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
	fflush(stdout);
	if (argc > 1)
		sleep(atoi(argv[1])); // (for another process to ask about it)
	return !(good && status == 0);
}
