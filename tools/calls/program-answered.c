// What the system says of the program that answers for another one (the one that started it), when that program's file is opened
// for writing, has other contents or is emptied, and when it has ended: program-answered.sh runs it.
//   program-answered <program> <the other one>      says it in eight cases
//   program-answered start <other> <pipe>   starts the other one, says its number, and waits for its input to end
//   <the other one> ask                     a line of input: says who answers for it; no more input: ends
#include <errno.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
extern int responsibility_spawnattrs_setdisclaim(posix_spawnattr_t*, int);
static char me[1024];

static void say(void)
{
	audit_token_t token;
	mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;
	task_info(mach_task_self(), TASK_AUDIT_TOKEN, (task_info_t) &token, &count);
	char path[1024] = "", identifier[256] = "", list[1024] = "";
	uint64_t path_length = sizeof(path), identifier_length = sizeof(identifier), list_length = sizeof(list);
	uint32_t status[2] = { 0 };
	audit_token_t answers = { 0 };
	uint64_t asked[25] = { (uint64_t) getpid(), token.val[7] };
	asked[0x10 / 8] = (uint64_t) &answers; asked[0x98 / 8] = (uint64_t) status;
	asked[0x18 / 8] = (uint64_t) &path_length; asked[0x20 / 8] = (uint64_t) path;
	asked[0x40 / 8] = (uint64_t) &identifier_length; asked[0x48 / 8] = (uint64_t) identifier;
	asked[0x60 / 8] = (uint64_t) &list_length; asked[0x68 / 8] = (uint64_t) list;
	if (syscall(381 /* __mac_syscall */, "Quarantine", 0xb6, asked) != 0) { printf("%s\n", strerror(errno)); fflush(stdout); return; }
	const char* name = strrchr(path, '/');
	const pid_t who = (pid_t) answers.val[5];
	printf("%s answers, its program %s, its identifier %s, its status %08x, its entitlements %s\n", who == getpid() ? "itself" : who == getppid() ? "its starter" : who ? "another" : "nobody",
		name ? name + 1 : "not said", identifier[0] ? identifier : "not said", status[0], memmem(list, list_length < sizeof(list) ? list_length : 0, "security.first", 14) ? "first" : list_length ? "others" : "none");
	fflush(stdout);
}

static pid_t start(const char* program, char** arguments, int in, int out, int give_up)
{
	posix_spawn_file_actions_t actions; posix_spawnattr_t attributes; pid_t child = 0;
	posix_spawn_file_actions_init(&actions); posix_spawnattr_init(&attributes);
	posix_spawnattr_setflags(&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);
	posix_spawn_file_actions_adddup2(&actions, in, 0); posix_spawn_file_actions_adddup2(&actions, out, 1); posix_spawn_file_actions_adddup2(&actions, 2, 2);
	// (the other one's input and output are handed through)
	if (give_up) { posix_spawn_file_actions_adddup2(&actions, give_up, 3); responsibility_spawnattrs_setdisclaim(&attributes, 1); }
	int error = posix_spawn(&child, program, &actions, &attributes, arguments, environ);
	if (error) { printf("%s doesn't start: %s\n", program, strerror(error)); exit(2); }
	return child;
}

static void write_over(int fd, const char* other)
{
	char bytes[65536];
	ssize_t length;
	int from = open(other, O_RDONLY);
	while ((length = read(from, bytes, sizeof(bytes))) > 0)
		if (write(fd, bytes, length) != length) { printf("  writing to it: %s\n", strerror(errno)); break; }
	close(from);
}

int main(int count, char** given)
{
	uint32_t room = sizeof(me);
	_NSGetExecutablePath(me, &room);
	signal(SIGPIPE, SIG_IGN);
	if (count > 1 && !strcmp(given[1], "ask"))
	{
		char byte;
		while (read(0, &byte, 1) == 1) say();
		return 0;
	}
	if (count > 2 && !strcmp(given[1], "start")) // its input: ends it; 3: the other one's input; its output is the other one's
	{
		start(given[2], (char*[]) { given[2], "ask", NULL }, 3, 1, 0);
		close(3);
		char byte;
		while (read(0, &byte, 1) == 1) {}
		return 0;
	}
	for (int ended = 0; ended < 2; ended++)
		for (int opened = 0; opened < 4; opened++)
		{
			int ends[2], asks[2], says[2], status;
			pipe(ends); pipe(asks); pipe(says);
			char copy[1100];
			snprintf(copy, sizeof(copy), "%s.%d%d", given[1], ended, opened); // (each its own file: first, copied by the script)
			pid_t starter = start(copy, (char*[]) { copy, "start", given[2], NULL }, ends[0], says[1], asks[0]);
			close(ends[0]); close(asks[0]); close(says[1]);
			FILE* answers = fdopen(says[0], "r");
			char line[2048];
			printf("== the starter %s, its file %s\n", ended ? "has ended" : "runs", opened == 3 ? "was emptied" : opened > 1 ? "has the other one's contents" : opened ? "was opened for writing" : "is as it was");
			write(asks[1], "?", 1);
			printf("  before: %s", fgets(line, sizeof(line), answers) ? line : "no answer\n");
			if (ended) { close(ends[1]); waitpid(starter, &status, 0); usleep(300000); }
			if (opened) { int fd = open(copy, O_WRONLY | (opened == 3 ? O_TRUNC : 0)); if (fd < 0) printf("  opening it: %s\n", strerror(errno)); else { if (opened == 2) write_over(fd, given[2]); close(fd); } }
			write(asks[1], "?", 1);
			printf("  then: %s", fgets(line, sizeof(line), answers) ? line : "no answer\n");
			close(asks[1]); fclose(answers);
			if (!ended) { close(ends[1]); waitpid(starter, &status, 0); }
		}
	return 0;
}
