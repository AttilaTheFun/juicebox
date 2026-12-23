// NECP clients and flows as the kernel keeps them: what each action answers, and how many one process may have.
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <uuid/uuid.h>
int necp_open(int flags);
int necp_client_action(int fd, uint32_t action, uuid_t id, size_t id_length, uint8_t* buffer, size_t size);
#define SAY(what, call) do { errno = 0; int r = (call); printf("%-46s %d (errno %d)\n", what, r, r < 0 ? errno : 0); } while (0)

// Where to: a remote address (a TLV: type 13, its length, then a prefix's byte and a sockaddr_in), 127.0.0.1 port 80.
static uint8_t ask[5 + 17] = { 13, 17, 0, 0, 0, 0, 16, 2, 0, 80, 127, 0, 0, 1 };

int main(int argc, char** argv)
{
	int count = argc > 1 ? atoi(argv[1]) : 1000;
	int fd = necp_open(0);
	printf("necp_open %s\n", fd >= 0 ? "a descriptor" : "failed");
	uint8_t result[1536], flow[36];
	uuid_t a, b, own, unknown;
	uuid_generate(unknown);
	SAY("add with no parameters", necp_client_action(fd, 1, a, 16, ask, 0));
	SAY("add", necp_client_action(fd, 1, a, 16, ask, sizeof(ask)));
	errno = 0; printf("copy its result: %s\n", necp_client_action(fd, 4, a, 16, result, sizeof(result)) > 0 ? "some bytes" : strerror(errno));
	memset(flow, 0, sizeof(flow));
	SAY("add a flow", necp_client_action(fd, 17, a, 16, flow, sizeof(flow)));
	memcpy(own, flow + 16, 16);
	printf("the flow's ID %s the client's\n", memcmp(own, a, 16) ? "isn't" : "is");
	SAY("remove the flow", necp_client_action(fd, 18, own, 16, 0, 0));
	SAY("remove the flow again", necp_client_action(fd, 18, own, 16, 0, 0));
	errno = 0; printf("the client's result after it: %s\n", necp_client_action(fd, 4, a, 16, result, sizeof(result)) > 0 ? "some bytes" : strerror(errno));
	memset(flow, 0, sizeof(flow));
	flow[32] = 2; // by the client's ID
	SAY("add a flow by the client's ID", necp_client_action(fd, 17, a, 16, flow, sizeof(flow)));
	printf("the flow's ID %s the client's\n", memcmp(flow + 16, a, 16) ? "isn't" : "is");
	SAY("remove that flow", necp_client_action(fd, 18, a, 16, 0, 0));
	errno = 0; printf("the client's result after it: %s\n", necp_client_action(fd, 4, a, 16, result, sizeof(result)) > 0 ? "some bytes" : strerror(errno));
	SAY("remove a flow nobody made", necp_client_action(fd, 18, unknown, 16, 0, 0));
	SAY("remove the client", necp_client_action(fd, 2, a, 16, 0, 0));
	SAY("remove the client again", necp_client_action(fd, 2, a, 16, 0, 0));
	SAY("remove a client nobody made", necp_client_action(fd, 2, unknown, 16, 0, 0));
	int second = necp_open(0);
	SAY("add on another descriptor", necp_client_action(second, 1, b, 16, ask, sizeof(ask)));
	SAY("remove it by the first", necp_client_action(fd, 2, b, 16, 0, 0));
	SAY("remove it by its own", necp_client_action(second, 2, b, 16, 0, 0));
	SAY("add on it again", necp_client_action(second, 1, b, 16, ask, sizeof(ask)));
	close(second);
	SAY("remove it with its descriptor closed", necp_client_action(fd, 2, b, 16, 0, 0));
	uuid_t* ids = calloc((size_t) count, sizeof(uuid_t));
	int made = 0, found = 0, gone = 0;
	while (made < count && necp_client_action(fd, 1, ids[made], 16, ask, sizeof(ask)) == 0) made++;
	for (int i = 0; i < made; i++) found += necp_client_action(fd, 4, ids[i], 16, result, sizeof(result)) > 0;
	for (int i = 0; i < made; i++) gone += necp_client_action(fd, 2, ids[i], 16, 0, 0) == 0;
	printf("%d clients at once: %d made, %d answer, %d removed\n", count, made, found, gone);
	made = 0;
	while (made < 5 * count && necp_client_action(fd, 1, a, 16, ask, sizeof(ask)) == 0 && necp_client_action(fd, 2, a, 16, 0, 0) == 0) made++;
	printf("%d clients one after another: %d\n", 5 * count, made);
	return 0;
}
