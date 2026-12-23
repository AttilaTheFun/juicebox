// session-inheritance: a program is in its parent's session however it was started.
//
// A process has its parent's audit session (getaudit_addr), and the servers know their callers by it: the window
// server lists the windows only to a caller in the desktop's session. juicebox kept each process's session in a file
// that a fork's child didn't have, so a program started by such a child (all that a shell starts from a subshell: a
// loop in a pipeline, `$(tool | cut -c1-9)`) was in launchd's session, 100000. CGWindowListCopyWindowInfo gave it
// nothing.
//
//   xcrun clang -O1 -o /tmp/session-inheritance session-inheritance.c && /tmp/session-inheritance
//
// Joins a session of its own first where it may (root), then asks from: a program it spawns, one a fork's child
// starts, one that child's child starts, and one whose parent has ended.
#include <bsm/audit.h>
#include <mach/mach.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

int main(int argc, char** argv) {
	struct auditinfo_addr mine;
	memset(&mine, 0, sizeof mine);
	getaudit_addr(&mine, sizeof mine);
	if (argc > 3) {
		// a program started somehow: is it in the session it should be, and does its token say so?
		int descriptor = atoi(argv[3]);
		audit_token_t token;
		mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;
		kern_return_t r = task_info(mach_task_self(), TASK_AUDIT_TOKEN, (task_info_t)&token, &count);
		int expected = atoi(argv[2]);
		char good = mine.ai_asid == expected && r == 0 && (int)token.val[6] == expected;
		printf("%-34s session %d, token %d: %s\n", argv[1], mine.ai_asid, r == 0 ? (int)token.val[6] : -1,
			good ? "right" : "WRONG");
		fflush(stdout);
		write(descriptor, good ? "y" : "n", 1);
		return 0;
	}
	if (geteuid() == 0) {
		mine.ai_asid = AU_ASSIGN_ASID;
		setaudit_addr(&mine, sizeof mine);
		getaudit_addr(&mine, sizeof mine);
	}
	printf("session %d\n", mine.ai_asid);
	fflush(stdout);
	int answers[2];
	pipe(answers);
	char expected[16], descriptor[16];
	snprintf(expected, sizeof expected, "%d", mine.ai_asid);
	snprintf(descriptor, sizeof descriptor, "%d", answers[1]);
	const char* names[] = { "spawned", "a fork's child's", "a fork's child's child's", "one whose parent has ended" };
	int good = 0;
	for (int i = 0; i < 4; i++) {
		char* arguments[] = { argv[0], (char*)names[i], expected, descriptor, NULL };
		pid_t started = 0;
		if (i > 0 && (started = fork()) == 0) {
			// (nothing asked about sessions here, as a shell doesn't)
			if (i == 2) {
				pid_t second = fork();
				if (second) {
					waitpid(second, NULL, 0);
					_exit(0);
				}
			}
			pid_t child;
			posix_spawn(&child, argv[0], NULL, NULL, arguments, environ);
			if (i < 3)
				waitpid(child, NULL, 0);
			_exit(0);
		}
		if (i == 0)
			posix_spawn(&started, argv[0], NULL, NULL, arguments, environ);
		char answer = 0;
		read(answers[0], &answer, 1);
		good += answer == 'y';
		waitpid(started, NULL, 0);
	}
	printf("%d of 4 right\n", good);
	return good == 4 ? 0 : 1;
}
