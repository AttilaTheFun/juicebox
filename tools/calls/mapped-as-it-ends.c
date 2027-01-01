// mapped-as-it-ends [programs]: a program's memory is mapped over and over while the program is killed, at another moment each time,
// its threads suspended or not. The mapping may fail then, and that is all: nobody hangs, and the system is still there afterwards.
// Then memory that a program shares with its child (mmap, MAP_SHARED and no file) is mapped by either of them: the two go on sharing
// it, and with the mapping. Run it as root (task_for_pid). Prints three lines; exits with 1 if one isn't so, or nothing moves for 20 s.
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

static pid_t target;
static volatile int program;

static void late(int signal)
{
	printf("BAD  program %d: nothing moves for 20 s (process %d, of process %d)\n", program, getpid(), target); kill(target, SIGKILL); _exit(1);
}
static void* moves(void* unused) { for (;;) { volatile char used[20000]; used[getpid() % 20000] = 1; usleep(30); } }
static void* kills(void* after) { usleep((useconds_t) (long) after); kill(target, SIGKILL); return NULL; }

static int ends(int programs)
{
	unsigned long mappings = 0, refused = 0;
	for (program = 0; program < programs; program++)
	{
		int ready[2]; char byte; pipe(ready); alarm(20);
		if (!(target = fork()))
		{
			for (int i = 0; i < 4; i++) { pthread_t thread; pthread_create(&thread, NULL, moves, NULL); }
			char* memory = mmap(0, 8 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
			for (int i = 0; i < 8 << 20; i += 4096) memory[i] = 1;
			write(ready[1], "", 1);
			for (;;) pause();
		}
		read(ready[0], &byte, 1); close(ready[0]); close(ready[1]);
		task_t task = MACH_PORT_NULL;
		kern_return_t error = task_for_pid(mach_task_self(), target, &task);
		if (error) { printf("BAD  task_for_pid: %s\n", mach_error_string(error)); return 1; }
		pthread_t killer; pthread_create(&killer, NULL, kills, (void*) (long) (program * 37 % 12000));
		const int suspends = program % 2;
		for (mach_vm_address_t at = 0;;)
		{
			mach_vm_size_t size; vm_region_basic_info_data_64_t about; mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64; mach_port_t unused = MACH_PORT_NULL;
			if (suspends) task_suspend(task);
			if (mach_vm_region(task, &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t) &about, &count, &unused))
			{
				if (suspends) task_resume(task);
				if (kill(target, 0) || waitpid(target, NULL, WNOHANG)) break; // (it has ended)
				at = 0;
				continue;
			}
			if ((about.protection & VM_PROT_WRITE) && size <= 64 << 20)
			{
				mach_vm_address_t here = 0; vm_prot_t now = VM_PROT_READ, most = VM_PROT_READ;
				if (!mach_vm_remap_new(mach_task_self(), &here, size, 0, VM_FLAGS_ANYWHERE, task, at, FALSE, &now, &most, VM_INHERIT_NONE)) { ++mappings; mach_vm_deallocate(mach_task_self(), here, size); } else ++refused;
			}
			if (suspends) task_resume(task);
			at += size;
		}
		pthread_join(killer, NULL); waitpid(target, NULL, 0); mach_port_deallocate(mach_task_self(), task);
	}
	alarm(0);
	if (!mappings) { printf("BAD  nothing was mapped\n"); return 1; }
	printf("ok   %d programs ended while their memory was mapped (%lu mappings, %lu refused)\n", programs, mappings, refused);
	return 0;
}

// (memory[0]: what the parent writes, [1]: the child, [2]: by the mapping, [3]: whose turn)
static int turn(volatile int* memory, int of) { for (int i = 0; i < 5000 && memory[3] != of; i++) usleep(1000); return memory[3] == of; }
static volatile int* map_of(pid_t process, volatile int* memory)
{
	task_t task = MACH_PORT_NULL; mach_vm_address_t here = 0; vm_prot_t now = VM_PROT_READ | VM_PROT_WRITE, most = now;
	if (task_for_pid(mach_task_self(), process, &task) || mach_vm_remap_new(mach_task_self(), &here, 16384, 0, VM_FLAGS_ANYWHERE, task, (mach_vm_address_t) memory, FALSE, &now, &most, VM_INHERIT_NONE)) return NULL;
	return (volatile int*) here;
}
static int shared(int child_maps)
{
	volatile int* memory = mmap(0, 16384, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
	const char* who = child_maps ? "the child maps its parent's" : "the parent maps its child's";
	volatile int* mapped = NULL;
	const pid_t parent = getpid();
	alarm(20);
	if (!(target = fork()))
	{
		if (child_maps && !(mapped = map_of(parent, memory))) _exit(2);
		memory[3] = 1;
		if (!turn(memory, 2) || memory[0] != 11 || (child_maps && mapped[0] != 11)) _exit(3);
		memory[1] = 22; if (child_maps) mapped[2] = 33;
		memory[3] = 3;
		for (;;) pause();
	}
	int status = 0, right = turn(memory, 1);
	if (right && !child_maps) right = (mapped = map_of(target, memory)) != NULL;
	memory[0] = 11; memory[3] = 2;
	right = right && turn(memory, 3) && memory[1] == 22;
	if (right && child_maps) right = memory[2] == 33;
	if (right && !child_maps) { mapped[2] = 44; right = mapped[1] == 22 && memory[2] == 44; }
	kill(target, SIGKILL); waitpid(target, &status, 0); alarm(0);
	printf("%s shared memory, and %s: all three are the same\n", right ? "ok  " : "BAD ", who);
	return !right;
}

int main(int argc, char** argv)
{
	setvbuf(stdout, 0, _IONBF, 0);
	signal(SIGALRM, late);
	sigset_t alarms; sigemptyset(&alarms); sigaddset(&alarms, SIGALRM); sigprocmask(SIG_UNBLOCK, &alarms, NULL);
	return ends(argc > 1 ? atoi(argv[1]) : 300) | shared(0) | shared(1);
}
