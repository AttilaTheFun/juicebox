// Messages that come to different ports of one kqueue are told in the order they came, but for a few, as on macOS.
//
//   xcrun clang -O1 -o /tmp/message-order message-order.c && /tmp/message-order [seconds, default 10]
//
// XPC gives each reply a port of its own, and libdispatch handles replies in the order kevent tells them: with two told
// the wrong way round, a program gets the answer to its second question first. 16 ports with a knote each, registered
// in a mixed order; bursts of 2 to 8 numbered messages to different ports, sent while a thread waits in kevent64 or just
// before it does. A Mac VM told 64 of 226,363 bursts out of order, 1 in 3,500 (2026-12-23); juicebox 1 in 10
// until darlingserver numbered its events, then 0 of 29,420. Exits 0 if fewer than 1 in 200 were and no message was lost.
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <time.h>

enum { PORTS = 16, MOST = 8 };
struct message { mach_msg_header_t header; unsigned number; };
struct received { struct message message; mach_msg_max_trailer_t trailer; };
static mach_port_t ports[PORTS];
static int kq, burst;
static unsigned long seed = 1;
static dispatch_semaphore_t go, done;

static unsigned any(unsigned below)
{
	seed = seed * 6364136223846793005UL + 1442695040888963407UL;
	return (unsigned) (seed >> 33) % below;
}

static void* sender(void* unused)
{
	for (;;)
	{
		dispatch_semaphore_wait(go, DISPATCH_TIME_FOREVER);
		int order[PORTS], count = burst;
		for (int i = 0; i < PORTS; i++)
			order[i] = i;
		for (int i = 0; i < count; i++)
		{
			int k = i + (int) any(PORTS - i), t = order[i];
			order[i] = order[k];
			order[k] = t;
		}
		for (uint64_t until = mach_absolute_time() + any(2000); mach_absolute_time() < until;);
		for (int i = 0; i < count; i++)
		{
			struct message m = { .number = (unsigned) i };
			m.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
			m.header.msgh_size = sizeof(m);
			m.header.msgh_remote_port = ports[order[i]];
			if (mach_msg(&m.header, MACH_SEND_MSG, sizeof(m), 0, 0, 0, 0) != KERN_SUCCESS)
				abort();
		}
		dispatch_semaphore_signal(done);
	}
	return NULL;
}

int main(int argc, char** argv)
{
	time_t end = time(NULL) + (argc > 1 ? atoi(argv[1]) : 10);
	long bursts = 0, messages = 0, disordered = 0, between = 0, lost = 0;
	pthread_t thread;

	kq = kqueue();
	go = dispatch_semaphore_create(0);
	done = dispatch_semaphore_create(0);
	for (int i = 0; i < PORTS; i++)
	{
		struct kevent64_s change;
		mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &ports[i]);
		mach_port_insert_right(mach_task_self(), ports[i], ports[i], MACH_MSG_TYPE_MAKE_SEND);
		EV_SET64(&change, ports[i], EVFILT_MACHPORT, EV_ADD | EV_ENABLE, 0, 0, 0, 0, 0);
		if (kevent64(kq, &change, 1, NULL, 0, 0, NULL) != 0)
			return perror("kevent64"), 2;
	}
	pthread_create(&thread, NULL, sender, NULL);
	while (time(NULL) < end && lost == 0)
	{
		int count = burst = 2 + (int) any(MOST - 1), got = 0, last = -1, wrong = 0, across = 0, call = 0, last_call = 0;
		dispatch_semaphore_signal(go);
		while (got < count)
		{
			struct kevent64_s events[PORTS];
			struct timespec wait = { 3, 0 };
			int n = kevent64(kq, NULL, 0, events, PORTS, 0, &wait);
			call++;
			if (n <= 0)
			{
				lost += count - got;
				break;
			}
			for (int i = 0; i < n; i++)
			{
				struct received r;
				if (mach_msg(&r.message.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof(r), (mach_port_t) events[i].ident, 0, 0) != KERN_SUCCESS)
					continue;
				if ((int) r.message.number < last)
					wrong = 1, across |= last_call != call;
				last_call = call;
				last = (int) r.message.number;
				got++;
			}
		}
		dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
		bursts++;
		messages += got;
		disordered += wrong;
		between += across;
	}
	printf("message-order: %ld bursts, %ld messages: %ld bursts out of order (%ld between two calls), %ld messages lost: %s\n", bursts, messages,
		disordered, between, lost, disordered * 200 >= bursts || lost ? "WRONG" : "right");
	return disordered * 200 >= bursts || lost;
}
