// thread_get_state: a thread that asks for its own registers gets them as they were at the call (mach_msg2's trap): the
// stack pointer in this stack, the pc after that trap, a saved vector register; by each flavor that holds them, from the
// first thread and another; and another thread's still come. juicebox said it had succeeded and gave zeros. Exits with 1
// when an answer isn't a Mac's.
//
//   clang -O1 -o own-registers own-registers.c && ./own-registers
#include <mach/mach.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static int wrong;
static void say(const char *who, const char *what, int right) { printf("%s %s: %s\n", right ? "ok   " : "WRONG", who, what); wrong += !right; }
// the state's words: x0 to x28, fp, lr, sp, pc, then cpsr and flags
static int here(const unsigned long long *x, const char *local) {
	long below = local - (const char *)x[31];
	return below > 0 && below < 16384 && x[16] == (unsigned long long)-47 && x[29] > x[31] && x[30] && x[32] && ((unsigned *)&x[33])[1] == 1;
}
__attribute__((noinline)) static void own(const char *who) {
	char local; thread_t self = mach_thread_self(); unsigned count = ARM_THREAD_STATE64_COUNT; unsigned long long x[34]; memset(x, 0xAA, sizeof x);
	kern_return_t code = thread_get_state(self, ARM_THREAD_STATE64, (thread_state_t)x, &count);
	say(who, "ARM_THREAD_STATE64", !code && count == 68 && here(x, &local));
	struct { unsigned flavor, count; unsigned long long x[34]; } all; memset(&all, 0xAA, sizeof all); count = ARM_UNIFIED_THREAD_STATE_COUNT;
	code = thread_get_state(self, ARM_THREAD_STATE, (thread_state_t)&all, &count);
	say(who, "ARM_THREAD_STATE", !code && count == 70 && all.flavor == ARM_THREAD_STATE64 && all.count == 68 && here(all.x, &local));
	arm_neon_state64_t v; memset(&v, 0, sizeof v); count = ARM_NEON_STATE64_COUNT;
	__asm__ volatile("movi v8.16b, #0x5a" ::: "v8");
	code = thread_get_state(self, ARM_NEON_STATE64, (thread_state_t)&v, &count);
	say(who, "ARM_NEON_STATE64", !code && count == 132 && (unsigned long long)v.__v[8] == 0x5a5a5a5a5a5a5a5aull);
	count = 10; code = thread_get_state(self, ARM_THREAD_STATE64, (thread_state_t)x, &count);
	say(who, "too small a count is refused", code == KERN_INVALID_ARGUMENT && count == 10);
	mach_port_deallocate(mach_task_self(), self);
}
static void *second(void *x) { own("another thread, its own"); return x; }
static void *sleeper(void *x) { *(char **)x = (char *)&x; for (;;) sleep(100); return 0; }
int main(void) {
	pthread_t p; own("the first thread, its own"); pthread_create(&p, 0, second, 0); pthread_join(p, 0);
	char *volatile stack = 0; pthread_create(&p, 0, sleeper, (void *)&stack); usleep(200000);
	// (suspended, as a debugger or a crash reporter asks; a Mac answers without that too, juicebox with zeros: S79)
	unsigned count = ARM_THREAD_STATE64_COUNT; unsigned long long x[34]; memset(x, 0xAA, sizeof x); thread_suspend(pthread_mach_thread_np(p));
	kern_return_t code = thread_get_state(pthread_mach_thread_np(p), ARM_THREAD_STATE64, (thread_state_t)x, &count);
	long below = stack - (char *)x[31];
	say("a suspended thread, from outside", "ARM_THREAD_STATE64", !code && count == 68 && below > 0 && below < 16384 && ((unsigned *)&x[33])[1] == 1);
	return wrong != 0;
}
