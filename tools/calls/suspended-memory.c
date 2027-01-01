// suspended-memory [rounds]: a program reads another one's memory while it has it suspended, by mapping it (as `sample` does), over
// and over, with the other one's threads stopped wherever they are. Every mapping is there at once and holds what it should. Run it
// as root (task_for_pid). Prints a line; exits with 1 if a mapping fails, holds something else, or takes longer than 20 s.
#include <mach/mach.h>
#include <mach/mach_error.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

enum { PIECE = 16384, PIECES = 8192 };
static struct shared { volatile int ready; volatile mach_vm_address_t memory; volatile unsigned long count; volatile unsigned round; } *m;
static pid_t target;

static void* computes(void* unused) { for (;;) ++m->count; }
static void* sleeps(void* unused) { for (;;) { usleep(50); ++m->count; } }
static void* asks(void* unused) { for (;;) { mach_port_t port; mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port); mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1); } }
static void* receives(void* unused)
{
	mach_port_t port; mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
	for (;;) { struct { mach_msg_header_t header; char room[256]; } message; mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof message, port, 1, MACH_PORT_NULL); }
}
static void late(int signal)
{
	printf("BAD  round %u: no answer after 20 s (process %d, of process %d)\n", m->round, getpid(), target); kill(target, SIGKILL); _exit(1);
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
		void* (*const kinds[])(void*) = { computes, sleeps, asks, receives, sleeps, asks };
		for (int i = 0; i < 6; i++) { pthread_t thread; pthread_create(&thread, NULL, kinds[i], NULL); }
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
	return bad;
}
