/*
 * cancel-rounds.c (juicebox): many XPC connections made, used and cancelled at once; is every message told once?
 *
 * Each round sends messages that want no answer, others that do, and cancels: after a barrier (then the service must
 * have got every message) or at once, with answers on their way (then no reply block may run twice). A deleted event
 * source must neither lose the message it was told of nor tell one again (S39's fix: EV_DELETE of a knote whose event is
 * read but not handled yet). clang -fblocks -o cancel-rounds cancel-rounds.c && ./cancel-rounds [rounds]
 *
 * Only told, not judged: clients that never heard that they were closed. A Mac has 4 of 288000; here 2-3 of 100 (S47),
 * 12 of 100 before S39's fix.
 */
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
enum { THREADS = 8, MESSAGES = 10 };
static atomic_int got, invalid, peers, closed, twice, never;
int main(int c, char **v) {
	int rounds = c > 1 ? atoi(v[1]) : 50;
	xpc_connection_t l = xpc_connection_create(NULL, NULL);
	xpc_connection_set_event_handler(l, ^(xpc_object_t p) {
		if (xpc_get_type(p) != XPC_TYPE_CONNECTION) return;
		atomic_fetch_add(&peers, 1);
		xpc_connection_set_event_handler((xpc_connection_t) p, ^(xpc_object_t m) {
			if (xpc_get_type(m) == XPC_TYPE_ERROR) { if (m == XPC_ERROR_CONNECTION_INVALID) atomic_fetch_add(&invalid, 1); return; }
			if (xpc_dictionary_get_bool(m, "counts")) atomic_fetch_add(&got, 1);
			xpc_object_t r = xpc_dictionary_create_reply(m);
			if (r) { xpc_connection_send_message((xpc_connection_t) p, r); xpc_release(r); }
		});
		xpc_connection_resume((xpc_connection_t) p);
	});
	xpc_connection_resume(l);
	xpc_endpoint_t e = xpc_endpoint_create(l);
	atomic_int *ran = calloc(THREADS * rounds * MESSAGES, sizeof *ran);
	dispatch_apply(THREADS, dispatch_get_global_queue(0, 0), ^(size_t t) {
		for (int r = 0; r < rounds; r++) {
			int barrier = r % 2;
			dispatch_semaphore_t sent = dispatch_semaphore_create(0);
			xpc_connection_t k = xpc_connection_create_from_endpoint(e);
			xpc_connection_set_event_handler(k, ^(xpc_object_t x) { if (x == XPC_ERROR_CONNECTION_INVALID) atomic_fetch_add(&closed, 1); });
			xpc_connection_resume(k);
			for (int i = 0; i < MESSAGES; i++) {
				xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
				xpc_dictionary_set_bool(m, "counts", barrier);
				atomic_int *one = &ran[(t * rounds + r) * MESSAGES + i];
				if (i % 2) xpc_connection_send_message_with_reply(k, m, dispatch_get_global_queue(0, 0), ^(xpc_object_t a) { atomic_fetch_add(one, 1); });
				else { xpc_connection_send_message(k, m); atomic_fetch_add(one, 1); }
				xpc_release(m);
			}
			if (barrier) { xpc_connection_send_barrier(k, ^{ dispatch_semaphore_signal(sent); }); dispatch_semaphore_wait(sent, DISPATCH_TIME_FOREVER); }
			else if (r % 4) usleep(rand() % 300);
			xpc_connection_cancel(k); xpc_release(k); dispatch_release(sent);
		}
	});
	int all = THREADS * rounds, want = THREADS * (rounds / 2) * MESSAGES;
	for (int w = 0; w < 50; w++) {
		never = twice = 0;
		for (int i = 0; i < all * MESSAGES; i++) { never += ran[i] == 0; twice += ran[i] > 1; }
		if (got == want && closed == all && invalid == peers) break;
		usleep(100000);
	}
	int bad = twice || got != want || invalid != peers;
	printf("%s: %d connections; messages before a barrier: %d of %d told; reply blocks never run %d, run twice %d; clients closed %d of %d; %d peers, %d of them closed\n",
		bad ? "WRONG" : "right", all, got, want, never, twice, closed, all, peers, invalid);
	return bad;
}
