// interrupted-reply.c: a signal never fails a call that sends a request and receives its reply (S63).
//
// Most of Mach's calls are one mach_msg() that does both. Where the reply has memory with it (task_threads' ports,
// mach_port_names' names, vm_read's bytes), that memory is mapped in the caller as the reply arrives; a signal at just
// that moment must not show. The Objective-C runtime calls task_threads() and ends the program when it fails, which
// took WebKit's web process in a simulator once in eight launches.
//
// The second half of the time goes to a server of the test's own, whose replies carry memory, an array of ports and a
// port: each request must reach it once, each reply arrive once, and nothing that came with them be lost or left over.
// Then the same with a handler that leaves the call by siglongjmp() (the next one, with the same buffer, is a new call),
// and with a handler that makes such calls itself and is interrupted in them.
//
//   cc -O interrupted-reply.c -o interrupted-reply && ./interrupted-reply [seconds]     exit 0: right
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { others = 6, block = 40000 };
static atomic_int handled, done;
static pthread_t caller;

static sigjmp_buf out;
static volatile sig_atomic_t jumping, inside; // the handler leaves by siglongjmp(); a call it may leave is under way
static int jumps;
static void handler(int number) {
	int nth = atomic_fetch_add(&handled, 1);
	if (jumping && inside && nth % 3 == 0) { inside = 0; jumps++; siglongjmp(out, 1); }
}
static atomic_int handler_calls; // the other handler's calls are wanted
static void* idle(void* unused) { while (!atomic_load(&done)) usleep(20000); return NULL; }
static void* signals(void* unused) {
	for (int i = 0; !atomic_load(&done); i++) {
		pthread_kill(caller, atomic_load(&handler_calls) && i % 10 == 0 ? SIGUSR2 : SIGUSR1);
		usleep(150);
	}
	return NULL;
}

static int failed;
static void check(const char* call, int round, kern_return_t kr, int right) {
	if (kr == KERN_SUCCESS && right) return;
	if (failed++ < 8) printf("%s, round %d: %#x %s%s\n", call, round, kr, mach_error_string(kr), kr ? "" : ", but a wrong answer");
}

// The server: a request has a number and where to reply; the reply has that number and the three things with it
typedef struct { mach_msg_header_t header; int number; } request_t;
typedef struct {
	mach_msg_header_t header; mach_msg_body_t body;
	mach_msg_ool_descriptor_t memory; mach_msg_ool_ports_descriptor_t ports; mach_msg_port_descriptor_t port;
	int number;
} reply_t;
enum { listed = 3, rights = listed + 1, most = 1 << 24 };
static mach_port_t service, thing;
static unsigned char* bytes;
static unsigned char* seen; // by request number
static int requests, repeated, unanswered; // (the server thread's until it's joined)

static void* serve(void* unused) {
	mach_port_t list[listed] = { thing, thing, thing };
	for (;;) {
		struct { request_t request; mach_msg_trailer_t trailer; } in = { 0 };
		if (mach_msg(&in.request.header, MACH_RCV_MSG, 0, sizeof(in), service, 0, 0)) { puts("the server's receive failed"); exit(1); }
		if (in.request.number < 0) return NULL;
		requests++;
		repeated += seen[in.request.number % most]++ != 0;
		reply_t out = { .header = { .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0) | MACH_MSGH_BITS_COMPLEX,
			.msgh_size = sizeof(out), .msgh_remote_port = in.request.header.msgh_remote_port }, .body = { 3 }, .number = in.request.number };
		out.memory = (mach_msg_ool_descriptor_t){ .address = bytes, .size = block, .copy = MACH_MSG_VIRTUAL_COPY, .type = MACH_MSG_OOL_DESCRIPTOR };
		out.ports = (mach_msg_ool_ports_descriptor_t){ .address = list, .count = listed, .copy = MACH_MSG_PHYSICAL_COPY,
			.disposition = MACH_MSG_TYPE_MAKE_SEND, .type = MACH_MSG_OOL_PORTS_DESCRIPTOR };
		out.port = (mach_msg_port_descriptor_t){ .name = thing, .disposition = MACH_MSG_TYPE_MAKE_SEND, .type = MACH_MSG_PORT_DESCRIPTOR };
		unanswered += mach_msg(&out.header, MACH_SEND_MSG, sizeof(out), 0, 0, 0, 0) != 0;
	}
}

