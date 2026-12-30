// Which process a Unix socket names at its other end (LOCAL_PEERPID, LOCAL_PEEREPID, LOCAL_PEERTOKEN): the last one that used
// it, and which calls count as using it. unix-peer-pid.sh compares the lines with a Mac's.
#include <errno.h>
#include <fcntl.h>
#include <mach/message.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <unistd.h>
#ifndef LOCAL_PEERTOKEN
#define LOCAL_PEERTOKEN 6
#endif
static pid_t first, helper; // the process that makes everything, and its child
static struct sockaddr_un at = { .sun_family = AF_UNIX };

static const char *who(pid_t p)
{
	static char other[32];
	if (p == first) return "the first";
	if (p == helper) return "the second";
	snprintf(other, sizeof other, p == 0 ? "0" : "another");
	return other;
}
static void look(const char *what, int fd)
{
	pid_t p = -1, e = -1; audit_token_t t; socklen_t n = sizeof p;
	memset(&t, 0x55, sizeof t);
	printf("  %s:", what);
	if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &p, &n)) printf(" %s", strerror(errno)); else printf(" %s (%d bytes)", who(p), (int)n);
	n = sizeof e;
	if (getsockopt(fd, SOL_LOCAL, LOCAL_PEEREPID, &e, &n)) printf(", %s", strerror(errno)); else printf(", %s (%d)", who(e), (int)n);
	n = sizeof t;
	if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERTOKEN, &t, &n)) printf(", %s\n", strerror(errno)); else printf(", %s (%d)\n", who(t.val[5]), (int)n);
	fflush(stdout);
}
static int listening(void)
{
	int l = socket(AF_UNIX, SOCK_STREAM, 0); unlink(at.sun_path);
	if (l < 0 || bind(l, (void *)&at, sizeof at) || listen(l, 8)) { perror("  listen"); exit(1); }
	return l;
}
static int connected(void) { int c = socket(AF_UNIX, SOCK_STREAM, 0); if (c < 0 || connect(c, (void *)&at, sizeof at)) { perror("  connect"); exit(1); } return c; }

// The second process does something and stays until it is let go
static int go[2], done[2];
#define SECOND(...) do { char b_; pipe(go); pipe(done); fflush(stdout); helper = fork(); \
	if (!helper) { alarm(20); __VA_ARGS__; write(done[1], "", 1); close(go[1]); read(go[0], &b_, 1); _exit(0); } \
	close(done[1]); read(done[0], &b_, 1); } while (0)
static void let_go(void) { int s; close(go[0]); close(go[1]); close(done[0]); waitpid(helper, &s, 0); if (s) printf("  (the second ended with %d)\n", s); }
static void unblock(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }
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
static void in_kqueue(int fd, int filter, int flags) { struct kevent k; struct timespec none = { 0, 0 }; int q = kqueue(); EV_SET(&k, fd, filter, flags, 0, 0, 0); if (kevent(q, &k, 1, NULL, 0, &none)) perror("  kevent"); }

static void calls(void)
{
	char b[8] = { 0 }; struct iovec v = { b, 1 }; struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1 };
	int n; socklen_t len; struct stat st; struct sockaddr_un name; struct timespec none = { 0, 0 }; struct timeval at_once = { 0, 0 }; fd_set set;
