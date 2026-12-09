// pthread_cancel of a thread waiting in mach_msg(MACH_RCV_INTERRUPT), the way debugserver's exception thread waits
// (a receive that may be interrupted, and pthread_testcancel() before each): the receive ends, the thread acts on the
// cancel, and pthread_join returns. (Without it, lldb's detach hung: debugserver joins that thread.)
//   xcrun clang -O1 -o cancel-msg cancel-msg.c && ./cancel-msg
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1; checked 2026-12-09), exit status 0:
//   pthread_join: cancelled after 1 receive(s), 1 interrupted
//   pthread_cancel ends a thread waiting in mach_msg(MACH_RCV_INTERRUPT): right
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
	sleep(5);
	printf("pthread_join: still waiting after 5 s (%d receive(s), %d interrupted)\n", receives, interrupted);
	printf("pthread_cancel ends a thread waiting in mach_msg(MACH_RCV_INTERRUPT): WRONG\n");
	exit(1);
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
	return result == PTHREAD_CANCELED ? 0 : 1;
}
