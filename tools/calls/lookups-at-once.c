// lookups-at-once: many threads that look names up at the same time must all get their answers.
//
// libinfo asks mDNSResponder for all of a process's lookups over one shared connection; whichever thread reads it hands
// the others theirs. In juicebox one of Bazel's first lookups once ended with "Unknown host" although mDNSResponder had
// answered it (2026-12-25, ci:21's checks), as another was under way.
//
//   xcrun clang -O1 -o /tmp/lookups-at-once lookups-at-once.c && /tmp/lookups-at-once [lookups, default 3000] [threads, default 2]
//
// Needs a network. Each thread asks for one name after the other; every one of them exists, so every call must succeed.
// How often a Mac fails here isn't measured yet (docs/burndown.md, S57). It gives up after three minutes.
#include <netdb.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

static const char* const names[] = {
	"github.com", "release-assets.githubusercontent.com", "codeload.github.com", "raw.githubusercontent.com",
	"api.github.com", "objects.githubusercontent.com", "bcr.bazel.build", "www.apple.com",
};
enum { name_count = sizeof(names) / sizeof(names[0]) };
static atomic_bool stop;
static long wanted = 3000;
static atomic_long started, lookups, failures, slow;

static double now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void* ask(void* argument) {
	for (long i = (long)argument; !atomic_load(&stop) && atomic_fetch_add(&started, 1) < wanted; i++) {
		struct addrinfo hints = {.ai_flags = AI_CANONNAME, .ai_family = AF_UNSPEC};
		struct addrinfo* found = NULL;
		double began = now();
		int error = getaddrinfo(names[i % name_count], NULL, &hints, &found);
		double took = now() - began;
		atomic_fetch_add(&lookups, 1);
		if (took > 2) {
			atomic_fetch_add(&slow, 1);
		}
		if (error != 0 && atomic_fetch_add(&failures, 1) < 10) {
			printf("%s: %s after %.3f s\n", names[i % name_count], gai_strerror(error), took);
		}
		if (found) {
			freeaddrinfo(found);
		}
	}
	return NULL;
}

int main(int argc, char** argv) {
	if (argc > 1) {
		wanted = atol(argv[1]);
	}
	int threads = argc > 2 ? atoi(argv[2]) : 2;
	pthread_t thread[64];
	if (threads > 64) {
		threads = 64;
	}
	for (long i = 0; i < threads; i++) {
		pthread_create(&thread[i], NULL, ask, (void*)i);
	}
	double began = now();
	while (atomic_load(&lookups) < wanted && now() - began < 180) {
		struct timespec nap = {.tv_nsec = 100000000};
		nanosleep(&nap, NULL);
	}
	atomic_store(&stop, true);
	for (int i = 0; i < threads; i++) {
		pthread_join(thread[i], NULL);
	}
	printf("%ld lookups by %d threads: %ld failed, %ld took over 2 s\n", atomic_load(&lookups), threads, atomic_load(&failures), atomic_load(&slow));
	return atomic_load(&failures) != 0;
}
