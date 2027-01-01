// suspended-memory [rounds]: a program reads another one's memory while it has it suspended, by mapping it (as `sample` does), over
// and over, with the other one's threads stopped wherever they are, while threads come and go in it. Every mapping is there at once
// and holds what it should. Then all the memory there is of 20 small programs, one after the other, the stacks their threads are on
// included (one of them a deep one): they go on afterwards, their stacks hold what they held, and their arguments are the same. A
// quarter of them is mapped by two programs at once, another quarter is sent signals meanwhile, which it handles, and of another one
// the first thread has ended. Run it as root (task_for_pid). Prints two lines; exits with 1 if a mapping fails, holds something else, or takes longer than 20 s.
#include <mach/mach.h>
#include <mach/mach_error.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

enum { PIECE = 16384, PIECES = 8192 };
static struct shared { volatile int ready; volatile mach_vm_address_t memory; volatile unsigned long count; volatile unsigned round, changed, signals; } *m;
static pid_t target;

static void* computes(void* unused) { for (;;) ++m->count; }
static void* sleeps(void* unused) { for (;;) { usleep(50); ++m->count; } }
static void* asks(void* unused) { for (;;) { mach_port_t port; mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port); mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1); } }
static void* receives(void* unused)
{
	mach_port_t port; mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
	for (;;) { struct { mach_msg_header_t header; char room[256]; } message; mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof message, port, 1, MACH_PORT_NULL); }
}
static void* ends(void* unused) { ++m->count; return NULL; }
static void* starts(void* unused) { for (;;) { pthread_t thread; if (pthread_create(&thread, NULL, ends, NULL) == 0) pthread_join(thread, NULL); } }
static void* keeps(void* number)
{
	volatile unsigned long kept[64]; // (on its stack)
	for (int i = 0; i < 64; i++) kept[i] = (unsigned long) number ^ i;
	for (;;)
	{
		usleep(20); ++m->count;
		for (int i = 0; i < 64; i++) if (kept[i] != ((unsigned long) number ^ i)) ++m->changed;
	}
}
// (the same with 3 MB of other frames above it, each checked once it is back in it)
static void* deep(void* left)
{
	volatile unsigned long kept[512];
	for (int i = 0; i < 512; i++) kept[i] = (unsigned long) left * i;
	if (left) deep((char*) left - 1); else for (const unsigned long from = m->count; m->count < from + 400;) usleep(20);
	for (int i = 0; i < 512; i++) if (kept[i] != (unsigned long) left * i) ++m->changed;
	return NULL;
}
static void* deeper(void* unused) { for (;;) deep((void*) 750); }
static void late(int signal)
{
	printf("BAD  round %u: no answer after 20 s (process %d, of process %d)\n", m->round, getpid(), target); kill(target, SIGKILL); _exit(1);
}

