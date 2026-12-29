/*
 * interrupted-sim.c (juicebox): in a simulator, a launchd service dies while clients wait for its answers. Each
 * connection should hear that it was interrupted, its reply should come as an error, and its next request should reach
 * the service started in its place. Run by interrupted-sim.sh, which loads this program as the service too.
 *
 * S39: SpringBoard died in a new simulator, CoreSimulatorBridge's connection to it never finished disconnecting, and
 * every later install and launch waited for ever. A reply's event was read for its thread long before that thread ran,
 * and until then, and for good afterwards, the kernel side answered libdispatch's EV_DELETE with EINPROGRESS. On ci:16
 * 31 of 89 connections were dead after their service had died; on a Mac none of 120.
 *
 * Dead is a connection without an answer after 12 s, or with an error twice. One that takes over a second, or answers
 * after one error, is told as late and doesn't fail the test: a dead one never answers, and a busy machine can be slow.
 */
#include <xpc/xpc.h>
extern xpc_connection_t mk_service(const char *, dispatch_queue_t, uint64_t) __asm__("_xpc_connection_create_mach_service");
#define xpc_connection_create_mach_service mk_service
#include <dispatch/dispatch.h>
#include <mach/mach.h>
extern mach_port_t bootstrap_port; extern kern_return_t bootstrap_look_up(mach_port_t, const char *, mach_port_t *);
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#define NAME "test.interrupted"
static void ports(const char *who); static FILE *lg; static int deadlog, lastpid;
#define LG(...) do { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); fprintf(lg, "%ld.%03ld ", ts.tv_sec % 100000, ts.tv_nsec / 1000000); fprintf(lg, __VA_ARGS__); fflush(lg); } while (0)
static int server(void) {
	lg = fopen("/private/tmp/interrupted-sim.log", "a"); LG("S %d starts\n", getpid()); static int np;
	xpc_connection_t l = xpc_connection_create_mach_service(NAME, 0, XPC_CONNECTION_MACH_SERVICE_LISTENER);
	xpc_connection_set_event_handler(l, ^(xpc_object_t p) {
		if (xpc_get_type(p) != XPC_TYPE_CONNECTION) return;
		xpc_retain(p); int me = __sync_fetch_and_add(&np, 1); LG("S %d peer %d\n", getpid(), me);
		xpc_connection_set_event_handler(p, ^(xpc_object_t m) {
			if (xpc_get_type(m) != XPC_TYPE_DICTIONARY) { LG("S %d peer %d error\n", getpid(), me); return; } LG("S %d peer %d message conn %lld round %lld keep %d\n", getpid(), me, xpc_dictionary_get_int64(m, "conn"), xpc_dictionary_get_int64(m, "round"), xpc_dictionary_get_bool(m, "keep"));
			if (xpc_dictionary_get_bool(m, "keep")) { xpc_retain(m); return; }
			xpc_object_t r = xpc_dictionary_create_reply(m); xpc_dictionary_set_int64(r, "pid", getpid()); xpc_connection_send_message(p, r);
		});
		xpc_connection_resume(p);
	});
	signal(SIGUSR1, SIG_IGN); dispatch_source_t u = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGUSR1, 0, dispatch_get_global_queue(0, 0)); dispatch_source_set_event_handler(u, ^{ ports("S"); }); dispatch_resume(u);
	xpc_connection_resume(l); dispatch_main();
}
static void ports(const char *who) {
	mach_port_name_array_t n; mach_port_type_array_t t; mach_msg_type_number_t nc, tc; char b[3000]; int k = 0;
	if (mach_port_names(mach_task_self(), &n, &nc, &t, &tc)) return;
	for (unsigned i = 0; i < nc && k < 2900; i++) if (t[i] & MACH_PORT_TYPE_RECEIVE) {
		mach_port_status_t st; mach_msg_type_number_t c = MACH_PORT_RECEIVE_STATUS_COUNT;
		if (!mach_port_get_attributes(mach_task_self(), n[i], MACH_PORT_RECEIVE_STATUS, (mach_port_info_t) &st, &c)) k += snprintf(b + k, 3000 - k, " %x:%s%s%s msgs %u pset %x seq %u;", n[i], (t[i] & MACH_PORT_TYPE_SEND) ? "s" : "", st.mps_srights ? "S" : "", st.mps_pdrequest ? "P" : "", st.mps_msgcount, st.mps_pset, st.mps_seqno);
	}
	LG("%s %d receive ports:%s\n", who, getpid(), b);
}
static double now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }
int main(int c, char **v) {
	if (c > 2) return server();
	lg = fopen("/private/tmp/interrupted-sim.log", "w"); fclose(lg); lg = fopen("/private/tmp/interrupted-sim.log", "a"); setvbuf(stdout, 0, _IONBF, 0); int bad = 0;
	mach_port_t p = 0; bootstrap_look_up(bootstrap_port, NAME, &p);
	xpc_object_t (*mk)(mach_port_t) = dlsym(RTLD_DEFAULT, "xpc_endpoint_create_mach_port_4sim"); printf("service port %#x, 4sim %d\n", p, mk != 0);
	enum { N = 6 }; int rounds = c > 1 ? atoi(v[1]) : 12, first = 0, dead = 0, deadfirst = 0, late = 0, total = 0, failed = 0; double latest = 0; static xpc_connection_t cs[N]; static double heard[N], reply[N];
	for (int i = 0; i < N; i++) cs[i] = 0;
	for (int round = 0; round < rounds; round++) {
		__block int pid = 0; static int prev[N];
		for (int i = 0; i < N; i++) {
			if (!cs[i]) { cs[i] = xpc_connection_create_from_endpoint(mk(p)); xpc_connection_set_event_handler(cs[i], ^(xpc_object_t e) { heard[i] = now(); LG("C conn %d heard %s\n", i, e == XPC_ERROR_CONNECTION_INTERRUPTED ? "interrupted" : "other"); }); xpc_connection_resume(cs[i]); prev[i] = 0; }
			__block int ok = 0; dispatch_semaphore_t s = dispatch_semaphore_create(0); xpc_object_t m = xpc_dictionary_create(0, 0, 0); xpc_dictionary_set_int64(m, "conn", i); xpc_dictionary_set_int64(m, "round", round);
			xpc_connection_send_message_with_reply(cs[i], m, dispatch_get_global_queue(0, 0), ^(xpc_object_t r) { if (xpc_get_type(r) == XPC_TYPE_DICTIONARY) { ok = 1; pid = (int) xpc_dictionary_get_int64(r, "pid"); } dispatch_semaphore_signal(s); });
			double asked = now(); int none = dispatch_semaphore_wait(s, dispatch_time(0, 1e9)) != 0;
			if (none) { LG("C round %d conn %d no answer after 1 s\n", round, i); ports("C"); none = dispatch_semaphore_wait(s, dispatch_time(0, 11e9)) != 0; }
			int error = !none && !ok; // (the interruption itself, told late, say: a connection that works answers the next request)
			if (error) { LG("C round %d conn %d an error, asked again\n", round, i); s = dispatch_semaphore_create(0);
				xpc_connection_send_message_with_reply(cs[i], m, dispatch_get_global_queue(0, 0), ^(xpc_object_t r) { if (xpc_get_type(r) == XPC_TYPE_DICTIONARY) { ok = 1; pid = (int) xpc_dictionary_get_int64(r, "pid"); } dispatch_semaphore_signal(s); });
				none = dispatch_semaphore_wait(s, dispatch_time(0, 12e9)) != 0; }
			double took = now() - asked; // (the round's first request may wait for the service to be started again)
			if (!none && ok && (error || (i && took > 1))) { late++; if (took > latest) latest = took; printf("round %d: connection %d answered after %.1f s%s\n", round, i, took, error ? ", an error first" : ""); }
			if (none || !ok) { dead++; LG("C round %d conn %d DEAD\n", round, i); if (deadlog++ < 2) { ports("C"); int ask = pid > 0 ? pid : lastpid; if (ask > 0) kill(ask, SIGUSR1); } deadfirst += prev[i] == 1; printf("round %d: connection %d is dead: %s after %.1f s (its reply came %s)\n", round, i, none ? "no answer" : "errors alone", took, prev[i] == 1 ? "first" : "second"); xpc_connection_cancel(cs[i]); cs[i] = 0; }
		}
		if (pid <= 0) { failed++; printf("round %d: no connection was answered, so there is no service to kill\n", round); continue; } // (never kill(0): that is this test's own group)
		for (int i = 0; i < N; i++) { heard[i] = reply[i] = 0; if (!cs[i]) continue; xpc_object_t m = xpc_dictionary_create(0, 0, 0); xpc_dictionary_set_int64(m, "conn", i); xpc_dictionary_set_int64(m, "round", round); xpc_dictionary_set_bool(m, "keep", 1); xpc_connection_send_message_with_reply(cs[i], m, 0, ^(xpc_object_t r) { reply[i] = now(); }); }
		usleep(100000); lastpid = pid; LG("C kills %d\n", pid); kill(pid, SIGKILL); usleep(20000); ports("C after 20 ms"); usleep(380000); ports("C after 400 ms");
		for (int i = 0; i < N; i++) if (cs[i]) { total++; prev[i] = reply[i] && (!heard[i] || reply[i] < heard[i]) ? 1 : 2; first += prev[i] == 1; }
	}
	printf("%d deaths: the reply came first %d times; %d connections went dead, %d of them with the reply first; %d late, the latest after %.1f s; %d rounds without an answer\n", total, first, dead, deadfirst, late, latest, failed); return dead || failed;
}
