// pthread_cancel of a thread waiting in mach_msg(MACH_RCV_INTERRUPT), the way debugserver's exception thread waits
// (a receive that may be interrupted, and pthread_testcancel() before each): the receive ends, the thread acts on the
// cancel, and pthread_join returns. (Without it, lldb's detach hung: debugserver joins that thread.)
//   xcrun clang -O1 -o cancel-msg cancel-msg.c && ./cancel-msg
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1; checked 2026-12-09), exit status 0:
//   pthread_join: cancelled after 1 receive(s), 1 interrupted
//   pthread_cancel ends a thread waiting in mach_msg(MACH_RCV_INTERRUPT): right
//   marked before its wait: it waited for a second; then pthread_join cancelled
//   a cancel marked before the mach_msg wait leaves the wait (a message ends it, then the cancel): right
#include <mach/mach.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static mach_port_t port;
static volatile int receives, interrupted;

static void* waiter(void* arg)
{
	(void) arg;
	for (;;)
	{
		pthread_testcancel();
		struct
		{
			mach_msg_header_t header;
			char room[256];
		} message;
		receives++;
		kern_return_t kr = mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_INTERRUPT, 0, sizeof(message), port,
			MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
		if (kr == MACH_RCV_INTERRUPTED)
			interrupted++;
	}
	return NULL;
}

static void* watchdog(void* arg)
{
	(void) arg;
	sleep(8);
	printf("pthread_join: still waiting after 8 s (%d receive(s), %d interrupted)\n", receives, interrupted);
	printf("a thread waiting in mach_msg is not ended by its cancel (the check under way): WRONG\n");
	exit(1);
}

// the cancel marked before the wait: a thread marked (pthread_cancel) while it runs, which then waits in
// mach_msg(MACH_RCV_INTERRUPT) without passing a cancellation point first. On a Mac the wait goes on: the abort came
// with the mark, before the wait. A message then ends the receive, and the thread acts on the cancel at its
// pthread_testcancel().
static volatile int marked_go, marked_back;

static void* marked_waiter(void* arg)
{
	(void) arg;
	while (!marked_go)
		; // (no cancellation point: the mark comes while it runs)
	for (;;) {
		struct
		{
			mach_msg_header_t header;
			char room[256];
		} message;
		mach_msg(&message.header, MACH_RCV_MSG | MACH_RCV_INTERRUPT, 0, sizeof(message), port, MACH_MSG_TIMEOUT_NONE,
			MACH_PORT_NULL);
		marked_back++;
		pthread_testcancel();
	}
	return NULL;
}

static int marked_before(void)
{
	pthread_t thread;
	pthread_create(&thread, NULL, marked_waiter, NULL);
	usleep(100000);
	pthread_cancel(thread);
	marked_go = 1;
	usleep(1000000);
	int waited = marked_back == 0;
	// a message for it: the receive ends, and pthread_testcancel() acts on the cancel
	mach_port_insert_right(mach_task_self(), port, port, MACH_MSG_TYPE_MAKE_SEND);
	mach_msg_header_t hello = { .msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0), .msgh_size = sizeof(hello),
		.msgh_remote_port = port, .msgh_id = 1 };
	mach_msg(&hello, MACH_SEND_MSG, sizeof(hello), 0, MACH_PORT_NULL, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
	void* result = NULL;
	pthread_join(thread, &result);
	printf("marked before its wait: %s for a second; then pthread_join %s\n", waited ? "it waited" : "the wait ended",
		result == PTHREAD_CANCELED ? "cancelled" : "returned");
	printf("a cancel marked before the mach_msg wait leaves the wait (a message ends it, then the cancel): %s\n",
		waited && result == PTHREAD_CANCELED ? "right" : "WRONG");
	return waited && result == PTHREAD_CANCELED;
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port);
	pthread_t thread, dog;
	pthread_create(&thread, NULL, waiter, NULL);
	usleep(200000);
	pthread_create(&dog, NULL, watchdog, NULL);
	pthread_cancel(thread);
	void* result = NULL;
	pthread_join(thread, &result);
	printf("pthread_join: %s after %d receive(s), %d interrupted\n", result == PTHREAD_CANCELED ? "cancelled" : "returned",
		receives, interrupted);
	printf("pthread_cancel ends a thread waiting in mach_msg(MACH_RCV_INTERRUPT): %s\n",
		result == PTHREAD_CANCELED ? "right" : "WRONG");
	int ok = result == PTHREAD_CANCELED;
	ok &= marked_before();
	return ok ? 0 : 1;
}
