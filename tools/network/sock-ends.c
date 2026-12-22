// What EVFILT_SOCK says at a socket's real ends, beside sock-connect-race.c (which checks it never says so falsely).
// For each case, a socket with an EVFILT_SOCK knote for every note (EV_CLEAR, as Network.framework's), the case's
// action, then every event the knote gives within 500 ms: the notes ORed together, EV_EOF, the last data, and how long
// after the action the first note of each kind came. Printed one line a case, to compare with a Mac's (run it on both;
// the output has no addresses, times are rounded to 10 ms). Also getpeername() on a Unix stream socket whose peer
// has closed, which darling-xnu's socket_state() relies on (a peer still named: the end is a disconnect).
//   clang -O1 sock-ends.c -o sock-ends && ./sock-ends
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef EVFILT_SOCK
#define EVFILT_SOCK (-13)
#endif
static const struct { unsigned bit; const char *name; } kNotes[] = {
    { 0x1, "CONNRESET" }, { 0x2, "READCLOSED" }, { 0x4, "WRITECLOSED" }, { 0x8, "TIMEOUT" }, { 0x10, "NOSRCADDR" },
    { 0x20, "IFDENIED" }, { 0x40, "SUSPEND" }, { 0x80, "RESUME" }, { 0x100, "KEEPALIVE" }, { 0x200, "ADAPTIVE_WTIMO" },
    { 0x400, "ADAPTIVE_RTIMO" }, { 0x800, "CONNECTED" }, { 0x1000, "DISCONNECTED" }, { 0x2000, "CONNINFO_UPDATED" },
    { 0x4000, "NOTIFY_ACK" },
};

static double now(void) { struct timeval t; gettimeofday(&t, NULL); return t.tv_sec + t.tv_usec / 1e6; }

static struct sockaddr_un unix_address(const char *tag) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "/tmp/sock-ends-%d-%s.sock", getpid(), tag);
    unlink(a.sun_path);
    return a;
}

static int unix_listener(struct sockaddr_un *a) {
    int l = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(l, (struct sockaddr *) a, sizeof *a) || listen(l, 16)) { perror("listener"); exit(2); }
    return l;
}

static int kq_watch(int fd) {
    int kq = kqueue();
    struct kevent64_s add = { .ident = (uint64_t) fd, .filter = EVFILT_SOCK, .flags = EV_ADD | EV_CLEAR, .fflags = 0xffff };
    if (kevent64(kq, &add, 1, NULL, 0, 0, NULL) < 0) printf("  (EVFILT_SOCK on fd: %s)\n", strerror(errno));
    return kq;
}

// Every event within `ms` from now: says the notes, EV_EOF, data, and when each note first came after `t0`
static void collect(const char *name, int kq, double t0, int ms) {
    unsigned seen = 0, eof = 0; long long data = 0; int events = 0;
    int first[15]; for (int i = 0; i < 15; i++) first[i] = -1;
    double end = now() + ms / 1000.0;
    for (;;) {
        double left = end - now();
        if (left <= 0) break;
        struct timespec ts = { (time_t) left, (long) ((left - (time_t) left) * 1e9) };
        struct kevent64_s ev;
        int n = kevent64(kq, NULL, 0, &ev, 1, 0, &ts);
        if (n <= 0) break;
        events++;
        int at = (int) ((now() - t0) * 100 + 0.5) * 10;
        for (int i = 0; i < 15; i++)
            if ((ev.fflags & kNotes[i].bit) && first[i] < 0) first[i] = at;
        seen |= ev.fflags; eof |= (ev.flags & EV_EOF) != 0; data = ev.data;
    }
    printf("%-44s events %s, notes", name, events ? "yes" : "none");
    for (int i = 0; i < 15; i++)
        if (seen & kNotes[i].bit) printf(" %s(%d ms)", kNotes[i].name, first[i]);
    printf("%s, data %lld\n", eof ? ", EV_EOF" : "", data);
}

