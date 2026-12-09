// Every thread that ends gives back its port: the task's port names stay as many however many threads it has made.
// Looks at what is left of one joined thread's port name (nothing, within a second), then makes 200,000 threads, one after another,
// each checking that its own port is valid (mach_thread_self), and counts the task's port names before and after.
// In the container every thread that ended left its name behind (a dead name with two references: the one
// libpthread is given at the thread's start, which XNU's bsdthread_terminate gives back, and applehost's own), and a
// process that had made some hundreds of thousands of threads started new ones without a port: libpthread traps at
// their start (psynch-stress.c, two of two runs of 120 s).
//   xcrun clang -O1 -o thread-ports thread-ports.c && ./thread-ports
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1), exit status 0 (checked 2026-12-09):
//   a joined thread's port name: gone (at once)
//   200000 threads: port names 11 before, 11 after; 0 without a valid port: right
#include <mach/mach.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void* body(void* arg)
{
	mach_port_t self = mach_thread_self();
	int ok = MACH_PORT_VALID(self) && pthread_mach_thread_np(pthread_self()) == self;
	mach_port_deallocate(mach_task_self(), self);
	return (void*) (long) ok;
}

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

int main(int argc, char** argv)
{
	long total = argc > 1 ? atol(argv[1]) : 200000, bad = 0;
	unsigned before = names();
	// what is left of one joined thread's port name: on a Mac nothing (the name is gone)
	pthread_t first;
	pthread_create(&first, NULL, body, NULL);
	mach_port_t port = pthread_mach_thread_np(first);
	pthread_join(first, NULL);
	// (libpthread wakes the joiner before the thread's last call, bsdthread_terminate, gives the name back: a joiner
	// may come back first, so the name has a second to go)
	mach_port_urefs_t send = 0, dead = 0;
	int waited = 0, gone = 0;
	for (; waited <= 1000; waited++) {
		send = dead = 0;
		kern_return_t ks = mach_port_get_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, &send);
		mach_port_get_refs(mach_task_self(), port, MACH_PORT_RIGHT_DEAD_NAME, &dead);
		if ((gone = ks == KERN_INVALID_NAME))
			break;
		usleep(1000);
	}
	if (gone)
		printf("a joined thread's port name: gone (%s)\n", waited ? "within a second" : "at once");
	else
		printf("a joined thread's port name: still there after a second (send refs %u, dead-name refs %u)\n", send, dead);
	before = names();
	for (long i = 1; i <= total; i++) {
		pthread_t t;
		void* ok = NULL;
		if (pthread_create(&t, NULL, body, NULL) != 0 || pthread_join(t, &ok) != 0 || !ok)
			bad++;
		if (i % 20000 == 0)
			printf("%ld threads: %u port names (%u before), %ld without a valid port\n", i, names(), before, bad);
	}
	unsigned after = names();
	int right = gone && bad == 0 && after < before + 100;
	printf("%ld threads: port names %u before, %u after; %ld without a valid port: %s\n", total, before, after, bad, right ? "right" : "WRONG");
	return !right;
}