// (what it was started with, as `ps` asks: on its first thread's stack)
static size_t arguments(char* said, size_t room)
{
	memset(said, 0, room);
	return sysctl((int[]) { CTL_KERN, KERN_PROCARGS2, target }, 3, said, &room, NULL, 0) ? 0 : room;
}
static void signalled(int signal) { volatile char on_its_stack[512]; memset((char*) on_its_stack, signal, sizeof(on_its_stack)); ++m->signals; }
// all that it can write to, a piece at a time, with the program suspended for each: how many
static unsigned long all_of(task_t task)
{
	unsigned long mappings = 0;
	for (mach_vm_address_t at = 0;;)
	{
		mach_vm_size_t size; vm_region_basic_info_data_64_t about; mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64; mach_port_t unused = MACH_PORT_NULL;
		task_suspend(task);
		if (mach_vm_region(task, &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t) &about, &count, &unused)) { task_resume(task); break; }
		if ((about.protection & VM_PROT_WRITE) && size <= 64 << 20)
		{
			mach_vm_address_t here = 0; vm_prot_t now = VM_PROT_READ, most = VM_PROT_READ;
			if (!mach_vm_remap_new(mach_task_self(), &here, size, 0, VM_FLAGS_ANYWHERE, task, at, FALSE, &now, &most, VM_INHERIT_NONE)) { ++mappings; mach_vm_deallocate(mach_task_self(), here, size); }
		}
		task_resume(task); at += size;
	}
	return mappings;
}
static int everywhere(int programs)
{
	static char before_it[65536], after_it[65536];
	unsigned long mappings = 0;
	for (int i = 0; i < programs; i++)
	{
		enum { ALONE, TWO_AT_ONCE, WITH_SIGNALS, FIRST_ENDED } how = i % 4;
		m->round = i; m->ready = 0; m->changed = 0; m->signals = 0; alarm(20);
		if (!(target = fork()))
		{
			signal(SIGUSR1, signalled);
			pthread_attr_t large; pthread_attr_init(&large); pthread_attr_setstacksize(&large, 8 << 20);
			for (long k = 1; k < 6; k++) { pthread_t thread; pthread_create(&thread, &large, k < 4 ? keeps : k < 5 ? starts : deeper, (void*) k); }
			// (the signals go to those, and not to the thread that pauses)
			sigset_t only_others; sigemptyset(&only_others); sigaddset(&only_others, SIGUSR1); pthread_sigmask(SIG_BLOCK, &only_others, NULL);
			m->ready = 1;
			if (how == FIRST_ENDED) pthread_exit(NULL);
			for (;;) pause();
		}
		while (!m->ready) usleep(1000);
		usleep(i * 150);
		task_t task = MACH_PORT_NULL;
		kern_return_t error = task_for_pid(mach_task_self(), target, &task);
		if (error) { printf("BAD  task_for_pid: %s\n", mach_error_string(error)); return 1; }
		const size_t length = arguments(before_it, sizeof(before_it));
		const pid_t helps = how == TWO_AT_ONCE || how == WITH_SIGNALS ? fork() : 0;
		if ((how == TWO_AT_ONCE || how == WITH_SIGNALS) && !helps)
		{
			if (how == TWO_AT_ONCE) _exit(task_for_pid(mach_task_self(), target, &task) || !all_of(task));
			for (;;) { kill(target, SIGUSR1); usleep(200); }
		}
		mappings += all_of(task);
		int status = 0;
		if (how == WITH_SIGNALS) kill(helps, SIGKILL);
		if (helps) waitpid(helps, &status, 0);
		if (how == TWO_AT_ONCE && status) { printf("BAD  program %d: the second one mapped nothing\n", i); kill(target, SIGKILL); return 1; }
		const unsigned long before = m->count;
		for (int k = 0; k < 5000 && (m->count < before + 50 || (how == WITH_SIGNALS && !m->signals)); k++) usleep(1000);
		const char* wrong = m->changed ? "has something else on its stacks" : m->count < before + 50 ? "doesn't go on" : how == WITH_SIGNALS && !m->signals ? "has handled no signal" : NULL;
		if (!wrong && (!length || arguments(after_it, sizeof(after_it)) != length || memcmp(before_it, after_it, length))) wrong = "has other arguments";
		if (wrong) { printf("BAD  program %d (%s) %s afterwards\n", i, how == ALONE ? "mapped by one" : how == FIRST_ENDED ? "its first thread has ended" : how == TWO_AT_ONCE ? "mapped by two" : "sent signals", wrong); kill(target, SIGKILL); return 1; }
		mach_port_deallocate(mach_task_self(), task); kill(target, SIGKILL); waitpid(target, 0, 0);
	}
	alarm(0);
	if (!mappings) { printf("BAD  nothing was mapped\n"); return 1; }
	printf("ok   all the memory of %d suspended programs, their stacks too\n", programs);
	return 0;
}

int main(int argc, char** argv)
{
	setvbuf(stdout, 0, _IONBF, 0);
	const int rounds = argc > 1 ? atoi(argv[1]) : 3000;
	m = mmap(0, sizeof *m, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
	if (!(target = fork()))
	{
		unsigned* memory = mmap(0, (size_t) PIECE * PIECES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
		for (int i = 0; i < PIECES; i++) memory[i * (PIECE / 4)] = i ^ 0x5a5a5a5a;
		void* (*const kinds[])(void*) = { computes, sleeps, asks, receives, sleeps, asks, starts, starts };
		for (int i = 0; i < 8; i++) { pthread_t thread; pthread_create(&thread, NULL, kinds[i], NULL); }
		m->memory = (mach_vm_address_t) memory; m->ready = 1;
		for (;;) pause();
	}
	while (!m->ready) usleep(1000);
	task_t task = MACH_PORT_NULL;
	kern_return_t error = task_for_pid(mach_task_self(), target, &task);
	if (error) { printf("BAD  task_for_pid: %s\n", mach_error_string(error)); kill(target, SIGKILL); return 1; }
	signal(SIGALRM, late);
	sigset_t alarms; sigemptyset(&alarms); sigaddset(&alarms, SIGALRM); sigprocmask(SIG_UNBLOCK, &alarms, NULL);
	int bad = 0;
	for (int i = 0; i < rounds && !bad; i++)
	{
		const int piece = i % PIECES;
		mach_vm_address_t here = 0; vm_prot_t now = VM_PROT_READ, most = VM_PROT_READ;
		m->round = i; alarm(20);
		error = task_suspend(task);
		if (!error) error = mach_vm_remap_new(mach_task_self(), &here, PIECE, 0, VM_FLAGS_ANYWHERE, task, m->memory + (mach_vm_address_t) piece * PIECE, FALSE, &now, &most, VM_INHERIT_NONE);
		if (error) { printf("BAD  round %d: %s\n", i, mach_error_string(error)); bad = 1; break; }
		if (*(unsigned*) here != (unsigned) (piece ^ 0x5a5a5a5a)) { printf("BAD  round %d: it holds something else\n", i); bad = 1; }
		mach_vm_deallocate(mach_task_self(), here, PIECE);
		if ((error = task_resume(task))) { printf("BAD  round %d: resuming: %s\n", i, mach_error_string(error)); bad = 1; }
		if (i % 4 == 0) usleep(i % 97); // (so that its threads get somewhere else)
	}
	alarm(0); kill(target, SIGKILL); waitpid(target, 0, 0);
	if (!bad) printf("ok   the memory of a suspended program: %d mappings\n", rounds);
	return bad || everywhere(20);
}