static uint64_t mapped(void) {
	uint64_t all = 0; mach_vm_address_t at = 0; mach_vm_size_t size;
	for (;; at += size) {
		vm_region_basic_info_data_64_t info; mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64; mach_port_t object;
		if (mach_vm_region(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &count, &object)) return all;
		all += size;
	}
}

typedef struct { reply_t reply; mach_msg_trailer_t trailer; } received_t;
static atomic_int numbers; // of the requests

static kern_return_t call(received_t* in, mach_port_t back, int number) {
	request_t* request = (request_t*)in;
	*request = (request_t){ { MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE), sizeof(*request), service, back }, number };
	return mach_msg(&request->header, MACH_SEND_MSG | MACH_RCV_MSG, sizeof(*request), sizeof(*in), back, 0, 0);
}

static void take(const char* whose, received_t* in, int number, kern_return_t kr, int held_before) { // checks a reply and lets go of what came with it
	check(whose, number, kr, in->reply.number == number);
	if (kr) return;
	check("its memory", number, 0, in->reply.memory.size == block && memcmp(in->reply.memory.address, bytes, block) == 0);
	mach_port_t* list = in->reply.ports.address;
	check("its ports", number, 0, in->reply.ports.count == listed && list[0] == thing && list[1] == thing && list[2] == thing && in->reply.port.name == thing);
	mach_port_urefs_t held = 0;
	kr = mach_port_get_refs(mach_task_self(), thing, MACH_PORT_RIGHT_SEND, &held);
	if (held_before >= 0) check("its rights", number, kr, held == (unsigned)held_before + rights);
	mach_port_mod_refs(mach_task_self(), thing, MACH_PORT_RIGHT_SEND, -rights);
	vm_deallocate(mach_task_self(), (vm_address_t)in->reply.memory.address, block);
	vm_deallocate(mach_task_self(), (vm_address_t)list, listed * sizeof(*list));
}

static mach_port_t new_port(void) {
	mach_port_t port;
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
	return port;
}

static void let_go(mach_port_t port) { mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1); }

static void count(int seconds) {
	mach_port_t back = new_port();
	received_t in;
	for (time_t end = time(NULL) + seconds; time(NULL) < end;) {
		int number = atomic_fetch_add(&numbers, 1);
		take("a call of the test's own", &in, number, call(&in, back, number), 0);
	}
	usleep(1000); // (and no timeout below: each signal could start it anew)
	kern_return_t kr = mach_msg(&in.reply.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(in), back, 0, 0);
	check("one more reply than calls", numbers, kr == MACH_RCV_TIMED_OUT ? 0 : kr, kr == MACH_RCV_TIMED_OUT);
	let_go(back);
}

// The handler leaves the call: what it was about to get is nobody's. The next call has the same buffer and another port,
// as the reply may still come to the old one. It may not be left: it has to get its reply.
static int left_calls;
static void jump(int seconds) {
	static received_t in;
	static mach_port_t back;
	static time_t end;
	static int may_leave;
	end = time(NULL) + seconds;
	may_leave = 1;
	back = new_port();
	jumping = 1;
	while (time(NULL) < end) {
		if (sigsetjmp(out, 1)) { let_go(back); back = new_port(); may_leave = 0; continue; }
		int number = atomic_fetch_add(&numbers, 1);
		inside = may_leave;
		kern_return_t kr = call(&in, back, number);
		inside = 0;
		take("a call after one that was left", &in, number, kr, -1);
		left_calls++;
		may_leave = 1;
	}
	jumping = 0;
	let_go(back);
}

// (one call at a time: the handler isn't interrupted by its own signal)
static mach_port_t handlers_port;
static int in_handler;
static void calling_handler(int unused) {
	static received_t in;
	int number = atomic_fetch_add(&numbers, 1);
	take("a call of the handler's", &in, number, call(&in, handlers_port, number), -1);
	in_handler++;
}

