// recvmsg and recvfrom with a place for the sender's address that is not writable memory: a Mac hands over the
// datagram all the same, and the address is not written (no EFAULT; macOS 27.2). The emulation wrote the address
// there itself, and the process ended on it. This asks both calls with an address that is no mapping, with one that
// is read-only, and then with a good one.
// xcrun clang -O1 -o recv-fault recv-fault.c && ./recv-fault     (exit status 0, five lines that end "right")
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

static int receiver, sender;
static struct sockaddr_in to = { .sin_len = sizeof(to), .sin_family = AF_INET };

// one datagram waiting, whatever an earlier call left (whether a refused call takes its datagram is not asked)
static void one_waiting(const char* text)
{
	char rest[16];
	while (recv(receiver, rest, sizeof(rest), MSG_DONTWAIT) > 0)
		;
	sendto(sender, text, 3, 0, (struct sockaddr*) &to, sizeof(to));
	usleep(50000);
}

int main(void)
{
	int wrong = 0;
	receiver = socket(AF_INET, SOCK_DGRAM, 0);
	sender = socket(AF_INET, SOCK_DGRAM, 0);
	to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t length = sizeof(to);
	if (bind(receiver, (struct sockaddr*) &to, sizeof(to)) != 0 || getsockname(receiver, (struct sockaddr*) &to, &length) != 0)
	{
		perror("bind");
		return 2;
	}
	// a page that is nothing, and one that may only be read
	char* nothing = mmap(NULL, 0x4000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
	munmap(nothing, 0x4000);
	char* read_only = mmap(NULL, 0x4000, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0);
	char data[16];
	struct sockaddr_in from;

	one_waiting("one");
	length = sizeof(from);
	errno = 0;
	ssize_t n = recvfrom(receiver, data, sizeof(data), MSG_DONTWAIT, (struct sockaddr*) nothing, &length);
	int ok = n == 3 && memcmp(data, "one", 3) == 0;
	printf("recvfrom, the address a place that is no memory: %zd, errno %d: %s\n", n, errno, ok ? "right" : "WRONG");
	wrong += !ok;

	struct iovec part = { data, sizeof(data) };
	struct msghdr message = { .msg_name = nothing, .msg_namelen = sizeof(from), .msg_iov = &part, .msg_iovlen = 1 };
	one_waiting("one");
	errno = 0;
	n = recvmsg(receiver, &message, MSG_DONTWAIT);
	ok = n == 3 && memcmp(data, "one", 3) == 0;
	printf("recvmsg, the same: %zd, errno %d: %s\n", n, errno, ok ? "right" : "WRONG");
	wrong += !ok;

	message.msg_name = read_only;
	one_waiting("one");
	errno = 0;
	n = recvmsg(receiver, &message, MSG_DONTWAIT);
	ok = n == 3 && memcmp(data, "one", 3) == 0;
	printf("recvmsg, the address in memory that may only be read: %zd, errno %d: %s\n", n, errno, ok ? "right" : "WRONG");
	wrong += !ok;

	one_waiting("one");
	message.msg_name = &from;
	message.msg_namelen = sizeof(from);
	memset(&from, 0, sizeof(from));
	n = recvmsg(receiver, &message, MSG_DONTWAIT);
	ok = n == 3 && memcmp(data, "one", 3) == 0 && from.sin_family == AF_INET && message.msg_namelen == sizeof(from);
	printf("recvmsg, a good address: %zd bytes, family %d, %u bytes of address: %s\n", n, from.sin_family, message.msg_namelen, ok ? "right" : "WRONG");
	wrong += !ok;

	one_waiting("two");
	length = sizeof(from);
	n = recvfrom(receiver, data, sizeof(data), MSG_DONTWAIT, (struct sockaddr*) &from, &length);
	ok = n == 3 && memcmp(data, "two", 3) == 0 && length == sizeof(from);
	printf("recvfrom, a good address: %zd bytes, %u bytes of address: %s\n", n, length, ok ? "right" : "WRONG");
	wrong += !ok;
	return wrong != 0;
}
