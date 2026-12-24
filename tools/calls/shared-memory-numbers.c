// Memory shared through a memory entry must be the memory asked for, whatever number the file behind it has. darlingserver
// found the file behind a shared mapping by its inode number alone, and each of Linux's file systems numbers its own: a
// POSIX shared memory object with the number of some other shared memory was taken for that one. The simulator's
// services then read another program's memory, or died of SIGBUS where that was shorter.
//   xcrun clang -O1 -o shared-memory-numbers shared-memory-numbers.c && ./shared-memory-numbers [seconds]
// It shares 64 pieces of its own memory, and then makes POSIX shared memory objects until their numbers have passed those
// of the 64 (told, in juicebox, by Darling's own system call 599, which gives the descriptor behind a program's memory
// and is how the Metal host gets a program's buffers). The memory entry of an object with the number of one of them must
// map the object's memory, and call 599 must not give the other's. On a Mac there are no such numbers: 20,000 objects.
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#pragma clang diagnostic ignored "-Wdeprecated-declarations" // (syscall)

static sigjmp_buf fault;
static void faulted(int signal) { siglongjmp(fault, signal); }
static size_t size;
static int checked, other, died, failed, handed;

static unsigned long long number(int file)
{
	struct stat status;
	return fstat(file, &status) == 0 ? status.st_ino : 0;
}

// Darling's: the descriptor behind this memory, or -1
static int behind(void* memory, size_t length, uint64_t* offset)
{
	uint32_t same = 0;
	return (int) syscall(599, memory, (uint64_t) length, offset, &same);
}

static int object(void)
{
	char name[32];
	snprintf(name, sizeof(name), "/numbers.%d", (int) getpid());
	int file = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (file < 0 || shm_unlink(name))
	{
		perror("shm_open");
		exit(2);
	}
	return file;
}

static mach_port_t entry_of(void* memory, size_t length)
{
	memory_object_size_t given = length;
	mach_port_t entry = MACH_PORT_NULL;
	kern_return_t kr = mach_make_memory_entry_64(mach_task_self(), &given, (memory_object_offset_t) (uintptr_t) memory, VM_PROT_READ | VM_PROT_WRITE, &entry, MACH_PORT_NULL);
	return kr == KERN_SUCCESS ? entry : MACH_PORT_NULL;
}

static void check(int file, bool darling)
{
	static int mark;
	if (ftruncate(file, (off_t) size))
	{
		perror("ftruncate");
		exit(2);
	}
	int* memory = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
	if (memory == MAP_FAILED)
	{
		perror("mmap");
		exit(2);
	}
	memory[0] = ++mark;
	memory[size / sizeof(int) - 1] = ~mark;
	mach_port_t entry = entry_of(memory, size);
	mach_vm_address_t address = 0;
	checked++;
	if (!entry || mach_vm_map(mach_task_self(), &address, size, 0, VM_FLAGS_ANYWHERE, entry, 0, FALSE, VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_NONE) != KERN_SUCCESS)
		failed++;
	else if (sigsetjmp(fault, 1))
		died++;
	else if (memcmp((void*) address, memory, size) != 0)
		other++;
	if (darling)
	{
		uint64_t offset = 0;
		char* read = calloc(1, size);
		int descriptor = behind(memory, size, &offset);
		if (descriptor < 0 || pread(descriptor, read, size, (off_t) offset) != (ssize_t) size || memcmp(read, memory, size) != 0)
			handed++;
		free(read);
		if (descriptor >= 0)
			close(descriptor);
	}
	if (address)
		mach_vm_deallocate(mach_task_self(), address, size);
	if (entry)
		mach_port_deallocate(mach_task_self(), entry);
	munmap(memory, size);
}

static int* map_of(mach_port_t entry)
{
	mach_vm_address_t address = 0;
	kern_return_t kr = mach_vm_map(mach_task_self(), &address, size, 0, VM_FLAGS_ANYWHERE, entry, 0, FALSE, VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_NONE);
	return kr == KERN_SUCCESS ? (int*) address : NULL;
}

