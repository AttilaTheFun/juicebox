// Threads with the smallest stack macOS allows (16 KB, PTHREAD_STACK_MIN) that make file calls in a loop. On a Mac
// the kernel serves a call on its own stack, so this just works. In the container the emulation served it on the
// caller's stack and took 29 to 38 KB of it (depth.c): such a thread wrote past the end of its stack, into its
// guard page (a crash) or, where another thread's memory lay below, into that. Now the emulation has a stack of
// its own for each thread (applehost.c, serve_call). Run with the calls direct and trapped
// (/private/var/db/applehost-no-direct): xcrun clang -O1 -o small-stack small-stack.c && ./small-stack
// Exit status 0, and "8 threads, ... calls each, all answers right".
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { kThreads = 8, kRounds = 3000 };
static int wrong[kThreads];

static void* body(void* argument)
{
	int index = (int) (long) argument, bad = 0;
	char name[64];
	snprintf(name, sizeof(name), "/tmp/small-stack.%d.%d", (int) getpid(), index);
	for (int round = 0; round < kRounds; round++)
	{
		struct stat st;
		bad += stat("/usr/bin/true", &st) != 0 || !S_ISREG(st.st_mode);
		bad += stat("/usr/lib/not-there-at-all", &st) != -1 || errno != ENOENT;
		bad += stat("/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk/usr/include/stdio.h", &st) != 0;
		int fd = open("/usr/bin/true", O_RDONLY);
		char magic[4] = { 0 };
		bad += fd < 0 || read(fd, magic, 4) != 4;
		close(fd);
		if (round % 100 == 0)
		{
			fd = open(name, O_RDWR | O_CREAT | O_TRUNC, 0600);
			bad += fd < 0 || write(fd, name, strlen(name)) != (ssize_t) strlen(name);
			close(fd);
			bad += access(name, R_OK) != 0 || unlink(name) != 0;
		}
	}
	wrong[index] = bad;
	return NULL;
}

int main(void)
{
	pthread_t threads[kThreads];
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	if (pthread_attr_setstacksize(&attr, PTHREAD_STACK_MIN) != 0)
	{
		printf("no thread with a stack of %d bytes\n", (int) PTHREAD_STACK_MIN);
		return 2;
	}
	for (long i = 0; i < kThreads; i++)
		if (pthread_create(&threads[i], &attr, body, (void*) i) != 0)
		{
			printf("thread %ld was not made\n", i);
			return 2;
		}
	int bad = 0;
	for (int i = 0; i < kThreads; i++)
	{
		pthread_join(threads[i], NULL);
		bad += wrong[i];
	}
	printf("%d threads with %d bytes of stack, %d rounds of calls each, %s\n", kThreads, (int) PTHREAD_STACK_MIN, kRounds,
		bad ? "WRONG answers" : "all answers right");
	return bad != 0;
}
