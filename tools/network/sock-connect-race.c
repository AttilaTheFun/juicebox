// EVFILT_SOCK must never say a live Unix-socket connection is disconnected (darling-xnu socket-state-race,
// docs/burndown.md S17). A Unix server accepts and keeps every connection. Each round: a new stream socket, an
// EVFILT_SOCK knote on it for every note (as Network.framework's), then connect() on this thread while another thread
// collects the kqueue's events (so the knote is looked at while the connect completes), and getppid() churn on four
// more to widen the window. Any NOTE_DISCONNECTED, NOTE_READCLOSED or NOTE_WRITECLOSED, or EV_EOF, for a connection
// whose peer is there is a failure; NOTE_CONNECTED is counted. A Mac: 0 wrong. Exit status 0 when so.
//   clang -O1 sock-connect-race.c -o sock-connect-race && ./sock-connect-race [rounds]
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef EVFILT_SOCK
#define EVFILT_SOCK (-13)
#endif
#define NOTE_READCLOSED 0x00000002
#define NOTE_WRITECLOSED 0x00000004
#define NOTE_CONNECTED 0x00000800
#define NOTE_DISCONNECTED 0x00001000
#define NOTES_ALL 0x0000ffff

static atomic_int stop, wrong, connected_notes;
static int kq;

static void *collect(void *unused) {
    (void) unused;
    struct kevent64_s ev[16];
    struct timespec tick = { 0, 1000000 };
    while (!atomic_load(&stop)) {
        int n = kevent64(kq, NULL, 0, ev, 16, 0, &tick);
        for (int i = 0; i < n; i++) {
            if (ev[i].filter != EVFILT_SOCK)
                continue;
            if (ev[i].fflags & NOTE_CONNECTED)
                atomic_fetch_add(&connected_notes, 1);
            if ((ev[i].fflags & (NOTE_DISCONNECTED | NOTE_READCLOSED | NOTE_WRITECLOSED)) || (ev[i].flags & EV_EOF)) {
                if (atomic_fetch_add(&wrong, 1) < 5)
                    printf("fd %llu: fflags 0x%x flags 0x%x data %lld on a live connection\n", (unsigned long long) ev[i].ident,
                           ev[i].fflags, ev[i].flags, (long long) ev[i].data);
            }
        }
    }
    return NULL;
}

static void *churn(void *unused) {
    (void) unused;
    while (!atomic_load(&stop))
        (void) getppid();
    return NULL;
}

static void *serve(void *arg) {
    int listener = *(int *) arg;
    for (;;) {
        int c = accept(listener, NULL, NULL); // (kept: the peer stays)
        if (c < 0)
            return NULL;
    }
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    int rounds = argc > 1 ? atoi(argv[1]) : 2000;
    struct rlimit files = { 8192, 8192 }; // (the server keeps every connection it accepted)
    setrlimit(RLIMIT_NOFILE, &files);
    struct sockaddr_un address = { .sun_family = AF_UNIX };
    snprintf(address.sun_path, sizeof address.sun_path, "/tmp/sock-connect-race-%d.sock", getpid());
    unlink(address.sun_path);
    int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(listener, (struct sockaddr *) &address, sizeof address) || listen(listener, 1024)) {
        printf("server: %s\n", strerror(errno));
        return 2;
    }
    kq = kqueue();
    pthread_t threads[6];
    pthread_create(&threads[0], NULL, serve, &listener);
    pthread_create(&threads[1], NULL, collect, NULL);
    for (int i = 2; i < 6; i++)
        pthread_create(&threads[i], NULL, churn, NULL);

    int *fds = calloc(rounds, sizeof(int)), made = 0;
    for (int r = 0; r < rounds; r++) {
        int s = socket(AF_UNIX, SOCK_STREAM, 0);
        if (s < 0)
            break; // (out of descriptors: as many rounds as there were)
        struct kevent64_s add = { .ident = (uint64_t) s, .filter = EVFILT_SOCK, .flags = EV_ADD | EV_CLEAR, .fflags = NOTES_ALL };
        if (kevent64(kq, &add, 1, NULL, 0, 0, NULL) < 0) {
            printf("EVFILT_SOCK: %s\n", strerror(errno));
            return 2;
        }
        if (connect(s, (struct sockaddr *) &address, sizeof address) < 0) {
            printf("connect %d: %s\n", r, strerror(errno));
            close(s);
            break;
        }
        fds[made++] = s;
        if (made % 200 == 0) { // (a few hundred at a time: closed while the knotes go, after their events were taken)
            usleep(20000);
            for (int i = 0; i < made; i++) {
                struct kevent64_s del = { .ident = (uint64_t) fds[i], .filter = EVFILT_SOCK, .flags = EV_DELETE };
                kevent64(kq, &del, 1, NULL, 0, 0, NULL);
                close(fds[i]);
            }
            made = 0;
        }
    }
    usleep(50000);
    atomic_store(&stop, 1);
    for (int i = 1; i < 6; i++)
        pthread_join(threads[i], NULL);
    printf("%d connections made with an EVFILT_SOCK knote while it was looked at: %d NOTE_CONNECTED, %d said disconnected "
           "or closed while their peer was there\n", rounds, atomic_load(&connected_notes), atomic_load(&wrong));
    unlink(address.sun_path);
    return atomic_load(&wrong) == 0 ? 0 : 1;
}
