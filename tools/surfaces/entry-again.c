// Shared memory mapped again and again at one address, unmapped in between: what each mapping shared is let go.
// (juicebox S15: darlingserver kept all but the first for good. On Linux, before and after:
//  ls -l /proc/$(pgrep -x darlingserver)/fd | grep -c memory-entry)
//
//     clang -o entry-again entry-again.c && ./entry-again [times]
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

int main(int argc, char** argv)
{
	const int times = argc > 1 ? atoi(argv[1]) : 300;
	const memory_object_size_t length = 1 << 20;
	mach_vm_address_t at = 0;
	for (int i = 0; i < times; i++)
	{
		memory_object_size_t size = length;
		mach_port_t entry = MACH_PORT_NULL;
		kern_return_t r = mach_make_memory_entry_64(mach_task_self(), &size, 0, MAP_MEM_NAMED_CREATE | VM_PROT_READ | VM_PROT_WRITE, &entry, MACH_PORT_NULL);
		if (r == KERN_SUCCESS)
			r = mach_vm_map(mach_task_self(), &at, size, 0, at ? VM_FLAGS_FIXED : VM_FLAGS_ANYWHERE, entry, 0, FALSE,
				VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_SHARE);
		if (r != KERN_SUCCESS)
			return printf("time %d: %s\n", i, mach_error_string(r)), 1;
		int* memory = (int*) at;
		if (*memory != 0)
			return printf("time %d: the memory of time %d is still there\n", i, *memory - 1), 1;
		*memory = i + 1;
		mach_port_deallocate(mach_task_self(), entry);
		munmap(memory, length);
	}
	printf("%d times at one address\n", times);
	return 0;
}