// a connected Unix stream pair: c (watched, the client) and s (the server's end)
static void unix_pair(const char *tag, int *c, int *s, int *kq, int *l) {
    struct sockaddr_un a = unix_address(tag);
    *l = unix_listener(&a);
    *c = socket(AF_UNIX, SOCK_STREAM, 0);
    *kq = kq_watch(*c);
    if (connect(*c, (struct sockaddr *) &a, sizeof a)) { perror("connect"); exit(2); }
    *s = accept(*l, NULL, NULL);
    unlink(a.sun_path);
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    int c, s, kq, l;

    // 0. connected, nothing more (the baseline the cases differ from)
    unix_pair("base", &c, &s, &kq, &l);
    collect("unix stream: connected", kq, now(), 500);
    close(c); close(s); close(l); close(kq);

    // 1. the peer closes after the connection; and getpeername() then
    unix_pair("close", &c, &s, &kq, &l);
    collect("unix stream: connected (drained)", kq, now(), 200);
    double t = now(); close(s);
    collect("unix stream: the peer closes", kq, t, 500);
    { struct sockaddr_un p; socklen_t n = sizeof p;
      int r = getpeername(c, (struct sockaddr *) &p, &n);
      printf("%-44s %s\n", "unix stream: getpeername after the peer closed", r == 0 ? "names a peer" : strerror(errno)); }
    close(c); close(l); close(kq);

    // 2. a connect that fails: nothing listening at a bound path (refused); no such path
    { struct sockaddr_un a = unix_address("refused");
      int b = socket(AF_UNIX, SOCK_STREAM, 0); bind(b, (struct sockaddr *) &a, sizeof a); // bound, not listening
      c = socket(AF_UNIX, SOCK_STREAM, 0); kq = kq_watch(c); t = now();
      int r = connect(c, (struct sockaddr *) &a, sizeof a);
      printf("%-44s connect: %s\n", "unix stream: refused", r == 0 ? "connected" : strerror(errno));
      collect("unix stream: refused", kq, t, 500);
      close(c); close(b); close(kq); unlink(a.sun_path);
      struct sockaddr_un missing = unix_address("missing");
      c = socket(AF_UNIX, SOCK_STREAM, 0); kq = kq_watch(c); t = now();
      r = connect(c, (struct sockaddr *) &missing, sizeof missing);
      printf("%-44s connect: %s\n", "unix stream: no such path", r == 0 ? "connected" : strerror(errno));
      collect("unix stream: no such path", kq, t, 500);
      close(c); close(kq); }

    // 3. shutdown, each direction, from each side
    static const struct { const char *name; int side, how; } shuts[] = {
        { "unix stream: shutdown(SHUT_WR) here", 0, SHUT_WR }, { "unix stream: shutdown(SHUT_RD) here", 0, SHUT_RD },
        { "unix stream: shutdown(SHUT_WR) by the peer", 1, SHUT_WR }, { "unix stream: shutdown(SHUT_RD) by the peer", 1, SHUT_RD },
    };
    for (int i = 0; i < 4; i++) {
        unix_pair("shut", &c, &s, &kq, &l);
        // (the connect's own notes taken first)
        { struct timespec z = { 0, 200000000 }; struct kevent64_s ev; while (kevent64(kq, NULL, 0, &ev, 1, 0, &z) > 0) {} }
        t = now(); shutdown(shuts[i].side ? s : c, shuts[i].how);
        collect(shuts[i].name, kq, t, 500);
        close(c); close(s); close(l); close(kq);
    }

    // 4. datagram sockets, connected and not: UDP and Unix
    { int u = socket(AF_INET, SOCK_DGRAM, 0); kq = kq_watch(u);
      collect("udp: not connected", kq, now(), 300);
      struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(9), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
      t = now(); connect(u, (struct sockaddr *) &to, sizeof to);
      collect("udp: connected to loopback", kq, t, 300);
      close(u); close(kq);
      struct sockaddr_un a = unix_address("dgram");
      int r = socket(AF_UNIX, SOCK_DGRAM, 0); bind(r, (struct sockaddr *) &a, sizeof a);
      int d = socket(AF_UNIX, SOCK_DGRAM, 0); kq = kq_watch(d);
      collect("unix dgram: not connected", kq, now(), 300);
      t = now(); connect(d, (struct sockaddr *) &a, sizeof a);
      collect("unix dgram: connected", kq, t, 300);
      t = now(); close(r);
      collect("unix dgram: the peer closes", kq, t, 300);
      close(d); close(kq); unlink(a.sun_path); }
    return 0;
}
