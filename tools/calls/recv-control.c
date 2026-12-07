// recvmsg's control messages in a buffer that is exactly as big as they are, and in one that is too small: nothing
// is written behind the buffer, and a message that does not fit is left out (a Mac does not set MSG_CTRUNC for it).
// The emulation asks Linux for IP_PKTINFO where a program asks for a datagram's destination (IP_RECVDSTADDR), gave
// Linux too little room for it, and copied the message Linux had cut short as it stood: 20 bytes into the 16 a
// program has for a destination. netbiosd's msghdr lay behind its buffer, and it ended at every boot.
// xcrun clang -O1 -o recv-control recv-control.c && ./recv-control     (exit status 0, three lines that end "right"; so on a Mac, macOS 27.2)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int receiver, sender;
static struct sockaddr_in to = { .sin_len = sizeof(to), .sin_family = AF_INET };

// a buffer for control messages with a word behind it that nobody may touch
static struct
{
	char control[64];
	uint64_t behind[2];
} room;

static ssize_t receive(size_t size, struct msghdr* message)
{
	static char data[16];
	static struct iovec part = { data, sizeof(data) };
	static struct sockaddr_in from;
	char rest[16];
	while (recv(receiver, rest, sizeof(rest), MSG_DONTWAIT) > 0)
		;
	sendto(sender, "one", 3, 0, (struct sockaddr*) &to, sizeof(to));
	usleep(50000);
	memset(&room, 0x5a, sizeof(room));
	// (the word behind is right behind the part that is handed over)
	memset(message, 0, sizeof(*message));
	message->msg_name = &from;
	message->msg_namelen = sizeof(from);
	message->msg_iov = &part;
	message->msg_iovlen = 1;
	message->msg_control = room.control + sizeof(room.control) - size;
	message->msg_controllen = (socklen_t) size;
	return recvmsg(receiver, message, MSG_DONTWAIT);
}

static int untouched(void)
{
	return room.behind[0] == 0x5a5a5a5a5a5a5a5aull && room.behind[1] == 0x5a5a5a5a5a5a5a5aull;
}

int main(void)
{
	int wrong = 0, on = 1;
	receiver = socket(AF_INET, SOCK_DGRAM, 0);
	sender = socket(AF_INET, SOCK_DGRAM, 0);
	to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t length = sizeof(to);
	if (bind(receiver, (struct sockaddr*) &to, sizeof(to)) != 0 || getsockname(receiver, (struct sockaddr*) &to, &length) != 0
		|| setsockopt(receiver, IPPROTO_IP, IP_RECVDSTADDR, &on, sizeof(on)) != 0)
	{
		perror("bind");
		return 2;
	}
	struct msghdr message;

	// the destination, in a buffer of exactly its size (16 bytes)
	ssize_t n = receive(CMSG_SPACE(sizeof(struct in_addr)), &message);
	struct cmsghdr* first = (struct cmsghdr*) message.msg_control;
	int ok = n == 3 && untouched() && message.msg_controllen == CMSG_SPACE(sizeof(struct in_addr)) && !(message.msg_flags & MSG_CTRUNC)
		&& first->cmsg_level == IPPROTO_IP && first->cmsg_type == IP_RECVDSTADDR && first->cmsg_len == CMSG_LEN(sizeof(struct in_addr))
		&& memcmp(CMSG_DATA(first), &to.sin_addr, 4) == 0;
	printf("the destination in 16 bytes: %zd, %u bytes of control, flags 0x%x, type %d, behind %s: %s\n", n, message.msg_controllen,
		message.msg_flags, first->cmsg_type, untouched() ? "untouched" : "WRITTEN", ok ? "right" : "WRONG");
	wrong += !ok;

	// the destination and the interface, in a buffer for the destination alone
	if (setsockopt(receiver, IPPROTO_IP, IP_RECVIF, &on, sizeof(on)) != 0)
	{
		perror("IP_RECVIF");
		return 2;
	}
	n = receive(CMSG_SPACE(sizeof(struct in_addr)), &message);
	first = (struct cmsghdr*) message.msg_control;
	ok = n == 3 && untouched() && message.msg_controllen == CMSG_SPACE(sizeof(struct in_addr)) && !(message.msg_flags & MSG_CTRUNC)
		&& first->cmsg_type == IP_RECVDSTADDR && memcmp(CMSG_DATA(first), &to.sin_addr, 4) == 0;
	printf("the destination and the interface in 16 bytes: %zd, %u bytes of control, flags 0x%x, behind %s: %s\n", n,
		message.msg_controllen, message.msg_flags, untouched() ? "untouched" : "WRITTEN", ok ? "right" : "WRONG");
	wrong += !ok;

	// and both with room for both: the destination first, then the interface
	n = receive(sizeof(room.control), &message);
	first = (struct cmsghdr*) message.msg_control;
	struct cmsghdr* second = CMSG_NXTHDR(&message, first);
	ok = n == 3 && untouched() && !(message.msg_flags & MSG_CTRUNC) && first->cmsg_type == IP_RECVDSTADDR && second
		&& second->cmsg_type == IP_RECVIF && memcmp(CMSG_DATA(first), &to.sin_addr, 4) == 0;
	printf("both with room for both: %zd, %u bytes of control, flags 0x%x, types %d and %d: %s\n", n, message.msg_controllen,
		message.msg_flags, first->cmsg_type, second ? second->cmsg_type : -1, ok ? "right" : "WRONG");
	wrong += !ok;
	return wrong != 0;
}
