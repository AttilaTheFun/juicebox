// Workqueue threads (the ones libdispatch runs blocks on) give their port names back too when they end: a burst of
// work starts them, a quiet spell lets them go, and the task's port names are counted after each spell.
// (thread-ports.c is the same for threads of pthread_create, which did not.)
//   xcrun clang -O1 -o workq-ports workq-ports.c && ./workq-ports
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1), exit status 0 (checked 2026-12-09):
//   8 rounds: port names 12 after the first, 12 after the last: right
// In the container (2026-12-09), the same: 77 after the first, 77 after the last: right.
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static unsigned names(void)
{
	mach_port_name_array_t n;
	mach_port_type_array_t t;
	mach_msg_type_number_t nc = 0, tc = 0;
	if (mach_port_names(mach_task_self(), &n, &nc, &t, &tc) != KERN_SUCCESS)
		return 0;
	vm_deallocate(mach_task_self(), (vm_address_t) n, nc * sizeof(*n));
	vm_deallocate(mach_task_self(), (vm_address_t) t, tc * sizeof(*t));
	return nc;
}

static void burst(void)
{
	dispatch_group_t group = dispatch_group_create();
	for (int i = 0; i < 400; i++)
		dispatch_group_async(group, dispatch_get_global_queue(i % 2 ? QOS_CLASS_UTILITY : QOS_CLASS_DEFAULT, 0), ^{
			usleep(5000);
		});
	dispatch_group_wait(group, DISPATCH_TIME_FOREVER);
	dispatch_release(group);
}

int main(int argc, char** argv)
{
	int rounds = argc > 1 ? atoi(argv[1]) : 8, quiet = argc > 2 ? atoi(argv[2]) : 8;
	burst();
	sleep(quiet);
	unsigned first = names(), last = first;
	for (int r = 1; r <= rounds; r++) {
		burst();
		sleep(quiet);
		last = names();
		printf("round %d: %u port names (%u after the first)\n", r, last, first);
	}
	int right = last < first + 20;
	printf("%d rounds: port names %u after the first, %u after the last: %s\n", rounds, first, last, right ? "right" : "WRONG");
	return !right;
}
