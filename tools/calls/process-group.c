// The processes of a group and of a session, by sysctl (KERN_PROC_PGRP, KERN_PROC_SESSION), as Bazel's process-wrapper asks
// after every command it runs: who is listed while they run, once the leader has ended but isn't waited for (a zombie), and
// once it is gone; and what a listing takes. juicebox asked darlingserver about every process there was: 46 ms among 435,
// twice for each command. Exits with 1 when an answer isn't a Mac's (juicebox may list a session, which a Mac doesn't offer),
// or a listing takes over 10 ms (a Mac: under 0.01 ms).
//
//   clang -O1 -o process-group process-group.c && ./process-group
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/event.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static int wrong;
static void say(int ok, const char *what, int got, int expected) {
	printf("%s %s: %d%s", ok ? "ok   " : "WRONG", what, got, ok ? "\n" : "");
	if (!ok) printf(", not %d\n", expected), wrong++;
}
// how many processes the listing has; -1 for an error; -2 when one of them isn't among the expected
static int list(int what, int id, const pid_t *expected, int n) {
	int name[] = { CTL_KERN, KERN_PROC, what, id }, found = 0;
	size_t size = 0;
	if (sysctl(name, 4, NULL, &size, NULL, 0)) return -1;
	size += 16 * sizeof(struct kinfo_proc);
	struct kinfo_proc *all = malloc(size);
	if (sysctl(name, 4, all, &size, NULL, 0)) { free(all); return -1; }
	int count = (int)(size / sizeof *all);
	for (int i = 0; i < count; i++) for (int k = 0; k < n; k++) found += all[i].kp_proc.p_pid == expected[k];
	free(all);
	return found == count ? count : -2;
}
static void ended(pid_t pid) {
	int queue = kqueue(); struct kevent change, event;
	EV_SET(&change, pid, EVFILT_PROC, EV_ADD, NOTE_EXIT, 0, 0); kevent(queue, &change, 1, &event, 1, NULL); close(queue);
}
// waits until launchd has waited for an orphan, and says how long that took: -1 after 30 s
static int reaped(pid_t pid) {
	for (int ms = 0; ms < 30000; ms += 10) { if (kill(pid, 0) && errno == ESRCH) return ms; usleep(10000); }
	return -1;
}
int main(void) {
	int up[2], numbers[2]; pid_t leader, both[2], p[3];
	pipe(up); pipe(numbers);
	if (!(leader = fork())) {
		setsid();
		if (!(both[0] = fork())) for (;;) pause();
		if (!(both[1] = fork())) { setpgid(0, 0); write(up[1], "", 1); for (;;) pause(); }
		char c; read(up[0], &c, 1);
		write(numbers[1], both, sizeof both);
		for (;;) pause();
	}
	read(numbers[0], both, sizeof both);
	p[0] = leader; p[1] = both[0]; p[2] = both[1];
	int n;
	n = list(KERN_PROC_PGRP, leader, p, 2); say(n == 2, "the group: its leader and another", n, 2);
	n = list(KERN_PROC_PGRP, p[2], p + 2, 1); say(n == 1, "a group of one in the same session", n, 1);
	n = list(KERN_PROC_SESSION, leader, p, 3); say(n == 3 || n == -1, "the session (a Mac: -1, not offered)", n, 3);
	kill(leader, SIGKILL); ended(leader);
	n = list(KERN_PROC_PGRP, leader, p, 2); say(n == 2, "the leader has ended, not waited for", n, 2);
	// (the other two are launchd's children now, and stay listed until it has waited for them: a moment on a busy machine)
	kill(p[1], SIGKILL); kill(p[2], SIGKILL);
	int first = reaped(p[1]), second = reaped(p[2]);
	printf("%s launchd waited for the leader's children after %d and %d ms\n", first < 0 || second < 0 ? "WRONG" : "ok   ", first, second);
	wrong += first < 0 || second < 0;
	n = list(KERN_PROC_PGRP, leader, p, 1); say(n == 1, "only the ended leader is left", n, 1);
	waitpid(leader, NULL, 0);
	n = list(KERN_PROC_PGRP, leader, p, 0); say(n == 0, "the leader waited for: nobody", n, 0);
	pid_t self = getpid();
	unsigned long long from = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
	for (int i = 0; i < 20; i++) list(KERN_PROC_PGRP, getpgrp(), &self, 1);
	double each = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - from) / 1e6 / 40;
	printf("%s one listing takes %.2f ms\n", each <= 10 ? "ok   " : "WRONG", each); wrong += each > 10;
	return wrong != 0;
}