static void nested(int seconds) {
	mach_port_t back = new_port();
	received_t in;
	handlers_port = new_port();
	atomic_store(&handler_calls, 1);
	for (time_t end = time(NULL) + seconds; time(NULL) < end;) {
		int number = atomic_fetch_add(&numbers, 1);
		take("a call around the handler's", &in, number, call(&in, back, number), -1);
	}
	atomic_store(&handler_calls, 0);
	usleep(20000);
	let_go(back);
}

int main(int argc, char** argv) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	int seconds = argc > 1 ? atoi(argv[1]) : 20, rounds = 0;
	alarm(seconds + 100);
	struct sigaction action = { .sa_handler = handler, .sa_flags = SA_RESTART };
	sigaction(SIGUSR1, &action, NULL);
	action.sa_handler = calling_handler;
	sigaction(SIGUSR2, &action, NULL);
	seen = calloc(most, 1);
	bytes = malloc(block);
	for (int i = 0; i < block; i++) bytes[i] = i * 7;
	pthread_t threads[others], signaller;
	for (int i = 0; i < others; i++) pthread_create(&threads[i], NULL, idle, NULL);
	caller = pthread_self();
	pthread_create(&signaller, NULL, signals, NULL);
	usleep(100000);
	for (time_t end = time(NULL) + (seconds + 1) / 2; time(NULL) < end; rounds++) {
		thread_act_array_t list = NULL; mach_msg_type_number_t count = 0;
		kern_return_t kr = task_threads(mach_task_self(), &list, &count);
		check("task_threads", rounds, kr, count == others + 2 && list);
		if (!kr) {
			for (unsigned i = 0; i < count; i++) check("a thread's name", rounds, mach_port_deallocate(mach_task_self(), list[i]), 1);
			vm_deallocate(mach_task_self(), (vm_address_t)list, count * sizeof(*list));
		}
		vm_offset_t read = 0; mach_msg_type_number_t size = 0;
		kr = mach_vm_read(mach_task_self(), (mach_vm_address_t)bytes, block, &read, &size);
		check("mach_vm_read", rounds, kr, size == block && read && memcmp((void*)read, bytes, block) == 0);
		if (!kr) vm_deallocate(mach_task_self(), read, size);
	}

	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &service);
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &thing);
	pthread_t server;
	pthread_create(&server, NULL, serve, NULL);
	count(1); // (what is mapped once and for all is, before it's measured)
	uint64_t first = mapped();
	count(seconds / 4);
	int64_t more = mapped() - first;
	int round = atomic_load(&numbers); // so far each was called once and answered once
	mach_port_status_t status = { 0 }; mach_msg_type_number_t size = MACH_PORT_RECEIVE_STATUS_COUNT;
	check("the port's status", round, mach_port_get_attributes(mach_task_self(), thing, MACH_PORT_RECEIVE_STATUS, (mach_port_info_t)&status, &size), 1);
	check("requests sent once each", round, 0, requests == round && !repeated && !unanswered);
	check("rights made", round, 0, status.mps_mscount == (unsigned)round * rights);
	check("rights left over", round, 0, !status.mps_srights);
	jump((seconds + 7) / 8);
	nested((seconds + 7) / 8);

	atomic_store(&done, 1);
	pthread_join(signaller, NULL);
	for (int i = 0; i < others; i++) pthread_join(threads[i], NULL);
	request_t last = { { MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND, 0), sizeof(last), service, 0 }, -1 };
	mach_msg(&last.header, MACH_SEND_MSG, sizeof(last), 0, 0, 0, 0);
	pthread_join(server, NULL);
	check("a request sent twice", 0, 0, !repeated); // (a reply to a call that was left finds no port)
	check("memory left over", round, 0, more < 1 << 20);
	printf("%d rounds, %d signals, %d wrong\n", rounds + atomic_load(&numbers), atomic_load(&handled), failed);
	printf("%d calls of its own: %u rights made, %s left; %lld KB more mapped\n", round, status.mps_mscount, status.mps_srights ? "some" : "none", more / 1024);
	printf("%d calls left by the handler, %d others between them; %d calls by the handler\n", jumps, left_calls, in_handler);
	if (jumps < 10 || in_handler < 10) { puts("too few of those: this tested little"); return 1; }
	if (atomic_load(&handled) < (rounds + atomic_load(&numbers)) / 50) { puts("too few signals: this tested little"); return 1; }
	puts(failed ? "WRONG" : "right");
	return failed != 0;
}
