// An EVFILT_EXCEPT knote must go with its socket's close, as XNU's knote_fdclose drops every knote on the descriptor
// (darling-libkqueue except-closed-fd). A stream socketpair; an EVFILT_EXCEPT knote (NOTE_OOB) on one end; that end
// closed. The peer must then see the end of the stream (read 0): on a Mac it does. A knote left behind keeps a
// duplicate of the closed socket open, and the peer reads EAGAIN instead. Then the next socket given the same number:
// an EVFILT_EXCEPT EV_ADD on it must watch it, not the old one (with its own peer open, it reports nothing).
//   clang -O1 except-closed-fd.c -o except-closed-fd && ./except-closed-fd
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <unistd.h>

int main(void) {
    int kq = kqueue(), sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv)) { perror("socketpair"); return 2; }
    struct kevent64_s add = { .ident = (uint64_t) sv[0], .filter = EVFILT_EXCEPT, .flags = EV_ADD, .fflags = NOTE_OOB };
    if (kevent64(kq, &add, 1, NULL, 0, 0, NULL) < 0) { perror("EVFILT_EXCEPT"); return 2; }
    int closed = sv[0];
    close(sv[0]);
    fcntl(sv[1], F_SETFL, O_NONBLOCK);
    usleep(100000);
    char c;
    ssize_t n = read(sv[1], &c, 1);
    int end = n == 0;
    printf("after closing the watched end (fd %d): the peer read %zd%s: %s\n", closed, n, n < 0 ? (errno == EAGAIN ? " (EAGAIN)" : "") : "",
           end ? "the end, as on a Mac" : "NOT the end: the closed socket is still open somewhere");
    // the next socket given that number, its own peer open: its EVFILT_EXCEPT knote must report nothing. A knote left
    // from the closed socket would be found by EV_ADD and report the old socket's end once the old peer goes too.
    close(sv[1]);
    int s2[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, s2);
    int fresh = s2[0] == closed ? s2[0] : s2[1] == closed ? s2[1] : -1;
    int ok2 = 1;
    if (fresh >= 0) {
        struct kevent64_s add2 = { .ident = (uint64_t) fresh, .filter = EVFILT_EXCEPT, .flags = EV_ADD, .fflags = NOTE_OOB };
        kevent64(kq, &add2, 1, NULL, 0, 0, NULL);
        struct kevent64_s ev; struct timespec wait = { 0, 300000000 };
        int got = kevent64(kq, NULL, 0, &ev, 1, 0, &wait);
        ok2 = got == 0;
        printf("the next socket given fd %d (its peer open): its EVFILT_EXCEPT knote %s\n", fresh,
               ok2 ? "reported nothing, as on a Mac" : (ev.flags & EV_EOF) ? "reported EV_EOF: the closed socket's knote, still there" : "reported an event it shouldn't");
    } else {
        printf("(the next socket didn't get fd %d; the second check skipped)\n", closed);
    }
    return end && ok2 ? 0 : 1;
}