// The opposite: memory that is shared stays shared. A write to any of these is seen in all the others: the memory, its
// entry's mapping, the mapping of a second entry made of the memory (shared by then), and that of one made of a mapping.
static int not_shared(int* memory, const char* what, bool darling)
{
	enum { ALL = 4 };
	int* seen[ALL] = { memory };
	int wrong = 0;
	size_t last = size / sizeof(int) - 1;
	memory[0] = memory[last] = 1;
	seen[1] = map_of(entry_of(memory, size));
	seen[2] = map_of(entry_of(memory, size));
	seen[3] = seen[1] ? map_of(entry_of(seen[1], size)) : NULL;
	for (int i = 0; i < ALL; i++)
		for (int j = 0; j < ALL; j++)
		{
			if (!seen[i] || !seen[j])
			{
				wrong++;
				continue;
			}
			int mark = 1000 + 10 * i + j;
			((volatile int*) seen[i])[0] = mark;
			((volatile int*) seen[i])[last] = -mark;
			wrong += ((volatile int*) seen[j])[0] != mark || ((volatile int*) seen[j])[last] != -mark;
		}
	if (darling)
	{
		// (and the descriptor is said to be the memory itself, and is)
		uint64_t offset = 0;
		uint32_t same = 0;
		int mark = 0, descriptor = (int) syscall(599, memory, (uint64_t) size, &offset, &same);
		((volatile int*) memory)[0] = 77;
		wrong += descriptor < 0 || !same || pread(descriptor, &mark, sizeof(mark), (off_t) offset) != sizeof(mark) || mark != 77;
		close(descriptor);
	}
	printf("%s: %s\n", what, wrong ? "NOT SHARED" : "shared");
	return wrong;
}

int main(int argc, char** argv)
{
	int seconds = argc > 1 ? atoi(argv[1]) : 120, met = 0;
	enum { MINE = 64 };
	bool darling = access("/Volumes/SystemRoot/usr/local/libexec/darling", F_OK) == 0;
	time_t end = time(NULL) + seconds;
	size = 4 * (size_t) getpagesize();
	signal(SIGBUS, faulted);
	signal(SIGSEGV, faulted);
	int apart = 0;
	vm_address_t allocated = 0;
	vm_allocate(mach_task_self(), &allocated, size, VM_FLAGS_ANYWHERE);
	apart += not_shared((int*) allocated, "allocated memory", darling);
	apart += not_shared(mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0), "anonymous shared memory", darling);
	int posix = object();
	ftruncate(posix, (off_t) size);
	// (juicebox: the entry of one is a copy, see docs/burndown.md, S37: said, not counted)
	int copied = not_shared(mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, posix, 0), "a POSIX shared memory object", darling);
	if (!darling)
		apart += copied;
	if (!darling)
		for (int i = 0; i < 20000; i++)
		{
			int file = object();
			check(file, false);
			close(file);
		}
	else
	{
		// this program's own shared memory, by turns as long as the objects and shorter
		unsigned long long sought[MINE], last = 0, at = 0;
		for (int i = 0; i < MINE; i++)
		{
			size_t length = i % 2 ? size / 4 : size;
			char* mine = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
			memset(mine, 1 + i, length);
			uint64_t offset;
			int file = entry_of(mine, length) ? behind(mine, length, &offset) : -1;
			sought[i] = number(file);
			if (sought[i] > last)
				last = sought[i];
			close(file);
		}
		while (at < last && time(NULL) < end)
		{
			int file = object();
			at = number(file);
			for (int i = 0; i < MINE; i++)
				if (sought[i] == at)
				{
					check(file, true);
					met++;
					break;
				}
			close(file);
		}
		printf("%d of %d numbers met, up to %llu of %llu\n", met, MINE, at, last);
	}
	printf("%d objects: %d mapped as other memory, %d died reading, %d not shared, %d handed over as other memory\n", checked, other, died, failed, handed);
	return checked < MINE / 2 || apart || other || died || failed || handed;
}
