// interrupted-send.c: a signal that interrupts a send or a receive loses nothing of the message (S59, S60).
//
// One thread sends messages with out-of-line memory to a port whose queue is full most of the time, another receives
// them slowly, and a third sends one of the two signals all along. mach_msg() without MACH_SEND_INTERRUPT must never
// fail, and every message must arrive once, in order, with its memory as it was. With MACH_SEND_INTERRUPT it may answer
// MACH_SEND_INTERRUPTED, exactly that, with the message and its memory back in the buffer; with MACH_RCV_INTERRUPT,
// MACH_RCV_INTERRUPTED, and the message comes with the next receive. A run in which no call was interrupted is wrong
// too: it tested nothing.
//
// 1 MB apart from 48 KB: darlingserver keeps a copy that large in a file, not in its own memory.
//
//   cc -O interrupted-send.c -o interrupted-send && ./interrupted-send [messages] [KB each]     exit 0: right
//   without arguments: 3000 messages of 48 KB, then 300 of 1 MB
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct { mach_msg_header_t header; mach_msg_body_t body; mach_msg_ool_descriptor_t memory; int number; } message;
typedef struct { message message; mach_msg_trailer_t trailer; } received;

static mach_port_t port;
static int messages, size_each, wrong, receives_interrupted, slow;
static mach_msg_option_t receive_more;
static atomic_int handled, done;
static pthread_t signalled;

static void handler(int number) { atomic_fetch_add(&handled, 1); }

static int whole(const unsigned char* memory, int number) {
	for (int i = 0; i < size_each; i += 512) if (memory[i] != (unsigned char)(number + i / 512)) return 0;
	return 1;
}

static void* receive(void* unused) {
	for (int expected = 0; expected < messages; expected++) {
		received r = {0};
		kern_return_t kr;
		while ((kr = mach_msg(&r.message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT | receive_more, 0, sizeof(r), port, 20000, MACH_PORT_NULL)) == MACH_RCV_INTERRUPTED && receive_more) receives_interrupted++;
		if (kr) { printf("receive %d: %#x %s\n", expected, kr, mach_error_string(kr)); exit(1); }
		if (r.message.number != expected || r.message.memory.size != size_each || !r.message.memory.address || !whole(r.message.memory.address, expected)) {
			if (wrong++ < 5) printf("message %d arrived as %d, %u bytes at %p\n", expected, r.message.number, r.message.memory.size, r.message.memory.address);
		}
		if (r.message.memory.address) vm_deallocate(mach_task_self(), (vm_address_t)r.message.memory.address, r.message.memory.size);
		// slow enough that the queue is full when the next send comes, however large the messages
		if (slow) usleep(100 + size_each / 1024 * 5);
	}
	atomic_store(&done, 1);
	return NULL;
}

static void* signals(void* unused) {
	while (!atomic_load(&done)) { pthread_kill(signalled, SIGUSR1); usleep(150); }
	return NULL;
}

// the signals go to the sender or to the receiver; `more` is what that one's mach_msg() calls get besides
static int run(const char* name, int to_receiver, mach_msg_option_t more) {
	pthread_t receiver, signaller;
	int interrupted = 0, failed = 0, before = wrong;
	atomic_store(&done, 0); atomic_store(&handled, 0); receives_interrupted = 0;
	slow = !to_receiver; receive_more = to_receiver ? more : 0;
	pthread_create(&receiver, NULL, receive, NULL);
	signalled = to_receiver ? receiver : pthread_self();
	pthread_create(&signaller, NULL, signals, NULL);
	for (int n = 0; n < messages; n++) {
		vm_address_t memory = 0;
		if (vm_allocate(mach_task_self(), &memory, size_each, VM_FLAGS_ANYWHERE)) { puts("vm_allocate failed"); exit(1); }
		for (int i = 0; i < size_each; i += 512) ((unsigned char*)memory)[i] = n + i / 512;
		message m = {0};
		m.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0) | MACH_MSGH_BITS_COMPLEX;
		m.header.msgh_size = sizeof(m);
		m.header.msgh_remote_port = port;
		m.body.msgh_descriptor_count = 1;
		m.memory.address = (void*)memory; m.memory.size = size_each; m.memory.deallocate = 1;
		m.memory.copy = MACH_MSG_VIRTUAL_COPY; m.memory.type = MACH_MSG_OOL_DESCRIPTOR;
		m.number = n;
		if (to_receiver) usleep(300);  // so that the receiver waits
		for (;;) {
			kern_return_t kr = mach_msg(&m.header, MACH_SEND_MSG | (to_receiver ? 0 : more), sizeof(m), 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
			if (kr == KERN_SUCCESS) break;
			if (kr != MACH_SEND_INTERRUPTED || !more || to_receiver) {
				if (failed++ < 5) printf("send %d: %#x %s\n", n, kr, mach_error_string(kr));
				if (failed > 100 || (kr & ~0x3e00) != MACH_SEND_INTERRUPTED) exit(1);
			}
			interrupted++;
			if (!m.memory.address || !whole(m.memory.address, n)) { printf("send %d came back without its memory (%p)\n", n, m.memory.address); exit(1); }
		}
	}
	// the receiver ends the signals when it has everything; it stays joinable until the last one is sent
	pthread_join(signaller, NULL); pthread_join(receiver, NULL);
	if (to_receiver) interrupted = receives_interrupted;
	printf("%s, %d KB: %d messages, %d signals, %d calls interrupted, %d failed, %d wrong\n", name, size_each / 1024, messages, atomic_load(&handled), interrupted, failed, wrong - before);
	if (failed || wrong != before) return 1;
	return more && !interrupted ? -1 : 0;
}

// again if no call was interrupted: on a busy machine that is a matter of luck (few of a hundred large ones are)
static int sure(const char* name, int to_receiver, mach_msg_option_t more) {
	for (int again = 0; again < 10; again++) {
		int bad = run(name, to_receiver, more);
		if (bad >= 0) return bad;
	}
	puts("no call was interrupted: this tested nothing");
	return 1;
}

static int all(int count, int kilobytes) {
	messages = count; size_each = kilobytes * 1024;
	return sure("send", 0, 0) | sure("MACH_SEND_INTERRUPT", 0, MACH_SEND_INTERRUPT) | sure("receive", 1, 0) | sure("MACH_RCV_INTERRUPT", 1, MACH_RCV_INTERRUPT);
}

int main(int argc, char** argv) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	struct sigaction action = { .sa_handler = handler, .sa_flags = SA_RESTART };
	sigaction(SIGUSR1, &action, NULL);
	if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port)) return 1;
	mach_port_limits_t limits = { 1 };
	mach_port_set_attributes(mach_task_self(), port, MACH_PORT_LIMITS_INFO, (mach_port_info_t)&limits, MACH_PORT_LIMITS_INFO_COUNT);
	alarm(200);
	int bad = argc > 1 ? all(atoi(argv[1]), argc > 2 ? atoi(argv[2]) : 48) : all(3000, 48) | all(300, 1024);
	puts(bad ? "WRONG" : "right");
	return bad;
}
