// How much of a thread's stack a system call takes, below the caller. On a Mac the kernel has a stack of its own,
// and the numbers are the stubs' few bytes (47 to 95). In the container the emulation ran on the calling thread's
// stack, under the trap's signal frame or the direct call's 832 bytes: 10 KB for a getppid and 29 to 38 KB for a
// call with a path, more than the 16 KB a thread may have (small-stack.c). With a stack of its own for the
// emulation (applehost.c, serve_call) what is left is the frame the call arrives in: under 1 KB direct, the signal's
// frame trapped. A thread fills its stack below itself with a pattern, makes one call, and the deepest byte that
// changed is the answer. Run with and without /private/var/db/applehost-no-direct:
// xcrun clang -O1 -o depth depth.c && ./depth
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// (The thread fills its own stack below itself. A thread on a stack the program hands it, pthread_attr_setstack,
// would do with less code, and ends with a bus error in the container, trapped or direct: a bug of its own.)
static int which;

__attribute__((noinline)) static void call(void)
{
	struct stat st;
	char c;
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
}

static void* measure(void* result)
{
	// (the stack from its low end, as libpthread says where it is, up to a little below this function's frame)
	unsigned char* bottom = (unsigned char*) pthread_get_stackaddr_np(pthread_self()) - pthread_get_stacksize_np(pthread_self()) + 0x10000;
	unsigned char* top = bottom + (((uintptr_t) __builtin_frame_address(0) - (uintptr_t) bottom - 1024) & ~(uintptr_t) 15);
	for (volatile unsigned char* at = bottom; at < top; at++)
		*at = 0xA5;
	call();
	unsigned char* lowest = bottom;
	while (lowest < top && *lowest == 0xA5)
		lowest++;
	*(long*) result = (long) (top - lowest);
	return NULL;
}

int main(void)
{
	static const char* names[] = { "getppid", "stat, a file", "stat, a deep path", "stat, a missing file", "stat, dots and a missing directory",
		"open and close", "create, close, unlink", "read of no file", "access through a link" };
	for (which = 0; which < 9; which++)
	{
		long used = 0;
		pthread_attr_t attr;
		pthread_attr_init(&attr);
		pthread_attr_setstacksize(&attr, 1 << 20);
		pthread_t thread;
		pthread_create(&thread, &attr, measure, &used);
		pthread_join(thread, NULL);
		printf("%-36s %6ld bytes below the caller\n", names[which], used);
	}
	return 0;
}
