// Each process in the process tables has its own user, not the caller's (S56): `ps`, `pgrep -u` and programs that pick
// processes by user read them. Run as a normal user and as root; every check is the same on a Mac.
//
//   xcrun clang -O1 -o /tmp/process-owners tools/calls/process-owners.c && /tmp/process-owners
//
// Exit status 0 when all are right.
#include <errno.h>
#include <libproc.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

static int wrong;

static void check(const char* what, int right)
{
	printf("%s %s\n", right ? "ok   " : "WRONG", what);
	wrong += !right;
}

// The table's entries for one question (KERN_PROC_UID and a user, say); the caller frees them.
static struct kinfo_proc* table(int what, int argument, int* count)
{
	int name[4] = { CTL_KERN, KERN_PROC, what, argument };
	size_t size = 0;
	*count = 0;
	if (sysctl(name, 4, NULL, &size, NULL, 0) != 0)
		return NULL;
	size += 200 * sizeof(struct kinfo_proc); // processes start while we ask
	struct kinfo_proc* list = malloc(size);
	if (list == NULL || sysctl(name, 4, list, &size, NULL, 0) != 0)
	{
		free(list);
		return NULL;
	}
	*count = (int)(size / sizeof(struct kinfo_proc));
	return list;
}

static int table_has(int what, int argument, pid_t pid)
{
	int count, found = 0;
	struct kinfo_proc* list = table(what, argument, &count);
	for (int i = 0; i < count; i++)
		found |= list[i].kp_proc.p_pid == pid;
	free(list);
	return found;
}

static int list_has(uint32_t type, uid_t user, pid_t pid)
{
	static pid_t pids[20000];
	int found = 0, size = proc_listpids(type, user, pids, sizeof(pids));
	for (int i = 0; i < size / (int)sizeof(pid_t); i++)
		found |= pids[i] == pid;
	return found;
}

// the users and groups the table gives for one process
static int owner(pid_t pid, uid_t* user, uid_t* real, gid_t* group, gid_t* real_group)
{
	int count;
	struct kinfo_proc* one = table(KERN_PROC_PID, pid, &count);
	if (count == 1)
	{
		*user = one->kp_eproc.e_ucred.cr_uid;
		*real = one->kp_eproc.e_pcred.p_ruid;
		*group = one->kp_eproc.e_ucred.cr_groups[0];
		*real_group = one->kp_eproc.e_pcred.p_rgid;
	}
	free(one);
	return count == 1;
}

