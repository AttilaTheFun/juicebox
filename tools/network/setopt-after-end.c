// setsockopt on a socket whose directions have ended: when does the kernel refuse it? And what does a zero SO_LINGER
// do to an answer still on its way? (juicebox: S11. Network.framework asks for the abort of a zero SO_LINGER on
// connections both sides have ended, and counts on XNU's refusal: Linux took it, and cut the answer off.)
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
static void pair(int kind, int s[2])
{
	if (kind) { socketpair(AF_UNIX, SOCK_STREAM, 0, s); return; }
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	socklen_t l = sizeof(a);
	int listener = socket(AF_INET, SOCK_STREAM, 0);
	bind(listener, (struct sockaddr*) &a, l), listen(listener, 1), getsockname(listener, (struct sockaddr*) &a, &l);
	s[1] = socket(AF_INET, SOCK_STREAM, 0);
	connect(s[1], (struct sockaddr*) &a, l);
	s[0] = accept(listener, 0, 0);
	close(listener);
}
static const char* said(int r) { return r == 0 ? "ok" : errno == EINVAL ? "EINVAL" : strerror(errno); }
static void ask(int kind, const char* when, int s)
{
	usleep(20000);
	struct linger off = { 0, 0 };
	int one = 1, size = 65536, value = 0;
	socklen_t l = sizeof(value);
	printf("%s, %-34s linger %s", kind ? "unix" : "tcp ", when, said(setsockopt(s, SOL_SOCKET, SO_LINGER, &off, sizeof(off))));
	printf(", keepalive %s", said(setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one))));
	printf(", sndbuf %s", said(setsockopt(s, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size))));
	if (!kind) printf(", nodelay %s", said(setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one))));
	printf("; getsockopt %s\n", said(getsockopt(s, SOL_SOCKET, SO_SNDBUF, &value, &l)));
}
int main(void)
{
	char b[16];
	int bad = 0;
	for (int kind = 0; kind < 2; kind++)
	{
		int s[2], fresh = socket(kind ? AF_UNIX : AF_INET, SOCK_STREAM, 0);
		ask(kind, "new", fresh);
		pair(kind, s); ask(kind, "connected", s[0]);
		shutdown(s[0], SHUT_WR); ask(kind, "ended here", s[0]);
		shutdown(s[1], SHUT_WR); ask(kind, "ended here, then there", s[0]);
		read(s[0], b, 1); ask(kind, "the same, the end read", s[0]);
		pair(kind, s); shutdown(s[1], SHUT_WR); ask(kind, "ended there", s[0]);
		shutdown(s[0], SHUT_WR); ask(kind, "ended there, then here", s[0]);
		pair(kind, s); write(s[1], "x", 1); shutdown(s[1], SHUT_WR); shutdown(s[0], SHUT_WR); ask(kind, "ended both, a byte unread", s[0]);
		pair(kind, s); shutdown(s[0], SHUT_RD); ask(kind, "not reading here", s[0]);
		pair(kind, s); shutdown(s[0], SHUT_RDWR); ask(kind, "both ended here", s[0]);
		pair(kind, s); close(s[1]); ask(kind, "closed there", s[0]);
		struct linger now = { 1, 0 };
		pair(kind, s); setsockopt(s[1], SOL_SOCKET, SO_LINGER, &now, sizeof(now)); close(s[1]); ask(kind, "reset there", s[0]);
	}
	// 200 KB on their way when both have ended and the sender asks for an abort, then closes
	for (int i = 0; i < 20; i++)
	{
		int s[2], big = 400000;
		struct linger now = { 1, 0 };
		static char data[200000], in[65536];
		pair(0, s);
		setsockopt(s[0], SOL_SOCKET, SO_SNDBUF, &big, sizeof(big));
		shutdown(s[1], SHUT_WR);
		read(s[0], b, 1);
		ssize_t sent = send(s[0], data, sizeof(data), MSG_DONTWAIT), got = 0, n;
		shutdown(s[0], SHUT_WR);
		setsockopt(s[0], SOL_SOCKET, SO_LINGER, &now, sizeof(now));
		close(s[0]);
		while ((n = read(s[1], in, sizeof(in))) > 0) got += n;
		if (got != sent || n < 0) bad++;
		close(s[1]);
	}
	printf("cut off by the abort: %d of 20\n", bad);
	return bad != 0;
}
