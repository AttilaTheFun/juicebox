// pthread_setugid_np(), the identity that a thread assumes for itself, and what it starts then. Run as root and as a user;
// user-ids.sh compares the lines with a Mac's.
#include <dispatch/dispatch.h>
#include <errno.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/kauth.h>
#include <sys/wait.h>
#include <unistd.h>
extern int pthread_setugid_np(uid_t, gid_t);
extern int pthread_getugid_np(uid_t *, gid_t *);
static void now(const char *what, int r)
{
	int e = errno; uid_t u = 7; gid_t g = 7; errno = 0; int a = pthread_getugid_np(&u, &g);
	printf("  %s = %d%s%s; uid %d euid %d gid %d egid %d; assumed: %s %d %d\n", what, r, r ? " " : "", r ? strerror(e) : "", getuid(), geteuid(), getgid(), getegid(), a ? strerror(errno) : "yes", u, g);
}
#define TRY(call) do { errno = 0; int r = call; now(#call, r); } while (0)
static int step; static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t c = PTHREAD_COND_INITIALIZER;
static void at(int n) { pthread_mutex_lock(&m); while (step < n) pthread_cond_wait(&c, &m); pthread_mutex_unlock(&m); }
static void go(int n) { pthread_mutex_lock(&m); step = n; pthread_cond_broadcast(&c); pthread_mutex_unlock(&m); }
static void *other(void *x)
{
	at(1); now("another thread meanwhile", 0); TRY(pthread_setugid_np(502, 12)); go(2);
	return NULL; // (ends without giving it up)
}
static void *child(void *x) { now("a thread that it started", 0); return NULL; }
static int same, others;
static void *count(void *x) { uid_t u; gid_t g; int has = pthread_getugid_np(&u, &g) == 0 && u == 501 && g == 20 && geteuid() == 501; __sync_fetch_and_add(has ? &same : &others, 1); usleep(1000); return NULL; }
static void *grandchild(void *x) { pthread_t t; pthread_create(&t, NULL, count, NULL); pthread_join(t, NULL); return NULL; }
static void queued(void *x) { now("a workqueue thread", 0); }
static void started(const char *what, void *(*start)(void *))
{
	pthread_t t[100]; same = others = 0;
	for (int r = 0; r < 10; r++) { for (int i = 0; i < 100; i++) if (pthread_create(&t[i], NULL, start, NULL)) { printf("  no thread\n"); return; } for (int i = 0; i < 100; i++) pthread_join(t[i], NULL); }
	printf("  %s: %d with the identity, %d without\n", what, same, others);
}
int main(void)
{
	pthread_t t, k;
	setvbuf(stdout, 0, _IOLBF, 0); printf("settid as %d\n", geteuid());
	TRY(pthread_setugid_np(KAUTH_UID_NONE, KAUTH_GID_NONE));
	pthread_create(&t, NULL, other, NULL);
	TRY(pthread_setugid_np(501, 20)); go(1); at(2); pthread_join(t, NULL);
	now("after the other thread", 0);
	pthread_create(&k, NULL, child, NULL); pthread_join(k, NULL);
	started("1000 threads that it started", count); started("1000 threads that those started", grandchild);
	dispatch_sync_f(dispatch_get_global_queue(0, 0), NULL, queued);
	dispatch_group_t q = dispatch_group_create(); dispatch_group_async_f(q, dispatch_get_global_queue(0, 0), NULL, queued); dispatch_group_wait(q, DISPATCH_TIME_FOREVER);
	pid_t p = fork(); if (!p) { now("a child of fork()", 0); TRY(seteuid(0)); TRY(pthread_setugid_np(502, 20)); _exit(0); } waitpid(p, NULL, 0);
	printf("  a program that it starts: "); fflush(stdout); char *id[] = { "id", "-u", NULL }, *none[] = { NULL }; int e = posix_spawn(&p, "/usr/bin/id", NULL, NULL, id, none); if (e) printf("not started: %s\n", strerror(e)); else waitpid(p, NULL, 0);
	TRY(pthread_setugid_np(502, 20)); TRY(seteuid(501)); TRY(seteuid(0));
	TRY(pthread_setugid_np(KAUTH_UID_NONE, KAUTH_GID_NONE)); TRY(pthread_setugid_np(KAUTH_UID_NONE, KAUTH_GID_NONE));
	for (int i = 0; i < 1000; i++) if (pthread_setugid_np(501, 20) || pthread_setugid_np(KAUTH_UID_NONE, KAUTH_GID_NONE)) { TRY(-1); break; }
	now("a thousand times", 0); started("1000 threads after it was given up", count); TRY(pthread_setugid_np(0, 0));
	return 0;
}
