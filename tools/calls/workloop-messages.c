// Mach messages that arrive through workloops are each handled once, in order, and leave no memory behind.
//
//   xcrun clang -O1 -fblocks -o /tmp/workloop-messages workloop-messages.c && /tmp/workloop-messages [seconds, default 20]
//
// Each XPC connection's queue has a workloop, and libdispatch receives the connection's messages through it. Darling's
// workqueue copies every such message for the thread it is handed to, and must free the copy when that thread returns.
// 16 connections to a listener in this process send numbered messages, each answered with its number; the size varies,
// up to 12 KB, which XPC sends within the message. The process's memory is read after a quarter of the time (its
// buffers made by then) and at the end. Exits 0 if no message was lost, doubled or out of order and memory grew by
// less than 32 MB.
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <xpc/xpc.h>

enum { CONNECTIONS = 16, AT_ONCE = 32 };
static _Atomic long handled, wrong, unordered; // (told, not judged: replies have ports of their own; a Mac VM had 0 of 2.4 million: message-order.c)
static _Atomic int stop, open_ends = CONNECTIONS;
static char filler[12 * 1024];

static double resident(void)
{
	struct mach_task_basic_info info;
	mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
	if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t) &info, &count) != KERN_SUCCESS)
		return -1;
	return info.resident_size / 1048576.0;
}

struct end
{
	xpc_connection_t connection;
	dispatch_queue_t queue;
	int64_t sent, answered;
};

static void send_next(struct end* e)
{
	xpc_object_t message = xpc_dictionary_create(NULL, NULL, 0);
	int64_t number = ++e->sent;
	xpc_dictionary_set_int64(message, "number", number);
	xpc_dictionary_set_data(message, "filler", filler, (size_t) (number * 397 % sizeof(filler)));
	xpc_connection_send_message_with_reply(e->connection, message, e->queue, ^(xpc_object_t reply) {
		if (xpc_get_type(reply) != XPC_TYPE_DICTIONARY)
			wrong++, printf("message %lld: no reply but an error\n", number);
		else if (xpc_dictionary_get_int64(reply, "number") != number)
			wrong++, printf("message %lld: the reply to %lld\n", number, xpc_dictionary_get_int64(reply, "number"));
		if (++e->answered != number)
			unordered++;
		if (!stop)
			send_next(e);
		else if (e->answered == e->sent)
			open_ends--;
	});
	xpc_release(message);
}

int main(int argc, char** argv)
{
	int seconds = argc > 1 ? atoi(argv[1]) : 20;
	xpc_connection_t listener = xpc_connection_create(NULL, NULL);
	xpc_connection_set_event_handler(listener, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION)
			return;
		__block int64_t last = 0;
		xpc_retain(peer);
		xpc_connection_set_target_queue(peer, dispatch_queue_create("peer", NULL));
		xpc_connection_set_event_handler(peer, ^(xpc_object_t message) {
			if (xpc_get_type(message) != XPC_TYPE_DICTIONARY)
				return;
			int64_t number = xpc_dictionary_get_int64(message, "number");
			size_t size = 0;
			xpc_dictionary_get_data(message, "filler", &size);
			if (number != last + 1 || size != (size_t) (number * 397 % sizeof(filler)))
				wrong++, printf("message %lld after %lld, %zu bytes, not %zu\n", number, last, size, (size_t) (number * 397 % sizeof(filler)));
			last = number;
			handled++;
			xpc_object_t reply = xpc_dictionary_create_reply(message);
			xpc_dictionary_set_int64(reply, "number", number);
			xpc_connection_send_message(peer, reply);
			xpc_release(reply);
		});
		xpc_connection_resume(peer);
	});
	xpc_connection_resume(listener);

	xpc_endpoint_t endpoint = xpc_endpoint_create(listener);
	static struct end ends[CONNECTIONS];
	for (int i = 0; i < CONNECTIONS; i++)
	{
		struct end* e = &ends[i];
		e->queue = dispatch_queue_create("end", NULL);
		e->connection = xpc_connection_create_from_endpoint(endpoint);
		xpc_connection_set_event_handler(e->connection, ^(xpc_object_t event) {});
		xpc_connection_resume(e->connection);
		dispatch_async(e->queue, ^{
			for (int k = 0; k < AT_ONCE; k++)
				send_next(e);
		});
	}
	usleep((useconds_t) (seconds * 250000));
	double before = resident();
	long early = handled;
	usleep((useconds_t) (seconds * 750000));
	double after = resident();
	stop = 1;
	for (int i = 0; i < 100 && open_ends > 0; i++)
		usleep(100000);
	int ok = wrong == 0 && open_ends == 0 && handled > 0 && before > 0 && after - before < 32;
	printf("workloop-messages: %ld messages (%ld after the first reading), %ld wrong, %ld replies out of order, %d connections waiting, memory %.0f MB, then %.0f: %s\n",
		(long) handled, (long) handled - early, (long) wrong, (long) unordered, (int) open_ends, before, after, ok ? "right" : "WRONG");
	return !ok;
}
