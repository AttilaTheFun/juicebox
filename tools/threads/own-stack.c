// Threads on stacks the program supplies (pthread_attr_setstack), which it takes back the moment pthread_join
// returns: written over for the next thread (the first half) or unmapped (the second). On a Mac a thread that has
// woken its joiner makes one more call, bsdthread_terminate, which the kernel serves on a stack of its own: the
// thread's stack is no longer used, and the program may do with it what it likes.
// In the container that last call was served on the thread's stack (the emulation's frames, 14 KB of them): a
// joiner that wrote over the stack at once wrote over a call in progress, and the process died with a bus error
// or a segmentation fault, now and then (the first version of ../calls/depth.c, one run in a few). Since the
// emulation has its own stack (applehost.c, serve_call) only the call's arrival touches the thread's stack.
// It also makes 10,000 threads in all, where a process was ended at its 4097th ("too many threads": applehost's
// table of threads gave no entry back).
// xcrun clang -O1 -o own-stack own-stack.c && ./own-stack    (exit status 0, "... all joined")
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum { kStack = 256 * 1024 };

static void* body(void* argument)
{
	struct stat st;
	stat("/usr/bin/true", &st);
	return argument;
}

static int run(unsigned char* stack, long round)
{
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	if (pthread_attr_setstack(&attr, stack, kStack) != 0)
		return 1;
	pthread_t thread;
	void* out = NULL;
	if (pthread_create(&thread, &attr, body, (void*) round) != 0 || pthread_join(thread, &out) != 0)
		return 1;
	pthread_attr_destroy(&attr);
	return out != (void*) round;
}

int main(int argc, char** argv)
{
	int rounds = 5000, bad = 0; // (twice that many threads in all: more than applehost's table of 4096 held in a process's life)
	unsigned char* stack = mmap(0, kStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	for (long round = 0; round < rounds; round++)
	{
		memset(stack, 0xA5, kStack); // (over whatever the last thread left, the moment it was joined)
		bad += run(stack, round);
	}
	printf("%d threads on one stack, written over after each: %s\n", rounds, bad ? "WRONG" : "all joined");
	fflush(stdout);
	int unmapped_bad = 0;
	for (long round = 0; round < rounds; round++)
	{
		unsigned char* own = mmap(0, kStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
		unmapped_bad += run(own, round);
		munmap(own, kStack);
	}
	printf("%d threads each on a stack unmapped after it: %s\n", rounds, unmapped_bad ? "WRONG" : "all joined");
	return bad || unmapped_bad;
}