#define CALL(name, ...) do { int s[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, s); int fd = s[1]; unblock(fd); SECOND(__VA_ARGS__); look(name, s[0]); let_go(); close(s[0]); close(s[1]); } while (0)
	printf("a pair, and what the second process does with one end\n");
	CALL("nothing", (void)fd);
	CALL("write", write(fd, "x", 1)); CALL("write of nothing", write(fd, "x", 0)); CALL("writev", writev(fd, &v, 1)); CALL("send", send(fd, "x", 1, 0)); CALL("sendmsg", sendmsg(fd, &m, 0));
	CALL("read, nothing there", read(fd, b, 1)); CALL("readv, nothing there", readv(fd, &v, 1)); CALL("recv, nothing there", recv(fd, b, 1, 0)); CALL("recv to look only", recv(fd, b, 1, MSG_PEEK)); CALL("recvmsg", recvmsg(fd, &m, 0)); CALL("read of nothing", read(fd, b, 0));
	CALL("poll", { struct pollfd p = { fd, POLLIN, 0 }; poll(&p, 1, 0); }); CALL("poll for nothing", { struct pollfd p = { fd, 0, 0 }; poll(&p, 1, 0); });
	CALL("select", { FD_ZERO(&set); FD_SET(fd, &set); select(fd + 1, &set, NULL, NULL, &at_once); }); CALL("pselect to write", { FD_ZERO(&set); FD_SET(fd, &set); pselect(fd + 1, NULL, &set, NULL, &none, NULL); });
	CALL("select, not on it", { FD_ZERO(&set); select(fd + 1, &set, NULL, NULL, &at_once); });
	CALL("a new read event", in_kqueue(fd, EVFILT_READ, EV_ADD)); CALL("a new write event", in_kqueue(fd, EVFILT_WRITE, EV_ADD)); CALL("a new event, disabled", in_kqueue(fd, EVFILT_READ, EV_ADD | EV_DISABLE));
	CALL("getsockopt", { len = sizeof n; getsockopt(fd, SOL_SOCKET, SO_TYPE, &n, &len); }); CALL("setsockopt", { n = 4096; setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &n, sizeof n); });
	CALL("LOCAL_PEERPID", { len = sizeof n; getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &n, &len); });
	CALL("getsockname", { len = sizeof name; getsockname(fd, (void *)&name, &len); }); CALL("getpeername", { len = sizeof name; getpeername(fd, (void *)&name, &len); });
	CALL("fstat", fstat(fd, &st)); CALL("FIONREAD", ioctl(fd, FIONREAD, &n)); CALL("O_NONBLOCK", fcntl(fd, F_SETFL, 0)); CALL("dup", dup(fd)); CALL("dup, and a write", write(dup(fd), "x", 1)); CALL("close", close(fd));
	CALL("connect", { len = sizeof at; connect(fd, (void *)&at, len); }); CALL("bind", { name = at; snprintf(name.sun_path, sizeof name.sun_path, "/tmp/unix-peer-pid.b%d", first); bind(fd, (void *)&name, sizeof name); unlink(name.sun_path); }); CALL("listen", listen(fd, 1));
	CALL("shutdown to write", shutdown(fd, SHUT_WR)); CALL("shutdown to read", shutdown(fd, SHUT_RD));
}
static void waiting(void)
{
	int s[2]; char b;
	printf("the second waits for something to read\n");
#define WAITS(name, ...) do { socketpair(AF_UNIX, SOCK_STREAM, 0, s); fflush(stdout); helper = fork(); if (!helper) { alarm(20); close(s[0]); __VA_ARGS__; _exit(0); } usleep(400000); look(name, s[0]); \
		write(s[0], "x", 1); waitpid(helper, NULL, 0); close(s[0]); close(s[1]); } while (0)
	WAITS("read", read(s[1], &b, 1)); WAITS("poll", struct pollfd p = { s[1], POLLIN, 0 }; poll(&p, 1, -1)); WAITS("select", fd_set f; FD_ZERO(&f); FD_SET(s[1], &f); select(s[1] + 1, &f, NULL, NULL, NULL));
	WAITS("head, started by the second", dup2(s[1], 0); close(s[1]); execl("/usr/bin/head", "head", "-c1", NULL));
}
static void turns(void)
{
	int s[2]; char b;
	printf("in turns\n");
	socketpair(AF_UNIX, SOCK_STREAM, 0, s); SECOND(write(s[1], "x", 1)); look("the second wrote", s[0]); look("the other way", s[1]);
	read(s[0], &b, 1); look("the first read it", s[0]); write(s[1], "x", 1); look("the first wrote", s[0]); let_go(); look("the second has ended", s[0]); close(s[0]); close(s[1]);
	socketpair(AF_UNIX, SOCK_STREAM, 0, s); SECOND(write(s[1], "x", 1)); let_go(); look("the second wrote and has ended", s[0]); write(s[1], "x", 1); look("the first wrote then", s[0]); close(s[0]); close(s[1]);
}
static void listeners(void)
{
	int l, c, s; char b;
	printf("a listener\n");
	l = listening(); look("the listener itself", l); c = connected(); look("the caller, before accept", c); s = accept(l, NULL, NULL); look("the caller", c); look("the listener's side", s); close(s); look("the caller, the other side closed", c); close(c);
	SECOND({ unblock(l); int no = accept(l, NULL, NULL); (void)no; }); c = connected(); look("the second tried to accept before", c); let_go(); close(c); s = accept(l, NULL, NULL); close(s); close(l);
	l = listening(); SECOND({ struct pollfd p = { l, POLLIN, 0 }; poll(&p, 1, 0); }); c = connected(); look("the second polled the listener before", c); let_go(); close(c); close(l);
	l = listening(); SECOND(in_kqueue(l, EVFILT_READ, EV_ADD)); c = connected(); look("the second's event on the listener before", c); let_go(); close(c); close(l);
	l = listening(); SECOND(listen(l, 5)); c = connected(); look("the second listened again", c); let_go(); close(c); close(l);
	l = listening(); c = connected(); SECOND({ struct pollfd p = { l, POLLIN, 0 }; poll(&p, 1, 0); }); look("polled after the call", c); let_go(); close(c); close(l);
	l = listening(); c = connected(); SECOND({ int in = accept(l, NULL, NULL); (void)in; }); look("the second accepted", c); let_go(); look("and has ended", c); close(c); close(l);
	l = listening(); SECOND(connected()); s = accept(l, NULL, NULL); look("the second called", s); write(s, "x", 1); let_go(); look("and has ended", s); close(s); close(l);
	l = listening(); c = connected(); s = accept(l, NULL, NULL); SECOND(write(s, "x", 1)); look("the second wrote to what the first accepted", c); let_go(); close(c); close(s); close(l);
	l = socket(AF_UNIX, SOCK_STREAM, 0); unlink(at.sun_path); bind(l, (void *)&at, sizeof at); SECOND(listen(l, 5)); c = connected(); look("the first bound, the second listened", c); let_go(); close(c); close(l);
	l = listening(); c = connected(); close(l); look("the listener closed before accept", c); close(c);
	(void)b;
}
static void pass(void)
{
	int s[2], over[2], back[2]; char b;
	printf("a descriptor passed on\n");
	socketpair(AF_UNIX, SOCK_STREAM, 0, over); pipe(back); fflush(stdout); helper = fork();
	if (!helper) { alarm(20); int got = take_fd(over[1]); write(back[1], "", 1); read(over[1], &b, 1); write(got, "x", 1); write(back[1], "", 1); read(over[1], &b, 1); _exit(0); }
	socketpair(AF_UNIX, SOCK_STREAM, 0, s); send_fd(over[0], s[1]); read(back[0], &b, 1); look("the second has it", s[0]); look("where it came through", over[0]);
	write(over[0], "x", 1); read(back[0], &b, 1); look("the second wrote", s[0]); close(s[1]); look("the first closed its own", s[0]); write(over[0], "x", 1); waitpid(helper, NULL, 0); look("the second has ended", s[0]);
	close(s[0]); close(over[0]); close(over[1]);
}
static void ends(void)
{
	int s[2], c, l; pid_t p; audit_token_t t; socklen_t n; char b[64];
	printf("ends\n");
#define PAIR(name, ...) do { socketpair(AF_UNIX, SOCK_STREAM, 0, s); __VA_ARGS__; look(name, s[0]); close(s[0]); close(s[1]); } while (0)
	PAIR("the other end closed", close(s[1]); s[1] = -1); PAIR("closed, with something to read", write(s[1], "x", 1); close(s[1]); s[1] = -1);
	PAIR("it shut down writing", shutdown(s[1], SHUT_WR)); PAIR("it shut down reading", shutdown(s[1], SHUT_RD)); PAIR("this end shut down writing", shutdown(s[0], SHUT_WR)); PAIR("this end shut down reading", shutdown(s[0], SHUT_RD));
	PAIR("it shut down reading, then closed", shutdown(s[1], SHUT_RD); close(s[1]); s[1] = -1);
	PAIR("it shut down both", shutdown(s[1], SHUT_RDWR)); PAIR("this end shut down both", shutdown(s[0], SHUT_RDWR)); PAIR("each shut down writing", shutdown(s[0], SHUT_WR); shutdown(s[1], SHUT_WR)); PAIR("each shut down writing, then closed", shutdown(s[0], SHUT_WR); shutdown(s[1], SHUT_WR); close(s[1]); s[1] = -1);
	printf("other sockets\n");
	c = socket(AF_UNIX, SOCK_STREAM, 0); look("not connected", c); close(c); c = socket(AF_UNIX, SOCK_DGRAM, 0); look("datagrams, not connected", c); close(c);
	socketpair(AF_UNIX, SOCK_DGRAM, 0, s); look("a pair for datagrams", s[0]); close(s[1]); look("a pair for datagrams, the other end closed", s[0]); close(s[0]);
	l = socket(AF_UNIX, SOCK_DGRAM, 0); unlink(at.sun_path); bind(l, (void *)&at, sizeof at); c = socket(AF_UNIX, SOCK_DGRAM, 0); connect(c, (void *)&at, sizeof at); look("datagrams, connected", c); close(c); close(l); unlink(at.sun_path);
	pipe(s); look("a pipe", s[0]); close(s[0]); close(s[1]); look("no descriptor", -1);
	printf("sizes\n"); socketpair(AF_UNIX, SOCK_STREAM, 0, s);
	for (int i = 0; i < 5; i++) { memset(b, 0x55, sizeof b); n = (socklen_t[]){ 0, 2, 4, 8, 64 }[i]; int r = getsockopt(s[0], SOL_LOCAL, LOCAL_PEERPID, b, &n); memcpy(&p, b, 4); printf("  pid, room for %d: %d %s, %d, %s\n", (int[]){ 0, 2, 4, 8, 64 }[i], r, r ? strerror(errno) : "", (int)n, n < 4 ? "-" : who(p)); }
	for (int i = 0; i < 4; i++) { memset(b, 0x55, sizeof b); n = (socklen_t[]){ 0, 8, 32, 64 }[i]; int r = getsockopt(s[0], SOL_LOCAL, LOCAL_PEERTOKEN, b, &n); memcpy(&t, b, sizeof t); printf("  token, room for %d: %d %s, %d, %s\n", (int[]){ 0, 8, 32, 64 }[i], r, r ? strerror(errno) : "", (int)n, n < 32 ? "-" : who(t.val[5])); }
	n = 4; int r = setsockopt(s[0], SOL_LOCAL, LOCAL_PEERPID, b, n); printf("  setting it: %d %s\n", r, r ? strerror(errno) : "");
	close(s[0]); close(s[1]);
}
static void users(void)
{
	int l, c, s;
	printf("the second is another user\n");
	l = listening(); chmod(at.sun_path, 0777); SECOND({ if (setgid(20) || setuid(501)) perror("  setuid"); c = connected(); look("501 looks at root's listener", c); });
	s = accept(l, NULL, NULL); look("root looks at 501", s); let_go(); close(s); close(l);
}
int main(void)
{
	if (geteuid()) { fprintf(stderr, "run it as root\n"); return 2; }
	first = getpid(); signal(SIGPIPE, SIG_IGN); snprintf(at.sun_path, sizeof at.sun_path, "/tmp/unix-peer-pid.%d", first); alarm(100);
	calls(); waiting(); turns(); listeners(); pass(); users(); ends(); unlink(at.sun_path);
	return 0;
}