int main(void)
{
	pid_t self = getpid();
	uid_t me = geteuid(), user = -1, real = -1;
	gid_t group = -1, real_group = -1;
	struct proc_bsdshortinfo info;
	char line[160];

	printf("user %d (real %d), group %d (real %d)\n", me, getuid(), getegid(), getgid());

	int known = owner(1, &user, &real, &group, &real_group);
	snprintf(line, sizeof(line), "launchd is root's: user %d, real %d, group %d, real %d", user, real, group, real_group);
	check(line, known && user == 0 && real == 0 && group == 0 && real_group == 0);
	known = owner(self, &user, &real, &group, &real_group);
	snprintf(line, sizeof(line), "this program is its user's: user %d, real %d, group %d, real %d", user, real, group, real_group);
	check(line, known && user == me && real == getuid() && group == getegid() && real_group == getgid());

	check("root's processes, by user: launchd is one", table_has(KERN_PROC_UID, 0, 1) && table_has(KERN_PROC_RUID, 0, 1));
	check("this user's processes, by user: this program is one", table_has(KERN_PROC_UID, me, self) && table_has(KERN_PROC_RUID, getuid(), self));
	check("proc_listpids: root's have launchd", list_has(PROC_UID_ONLY, 0, 1) && list_has(PROC_RUID_ONLY, 0, 1));
	check("proc_listpids: this user's have this program", list_has(PROC_UID_ONLY, me, self) && list_has(PROC_RUID_ONLY, getuid(), self));

	int size = proc_pidinfo(1, PROC_PIDT_SHORTBSDINFO, 0, &info, sizeof(info));
	snprintf(line, sizeof(line), "proc_pidinfo: launchd's user %d, real %d", info.pbsi_uid, info.pbsi_ruid);
	check(line, size == sizeof(info) && info.pbsi_uid == 0 && info.pbsi_ruid == 0);

	// a process that has ended, until its parent collects it
	int came[2];
	char none;
	pipe(came);
	pid_t child = fork();
	if (child == 0)
		_exit(0);
	close(came[1]);
	read(came[0], &none, 1); // (the end of the pipe: the child is gone)
	close(came[0]);
	usleep(100000);
	user = real = -1;
	known = owner(child, &user, &real, &group, &real_group);
	snprintf(line, sizeof(line), "a child that has ended is its user's: listed %d, user %d, real %d", known, user, real);
	check(line, known && user == me && real == getuid());
	check("  and among this user's processes, not root's", table_has(KERN_PROC_UID, me, child) && (me == 0 || (!table_has(KERN_PROC_UID, 0, child) && !list_has(PROC_UID_ONLY, 0, child))));
	waitpid(child, NULL, 0);

	// processes that start and end while the tables are read: 300 of them, by a child
	pid_t starter = fork();
	if (starter == 0)
	{
		char* arguments[] = { "/usr/bin/true", NULL };
		for (int i = 0; i < 300; i++)
		{
			pid_t one;
			if (posix_spawn(&one, arguments[0], NULL, NULL, arguments, NULL) != 0)
				_exit(1);
			waitpid(one, NULL, 0);
		}
		_exit(0);
	}
	int seen = 0, others = 0, lists = 0, status = 0;
	while (waitpid(starter, &status, WNOHANG) == 0)
	{
		int count;
		struct kinfo_proc* list = table(KERN_PROC_ALL, 0, &count);
		for (int i = 0; i < count; i++)
		{
			if (list[i].kp_eproc.e_ppid != starter)
				continue;
			seen++;
			if (list[i].kp_eproc.e_ucred.cr_uid != me || list[i].kp_eproc.e_pcred.p_ruid != getuid())
				others++;
		}
		free(list);
		lists++;
	}
	printf("      (%d lists had %d of them)\n", lists, seen);
	check("processes that start and end while the tables are read are their user's", status == 0 && seen > 0 && others == 0);

	if (me != 0)
	{
		check("this user's processes don't have launchd", !table_has(KERN_PROC_UID, me, 1) && !list_has(PROC_UID_ONLY, me, 1));
		check("root's processes don't have this program", !table_has(KERN_PROC_UID, 0, self) && !list_has(PROC_UID_ONLY, 0, self));
	}
	else
	{
		// a child that becomes another user, for good and only in effect
		for (int effective = 0; effective < 2; effective++)
		{
			int ready[2];
			char byte;
			pipe(ready);
			pid_t child = fork();
			if (child == 0)
			{
				int failed = effective ? seteuid(501) : (setgid(20) || setuid(501));
				write(ready[1], failed ? "n" : "y", 1);
				pause();
				_exit(0);
			}
			read(ready[0], &byte, 1);
			known = owner(child, &user, &real, &group, &real_group);
			snprintf(line, sizeof(line), "a child after %s: user %d, real %d, group %d, real %d", effective ? "seteuid(501)" : "setgid(20) and setuid(501)", user, real, group, real_group);
			check(line, byte == 'y' && known && user == 501 && real == (effective ? 0 : 501) && group == (effective ? getegid() : 20) && real_group == (effective ? getgid() : 20));
			check("  it is found by its user", table_has(KERN_PROC_UID, 501, child) && list_has(PROC_UID_ONLY, 501, child));
			check(effective ? "  and by its real user, root" : "  and not among root's",
				effective ? table_has(KERN_PROC_RUID, 0, child) && list_has(PROC_RUID_ONLY, 0, child) : !table_has(KERN_PROC_UID, 0, child) && !list_has(PROC_UID_ONLY, 0, child));
			kill(child, SIGKILL);
			waitpid(child, NULL, 0);
			close(ready[0]);
			close(ready[1]);
		}
	}

	printf(wrong ? "%d wrong\n" : "all right\n", wrong);
	return wrong != 0;
}
