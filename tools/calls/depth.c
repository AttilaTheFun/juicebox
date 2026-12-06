// How much of a thread's stack a system call takes, below the caller: the emulation runs on the calling thread's
// stack (under the trap's signal frame, or under the direct call's 832 bytes). A thread with a stack of its own,
// filled with a pattern, makes one call; the deepest byte that changed is the answer. Run in the container, with
// and without /private/var/db/applehost-no-direct: xcrun clang -O1 -o depth depth.c && ./depth
// (On a Mac the kernel has its own stack: the numbers there are the stubs' few bytes.)
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum { kStack = 1 << 20 };
static unsigned char* stack;
static int which;
static unsigned char* at_call;

static void* call(void* unused)
{
	struct stat st;
	char c;
	volatile unsigned char mark;
	at_call = (unsigned char*) &mark;
	switch (which)
	{
	case 0: getppid(); break;
	case 1: stat("/usr/bin/true", &st); break;
	case 2: stat("/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk/usr/include/stdio.h", &st); break;
	case 3: stat("/usr/lib/libSystem.B.dylib", &st); break; // (missing: the directory is listed)
	case 4: stat("/private/var/db/../../../tmp/./not-there/x", &st); break;
	case 5: close(open("/usr/bin/true", O_RDONLY)); break;
	case 6: close(open("/tmp/depth.tmp", O_RDWR | O_CREAT, 0600)); unlink("/tmp/depth.tmp"); break;
	case 7: read(-1, &c, 1); break;
	case 8: access("/var/db/.AppleSetupDone", F_OK); break; // (a link on the way)
	}
	return NULL;
}

int main(void)
{
	static const char* names[] = { "getppid", "stat, a file", "stat, a deep path", "stat, a missing file", "stat, dots and a missing directory",
		"open and close", "create, close, unlink", "read of no file", "access through a link" };
	stack = mmap(0, kStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	for (which = 0; which < 9; which++)
	{
		memset(stack, 0xA5, kStack);
		pthread_attr_t attr;
		pthread_attr_init(&attr);
		pthread_attr_setstack(&attr, stack, kStack);
		pthread_t thread;
		pthread_create(&thread, &attr, call, NULL);
		pthread_join(thread, NULL);
		size_t lowest = 0;
		while (lowest < kStack && stack[lowest] == 0xA5)
			lowest++;
		printf("%-36s %6ld bytes below the caller\n", names[which], (long) (at_call - (stack + lowest)));
	}
	return 0;
}
