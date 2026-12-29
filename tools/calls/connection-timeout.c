// TCP_CONNECTIONTIMEOUT, the seconds a connect may take (`nc -G`, and Network.framework's connectionTimeout): it reads back,
// ends a connect nobody answers with ETIMEDOUT at that time, whether the program waits in connect() or not, and says nothing
// about a connection that stands: one whose data nobody reads for longer than the limit lives on. juicebox refused the
// option (ENOTSUP). Exits with 1 when an answer isn't a Mac's. All on the loopback address: a listener whose queue is full
// answers no more connects. (On Linux: a Mac resets those at once, so its middle checks, run there, say WRONG; against an
// address nobody answers at, a Mac gave the same times.) Takes about 10 seconds.
//
//   clang -O1 -o connection-timeout connection-timeout.c && ./connection-timeout
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
static int wrong;
static double now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }
static void say(int ok, const char *what, const char *got) { printf("%s %s: %s\n", ok ? "ok   " : "WRONG", what, got); wrong += !ok; }
static int tcp(void) { return socket(AF_INET, SOCK_STREAM, 0); }
static int limit(int s, int seconds) { return setsockopt(s, IPPROTO_TCP, TCP_CONNECTIONTIMEOUT, &seconds, sizeof seconds) ? errno : 0; }
static int limit_of(int s) { int v = -1; socklen_t n = sizeof v; return getsockopt(s, IPPROTO_TCP, TCP_CONNECTIONTIMEOUT, &v, &n) ? -errno : v; }
static int listener(struct sockaddr_in *a, int queue) {
	socklen_t n = sizeof *a; int l = tcp();
	*a = (struct sockaddr_in){ .sin_len = sizeof *a, .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	if (bind(l, (void *)a, n) || listen(l, queue) || getsockname(l, (void *)a, &n)) { perror("listener"); exit(2); }
	return l;
}
// waits for a connect that runs by itself: its error, 0 when it stands, -1 when it is still at it after `seconds`
static int outcome(int s, double seconds) {
	struct pollfd p = { s, POLLOUT }; int e = 0; socklen_t n = sizeof e;
	if (poll(&p, 1, (int)(seconds * 1000)) != 1) return -1;
	return getsockopt(s, SOL_SOCKET, SO_ERROR, &e, &n) ? errno : e;
}
static void ended(const char *what, int error, double took, double expected) {
	char got[200]; snprintf(got, sizeof got, "%s after %.2f s", error == -1 ? "still connecting" : error ? strerror(error) : "connected", took);
	say(error == ETIMEDOUT && took > expected - 0.3 && took < expected + 2, what, got);
}
int main(void) {
	setvbuf(stdout, NULL, _IONBF, 0);
	char got[200];
	int s = tcp(), first = limit_of(s), e;
	snprintf(got, sizeof got, "%d", first); say(first == 0, "a new socket's limit", got);
	e = limit(s, 7); snprintf(got, sizeof got, "error %d, then %d", e, limit_of(s)); say(!e && limit_of(s) == 7, "7 seconds, read back", got);
	e = limit(s, -1); snprintf(got, sizeof got, "error %d, then %d", e, limit_of(s)); say(e == EINVAL && limit_of(s) == 7, "-1 seconds", got);
	char c = 5; e = setsockopt(s, IPPROTO_TCP, TCP_CONNECTIONTIMEOUT, &c, 1) ? errno : 0;
	snprintf(got, sizeof got, "error %d", e); say(e == EINVAL, "one byte for a limit", got);
	close(s);
	s = tcp(); snprintf(got, sizeof got, "%d", limit_of(s)); say(limit_of(s) == 0, "the next socket with that number", got); close(s);
	if (wrong) return 1; // with no limit to end them, the connects below take minutes

	// a listener that answers no more: connects until one waits (the queue's length isn't the same everywhere)
	struct sockaddr_in full, reader; int l = listener(&full, 1), filled = 0, waits = 0;
	for (; filled < 300 && !waits; filled++) {
		int f = tcp(); fcntl(f, F_SETFL, O_NONBLOCK);
		if (connect(f, (void *)&full, sizeof full) && errno == EINPROGRESS) waits = outcome(f, 0.3) == -1;
	}
	snprintf(got, sizeof got, "after %d connects", filled); say(waits, "the listener's queue is full", got);
	if (!waits) return 1;

	for (int seconds = 1; seconds <= 2; seconds++) {
		char what[80]; snprintf(what, sizeof what, "connect() with a limit of %d s", seconds);
		s = tcp(); limit(s, seconds); double begin = now();
		e = connect(s, (void *)&full, sizeof full) ? errno : 0; ended(what, e, now() - begin, seconds); close(s);
	}
	for (int late = 0; late <= 1; late++) {
		s = tcp(); fcntl(s, F_SETFL, O_NONBLOCK); if (!late) limit(s, 2);
		double begin = now(); connect(s, (void *)&full, sizeof full); if (late) limit(s, 2);
		e = outcome(s, 10); ended(late ? "a limit of 2 s set while it connects" : "a connect nobody waits for, 2 s", e, now() - begin, 2); close(s);
	}

	// a connection that stands, with more sent than the other end takes in, for longer than the limit
	for (int waited = 0; waited <= 1; waited++) {
		int m = listener(&reader, 5); s = tcp(); limit(s, 1); if (!waited) fcntl(s, F_SETFL, O_NONBLOCK);
		e = connect(s, (void *)&reader, sizeof reader) ? errno : 0; if (e == EINPROGRESS) { struct pollfd p = { s, POLLOUT }; poll(&p, 1, 5000); e = 0; }
		int other = accept(m, NULL, NULL); fcntl(s, F_SETFL, O_NONBLOCK);
		static char block[65536]; long sent = 0, n, read_ = 0;
		double until = now() + 3; // well over the limit, still offering more
		while (now() < until) { n = write(s, block, sizeof block); if (n > 0) sent += n; else if (errno != EAGAIN) { e = errno; break; } else usleep(50000); }
		fcntl(other, F_SETFL, O_NONBLOCK); double stop = now() + 5;
		while (!e && read_ < sent && now() < stop) { n = read(other, block, sizeof block); if (n > 0) read_ += n; else if (n == 0) break; else if (errno != EAGAIN) { e = errno; break; } else usleep(1000); }
		snprintf(got, sizeof got, "%ld bytes sent, %ld read, %s", sent, read_, e ? strerror(e) : "no error");
		say(!e && sent > 0 && read_ == sent, waited ? "3 s unread after connect(), limit 1 s" : "3 s unread after a connect nobody waited for, limit 1 s", got);
		close(s); close(other); close(m);
	}
	close(l);
	return wrong != 0;
}
