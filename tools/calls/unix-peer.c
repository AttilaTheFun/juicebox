// Who a Unix socket says is at its other end (LOCAL_PEERCRED, getpeereid): the user who connected, or listened, or made the
// pair, at that moment. Run as root; unix-peer.sh compares the lines with a Mac's.
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/ucred.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
extern int pthread_setugid_np(uid_t, gid_t);
static struct sockaddr_un at = { .sun_family = AF_UNIX };
static void look(const char *who, int fd)
{
	struct xucred x; socklen_t n = sizeof x; uid_t u = 4242; gid_t g = 4242;
	memset(&x, 0x55, sizeof x); errno = 0;
	int r = getsockopt(fd, SOL_LOCAL, LOCAL_PEERCRED, &x, &n);
	if (r) printf("  %s: %s", who, strerror(errno));
	else { printf("  %s: size %d version %u uid %d groups", who, (int)n, x.cr_version, (int)x.cr_uid); for (int i = 0; i < x.cr_ngroups && i < NGROUPS; i++) printf(" %d", (int)x.cr_groups[i]); }
	errno = 0; r = getpeereid(fd, &u, &g);
	printf("; getpeereid %d %s uid %d gid %d\n", r, r ? strerror(errno) : "", (int)u, (int)g);
}
static void be(uid_t u, gid_t g) { gid_t only[2] = { g, 12 }; if (u && (setgroups(2, only) || setgid(g) || setuid(u))) { perror("  be"); exit(1); } }
static int listening(void)
{
	int l = socket(AF_UNIX, SOCK_STREAM, 0); unlink(at.sun_path);
	if (l < 0 || bind(l, (void *)&at, sizeof at) || chmod(at.sun_path, 0777) || listen(l, 8)) { perror("  listen"); exit(1); }
	return l;
}
static int connected(void) { int c = socket(AF_UNIX, SOCK_STREAM, 0); if (c < 0 || connect(c, (void *)&at, sizeof at)) { perror("  connect"); exit(1); } return c; }
#define CHILD(...) do { fflush(stdout); pid_t p = fork(); if (!p) { __VA_ARGS__; fflush(stdout); _exit(0); } int s; waitpid(p, &s, 0); if (s) printf("  (ended with %d)\n", s); } while (0)
static void both(uid_t server, uid_t client)
{
	int up[2], hold[2]; char b; pipe(up); pipe(hold);
	printf("listener %d, caller %d\n", server, client); fflush(stdout);
	pid_t p = fork();
	if (!p) { be(server, 20); int l = listening(); write(up[1], "", 1); int s = accept(l, NULL, NULL); read(hold[0], &b, 1); look("the listener sees", s); fflush(stdout); _exit(0); }
	read(up[0], &b, 1);
	CHILD(be(client, 20); int c = connected(); look("the caller sees", c); fflush(stdout); write(hold[1], "", 1); read(c, &b, 1));
	waitpid(p, NULL, 0); unlink(at.sun_path); close(up[0]); close(up[1]); close(hold[0]); close(hold[1]);
}
static void send_fd(int over, int fd)
{
	char b = 0, c[CMSG_SPACE(sizeof(int))] = { 0 }; struct iovec v = { &b, 1 }; struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = c, .msg_controllen = sizeof c };
	struct cmsghdr *h = CMSG_FIRSTHDR(&m); h->cmsg_level = SOL_SOCKET; h->cmsg_type = SCM_RIGHTS; h->cmsg_len = CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(h), &fd, sizeof fd);
	if (sendmsg(over, &m, 0) < 0) perror("  sendmsg");
}
static int take_fd(int over)
{
	char b, c[CMSG_SPACE(sizeof(int))]; struct iovec v = { &b, 1 }; struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = c, .msg_controllen = sizeof c };
	int fd = -1; if (recvmsg(over, &m, 0) < 0 || !CMSG_FIRSTHDR(&m)) perror("  recvmsg"); else memcpy(&fd, CMSG_DATA(CMSG_FIRSTHDR(&m)), sizeof fd);
	return fd;
}
static void *assumed(void *x)
{
	if (pthread_setugid_np(502, 12)) perror("  pthread_setugid_np");
	int l = socket(AF_UNIX, SOCK_STREAM, 0), v[2]; unlink(at.sun_path); bind(l, (void *)&at, sizeof at); listen(l, 8);
	int c = connected(), s = accept(l, NULL, NULL);
	look("a thread that is 502 connected", s); look("a thread that is 502 listened", c);
	socketpair(AF_UNIX, SOCK_STREAM, 0, v); look("a thread that is 502 made a pair", v[0]);
	return NULL;
}
int main(void)
{
	int l, c, s, v[2]; char b; pthread_t t;
	snprintf(at.sun_path, sizeof at.sun_path, "/tmp/unix-peer.%d", getpid()); umask(0);
	if (geteuid()) { fprintf(stderr, "run it as root\n"); return 2; }
	both(0, 0); both(0, 501); both(501, 0); both(501, 501); both(501, 502);

	printf("the user changes afterwards\n");
	CHILD(l = listening(); c = connected(); s = accept(l, NULL, NULL); seteuid(501); look("connected as root, 501 now", s); look("listened as root, 501 now", c);
		int d = connected(); int e = accept(l, NULL, NULL); look("connected as 501 to root's listener", e); look("its listener", d);
		seteuid(0); look("connected as 501, root now", e); listen(l, 8); setegid(12); listen(l, 8); d = connected(); look("listened again with another group", d));
	CHILD(l = listening(); fflush(stdout); pid_t p = fork(); if (!p) { be(501, 20); connected(); _exit(0); } waitpid(p, NULL, 0); s = accept(l, NULL, NULL); look("501 connected and has ended", s));

	printf("socketpair\n");
	CHILD(socketpair(AF_UNIX, SOCK_STREAM, 0, v); look("root's", v[0]); be(501, 20); look("root's, 501 now", v[1]); socketpair(AF_UNIX, SOCK_STREAM, 0, v); look("501's", v[0]); close(v[1]); look("501's, the other end closed", v[0]));
	CHILD(socketpair(AF_UNIX, SOCK_DGRAM, 0, v); look("datagrams", v[0]));

	printf("a descriptor that another process has\n");
	CHILD(l = listening(); int o[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, o); fflush(stdout);
		pid_t p = fork(); if (!p) { be(501, 20); send_fd(o[1], connected()); _exit(0); } waitpid(p, NULL, 0);
		c = take_fd(o[0]); s = accept(l, NULL, NULL); look("501 connected, root holds it now", s); look("what root holds: root's listener", c);
		fflush(stdout); p = fork(); if (!p) { be(502, 20); look("inherited by 502", s); fflush(stdout); _exit(0); } waitpid(p, NULL, 0);
		send_fd(o[1], s); int again = take_fd(o[0]); look("passed on", again); look("a copy", dup(s)));

	printf("a thread with an identity of its own\n");
	unlink(at.sun_path); // (the last one is root's, which the thread as 502 couldn't replace in /tmp)
	CHILD(pthread_create(&t, NULL, assumed, NULL); pthread_join(t, NULL));

	printf("sockets without another end\n");
	CHILD(s = socket(AF_UNIX, SOCK_STREAM, 0); look("new", s); look("listening", listening()); s = socket(AF_UNIX, SOCK_DGRAM, 0); look("new, datagrams", s);
		s = socket(AF_INET, SOCK_STREAM, 0); errno = 0; uid_t u = 7; gid_t g = 7; int r = getpeereid(s, &u, &g); printf("  an IP socket: getpeereid %d %s\n", r, strerror(errno)));
	CHILD(socketpair(AF_UNIX, SOCK_STREAM, 0, v); struct xucred x; socklen_t n = 8; memset(&x, 0x55, sizeof x); int r = getsockopt(v[0], SOL_LOCAL, LOCAL_PEERCRED, &x, &n);
		printf("  room for 8 bytes: %d size %d uid %d groups %x\n", r, (int)n, (int)x.cr_uid, (unsigned short)x.cr_ngroups);
		n = 8; r = getsockopt(v[0], SOL_LOCAL, LOCAL_PEERCRED, NULL, &n); printf("  no buffer: %d size %d\n", r, (int)n));
	unlink(at.sun_path); (void)b;
	return 0;
}
