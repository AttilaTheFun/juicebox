// A socket closed with data it never read. TCP: the peer's read fails with ECONNRESET, on the Mac as on Linux. A Unix
// socket: the Mac's peer reads what was sent to it, then the end; Linux resets that too. Exits 0 as a Mac does.
//   xcrun clang -o close-unread close-unread.c && ./close-unread
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
int main(void) {
	int wrong = 0;
	for (int unix_socket = 0; unix_socket < 2; unix_socket++) for (int answered = 0; answered < 2; answered++) {
		int client, server;
		if (unix_socket) { int pair[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, pair); client = pair[0]; server = pair[1]; }
		else {
			int l = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) }; socklen_t n = sizeof a;
			bind(l, (void *)&a, n); listen(l, 5); getsockname(l, (void *)&a, &n);
			client = socket(AF_INET, SOCK_STREAM, 0); connect(client, (void *)&a, n); server = accept(l, 0, 0); close(l);
		}
		write(client, "question", 8); usleep(50000);
		if (answered) write(server, "answer", 6);
		close(server); usleep(50000);
		char b[64]; errno = 0; long first = read(client, b, 64); int e1 = errno; errno = 0; long second = read(client, b, 64); int e2 = errno;
		printf("%s, %s: read %ld (%s), then %ld (%s)\n", unix_socket ? "unix" : "tcp", answered ? "answered" : "not answered", first, first < 0 ? strerror(e1) : "ok", second, second < 0 ? strerror(e2) : "ok");
		wrong += (first < 0 || second < 0) != !unix_socket;
		close(client);
	}
	return wrong != 0;
}
