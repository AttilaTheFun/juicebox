// A process's memory limit, as WebKit asks for it before it gives a page's WebAssembly memory (S62): there is none (-1)
// for root, and an ordinary process may not ask (EPERM). juicebox answered both with success and nothing filled in,
// which reads as a limit of 0 MB. What is expected here is what a Mac answers (measured on a macOS 27 VM, 2026-12-26;
// an ordinary program in the iPhone simulator gets the same as one on the Mac).
//
//   xcrun clang -o /tmp/memory-limit tools/calls/memory-limit.c && /tmp/memory-limit; sudo /tmp/memory-limit
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

// kern_memorystatus.h
extern int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags, void* buffer, size_t size);
#define GET_MEMLIMIT_PROPERTIES 8

static int failures;

static void expect(const char* what, int32_t pid, size_t size, int has_buffer, int wanted)
{
	int32_t limits[8]; // active, its attributes, inactive, its attributes, then the longer version's two
	memset(limits, 0xaa, sizeof(limits));
	errno = 0;
	int result = memorystatus_control(GET_MEMLIMIT_PROPERTIES, pid, 0, has_buffer ? limits : NULL, size);
	int error = result == 0 ? 0 : errno;
	if (geteuid() != 0)
		wanted = EPERM;

	int32_t untouched;
	memset(&untouched, 0xaa, sizeof(untouched));
	int right = error == wanted;
	for (size_t i = 0; i < 8; i++)
	{
		int filled = wanted == 0 && i < size / 4;
		right = right && limits[i] == (!filled ? untouched : i == 0 || i == 2 ? -1 : 0);
	}
	printf("%s %s: error %d (%d expected), limits %d and %d MB\n", right ? "ok   " : "WRONG", what, error, wanted,
		limits[0], limits[2]);
	failures += !right;
}

int main(void)
{
	printf("as user %d\n", geteuid());
	expect("its own", getpid(), 16, 1, 0);
	expect("its own, the longer version", getpid(), 24, 1, 0);
	expect("launchd's", 1, 16, 1, 0);
	expect("a size of neither version", getpid(), 8, 1, EINVAL);
	expect("process 0", 0, 16, 1, EINVAL);
	expect("no such process", 999999, 16, 1, ESRCH);
	expect("no buffer", getpid(), 16, 0, EINVAL);
	return failures != 0;
}
