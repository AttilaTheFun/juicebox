// signal-during-exec: a signal with a handler, arriving while its process execs, must not hurt anything.
//
// juicebox#175: darlingserver answered an exec's checkout but kept it as the main thread's active call. A signal handled
// between that answer and the exec then "resumed" the finished call: a jump to an old context, on a stack given back and
// used again, which ended the server and with it every process.
//
//   xcrun clang -O1 -o /tmp/signal-during-exec signal-during-exec.c && /tmp/signal-during-exec [children, default 200]
//
// Each child installs a SIGURG handler (ignored again once it has exec'd) and execs /usr/bin/true, while its parent sends
// it SIGURG again and again. Every child must exit 0 (as on a Mac VM: 300 of 300).
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void handler(int signal) { (void)signal; }

int main(int argc, char** argv) {
	int children = argc > 1 ? atoi(argv[1]) : 200, good = 0;
	long signals = 0;
	for (int i = 0; i < children; i++) {
		pid_t child = fork();
		if (child < 0) {
			perror("fork");
			return 1;
		}
		if (child == 0) {
			struct sigaction action;
			memset(&action, 0, sizeof action);
			action.sa_handler = handler;
			sigaction(SIGURG, &action, NULL);
			execl("/usr/bin/true", "true", (char*)NULL);
			_exit(127);
		}
		int status = 0, sent = 0;
		pid_t done;
		while ((done = waitpid(child, &status, WNOHANG)) == 0) {
			kill(child, SIGURG);
			signals++;
			// (without a pause the child gets nowhere, and on a busy machine not with a short one either: it grows)
			usleep(50 + sent++ / 4);
		}
		if (i % 50 == 49)
			fprintf(stderr, "%d children\n", i + 1); // (so a slow run can be told from a stuck one)
		if (done == child && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
			good++;
		} else {
			printf("child %d: waitpid %d (errno %d), status 0x%x\n", i, (int)done, done < 0 ? errno : 0, status);
		}
	}
	printf("%d of %d children exited 0 (%ld signals sent)\n", good, children, signals);
	return good == children ? 0 : 1;
}
