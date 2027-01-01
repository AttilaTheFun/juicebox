// suspender-ended: a program suspended by another that ends without resuming it goes on, as on a Mac; as long as somebody who
// suspended it lives, it stays suspended. Three processes: the watcher, the target (it counts in shared memory) and its children,
// the suspenders, who get the target's task port with task_for_pid: run it as root. Prints a line per case; exits with 1 if one is wrong
#include <mach/mach.h>
#include <mach/mach_error.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

struct shared { volatile unsigned long count; volatile int ready[2], go[2], error, target; } *m;
enum end { EXITS, KILLED, CRASHES, RESUMES_FIRST };

static int runs(void) { unsigned long a = m->count; usleep(400000); return m->count != a; }
static void until(volatile int* what) { for (int i = 0; !*what && i < 5000; ++i) usleep(1000); }

static void suspender(int n, int holds, int token, enum end end)
{
	task_t target = MACH_PORT_NULL; task_suspension_token_t t; kern_return_t kr = task_for_pid(mach_task_self(), m->target, &target);
	for (int i = 0; i < holds && !kr; ++i) kr = token ? task_suspend2(target, &t) : task_suspend(target);
	if (kr) m->error = kr;
	m->ready[n] = 1; until(&m->go[n]);
	if (end == RESUMES_FIRST) for (int i = 0; i < holds; ++i) token ? task_resume2(t) : task_resume(target);
	if (end == KILLED) kill(getpid(), SIGKILL);
	if (end == CRASHES) { signal(SIGSEGV, SIG_DFL); *(volatile int*) 8 = 1; }
	_exit(0);
}

static int bad;
static void say(const char* what, int got, int want) { printf("%s  %s: %s\n", got == want ? "ok " : "BAD", what, got ? "it runs" : "it is suspended"); if (got != want) bad = 1; }

static pid_t start(int many, int holds, int token, enum end end)
{
	memset(m, 0, sizeof *m);
	pid_t p = fork();
	if (!p) {
		m->target = getpid(); signal(SIGCHLD, SIG_IGN);
		// (one after the other: a suspended target can't start the second)
		if (many == 2) { if (!fork()) { until(&m->ready[0]); suspender(1, holds, token, end); } }
		if (!fork()) suspender(0, holds, token, end);
		for (;;) { ++m->count; usleep(1000); }
	}
	for (int i = 0; i < many; ++i) until(&m->ready[i]);
	usleep(100000);
	if (m->error) { printf("BAD  suspending: %s\n", mach_error_string(m->error)); bad = 1; }
	return p;
}
static void end(pid_t p) { kill(p, SIGKILL); waitpid(p, 0, 0); }

int main(int argc, char** argv)
{
	setvbuf(stdout, 0, _IONBF, 0);
	m = mmap(0, sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
	if (argc > 1 && !strcmp(argv[1], "hold")) { // leaves a program suspended by one that stays (suspended-down.sh)
		if (!fork()) {
			setsid(); freopen("/dev/null", "r", stdin); freopen("/dev/null", "w", stdout); freopen("/dev/null", "w", stderr);
			m->target = getpid();
			if (!fork()) {
				task_t target = MACH_PORT_NULL; kern_return_t kr = task_for_pid(mach_task_self(), m->target, &target);
				m->error = kr ? kr : task_suspend(target); m->ready[0] = 1; sleep(600); _exit(0);
			}
			for (;;) { ++m->count; usleep(1000); }
		}
		until(&m->ready[0]); usleep(100000); say("suspended by one that stays", m->error ? 1 : runs(), 0);
		return bad;
	}
	static const char* how[] = { "exits", "is killed", "crashes", "resumes it and exits" };
	for (int token = 0; token < 2; ++token) for (enum end e = EXITS; e <= RESUMES_FIRST; ++e) for (int holds = 1; holds <= 3; holds += 2) {
		if (token && holds > 1 && e == RESUMES_FIRST) continue;
		char what[200]; const char* by = token ? "task_suspend2" : "task_suspend";
		pid_t p = start(1, holds, token, e);
		snprintf(what, sizeof what, "%s, %d held", by, holds); say(what, runs(), 0);
		m->go[0] = 1; usleep(300000);
		snprintf(what, sizeof what, "%s, %d held, who did it %s", by, holds, how[e]); say(what, runs(), 1);
		end(p);
	}
	pid_t p = start(2, 1, 0, KILLED);
	say("two suspended it", runs(), 0); m->go[0] = 1; usleep(300000);
	say("one of the two is killed", runs(), 0); m->go[1] = 1; usleep(300000);
	say("and the other", runs(), 1); end(p);
	return bad;
}
