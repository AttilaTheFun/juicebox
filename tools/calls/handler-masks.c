// handler-masks.c: which signals are blocked while a signal's handler runs: those that were blocked in what it
// interrupted, its own, and those of its sa_mask. So a handler that another signal interrupts isn't started again inside
// itself. A signal that ends sigsuspend() or pselect() interrupts a call with a mask of its own: that one counts then.
//
//   cc handler-masks.c -o handler-masks && ./handler-masks     exit 0: right
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <sys/select.h>
#include <unistd.h>

static sigset_t inside; // the mask in the last SIGUSR1 handler
static int deep, deepest, runs, wrong;

static unsigned bits(const sigset_t* set) { return *(const unsigned*)set; }
static sigset_t set_of(int a, int b) {
	sigset_t set;
	sigemptyset(&set);
	if (a) sigaddset(&set, a);
	if (b) sigaddset(&set, b);
	return set;
}
static void check(const char* what, sigset_t is, sigset_t want) {
	int right = bits(&is) == bits(&want);
	wrong += !right;
	printf("%-52s %#x%s\n", what, bits(&is), right ? "" : " WRONG");
	if (!right) printf("%-52s %#x\n", "  it should be", bits(&want));
}

static void first(int number) { sigprocmask(SIG_BLOCK, NULL, &inside); }
static void second(int number) {
	if (++deep > deepest) deepest = deep;
	if (runs++ == 0) {
		raise(SIGUSR2); // stays pending until this returns
		raise(SIGUSR1);
		check("SIGUSR1's handler, inside SIGUSR2's", inside, set_of(SIGUSR1, SIGUSR2));
	}
	deep--;
}

int main(void) {
	struct sigaction action = { .sa_handler = first };
	sigaction(SIGUSR1, &action, NULL);
	action.sa_handler = second;
	sigaction(SIGUSR2, &action, NULL);
	sigset_t none = set_of(0, 0), hup = set_of(SIGHUP, 0), both = set_of(SIGUSR1, SIGHUP), after;

	raise(SIGUSR1);
	check("SIGUSR1's handler", inside, set_of(SIGUSR1, 0));
	sigprocmask(SIG_SETMASK, &hup, NULL);
	raise(SIGUSR1);
	check("the same with SIGHUP blocked", inside, set_of(SIGUSR1, SIGHUP));
	sigprocmask(SIG_BLOCK, NULL, &after);
	check("after it", after, hup);
	sigprocmask(SIG_SETMASK, &none, NULL);

	raise(SIGUSR2);
	printf("%-52s %d%s\n", "SIGUSR2's handler inside itself", deepest - 1, deepest == 1 ? "" : " WRONG");
	wrong += deepest != 1;

	sigprocmask(SIG_SETMASK, &both, NULL);
	raise(SIGUSR1);
	int result = sigsuspend(&none);
	wrong += result != -1 || errno != EINTR;
	check("a handler that ends sigsuspend() with no mask", inside, set_of(SIGUSR1, 0));
	sigprocmask(SIG_BLOCK, NULL, &after);
	check("after it", after, both);

	raise(SIGUSR1);
	struct timespec second = { 5, 0 };
	result = pselect(0, NULL, NULL, NULL, &second, &none);
	wrong += result != -1 || errno != EINTR;
	check("a handler that ends pselect() with no mask", inside, set_of(SIGUSR1, 0));
	sigprocmask(SIG_BLOCK, NULL, &after);
	check("after it", after, both);

	sigprocmask(SIG_SETMASK, &hup, NULL);
	raise(SIGUSR1);
	check("a handler after those, with SIGHUP blocked", inside, set_of(SIGUSR1, SIGHUP));

	puts(wrong ? "WRONG" : "right");
	return wrong != 0;
}
